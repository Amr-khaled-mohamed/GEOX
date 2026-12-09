// Conversion tools, raster management and Spatial Analyst / 3D Analyst surface tools on GDAL.
#include "gp/NativeCommon.h"

#include "data/GdalEnv.h"
#include "gp/GpTools.h"

#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QObject>
#include <QRegularExpression>

#include <gdal_alg.h>
#include <gdal_utils.h>
#include <ogr_spatialref.h>

#include <cmath>
#include <vector>

namespace cartova::gp::native {

using namespace def;
using namespace util;

namespace {

QString tr(const char *s) { return QObject::tr(s); }
const QString kConv = QStringLiteral("Conversion Tools");
const QString kDM = QStringLiteral("Data Management Tools");
const QString kSA = QStringLiteral("Spatial Analyst Tools");
const QString k3D = QStringLiteral("3D Analyst Tools");

int CPL_STDCALL gdalProgress(double complete, const char *, void *user)
{
    auto *ctx = static_cast<Ctx *>(user);
    if (ctx->progress)
        ctx->progress(complete);
    return ctx->cancelled() ? FALSE : TRUE;
}

QList<QByteArray> argvOf(const QStringList &a)
{
    QList<QByteArray> out;
    for (const QString &s : a)
        out << s.toUtf8();
    return out;
}
std::vector<char *> ptrs(QList<QByteArray> &l)
{
    std::vector<char *> v;
    for (QByteArray &b : l)
        v.push_back(b.data());
    v.push_back(nullptr);
    return v;
}

GDALDatasetUniquePtr openRaster(const QString &path, Ctx &ctx)
{
    const QString p = QDir::fromNativeSeparators(path.trimmed());
    GDALDatasetUniquePtr ds(GDALDataset::Open(gdal::openName(p).constData(), GDAL_OF_RASTER | GDAL_OF_READONLY));
    if (!ds)
        ctx.fail(tr("ERROR 000865: Input raster %1 does not exist or is not supported. %2").arg(QDir::toNativeSeparators(path), gdal::lastErrorMessage()));
    return ds;
}

bool rasterDone(const QString &out, Ctx &ctx)
{
    ctx.outputs << QDir::toNativeSeparators(out);
    ctx.info(tr("Raster written: %1").arg(QDir::toNativeSeparators(out)));
    return true;
}

// --- Conversion (vector) ---------------------------------------------------------------

bool translateVector(const QString &inPath, const QString &outPath, const QString &where, bool table, Ctx &ctx)
{
    InLayer in;
    if (!openIn(inPath, false, in, ctx))
        return false;
    if (!where.isEmpty() && in.layer->SetAttributeFilter(where.toUtf8().constData()) != OGRERR_NONE)
        return ctx.fail(tr("ERROR 000358: Invalid expression %1").arg(where));
    OutLayer out;
    if (!createOut(outPath, in.layer->GetSpatialRef(), table ? wkbNone : in.layer->GetGeomType(), out, ctx))
        return false;
    const QVector<int> map = addFields(in.layer->GetLayerDefn(), out.layer);
    std::unique_ptr<OGRCoordinateTransformation> ct;
    if (out.dataset.endsWith(QLatin1String(".geojson"), Qt::CaseInsensitive) || out.dataset.endsWith(QLatin1String(".json"), Qt::CaseInsensitive) ||
        out.dataset.endsWith(QLatin1String(".kml"), Qt::CaseInsensitive)) {
        // GeoJSON / KML are WGS 84 by definition.
        if (in.layer->GetSpatialRef()) {
            OGRSpatialReference wgs;
            wgs.SetWellKnownGeogCS("WGS84");
            wgs.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
            if (!in.layer->GetSpatialRef()->IsSame(&wgs))
                ct.reset(OGRCreateCoordinateTransformation(in.layer->GetSpatialRef(), &wgs));
        }
    }
    const GIntBig total = in.layer->GetFeatureCount();
    GIntBig n = 0;
    in.layer->ResetReading();
    for (OGRFeatureUniquePtr f(in.layer->GetNextFeature()); f; f.reset(in.layer->GetNextFeature())) {
        if (!tick(ctx, ++n, total))
            return false;
        OGRFeatureUniquePtr o(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
        copyValues(f.get(), o.get(), map);
        if (!table)
            if (OGRGeometry *g = f->StealGeometry()) {
                if (g->hasCurveGeometry()) {
                    OGRGeometry *lin = g->getLinearGeometry();
                    delete g;
                    g = lin;
                }
                if (ct)
                    g->transform(ct.get());
                o->SetGeometryDirectly(g);
            }
        write(out, o.get(), ctx);
    }
    return finish(out, ctx);
}

bool excelToTable(const Args &a, Ctx &ctx)
{
    const QString file = QDir::fromNativeSeparators(str(a, "Input_Excel_File"));
    GDALDatasetUniquePtr ds(GDALDataset::Open(file.toUtf8().constData(), GDAL_OF_VECTOR | GDAL_OF_READONLY));
    if (!ds)
        return ctx.fail(tr("ERROR 000732: %1 does not exist or is not supported.").arg(QDir::toNativeSeparators(file)));
    const QString sheet = str(a, "Sheet");
    OGRLayer *l = sheet.isEmpty() ? ds->GetLayer(0) : ds->GetLayerByName(sheet.toUtf8().constData());
    if (!l)
        return ctx.fail(tr("ERROR: sheet %1 not found.").arg(sheet));
    OutLayer out;
    if (!createOut(str(a, "Output_Table"), nullptr, wkbNone, out, ctx))
        return false;
    const QVector<int> map = addFields(l->GetLayerDefn(), out.layer);
    l->ResetReading();
    for (OGRFeatureUniquePtr f(l->GetNextFeature()); f; f.reset(l->GetNextFeature())) {
        OGRFeatureUniquePtr o(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
        copyValues(f.get(), o.get(), map);
        write(out, o.get(), ctx);
    }
    return finish(out, ctx);
}

bool tableToExcel(const Args &a, Ctx &ctx)
{
    QString outFile = QDir::fromNativeSeparators(str(a, "Output_Excel_File"));
    if (!outFile.endsWith(QLatin1String(".xlsx"), Qt::CaseInsensitive))
        outFile += QStringLiteral(".xlsx");
    const auto [ds, layer] = splitPath(str(a, "Input_Table"));
    if (!prepareOutputFile(outFile, ctx))
        return false;
    const gp::Result r = gp::exportTable(ds, layer, outFile, {});
    for (const QString &m : r.messages)
        ctx.messages.append({m.startsWith(QLatin1String("ERROR")) ? 2 : 0, m});
    if (r.ok)
        ctx.outputs << QDir::toNativeSeparators(outFile);
    return r.ok;
}

// --- Raster ------------------------------------------------------------------------------

bool warp(const QString &in, const QString &outPath, const QStringList &opts, Ctx &ctx)
{
    GDALDatasetUniquePtr src = openRaster(in, ctx);
    if (!src)
        return false;
    const QString out = rasterOutput(outPath, ctx);
    if (!prepareOutputFile(out, ctx))
        return false;
    QList<QByteArray> args = argvOf(QStringList{QStringLiteral("-of"), QStringLiteral("GTiff"), QStringLiteral("-co"), QStringLiteral("COMPRESS=LZW"),
                                                QStringLiteral("-co"), QStringLiteral("TILED=YES"), QStringLiteral("-co"), QStringLiteral("BIGTIFF=IF_SAFER")} + opts);
    auto argv = ptrs(args);
    GDALWarpAppOptions *o = GDALWarpAppOptionsNew(argv.data(), nullptr);
    GDALWarpAppOptionsSetProgress(o, gdalProgress, &ctx);
    GDALDatasetH h = GDALDataset::ToHandle(src.get());
    int usage = 0;
    GDALDatasetH r = GDALWarp(out.toUtf8().constData(), nullptr, 1, &h, o, &usage);
    GDALWarpAppOptionsFree(o);
    if (!r)
        return ctx.fail(tr("ERROR: %1").arg(gdal::lastErrorMessage()));
    GDALClose(r);
    return rasterDone(out, ctx);
}

bool translate(const QString &in, const QString &outPath, const QStringList &opts, Ctx &ctx)
{
    GDALDatasetUniquePtr src = openRaster(in, ctx);
    if (!src)
        return false;
    const QString out = rasterOutput(outPath, ctx);
    if (!prepareOutputFile(out, ctx))
        return false;
    QList<QByteArray> args = argvOf(QStringList{QStringLiteral("-of"), QStringLiteral("GTiff"), QStringLiteral("-co"), QStringLiteral("COMPRESS=LZW"),
                                                QStringLiteral("-co"), QStringLiteral("TILED=YES")} + opts);
    auto argv = ptrs(args);
    GDALTranslateOptions *o = GDALTranslateOptionsNew(argv.data(), nullptr);
    GDALTranslateOptionsSetProgress(o, gdalProgress, &ctx);
    int usage = 0;
    GDALDatasetH r = GDALTranslate(out.toUtf8().constData(), GDALDataset::ToHandle(src.get()), o, &usage);
    GDALTranslateOptionsFree(o);
    if (!r)
        return ctx.fail(tr("ERROR: %1").arg(gdal::lastErrorMessage()));
    GDALClose(r);
    return rasterDone(out, ctx);
}

bool dem(const QString &mode, const QString &in, const QString &outPath, const QStringList &opts, Ctx &ctx)
{
    GDALDatasetUniquePtr src = openRaster(in, ctx);
    if (!src)
        return false;
    const QString out = rasterOutput(outPath, ctx);
    if (!prepareOutputFile(out, ctx))
        return false;
    QList<QByteArray> args = argvOf(QStringList{QStringLiteral("-of"), QStringLiteral("GTiff"), QStringLiteral("-co"), QStringLiteral("COMPRESS=LZW"),
                                                QStringLiteral("-compute_edges")} + opts);
    auto argv = ptrs(args);
    GDALDEMProcessingOptions *o = GDALDEMProcessingOptionsNew(argv.data(), nullptr);
    GDALDEMProcessingOptionsSetProgress(o, gdalProgress, &ctx);
    int usage = 0;
    GDALDatasetH r = GDALDEMProcessing(out.toUtf8().constData(), GDALDataset::ToHandle(src.get()), mode.toUtf8().constData(), nullptr, o, &usage);
    GDALDEMProcessingOptionsFree(o);
    if (!r)
        return ctx.fail(tr("ERROR: %1").arg(gdal::lastErrorMessage()));
    GDALClose(r);
    return rasterDone(out, ctx);
}

QString zFactor(const Args &a) { return QString::number(number(a, "z_factor", 1.0), 'g', 12); }

bool contour(const Args &a, Ctx &ctx)
{
    GDALDatasetUniquePtr src = openRaster(str(a, "in_raster"), ctx);
    if (!src)
        return false;
    const double interval = number(a, "contour_interval", 0);
    if (interval <= 0)
        return ctx.fail(tr("ERROR 000735: Contour interval: a value greater than 0 is required."));
    const double base = number(a, "base_contour", 0);
    const double z = number(a, "z_factor", 1.0);
    const bool polygons = str(a, "contour_type").compare(QLatin1String("CONTOUR_POLYGON"), Qt::CaseInsensitive) == 0;
    OGRSpatialReference srs;
    const OGRSpatialReference *s = src->GetSpatialRef();
    OutLayer out;
    if (!createOut(str(a, "out_polyline_features"), s, polygons ? wkbMultiPolygon : wkbMultiLineString, out, ctx))
        return false;
    const int iId = addField(out.layer, QStringLiteral("Id"), OFTInteger);
    const int iC = addField(out.layer, polygons ? QStringLiteral("ContourMin") : QStringLiteral("Contour"), OFTReal);
    const int iMax = polygons ? addField(out.layer, QStringLiteral("ContourMax"), OFTReal) : -1;
    GDALRasterBand *band = src->GetRasterBand(1);
    int hasNd = 0;
    const double nd = band->GetNoDataValue(&hasNd);
    char **opts = nullptr;
    opts = CSLSetNameValue(opts, "LEVEL_INTERVAL", QByteArray::number(interval / z, 'g', 17).constData());
    opts = CSLSetNameValue(opts, "LEVEL_BASE", QByteArray::number(base / z, 'g', 17).constData());
    opts = CSLSetNameValue(opts, "ID_FIELD", QByteArray::number(iId).constData());
    opts = CSLSetNameValue(opts, polygons ? "ELEV_FIELD_MIN" : "ELEV_FIELD", QByteArray::number(iC).constData());
    if (polygons) {
        opts = CSLSetNameValue(opts, "ELEV_FIELD_MAX", QByteArray::number(iMax).constData());
        opts = CSLSetNameValue(opts, "POLYGONIZE", "YES");
    }
    if (hasNd)
        opts = CSLSetNameValue(opts, "NODATA", QByteArray::number(nd, 'g', 17).constData());
    const CPLErr err = GDALContourGenerateEx(GDALRasterBand::ToHandle(band), OGRLayer::ToHandle(out.layer), opts, gdalProgress, &ctx);
    CSLDestroy(opts);
    if (err != CE_None)
        return ctx.fail(tr("ERROR: %1").arg(gdal::lastErrorMessage()));
    if (z != 1.0) { // contour values back in z units
        std::vector<OGRFeatureUniquePtr> all;
        out.layer->ResetReading();
        for (OGRFeatureUniquePtr f(out.layer->GetNextFeature()); f; f.reset(out.layer->GetNextFeature())) {
            f->SetField(iC, f->GetFieldAsDouble(iC) * z);
            if (iMax >= 0)
                f->SetField(iMax, f->GetFieldAsDouble(iMax) * z);
            out.layer->SetFeature(f.get());
        }
    }
    out.written = out.layer->GetFeatureCount();
    return finish(out, ctx);
}

bool rasterToPolygon(const Args &a, Ctx &ctx)
{
    GDALDatasetUniquePtr src = openRaster(str(a, "in_raster"), ctx);
    if (!src)
        return false;
    OutLayer out;
    if (!createOut(str(a, "out_polygon_features"), src->GetSpatialRef(), wkbMultiPolygon, out, ctx))
        return false;
    const int iVal = addField(out.layer, QStringLiteral("gridcode"), OFTInteger);
    GDALRasterBand *band = src->GetRasterBand(1);
    const CPLErr err = GDALPolygonize(GDALRasterBand::ToHandle(band), GDALRasterBand::ToHandle(band->GetMaskBand()), OGRLayer::ToHandle(out.layer), iVal,
                                      nullptr, gdalProgress, &ctx);
    if (err != CE_None)
        return ctx.fail(tr("ERROR: %1").arg(gdal::lastErrorMessage()));
    if (flag(a, "simplify", QStringLiteral("SIMPLIFY"), true)) {
        double gt[6];
        src->GetGeoTransform(gt);
        const double tol = std::abs(gt[1]) * 0.5;
        std::vector<OGRFeatureUniquePtr> all;
        out.layer->ResetReading();
        for (OGRFeatureUniquePtr f(out.layer->GetNextFeature()); f; f.reset(out.layer->GetNextFeature()))
            if (OGRGeometry *g = f->GetGeometryRef()) {
                f->SetGeometryDirectly(g->SimplifyPreserveTopology(tol));
                out.layer->SetFeature(f.get());
            }
    }
    out.written = out.layer->GetFeatureCount();
    return finish(out, ctx);
}

bool rasterize(const QString &inFeatures, const QString &field, const QString &outPath, double cell, Ctx &ctx)
{
    InLayer in;
    if (!openIn(inFeatures, false, in, ctx))
        return false;
    if (cell <= 0) {
        OGREnvelope e;
        in.layer->GetExtent(&e);
        cell = std::max(e.MaxX - e.MinX, e.MaxY - e.MinY) / 250.0; // Pro's default: the shorter of width/height / 250
        ctx.info(tr("Cell size: %1").arg(cell));
    }
    const QString out = rasterOutput(outPath, ctx);
    if (!prepareOutputFile(out, ctx))
        return false;
    QStringList opts{QStringLiteral("-of"), QStringLiteral("GTiff"), QStringLiteral("-co"), QStringLiteral("COMPRESS=LZW"),
                     QStringLiteral("-tr"), QString::number(cell, 'g', 17), QString::number(cell, 'g', 17), QStringLiteral("-tap"),
                     QStringLiteral("-a_nodata"), QStringLiteral("-9999"), QStringLiteral("-ot"), QStringLiteral("Float32"),
                     QStringLiteral("-l"), in.name};
    const int fi = field.isEmpty() ? -1 : in.layer->GetLayerDefn()->GetFieldIndex(field.toUtf8().constData());
    if (fi >= 0) {
        const OGRFieldType t = in.layer->GetLayerDefn()->GetFieldDefn(fi)->GetType();
        if (t == OFTString)
            return ctx.fail(tr("ERROR: the value field must be numeric."));
        opts << QStringLiteral("-a") << field;
    } else {
        opts << QStringLiteral("-burn") << QStringLiteral("1");
    }
    QList<QByteArray> args = argvOf(opts);
    auto argv = ptrs(args);
    GDALRasterizeOptions *o = GDALRasterizeOptionsNew(argv.data(), nullptr);
    GDALRasterizeOptionsSetProgress(o, gdalProgress, &ctx);
    int usage = 0;
    GDALDatasetH r = GDALRasterize(out.toUtf8().constData(), nullptr, GDALDataset::ToHandle(in.ds.get()), o, &usage);
    GDALRasterizeOptionsFree(o);
    if (!r)
        return ctx.fail(tr("ERROR: %1").arg(gdal::lastErrorMessage()));
    GDALClose(r);
    return rasterDone(out, ctx);
}

bool rasterToPoint(const Args &a, Ctx &ctx)
{
    GDALDatasetUniquePtr src = openRaster(str(a, "in_raster"), ctx);
    if (!src)
        return false;
    const int w = src->GetRasterXSize(), h = src->GetRasterYSize();
    if (qint64(w) * h > 20000000)
        return ctx.fail(tr("ERROR: the raster has more than 20 million cells."));
    double gt[6];
    src->GetGeoTransform(gt);
    GDALRasterBand *band = src->GetRasterBand(1);
    int hasNd = 0;
    const double nd = band->GetNoDataValue(&hasNd);
    OutLayer out;
    if (!createOut(str(a, "out_point_features"), src->GetSpatialRef(), wkbPoint, out, ctx))
        return false;
    const int iVal = addField(out.layer, QStringLiteral("grid_code"), OFTReal);
    std::vector<double> row(w);
    for (int y = 0; y < h; ++y) {
        if (!tick(ctx, y, h))
            return false;
        if (band->RasterIO(GF_Read, 0, y, w, 1, row.data(), w, 1, GDT_Float64, 0, 0) != CE_None)
            return ctx.fail(gdal::lastErrorMessage());
        for (int x = 0; x < w; ++x) {
            if (hasNd && row[x] == nd)
                continue;
            OGRFeatureUniquePtr o(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
            o->SetField(iVal, row[x]);
            o->SetGeometryDirectly(new OGRPoint(gt[0] + (x + 0.5) * gt[1] + (y + 0.5) * gt[2], gt[3] + (x + 0.5) * gt[4] + (y + 0.5) * gt[5]));
            write(out, o.get(), ctx);
        }
    }
    return finish(out, ctx);
}

// Reclassify: remap "from to new;from to new" or "old new;old new"; unmatched -> NoData (or kept).
bool reclassify(const Args &a, Ctx &ctx)
{
    GDALDatasetUniquePtr src = openRaster(str(a, "in_raster"), ctx);
    if (!src)
        return false;
    struct R { double lo, hi, v; bool range; };
    std::vector<R> rules;
    for (const QString &row : list(a, "remap")) {
        const QStringList p = row.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
        if (p.size() >= 3)
            rules.push_back({p[0].toDouble(), p[1].toDouble(), p[2].toDouble(), true});
        else if (p.size() == 2)
            rules.push_back({p[0].toDouble(), p[0].toDouble(), p[1].toDouble(), false});
    }
    if (rules.empty())
        return ctx.fail(tr("ERROR 000735: Reclassification: Value is required"));
    const bool keepMissing = str(a, "missing_values", QStringLiteral("DATA")).compare(QLatin1String("DATA"), Qt::CaseInsensitive) == 0;
    const QString out = rasterOutput(str(a, "out_raster"), ctx);
    if (!prepareOutputFile(out, ctx))
        return false;
    const int w = src->GetRasterXSize(), h = src->GetRasterYSize();
    GDALDriver *drv = GetGDALDriverManager()->GetDriverByName("GTiff");
    const char *co[] = {"COMPRESS=LZW", "TILED=YES", nullptr};
    GDALDatasetUniquePtr dst(drv->Create(out.toUtf8().constData(), w, h, 1, GDT_Float32, const_cast<char **>(co)));
    if (!dst)
        return ctx.fail(gdal::lastErrorMessage());
    double gt[6];
    if (src->GetGeoTransform(gt) == CE_None)
        dst->SetGeoTransform(gt);
    if (src->GetSpatialRef())
        dst->SetSpatialRef(src->GetSpatialRef());
    GDALRasterBand *ib = src->GetRasterBand(1);
    GDALRasterBand *ob = dst->GetRasterBand(1);
    const double outNd = -9999;
    ob->SetNoDataValue(outNd);
    int hasNd = 0;
    const double nd = ib->GetNoDataValue(&hasNd);
    std::vector<double> row(w);
    std::vector<float> res(w);
    for (int y = 0; y < h; ++y) {
        if (!tick(ctx, y, h))
            return false;
        ib->RasterIO(GF_Read, 0, y, w, 1, row.data(), w, 1, GDT_Float64, 0, 0);
        for (int x = 0; x < w; ++x) {
            const double v = row[x];
            if (hasNd && v == nd) {
                res[x] = float(outNd);
                continue;
            }
            bool hit = false;
            for (const R &r : rules)
                if (r.range ? (v >= r.lo && v <= r.hi) : v == r.lo) {
                    res[x] = float(r.v);
                    hit = true;
                    break;
                }
            if (!hit)
                res[x] = keepMissing ? float(v) : float(outNd);
        }
        ob->RasterIO(GF_Write, 0, y, w, 1, res.data(), w, 1, GDT_Float32, 0, 0);
    }
    dst.reset();
    return rasterDone(out, ctx);
}

// Extent string "xmin ymin xmax ymax" or a dataset's extent.
bool extentOf(const QString &value, OGREnvelope &e, Ctx &ctx)
{
    const QStringList p = value.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
    bool ok = p.size() >= 4;
    double v[4] = {};
    for (int i = 0; ok && i < 4; ++i)
        v[i] = p[i].toDouble(&ok);
    if (ok) {
        e.MinX = v[0];
        e.MinY = v[1];
        e.MaxX = v[2];
        e.MaxY = v[3];
        return true;
    }
    // A dataset: raster or vector
    if (GDALDatasetUniquePtr r{GDALDataset::Open(gdal::openName(QDir::fromNativeSeparators(value)).constData(), GDAL_OF_RASTER | GDAL_OF_READONLY)}) {
        double gt[6];
        r->GetGeoTransform(gt);
        e.MinX = gt[0];
        e.MaxX = gt[0] + gt[1] * r->GetRasterXSize();
        e.MaxY = gt[3];
        e.MinY = gt[3] + gt[5] * r->GetRasterYSize();
        return true;
    }
    InLayer in;
    Ctx quiet;
    if (openIn(value, false, in, quiet) && in.layer->GetExtent(&e) == OGRERR_NONE)
        return true;
    return ctx.fail(tr("ERROR: invalid extent or dataset: %1").arg(value));
}

bool clipRaster(const Args &a, Ctx &ctx)
{
    QStringList opts;
    const QString tpl = str(a, "in_template_dataset");
    const bool byGeometry = str(a, "clipping_geometry").compare(QLatin1String("ClippingGeometry"), Qt::CaseInsensitive) == 0;
    if (byGeometry && !tpl.isEmpty()) {
        const auto [ds, layer] = splitPath(tpl);
        opts << QStringLiteral("-cutline") << ds;
        if (!layer.isEmpty())
            opts << QStringLiteral("-cl") << layer;
        if (str(a, "maintain_clipping_extent", QStringLiteral("NO_MAINTAIN_EXTENT")).compare(QLatin1String("MAINTAIN_EXTENT"), Qt::CaseInsensitive) != 0)
            opts << QStringLiteral("-crop_to_cutline");
    } else {
        OGREnvelope e;
        if (!extentOf(tpl.isEmpty() ? str(a, "rectangle") : tpl, e, ctx))
            return false;
        opts << QStringLiteral("-te") << QString::number(e.MinX, 'g', 17) << QString::number(e.MinY, 'g', 17)
             << QString::number(e.MaxX, 'g', 17) << QString::number(e.MaxY, 'g', 17);
    }
    if (!str(a, "nodata_value").isEmpty())
        opts << QStringLiteral("-dstnodata") << str(a, "nodata_value");
    return warp(str(a, "in_raster"), str(a, "out_raster"), opts, ctx);
}

bool extractByMask(const Args &a, Ctx &ctx)
{
    const QString mask = str(a, "in_mask_data");
    QStringList opts{QStringLiteral("-dstnodata"), QStringLiteral("-9999")};
    if (GDALDatasetUniquePtr r{GDALDataset::Open(gdal::openName(QDir::fromNativeSeparators(mask)).constData(), GDAL_OF_RASTER | GDAL_OF_READONLY)}) {
        OGREnvelope e;
        extentOf(mask, e, ctx);
        opts << QStringLiteral("-te") << QString::number(e.MinX, 'g', 17) << QString::number(e.MinY, 'g', 17)
             << QString::number(e.MaxX, 'g', 17) << QString::number(e.MaxY, 'g', 17);
    } else {
        const auto [ds, layer] = splitPath(mask);
        opts << QStringLiteral("-cutline") << ds << QStringLiteral("-crop_to_cutline");
        if (!layer.isEmpty())
            opts << QStringLiteral("-cl") << layer;
        if (str(a, "extraction_area", QStringLiteral("INSIDE")).compare(QLatin1String("OUTSIDE"), Qt::CaseInsensitive) == 0)
            ctx.warn(tr("WARNING: OUTSIDE extraction is not supported; the inside is extracted."));
    }
    return warp(str(a, "in_raster"), str(a, "out_raster"), opts, ctx);
}

bool mosaicToNew(const Args &a, Ctx &ctx)
{
    const QStringList inputs = list(a, "input_rasters");
    if (inputs.isEmpty())
        return ctx.fail(tr("ERROR 000735: Input Rasters: Value is required"));
    QString name = str(a, "raster_dataset_name_with_extension");
    if (QFileInfo(name).suffix().isEmpty())
        name += QStringLiteral(".tif");
    const QString out = QDir(QDir::fromNativeSeparators(str(a, "output_location"))).filePath(name);
    if (!prepareOutputFile(out, ctx))
        return false;
    std::vector<GDALDatasetUniquePtr> srcs;
    std::vector<GDALDatasetH> hs;
    for (const QString &p : inputs) {
        srcs.push_back(openRaster(p, ctx));
        if (!srcs.back())
            return false;
        hs.push_back(GDALDataset::ToHandle(srcs.back().get()));
    }
    QStringList opts{QStringLiteral("-of"), QStringLiteral("GTiff"), QStringLiteral("-co"), QStringLiteral("COMPRESS=LZW"),
                     QStringLiteral("-co"), QStringLiteral("TILED=YES"), QStringLiteral("-co"), QStringLiteral("BIGTIFF=IF_SAFER")};
    if (const double c = number(a, "cellsize", 0); c > 0)
        opts << QStringLiteral("-tr") << QString::number(c, 'g', 17) << QString::number(c, 'g', 17);
    if (!str(a, "coordinate_system_for_the_raster").isEmpty())
        opts << QStringLiteral("-t_srs") << str(a, "coordinate_system_for_the_raster");
    QList<QByteArray> args = argvOf(opts);
    auto argv = ptrs(args);
    GDALWarpAppOptions *o = GDALWarpAppOptionsNew(argv.data(), nullptr);
    GDALWarpAppOptionsSetProgress(o, gdalProgress, &ctx);
    int usage = 0;
    GDALDatasetH r = GDALWarp(out.toUtf8().constData(), nullptr, int(hs.size()), hs.data(), o, &usage);
    GDALWarpAppOptionsFree(o);
    if (!r)
        return ctx.fail(tr("ERROR: %1").arg(gdal::lastErrorMessage()));
    GDALClose(r);
    return rasterDone(out, ctx);
}

bool rasterProperties(const Args &a, Ctx &ctx)
{
    GDALDatasetUniquePtr src = openRaster(str(a, "in_raster"), ctx);
    if (!src)
        return false;
    const QString p = str(a, "property_type", QStringLiteral("MINIMUM")).toUpper();
    double gt[6] = {0, 1, 0, 0, 0, 1};
    src->GetGeoTransform(gt);
    GDALRasterBand *b = src->GetRasterBand(1);
    double mn = 0, mx = 0, mean = 0, sd = 0;
    if (p == QLatin1String("MINIMUM") || p == QLatin1String("MAXIMUM") || p == QLatin1String("MEAN") || p == QLatin1String("STD"))
        b->ComputeStatistics(FALSE, &mn, &mx, &mean, &sd, nullptr, nullptr);
    double v = 0;
    if (p == QLatin1String("MINIMUM")) v = mn;
    else if (p == QLatin1String("MAXIMUM")) v = mx;
    else if (p == QLatin1String("MEAN")) v = mean;
    else if (p == QLatin1String("STD")) v = sd;
    else if (p == QLatin1String("CELLSIZEX")) v = std::abs(gt[1]);
    else if (p == QLatin1String("CELLSIZEY")) v = std::abs(gt[5]);
    else if (p == QLatin1String("TOP")) v = gt[3];
    else if (p == QLatin1String("LEFT")) v = gt[0];
    else if (p == QLatin1String("RIGHT")) v = gt[0] + gt[1] * src->GetRasterXSize();
    else if (p == QLatin1String("BOTTOM")) v = gt[3] + gt[5] * src->GetRasterYSize();
    else if (p == QLatin1String("COLUMNCOUNT")) v = src->GetRasterXSize();
    else if (p == QLatin1String("ROWCOUNT")) v = src->GetRasterYSize();
    else if (p == QLatin1String("BANDCOUNT")) v = src->GetRasterCount();
    else return ctx.fail(tr("ERROR: property %1 is not supported.").arg(p));
    ctx.outputs << QString::number(v, 'g', 15);
    ctx.info(QStringLiteral("%1 = %2").arg(p).arg(v, 0, 'g', 15));
    return true;
}

} // namespace

void registerConversionRaster(QVector<ToolDef> &R)
{
    const QString C = QStringLiteral("conversion"), M = QStringLiteral("management"), S = QStringLiteral("sa"), D = QStringLiteral("3d");
    auto inRaster = [] { return in("in_raster", tr("Input raster"), "GPRasterLayer"); };
    auto outRaster = [] { return out("out_raster", tr("Output raster"), "DERasterDataset"); };

    // Conversion ▸ Feature / Table
    R << tool(C, kConv, QStringLiteral("To Geodatabase"), QStringLiteral("ExportFeatures"), tr("Export Features"),
                tr("Copies features (optionally only those matching an expression) to a new feature class, shapefile, GeoJSON or KML."),
                {in("in_features", tr("Input Features"), "GPFeatureLayer"), out("out_features", tr("Output Feature Class"), "DEFeatureClass"),
                 opt("where_clause", tr("Expression"), "GPSQLExpression")},
                [](const Args &a, Ctx &c) { return translateVector(str(a, "in_features"), str(a, "out_features"), str(a, "where_clause"), false, c); });
    R << tool(C, kConv, QStringLiteral("To Geodatabase"), QStringLiteral("ExportTable"), tr("Export Table"),
                tr("Copies table rows (optionally only those matching an expression) to a new table or CSV."),
                {in("in_table", tr("Input Table"), "GPTableView"), out("out_table", tr("Output Table"), "DETable"), opt("where_clause", tr("Expression"), "GPSQLExpression")},
                [](const Args &a, Ctx &c) { return translateVector(str(a, "in_table"), str(a, "out_table"), str(a, "where_clause"), true, c); });
    R << tool(C, kConv, QStringLiteral("To Geodatabase"), QStringLiteral("FeatureClassToFeatureClass"), tr("Feature Class To Feature Class"),
                tr("Copies features to a new feature class in a location with a name."),
                {in("in_features", tr("Input Features"), "GPFeatureLayer"), in("out_path", tr("Output Location"), "DEWorkspace"),
                 req("out_name", tr("Output Name"), "GPString"), opt("where_clause", tr("Expression"), "GPSQLExpression")},
                [](const Args &a, Ctx &c) {
                    const QString ws = QDir::fromNativeSeparators(str(a, "out_path"));
                    const bool container = ws.endsWith(QLatin1String(".gdb"), Qt::CaseInsensitive) || ws.endsWith(QLatin1String(".gpkg"), Qt::CaseInsensitive);
                    return translateVector(str(a, "in_features"), ws + QLatin1Char('/') + str(a, "out_name") + (container ? QString() : QStringLiteral(".shp")),
                                           str(a, "where_clause"), false, c);
                });
    R << tool(C, kConv, QStringLiteral("To Geodatabase"), QStringLiteral("TableToTable"), tr("Table To Table"),
                tr("Copies table rows to a new table in a location with a name."),
                {in("in_rows", tr("Input Rows"), "GPTableView"), in("out_path", tr("Output Location"), "DEWorkspace"),
                 req("out_name", tr("Output Name"), "GPString"), opt("where_clause", tr("Expression"), "GPSQLExpression")},
                [](const Args &a, Ctx &c) {
                    const QString ws = QDir::fromNativeSeparators(str(a, "out_path"));
                    const bool container = ws.endsWith(QLatin1String(".gdb"), Qt::CaseInsensitive) || ws.endsWith(QLatin1String(".gpkg"), Qt::CaseInsensitive);
                    return translateVector(str(a, "in_rows"), ws + QLatin1Char('/') + str(a, "out_name") + (container ? QString() : QStringLiteral(".dbf")),
                                           str(a, "where_clause"), true, c);
                });
    R << tool(C, kConv, QStringLiteral("Excel"), QStringLiteral("TableToExcel"), tr("Table To Excel"), tr("Exports a table to an Excel workbook (.xlsx)."),
                {in("Input_Table", tr("Input Table"), "GPTableView"), out("Output_Excel_File", tr("Output Excel File"), "DEFile")}, tableToExcel);
    R << tool(C, kConv, QStringLiteral("Excel"), QStringLiteral("ExcelToTable"), tr("Excel To Table"), tr("Imports a worksheet of an Excel workbook into a table."),
                {in("Input_Excel_File", tr("Input Excel File"), "DEFile"), out("Output_Table", tr("Output Table"), "DETable"), opt("Sheet", tr("Sheet"), "GPString")},
                excelToTable);
    R << tool(C, kConv, QStringLiteral("JSON"), QStringLiteral("FeaturesToJSON"), tr("Features To JSON"), tr("Writes features to a GeoJSON file (WGS 84)."),
                {in("in_features", tr("Input Features"), "GPFeatureLayer"), out("out_json_file", tr("Output JSON"), "DEFile"),
                 boolean("format_json", tr("Formatted JSON"), "FORMATTED", "NOT_FORMATTED", false), boolean("geoJSON", tr("Output to GeoJSON"), "GEOJSON", "NO_GEOJSON", true)},
                [](const Args &a, Ctx &c) {
                    QString o = str(a, "out_json_file");
                    if (QFileInfo(o).suffix().isEmpty())
                        o += QStringLiteral(".geojson");
                    if (!flag(a, "geoJSON", QStringLiteral("GEOJSON"), true))
                        c.warn(tr("WARNING: Esri JSON is not written; the output is GeoJSON."));
                    return translateVector(str(a, "in_features"), o, {}, false, c);
                });
    R << tool(C, kConv, QStringLiteral("JSON"), QStringLiteral("JSONToFeatures"), tr("JSON To Features"), tr("Imports a GeoJSON file into a feature class."),
                {in("in_json_file", tr("Input JSON"), "DEFile"), out("out_features", tr("Output Feature Class"), "DEFeatureClass")},
                [](const Args &a, Ctx &c) { return translateVector(str(a, "in_json_file"), str(a, "out_features"), {}, false, c); });
    R << tool(C, kConv, QStringLiteral("KML"), QStringLiteral("KMLToLayer"), tr("KML To Layer"), tr("Imports a KML file into a feature class."),
                {in("in_kml_file", tr("Input KML File"), "DEFile"), out("output_folder", tr("Output Feature Class"), "DEFeatureClass")},
                [](const Args &a, Ctx &c) { return translateVector(str(a, "in_kml_file"), str(a, "output_folder"), {}, false, c); });

    // Conversion ▸ Raster
    R << tool(C, kConv, QStringLiteral("From Raster"), QStringLiteral("RasterToPolygon"), tr("Raster to Polygon"), tr("Converts the cells of an integer raster to polygons (gridcode)."),
                {inRaster(), out("out_polygon_features", tr("Output polygon features"), "DEFeatureClass"),
                 boolean("simplify", tr("Simplify polygons"), "SIMPLIFY", "NO_SIMPLIFY", true), opt("raster_field", tr("Field"), "GPString", "Value")},
                rasterToPolygon);
    R << tool(C, kConv, QStringLiteral("From Raster"), QStringLiteral("RasterToPoint"), tr("Raster to Point"), tr("Creates a point at the center of each cell (grid_code)."),
                {inRaster(), out("out_point_features", tr("Output point features"), "DEFeatureClass"), opt("raster_field", tr("Field"), "GPString", "Value")},
                rasterToPoint);
    R << tool(C, kConv, QStringLiteral("To Raster"), QStringLiteral("PolygonToRaster"), tr("Polygon to Raster"), tr("Converts polygons to a raster using a value field."),
                {in("in_features", tr("Input Features"), "GPFeatureLayer", {QStringLiteral("Polygon")}), fields(req("value_field", tr("Value field"), "Field"), "in_features"),
                 out("out_rasterdataset", tr("Output Raster Dataset"), "DERasterDataset"),
                 codes(opt("cell_assignment", tr("Cell assignment type"), "GPString", "CELL_CENTER"), {{QStringLiteral("CELL_CENTER"), tr("Cell center")}}),
                 opt("priority_field", tr("Priority field"), "GPString"), opt("cellsize", tr("Cellsize"), "GPDouble")},
                [](const Args &a, Ctx &c) { return rasterize(str(a, "in_features"), str(a, "value_field"), str(a, "out_rasterdataset"), number(a, "cellsize", 0), c); });
    R << tool(C, kConv, QStringLiteral("To Raster"), QStringLiteral("FeatureToRaster"), tr("Feature to Raster"), tr("Converts features to a raster using a value field."),
                {in("in_features", tr("Input features"), "GPFeatureLayer"), fields(req("field", tr("Field"), "Field"), "in_features"),
                 out("out_raster", tr("Output raster"), "DERasterDataset"), opt("cell_size", tr("Output cell size"), "GPDouble")},
                [](const Args &a, Ctx &c) { return rasterize(str(a, "in_features"), str(a, "field"), str(a, "out_raster"), number(a, "cell_size", 0), c); });

    // Data Management ▸ Raster
    R << tool(M, kDM, QStringLiteral("Raster\\Raster Processing"), QStringLiteral("Clip"), tr("Clip Raster"),
                tr("Cuts a raster to a rectangle or to the outline of a template dataset."),
                {inRaster(), opt("rectangle", tr("Rectangle (xmin ymin xmax ymax)"), "GPString"), out("out_raster", tr("Output Raster Dataset"), "DERasterDataset"),
                 opt("in_template_dataset", tr("Output Extent (dataset)"), "GPFeatureLayer"), opt("nodata_value", tr("NoData Value"), "GPString"),
                 boolean("clipping_geometry", tr("Use Input Features for Clipping Geometry"), "ClippingGeometry", "NONE", false),
                 boolean("maintain_clipping_extent", tr("Maintain Clipping Extent"), "MAINTAIN_EXTENT", "NO_MAINTAIN_EXTENT", false)},
                clipRaster);
    R << tool(M, kDM, QStringLiteral("Raster\\Raster Processing"), QStringLiteral("Resample"), tr("Resample"), tr("Changes the cell size of a raster."),
                {inRaster(), out("out_raster", tr("Output Raster Dataset"), "DERasterDataset"), req("cell_size", tr("Output Cell Size"), "GPDouble"),
                 codes(opt("resampling_type", tr("Resampling Technique"), "GPString", "NEAREST"),
                       {{QStringLiteral("NEAREST"), tr("Nearest")}, {QStringLiteral("BILINEAR"), tr("Bilinear")}, {QStringLiteral("CUBIC"), tr("Cubic")}, {QStringLiteral("MAJORITY"), tr("Majority")}})},
                [](const Args &a, Ctx &c) {
                    const QString rs = str(a, "resampling_type", QStringLiteral("NEAREST")).toUpper();
                    const QString cs = QString::number(number(a, "cell_size", 0), 'g', 17);
                    return warp(str(a, "in_raster"), str(a, "out_raster"),
                                {QStringLiteral("-tr"), cs, cs, QStringLiteral("-r"),
                                 rs == QLatin1String("BILINEAR") ? QStringLiteral("bilinear") : rs == QLatin1String("CUBIC") ? QStringLiteral("cubic")
                                 : rs == QLatin1String("MAJORITY") ? QStringLiteral("mode") : QStringLiteral("near")},
                                c);
                });
    R << tool(M, kDM, QStringLiteral("Projections and Transformations\\Raster"), QStringLiteral("ProjectRaster"), tr("Project Raster"),
                tr("Projects a raster to another coordinate system."),
                {in("in_raster", tr("Input Raster"), "GPRasterLayer"), out("out_raster", tr("Output Raster Dataset"), "DERasterDataset"),
                 req("out_coor_system", tr("Output Coordinate System"), "GPCoordinateSystem"),
                 codes(opt("resampling_type", tr("Resampling Technique"), "GPString", "NEAREST"),
                       {{QStringLiteral("NEAREST"), tr("Nearest")}, {QStringLiteral("BILINEAR"), tr("Bilinear")}, {QStringLiteral("CUBIC"), tr("Cubic")}}),
                 opt("cell_size", tr("Output Cell Size"), "GPDouble")},
                [](const Args &a, Ctx &c) {
                    QStringList o{QStringLiteral("-t_srs"), str(a, "out_coor_system"), QStringLiteral("-r"),
                                  str(a, "resampling_type").compare(QLatin1String("BILINEAR"), Qt::CaseInsensitive) == 0 ? QStringLiteral("bilinear")
                                  : str(a, "resampling_type").compare(QLatin1String("CUBIC"), Qt::CaseInsensitive) == 0  ? QStringLiteral("cubic")
                                                                                                                         : QStringLiteral("near")};
                    if (const double cs = number(a, "cell_size", 0); cs > 0)
                        o << QStringLiteral("-tr") << QString::number(cs, 'g', 17) << QString::number(cs, 'g', 17);
                    return warp(str(a, "in_raster"), str(a, "out_raster"), o, c);
                });
    R << tool(M, kDM, QStringLiteral("Raster\\Raster Dataset"), QStringLiteral("CopyRaster"), tr("Copy Raster"), tr("Copies a raster to a new GeoTIFF, optionally with another pixel type."),
                {in("in_raster", tr("Input Raster"), "GPRasterLayer"), out("out_rasterdataset", tr("Output Raster Dataset"), "DERasterDataset"),
                 codes(opt("pixel_type", tr("Pixel Type"), "GPString"),
                       {{QStringLiteral("8_BIT_UNSIGNED"), tr("8 bit unsigned")}, {QStringLiteral("16_BIT_SIGNED"), tr("16 bit signed")}, {QStringLiteral("16_BIT_UNSIGNED"), tr("16 bit unsigned")},
                        {QStringLiteral("32_BIT_SIGNED"), tr("32 bit signed")}, {QStringLiteral("32_BIT_FLOAT"), tr("32 bit float")}, {QStringLiteral("64_BIT"), tr("64 bit")}})},
                [](const Args &a, Ctx &c) {
                    static const QHash<QString, QString> t{{QStringLiteral("8_BIT_UNSIGNED"), QStringLiteral("Byte")}, {QStringLiteral("16_BIT_SIGNED"), QStringLiteral("Int16")},
                                                           {QStringLiteral("16_BIT_UNSIGNED"), QStringLiteral("UInt16")}, {QStringLiteral("32_BIT_SIGNED"), QStringLiteral("Int32")},
                                                           {QStringLiteral("32_BIT_FLOAT"), QStringLiteral("Float32")}, {QStringLiteral("64_BIT"), QStringLiteral("Float64")}};
                    QStringList o;
                    if (t.contains(str(a, "pixel_type").toUpper()))
                        o << QStringLiteral("-ot") << t.value(str(a, "pixel_type").toUpper());
                    return translate(str(a, "in_raster"), str(a, "out_rasterdataset"), o, c);
                });
    R << tool(M, kDM, QStringLiteral("Raster\\Raster Dataset"), QStringLiteral("MosaicToNewRaster"), tr("Mosaic To New Raster"), tr("Merges several rasters into a new raster."),
                {multi(in("input_rasters", tr("Input Rasters"), "GPRasterLayer")), in("output_location", tr("Output Location"), "DEFolder"),
                 req("raster_dataset_name_with_extension", tr("Raster Dataset Name with Extension"), "GPString", "mosaic.tif"),
                 opt("coordinate_system_for_the_raster", tr("Spatial Reference for Raster"), "GPCoordinateSystem"),
                 opt("pixel_type", tr("Pixel Type"), "GPString"), opt("cellsize", tr("Cellsize"), "GPDouble"), req("number_of_bands", tr("Number of Bands"), "GPLong", "1")},
                mosaicToNew);
    R << tool(M, kDM, QStringLiteral("Raster\\Raster Properties"), QStringLiteral("GetRasterProperties"), tr("Get Raster Properties"), tr("Returns a property of a raster (minimum, cell size, rows, ...)."),
                {in("in_raster", tr("Input Raster"), "GPRasterLayer"),
                 codes(req("property_type", tr("Property type"), "GPString", "MINIMUM"),
                       {{QStringLiteral("MINIMUM"), tr("Minimum cell value")}, {QStringLiteral("MAXIMUM"), tr("Maximum cell value")}, {QStringLiteral("MEAN"), tr("Mean")},
                        {QStringLiteral("STD"), tr("Standard deviation")}, {QStringLiteral("CELLSIZEX"), tr("Cell size X")}, {QStringLiteral("CELLSIZEY"), tr("Cell size Y")},
                        {QStringLiteral("TOP"), tr("Top")}, {QStringLiteral("LEFT"), tr("Left")}, {QStringLiteral("RIGHT"), tr("Right")}, {QStringLiteral("BOTTOM"), tr("Bottom")},
                        {QStringLiteral("COLUMNCOUNT"), tr("Number of columns")}, {QStringLiteral("ROWCOUNT"), tr("Number of rows")}, {QStringLiteral("BANDCOUNT"), tr("Number of bands")}})},
                rasterProperties);
    R << tool(M, kDM, QStringLiteral("Raster\\Raster Properties"), QStringLiteral("BuildPyramids"), tr("Build Pyramids"), tr("Builds overviews (.ovr) so a raster draws quickly."),
                {in("in_raster_dataset", tr("Input Raster Dataset"), "GPRasterLayer")},
                [](const Args &a, Ctx &c) {
                    std::atomic_bool cancel{false};
                    const gp::Result r = gp::buildOverviews(QDir::fromNativeSeparators(str(a, "in_raster_dataset")), c.cancel ? *c.cancel : cancel, c.progress);
                    for (const QString &m : r.messages)
                        c.messages.append({m.startsWith(QLatin1String("ERROR")) ? 2 : 0, m});
                    return r.ok;
                });

    // Spatial Analyst ▸ Surface (and the same in 3D Analyst ▸ Raster ▸ Surface)
    for (const auto &[alias, title, set] : {std::tuple{S, kSA, QStringLiteral("Surface")}, std::tuple{D, k3D, QStringLiteral("Raster\\Surface")}}) {
        R << tool(alias, title, set, QStringLiteral("Slope"), tr("Slope"), tr("Calculates the steepness of each cell of an elevation raster."),
                    {inRaster(), outRaster(),
                     codes(opt("output_measurement", tr("Output measurement"), "GPString", "DEGREE"), {{QStringLiteral("DEGREE"), tr("Degree")}, {QStringLiteral("PERCENT_RISE"), tr("Percent rise")}}),
                     opt("z_factor", tr("Z factor"), "GPDouble", "1")},
                    [](const Args &a, Ctx &c) {
                        QStringList o{QStringLiteral("-s"), QStringLiteral("1"), QStringLiteral("-z"), zFactor(a)};
                        if (str(a, "output_measurement").compare(QLatin1String("PERCENT_RISE"), Qt::CaseInsensitive) == 0)
                            o << QStringLiteral("-p");
                        return dem(QStringLiteral("slope"), str(a, "in_raster"), str(a, "out_raster"), o, c);
                    });
        R << tool(alias, title, set, QStringLiteral("Aspect"), tr("Aspect"), tr("Calculates the downslope direction of each cell (degrees from north)."),
                    {inRaster(), outRaster()},
                    [](const Args &a, Ctx &c) { return dem(QStringLiteral("aspect"), str(a, "in_raster"), str(a, "out_raster"), {}, c); });
        R << tool(alias, title, set, QStringLiteral("Hillshade"), tr("Hillshade"), tr("Creates a shaded relief from an elevation raster."),
                    {inRaster(), outRaster(), opt("azimuth", tr("Azimuth"), "GPDouble", "315"), opt("altitude", tr("Altitude"), "GPDouble", "45"),
                     boolean("model_shadows", tr("Model shadows"), "SHADOWS", "NO_SHADOWS", false), opt("z_factor", tr("Z factor"), "GPDouble", "1")},
                    [](const Args &a, Ctx &c) {
                        return dem(QStringLiteral("hillshade"), str(a, "in_raster"), str(a, "out_raster"),
                                   {QStringLiteral("-az"), QString::number(number(a, "azimuth", 315)), QStringLiteral("-alt"), QString::number(number(a, "altitude", 45)),
                                    QStringLiteral("-z"), zFactor(a)},
                                   c);
                    });
        R << tool(alias, title, set, QStringLiteral("Contour"), tr("Contour"), tr("Creates contour lines (or polygons) from an elevation raster."),
                    {inRaster(), out("out_polyline_features", tr("Output feature class"), "DEFeatureClass"), req("contour_interval", tr("Contour interval"), "GPDouble"),
                     opt("base_contour", tr("Base contour"), "GPDouble", "0"), opt("z_factor", tr("Z factor"), "GPDouble", "1"),
                     codes(opt("contour_type", tr("Contour type"), "GPString", "CONTOUR"), {{QStringLiteral("CONTOUR"), tr("Contour")}, {QStringLiteral("CONTOUR_POLYGON"), tr("Contour polygon")}})},
                    contour);
    }
    R << tool(S, kSA, QStringLiteral("Extraction"), QStringLiteral("ExtractByMask"), tr("Extract by Mask"), tr("Keeps the cells of a raster inside a mask (polygons or a raster's extent)."),
                {inRaster(), in("in_mask_data", tr("Input raster or feature mask data"), "GPFeatureLayer"), outRaster(),
                 codes(opt("extraction_area", tr("Extraction Area"), "GPString", "INSIDE"), {{QStringLiteral("INSIDE"), tr("Inside")}, {QStringLiteral("OUTSIDE"), tr("Outside")}})},
                extractByMask);
    R << tool(S, kSA, QStringLiteral("Extraction"), QStringLiteral("ExtractByRectangle"), tr("Extract by Rectangle"), tr("Keeps the cells of a raster inside a rectangle."),
                {inRaster(), req("extent", tr("Extent (xmin ymin xmax ymax)"), "GPExtent"), outRaster()},
                [](const Args &a, Ctx &c) {
                    OGREnvelope e;
                    if (!extentOf(str(a, "extent"), e, c))
                        return false;
                    return warp(str(a, "in_raster"), str(a, "out_raster"),
                                {QStringLiteral("-te"), QString::number(e.MinX, 'g', 17), QString::number(e.MinY, 'g', 17), QString::number(e.MaxX, 'g', 17),
                                 QString::number(e.MaxY, 'g', 17)},
                                c);
                });
    R << tool(S, kSA, QStringLiteral("Reclass"), QStringLiteral("Reclassify"), tr("Reclassify"),
                tr("Changes cell values: ranges \"from to new\" or single values \"old new\", separated by ;"),
                {inRaster(), opt("reclass_field", tr("Reclass field"), "GPString", "Value"), req("remap", tr("Reclassification"), "GPValueTable"), outRaster(),
                 boolean("missing_values", tr("Change missing values to NoData"), "NODATA", "DATA", false)},
                reclassify);
}

} // namespace cartova::gp::native
