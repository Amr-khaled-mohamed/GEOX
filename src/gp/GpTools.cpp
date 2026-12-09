#include "gp/GpTools.h"
#include "core/SafeOverwrite.h"

#include "data/GdalEnv.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QSet>
#include <QObject>
#include <QRegularExpression>
#include <QSaveFile>

#include <gdal_priv.h>
#include <gdal_utils.h>
#include <ogr_spatialref.h>
#include <ogrsf_frmts.h>

#include <functional>
#include <map>
#include <numeric>
#include <vector>

namespace cartova::gp {

namespace {

struct ProgressData {
    const Progress *progress;
    const std::atomic_bool *cancel;
};

int CPL_STDCALL progressCallback(double complete, const char *, void *user)
{
    auto *d = static_cast<ProgressData *>(user);
    if (d->progress && *d->progress)
        (*d->progress)(complete);
    return d->cancel && d->cancel->load() ? FALSE : TRUE;
}

// Keeps QByteArrays alive while GDAL reads the char* argv.
struct Args {
    QList<QByteArray> store;
    std::vector<char *> argv;
    Args &operator<<(const QString &s)
    {
        store << s.toUtf8();
        return *this;
    }
    char **data()
    {
        argv.clear();
        for (QByteArray &b : store)
            argv.push_back(b.data());
        argv.push_back(nullptr);
        return argv.data();
    }
};

QString backup(const QString &path)
{
    if (!QFileInfo::exists(path))
        return {};
    const QString bak = path + QStringLiteral(".bak-") + QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss");
    return QFile::copy(path, bak) ? bak : QString();
}

QString sanitizeLayerName(QString name)
{
    name.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9_]")), QStringLiteral("_"));
    if (name.isEmpty() || name.front().isDigit())
        name.prepend(QLatin1Char('L'));
    return name.left(60);
}

Result vectorTranslate(const QString &source, const QString &layerName, const QString &output, const QString &crsId,
                       const std::atomic_bool &cancel, const Progress &progress)
{
    Result r;
    const QString driver = vectorDriverForPath(output);
    if (driver.isEmpty()) {
        r.messages << QObject::tr("ERROR: unsupported output format for %1").arg(output);
        return r;
    }
    GDALDatasetUniquePtr src(GDALDataset::Open(gdal::openName(source).constData(), GDAL_OF_VECTOR | GDAL_OF_READONLY));
    if (!src) {
        r.messages << QObject::tr("ERROR: cannot open %1: %2").arg(source, gdal::lastErrorMessage());
        return r;
    }

    const bool container = driver == QLatin1String("GPKG") || driver == QLatin1String("OpenFileGDB");
    const bool exists = QFileInfo::exists(output);
    const QString outLayer = container ? sanitizeLayerName(layerName.isEmpty() ? QFileInfo(source).completeBaseName()
                                                                                : layerName)
                                       : QString();
    Args a;
    a << "-f" << driver;
    if (container && exists)
        a << "-update";
    else if (exists)
        a << "-overwrite";
    if (!crsId.isEmpty())
        a << "-t_srs" << crsId;
    if (container)
        a << "-nln" << outLayer;
    a << "-skipfailures";
    if (!layerName.isEmpty())
        a << layerName;

    GDALVectorTranslateOptions *opts = GDALVectorTranslateOptionsNew(a.data(), nullptr);
    ProgressData pd{&progress, &cancel};
    GDALVectorTranslateOptionsSetProgress(opts, progressCallback, &pd);
    GDALDatasetH srcH = GDALDataset::ToHandle(src.get());
    int usageError = 0;
    CPLErrorReset();
    GDALDatasetH out = GDALVectorTranslate(output.toUtf8().constData(), nullptr, 1, &srcH, opts, &usageError);
    GDALVectorTranslateOptionsFree(opts);
    if (!out) {
        r.messages << (cancel.load() ? QObject::tr("Cancelled.")
                                     : QObject::tr("ERROR: %1").arg(gdal::lastErrorMessage()));
        return r;
    }
    GIntBig count = -1;
    if (GDALDatasetGetLayerCount(out) > 0) {
        OGRLayerH lyr = container ? GDALDatasetGetLayerByName(out, outLayer.toUtf8().constData())
                                  : GDALDatasetGetLayer(out, 0);
        if (lyr)
            count = OGR_L_GetFeatureCount(lyr, TRUE);
    }
    GDALClose(out);
    r.ok = true;
    r.output = output;
    r.outputLayer = outLayer;
    r.messages << QObject::tr("Wrote %1 feature(s) to %2%3")
                      .arg(count)
                      .arg(output, outLayer.isEmpty() ? QString() : QStringLiteral(" ▸ ") + outLayer);
    return r;
}

} // namespace

QString vectorDriverForPath(const QString &path)
{
    const QString ext = QFileInfo(path).suffix().toLower();
    if (ext == "shp") return QStringLiteral("ESRI Shapefile");
    if (ext == "gpkg") return QStringLiteral("GPKG");
    if (ext == "gdb") return QStringLiteral("OpenFileGDB");
    if (ext == "geojson" || ext == "json") return QStringLiteral("GeoJSON");
    if (ext == "kml") return QStringLiteral("KML");
    if (ext == "csv") return QStringLiteral("CSV");
    if (ext == "dxf") return QStringLiteral("DXF");
    if (ext == "tab") return QStringLiteral("MapInfo File");
    if (ext == "gml") return QStringLiteral("GML");
    return {};
}

QString outputVectorFilter()
{
    return QObject::tr("Shapefile (*.shp);;GeoPackage (*.gpkg);;File Geodatabase (*.gdb);;GeoJSON (*.geojson);;"
                       "KML (*.kml);;CSV (*.csv);;DXF (*.dxf);;MapInfo TAB (*.tab);;GML (*.gml)");
}

Result defineProjection(const QString &rawDataset, const QString &crsId)
{
    Result r;
    const QString dataset = gdal::normalizeDatasetPath(rawDataset);
    OGRSpatialReference srs;
    if (srs.SetFromUserInput(crsId.toUtf8().constData()) != OGRERR_NONE) {
        r.messages << QObject::tr("ERROR: invalid coordinate system.");
        return r;
    }
    const QFileInfo fi(dataset);

    // Shapefile: (re)write the .prj side-car in Esri WKT1, as ArcGIS does.
    if (fi.suffix().compare(QLatin1String("shp"), Qt::CaseInsensitive) == 0) {
        const QString prj = fi.dir().filePath(fi.completeBaseName() + QStringLiteral(".prj"));
        if (const QString bak = backup(prj); !bak.isEmpty())
            r.messages << QObject::tr("Backed up the previous projection to %1").arg(bak);
        char *wkt = nullptr;
        const char *opts[] = {"FORMAT=WKT1_ESRI", nullptr};
        if (srs.exportToWkt(&wkt, opts) != OGRERR_NONE || !wkt) {
            r.messages << QObject::tr("ERROR: this coordinate system cannot be written as an Esri .prj.");
            CPLFree(wkt);
            return r;
        }
        QSaveFile f(prj);
        if (!f.open(QIODevice::WriteOnly)) {
            r.messages << QObject::tr("ERROR: cannot write %1: %2").arg(prj, f.errorString());
            CPLFree(wkt);
            return r;
        }
        f.write(wkt);
        CPLFree(wkt);
        if (!f.commit()) {
            r.messages << QObject::tr("ERROR: cannot write %1: %2").arg(prj, f.errorString());
            return r;
        }
        r.ok = true;
        r.messages << QObject::tr("Defined %1 as %2 (wrote %3). Coordinates were not changed.")
                          .arg(fi.fileName(), QString::fromUtf8(srs.GetName()), QFileInfo(prj).fileName());
        return r;
    }

    // Rasters: store the projection in the .aux.xml side-car (read by GDAL and ArcGIS).
    GDALDatasetH ds = GDALOpenEx(dataset.toUtf8().constData(), GDAL_OF_RASTER | GDAL_OF_READONLY, nullptr, nullptr,
                                 nullptr);
    if (ds) {
        const QString aux = dataset + QStringLiteral(".aux.xml");
        if (const QString bak = backup(aux); !bak.isEmpty())
            r.messages << QObject::tr("Backed up the previous side-car to %1").arg(bak);
        const CPLErr err = GDALSetSpatialRef(ds, OGRSpatialReference::ToHandle(&srs));
        GDALClose(ds); // flushes the PAM .aux.xml
        if (err != CE_None) {
            r.messages << QObject::tr("ERROR: %1").arg(gdal::lastErrorMessage());
            return r;
        }
        r.ok = true;
        r.messages << QObject::tr("Defined %1 as %2 (stored in %3). Pixels were not changed.")
                          .arg(fi.fileName(), QString::fromUtf8(srs.GetName()), QFileInfo(aux).fileName());
        return r;
    }

    r.messages << QObject::tr("ERROR: Define Projection supports Shapefiles and rasters. For GeoPackage, "
                              "File Geodatabase and other containers, GEOX does not rewrite the source; "
                              "use Export Features to write a copy instead.");
    return r;
}

Result project(const QString &source, const QString &layerName, const QString &output, const QString &crsId,
               const std::atomic_bool &cancel, const Progress &progress)
{
    if (crsId.isEmpty()) {
        Result r;
        r.messages << QObject::tr("ERROR: choose an output coordinate system.");
        return r;
    }
    return vectorTranslate(source, layerName, output, crsId, cancel, progress);
}

Result exportFeatures(const QString &source, const QString &layerName, const QString &output,
                      const std::atomic_bool &cancel, const Progress &progress)
{
    return vectorTranslate(source, layerName, output, QString(), cancel, progress);
}

namespace {
// Duplicate consecutive vertices and too-few-point parts, recursively.
void structuralProblems(const OGRGeometry *g, QStringList &out)
{
    switch (wkbFlatten(g->getGeometryType())) {
    case wkbLineString:
    case wkbLinearRing: {
        const auto *ls = g->toSimpleCurve();
        const bool ring = wkbFlatten(g->getGeometryType()) == wkbLinearRing;
        if (ls->getNumPoints() < (ring ? 4 : 2))
            out << QObject::tr("too few points");
        for (int i = 1; i < ls->getNumPoints(); ++i)
            if (ls->getX(i) == ls->getX(i - 1) && ls->getY(i) == ls->getY(i - 1)) {
                out << QObject::tr("duplicate vertex");
                break;
            }
        break;
    }
    case wkbPolygon:
        for (const OGRLinearRing *r : *g->toPolygon())
            structuralProblems(r, out);
        break;
    case wkbMultiPoint:
    case wkbMultiLineString:
    case wkbMultiPolygon:
    case wkbGeometryCollection:
        for (const OGRGeometry *p : *g->toGeometryCollection())
            structuralProblems(p, out);
        break;
    default:
        break;
    }
}
} // namespace

namespace {

struct OpenLayer {
    GDALDatasetUniquePtr ds;
    OGRLayer *layer = nullptr;
};

OpenLayer openLayer(const QString &source, const QString &layerName, QString *error)
{
    OpenLayer o;
    o.ds.reset(GDALDataset::Open(gdal::openName(source).constData(), GDAL_OF_VECTOR | GDAL_OF_READONLY));
    if (!o.ds) {
        *error = QObject::tr("ERROR: cannot open %1: %2").arg(source, gdal::lastErrorMessage());
        return o;
    }
    o.layer = layerName.isEmpty() ? o.ds->GetLayer(0) : o.ds->GetLayerByName(layerName.toUtf8().constData());
    if (!o.layer)
        *error = QObject::tr("ERROR: layer %1 not found in %2").arg(layerName, source);
    return o;
}

// Creates the output dataset/layer (Shapefile, GeoPackage, File GDB...) for an analysis result.
struct OutLayer {
    GDALDatasetUniquePtr ds;
    OGRLayer *layer = nullptr;
    QString name;
};

OutLayer createOutput(const QString &output, const OGRSpatialReference *srs, OGRwkbGeometryType type,
                      const QString &baseName, QString *error)
{
    OutLayer o;
    const QString driverName = vectorDriverForPath(output);
    GDALDriver *drv = GetGDALDriverManager()->GetDriverByName(driverName.toUtf8().constData());
    if (!drv) {
        *error = QObject::tr("ERROR: unsupported output format for %1").arg(output);
        return o;
    }
    const bool container = driverName == QLatin1String("GPKG") || driverName == QLatin1String("OpenFileGDB");
    if (container && QFileInfo::exists(output))
        o.ds.reset(GDALDataset::Open(output.toUtf8().constData(), GDAL_OF_VECTOR | GDAL_OF_UPDATE));
    else {
        if (QFileInfo::exists(output)) { // the user confirmed overwrite; a copy is kept first
            if (!safety::keepCopyBeforeOverwrite(output, nullptr, error))
                return o;
            drv->Delete(output.toUtf8().constData());
        }
        o.ds.reset(drv->Create(output.toUtf8().constData(), 0, 0, 0, GDT_Unknown, nullptr));
    }
    if (!o.ds) {
        *error = QObject::tr("ERROR: cannot create %1: %2").arg(output, gdal::lastErrorMessage());
        return o;
    }
    o.name = container ? sanitizeLayerName(baseName) : QFileInfo(output).completeBaseName();
    for (int n = 2; container && o.ds->GetLayerByName(o.name.toUtf8().constData()); ++n)
        o.name = sanitizeLayerName(baseName) + QStringLiteral("_%1").arg(n);
    o.layer = o.ds->CreateLayer(o.name.toUtf8().constData(), srs, type, nullptr);
    if (!o.layer)
        *error = QObject::tr("ERROR: cannot create layer %1: %2").arg(o.name, gdal::lastErrorMessage());
    return o;
}

void copyFields(OGRLayer *from, OGRLayer *to)
{
    OGRFeatureDefn *defn = from->GetLayerDefn();
    for (int i = 0; i < defn->GetFieldCount(); ++i)
        to->CreateField(defn->GetFieldDefn(i));
}

Result finish(Result r, const OutLayer &o, const QString &output)
{
    r.ok = true;
    r.output = output;
    const QString driver = vectorDriverForPath(output);
    if (driver == QLatin1String("GPKG") || driver == QLatin1String("OpenFileGDB"))
        r.outputLayer = o.name;
    r.messages << QObject::tr("Wrote %1 feature(s) to %2%3")
                      .arg(o.layer->GetFeatureCount(TRUE))
                      .arg(output, r.outputLayer.isEmpty() ? QString() : QStringLiteral(" ▸ ") + r.outputLayer);
    return r;
}

} // namespace

Result buffer(const QString &source, const QString &layerName, const QString &output, double distance,
              const std::atomic_bool &cancel, const Progress &progress)
{
    Result r;
    QString err;
    OpenLayer in = openLayer(source, layerName, &err);
    if (!in.layer) {
        r.messages << err;
        return r;
    }
    if (const OGRSpatialReference *srs = in.layer->GetSpatialRef(); srs && srs->IsGeographic())
        r.messages << QObject::tr("WARNING: the input is in a geographic coordinate system, so the distance is in "
                                  "degrees. Project the data first for a distance in metres.");
    OutLayer out = createOutput(output, in.layer->GetSpatialRef(), wkbMultiPolygon,
                                QString::fromUtf8(in.layer->GetName()) + "_Buffer", &err);
    if (!out.layer) {
        r.messages << err;
        return r;
    }
    copyFields(in.layer, out.layer);
    const GIntBig total = std::max<GIntBig>(GIntBig(1), in.layer->GetFeatureCount(TRUE));
    GIntBig n = 0;
    out.ds->StartTransaction();
    in.layer->ResetReading();
    for (OGRFeatureUniquePtr f(in.layer->GetNextFeature()); f; f.reset(in.layer->GetNextFeature())) {
        if (cancel.load()) {
            out.ds->RollbackTransaction();
            r.messages << QObject::tr("Cancelled.");
            return r;
        }
        if (++n % 500 == 0 && progress)
            progress(double(n) / total);
        const OGRGeometry *g = f->GetGeometryRef();
        if (!g || g->IsEmpty())
            continue;
        std::unique_ptr<OGRGeometry> b(g->Buffer(distance, 16));
        if (!b)
            continue;
        OGRFeatureUniquePtr o(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
        o->SetFrom(f.get(), TRUE);
        o->SetGeometryDirectly(OGRGeometryFactory::forceToMultiPolygon(b.release()));
        out.layer->CreateFeature(o.get());
    }
    out.ds->CommitTransaction();
    return finish(r, out, output);
}

Result overlay(Overlay op, const QString &source, const QString &layerName, const QString &methodSource,
               const QString &methodLayer, const QString &output, const std::atomic_bool &cancel,
               const Progress &progress)
{
    Result r;
    QString err;
    OpenLayer in = openLayer(source, layerName, &err);
    OpenLayer method = in.layer ? openLayer(methodSource, methodLayer, &err) : OpenLayer{};
    if (!in.layer || !method.layer) {
        r.messages << err;
        return r;
    }
    const OGRSpatialReference *a = in.layer->GetSpatialRef(), *b = method.layer->GetSpatialRef();
    if (a && b && !a->IsSame(b)) {
        r.messages << QObject::tr("ERROR: the two inputs use different coordinate systems. Project one of them "
                                  "first (Analysis ▸ Project).");
        return r;
    }
    const char *names[] = {"Clip", "Intersect", "Union", "Erase"};
    const QString suffix = QString::fromLatin1(names[int(op)]);
    // Result type follows the input (Clip/Erase/Intersect keep it; Union of polygons is polygonal).
    OutLayer out = createOutput(output, a, wkbUnknown, QString::fromUtf8(in.layer->GetName()) + "_" + suffix, &err);
    if (!out.layer) {
        r.messages << err;
        return r;
    }
    struct Ctx {
        const Progress *progress;
        const std::atomic_bool *cancel;
    } ctx{&progress, &cancel};
    auto cb = [](double complete, const char *, void *user) -> int {
        auto *c = static_cast<Ctx *>(user);
        if (c->progress && *c->progress)
            (*c->progress)(complete);
        return c->cancel->load() ? FALSE : TRUE;
    };
    const char *opts[] = {"SKIP_FAILURES=YES", "PROMOTE_TO_MULTI=YES", nullptr};
    OGRErr e = OGRERR_FAILURE;
    out.ds->StartTransaction();
    switch (op) {
    case Overlay::Clip: e = in.layer->Clip(method.layer, out.layer, const_cast<char **>(opts), cb, &ctx); break;
    case Overlay::Intersect: e = in.layer->Intersection(method.layer, out.layer, const_cast<char **>(opts), cb, &ctx); break;
    case Overlay::Union: e = in.layer->Union(method.layer, out.layer, const_cast<char **>(opts), cb, &ctx); break;
    case Overlay::Erase: e = in.layer->Erase(method.layer, out.layer, const_cast<char **>(opts), cb, &ctx); break;
    }
    if (e != OGRERR_NONE) {
        out.ds->RollbackTransaction();
        r.messages << (cancel.load() ? QObject::tr("Cancelled.") : QObject::tr("ERROR: %1").arg(gdal::lastErrorMessage()));
        return r;
    }
    out.ds->CommitTransaction();
    return finish(r, out, output);
}

Result dissolve(const QString &source, const QString &layerName, const QString &field, const QString &output,
                const std::atomic_bool &cancel, const Progress &progress)
{
    Result r;
    QString err;
    OpenLayer in = openLayer(source, layerName, &err);
    if (!in.layer) {
        r.messages << err;
        return r;
    }
    const int fi = field.isEmpty() ? -1 : in.layer->GetLayerDefn()->GetFieldIndex(field.toUtf8().constData());
    if (!field.isEmpty() && fi < 0) {
        r.messages << QObject::tr("ERROR: field %1 not found").arg(field);
        return r;
    }
    // Group geometries by the dissolve field, then union each group (GEOS cascaded union).
    std::map<QString, std::unique_ptr<OGRGeometryCollection>> groups;
    QStringList order;
    const GIntBig total = std::max<GIntBig>(GIntBig(1), in.layer->GetFeatureCount(TRUE));
    GIntBig n = 0;
    in.layer->ResetReading();
    for (OGRFeatureUniquePtr f(in.layer->GetNextFeature()); f; f.reset(in.layer->GetNextFeature())) {
        if (cancel.load()) {
            r.messages << QObject::tr("Cancelled.");
            return r;
        }
        if (++n % 1000 == 0 && progress)
            progress(0.5 * double(n) / total);
        const OGRGeometry *g = f->GetGeometryRef();
        if (!g || g->IsEmpty())
            continue;
        const QString key = fi < 0 ? QString() : QString::fromUtf8(f->GetFieldAsString(fi));
        auto &coll = groups[key];
        if (!coll) {
            coll = std::make_unique<OGRGeometryCollection>();
            order << key;
        }
        coll->addGeometry(g);
    }
    const OGRwkbGeometryType gt = OGR_GT_GetCollection(wkbFlatten(in.layer->GetGeomType()));
    OutLayer out = createOutput(output, in.layer->GetSpatialRef(), gt == wkbUnknown ? wkbUnknown : gt,
                                QString::fromUtf8(in.layer->GetName()) + "_Dissolve", &err);
    if (!out.layer) {
        r.messages << err;
        return r;
    }
    if (fi >= 0)
        out.layer->CreateField(in.layer->GetLayerDefn()->GetFieldDefn(fi));
    out.ds->StartTransaction();
    int k = 0;
    for (const QString &key : std::as_const(order)) {
        if (cancel.load()) {
            out.ds->RollbackTransaction();
            r.messages << QObject::tr("Cancelled.");
            return r;
        }
        if (progress)
            progress(0.5 + 0.5 * double(++k) / order.size());
        std::unique_ptr<OGRGeometry> merged(groups[key]->UnionCascaded());
        if (!merged) // lines/points: plain union
            merged.reset(groups[key]->UnaryUnion());
        if (!merged)
            continue;
        OGRFeatureUniquePtr o(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
        if (fi >= 0)
            o->SetField(0, key.toUtf8().constData());
        o->SetGeometryDirectly(gt == wkbUnknown ? merged.release() : OGRGeometryFactory::forceTo(merged.release(), gt));
        out.layer->CreateFeature(o.get());
    }
    out.ds->CommitTransaction();
    r.messages << QObject::tr("%n group(s) dissolved.", nullptr, order.size());
    return finish(r, out, output);
}

Result checkRoadNetwork(const QString &source, const QString &layerName, double tol, double search,
                        const QString &output, const std::atomic_bool &cancel, const Progress &progress)
{
    Result r;
    QString err;
    OpenLayer in = openLayer(source, layerName, &err);
    if (!in.layer) {
        r.messages << err;
        return r;
    }
    const OGRwkbGeometryType gt = wkbFlatten(in.layer->GetGeomType());
    if (gt != wkbLineString && gt != wkbMultiLineString && gt != wkbUnknown) {
        r.messages << QObject::tr("ERROR: Check Road Network needs a line layer (road centerlines).");
        return r;
    }

    // --- Load lines (each part = one polyline), remember its feature
    struct Line {
        qint64 fid;
        std::unique_ptr<OGRGeometry> geom;
        OGREnvelope env;
    };
    std::vector<Line> lines;
    struct End {
        double x, y;
        int line;
    };
    std::vector<End> ends;
    in.layer->ResetReading();
    for (OGRFeatureUniquePtr f(in.layer->GetNextFeature()); f; f.reset(in.layer->GetNextFeature())) {
        if (cancel.load()) {
            r.messages << QObject::tr("Cancelled.");
            return r;
        }
        const OGRGeometry *g = f->GetGeometryRef();
        if (!g || g->IsEmpty())
            continue;
        std::unique_ptr<OGRGeometry> lin(g->hasCurveGeometry() ? g->getLinearGeometry() : g->clone());
        auto addPart = [&](const OGRLineString *ls) {
            if (ls->getNumPoints() < 2)
                return;
            Line L{f->GetFID(), std::unique_ptr<OGRGeometry>(ls->clone()), {}};
            L.geom->getEnvelope(&L.env);
            const int idx = static_cast<int>(lines.size());
            lines.push_back(std::move(L));
            ends.push_back({ls->getX(0), ls->getY(0), idx});
            ends.push_back({ls->getX(ls->getNumPoints() - 1), ls->getY(ls->getNumPoints() - 1), idx});
        };
        if (wkbFlatten(lin->getGeometryType()) == wkbLineString)
            addPart(lin->toLineString());
        else if (wkbFlatten(lin->getGeometryType()) == wkbMultiLineString)
            for (const OGRLineString *ls : *lin->toMultiLineString())
                addPart(ls);
    }
    if (lines.empty()) {
        r.messages << QObject::tr("The layer has no lines.");
        r.ok = true;
        return r;
    }

    // --- Uniform grid over line envelopes for neighbour queries
    OGREnvelope all;
    for (const Line &L : lines)
        all.Merge(L.env);
    const double cell = std::max({search * 2, tol * 10, std::max(all.MaxX - all.MinX, all.MaxY - all.MinY) / 400.0, 1e-9});
    auto key = [&](int cx, int cy) { return (qint64(cx) << 32) ^ qint64(quint32(cy)); };
    QHash<qint64, QVector<int>> grid;
    for (int i = 0; i < int(lines.size()); ++i) {
        const OGREnvelope &e = lines[i].env;
        for (int cx = int(std::floor((e.MinX - all.MinX) / cell)); cx <= int(std::floor((e.MaxX - all.MinX) / cell)); ++cx)
            for (int cy = int(std::floor((e.MinY - all.MinY) / cell)); cy <= int(std::floor((e.MaxY - all.MinY) / cell)); ++cy)
                grid[key(cx, cy)].append(i);
    }
    auto near = [&](double x, double y, double radius) {
        QSet<int> out;
        for (int cx = int(std::floor((x - radius - all.MinX) / cell)); cx <= int(std::floor((x + radius - all.MinX) / cell)); ++cx)
            for (int cy = int(std::floor((y - radius - all.MinY) / cell)); cy <= int(std::floor((y + radius - all.MinY) / cell)); ++cy)
                for (int i : grid.value(key(cx, cy)))
                    out.insert(i);
        return out;
    };

    // --- Output issues layer
    OutLayer out = createOutput(output, in.layer->GetSpatialRef(), wkbPoint,
                                QString::fromUtf8(in.layer->GetName()) + "_NetworkIssues", &err);
    if (!out.layer) {
        r.messages << err;
        return r;
    }
    OGRFieldDefn ft("IssueType", OFTString);
    ft.SetWidth(32);
    OGRFieldDefn fs("Severity", OFTString);
    fs.SetWidth(10);
    OGRFieldDefn ff("SourceFID", OFTInteger64);
    OGRFieldDefn fd("Distance", OFTReal);
    out.layer->CreateField(&ft);
    out.layer->CreateField(&fs);
    out.layer->CreateField(&ff);
    out.layer->CreateField(&fd);
    QHash<QString, int> counts;
    QSet<qint64> flagged;
    out.ds->StartTransaction();
    auto issue = [&](const QString &type, const QString &severity, qint64 fid, double x, double y, double dist) {
        OGRFeatureUniquePtr o(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
        o->SetField("IssueType", type.toUtf8().constData());
        o->SetField("Severity", severity.toUtf8().constData());
        o->SetField("SourceFID", static_cast<GIntBig>(fid));
        if (dist >= 0)
            o->SetField("Distance", dist);
        o->SetGeometryDirectly(new OGRPoint(x, y));
        out.layer->CreateFeature(o.get());
        counts[type]++;
        flagged.insert(fid);
    };

    // --- Union-find for connectivity (lines touching within tolerance)
    std::vector<int> parent(lines.size());
    std::iota(parent.begin(), parent.end(), 0);
    std::function<int(int)> findRoot = [&](int a) { return parent[a] == a ? a : parent[a] = findRoot(parent[a]); };
    auto unite = [&](int a, int b) { parent[findRoot(a)] = findRoot(b); };

    // --- Endpoint analysis
    for (size_t k = 0; k < ends.size(); ++k) {
        if (cancel.load()) {
            out.ds->RollbackTransaction();
            r.messages << QObject::tr("Cancelled.");
            return r;
        }
        if (k % 500 == 0 && progress)
            progress(0.8 * double(k) / ends.size());
        const End &e = ends[k];
        OGRPoint pt(e.x, e.y);
        bool connected = false;
        double nearest = -1;
        int nearestLine = -1;
        for (int j : near(e.x, e.y, search)) {
            const double d = lines[j].geom->Distance(&pt);
            if (j == e.line) {
                // A closed loop or a line touching itself at the end is connected to itself.
                continue;
            }
            if (d <= tol) {
                connected = true;
                unite(e.line, j);
            } else if (d <= search && (nearest < 0 || d < nearest)) {
                nearest = d;
                nearestLine = j;
            }
        }
        if (connected)
            continue;
        // Overshoot: the end segment crossed another line within `search` of this end.
        bool overshoot = false;
        double overshootDist = -1;
        {
            const auto *ls = lines[e.line].geom->toLineString();
            const int n = ls->getNumPoints();
            const bool atStart = ends[k].x == ls->getX(0) && ends[k].y == ls->getY(0) && (k % 2 == 0);
            OGRLineString tail;
            // Walk from the end inwards until `search` length is covered.
            double acc = 0;
            int i = atStart ? 0 : n - 1;
            const int step = atStart ? 1 : -1;
            tail.addPoint(ls->getX(i), ls->getY(i));
            for (int m = i + step; m >= 0 && m < n && acc < search; m += step) {
                acc += std::hypot(ls->getX(m) - ls->getX(m - step), ls->getY(m) - ls->getY(m - step));
                tail.addPoint(ls->getX(m), ls->getY(m));
            }
            for (int j : near(e.x, e.y, search)) {
                if (j == e.line || !tail.Intersects(lines[j].geom.get()))
                    continue;
                std::unique_ptr<OGRGeometry> x(tail.Intersection(lines[j].geom.get()));
                if (x && !x->IsEmpty()) {
                    overshoot = true;
                    overshootDist = x->Distance(&pt);
                    unite(e.line, j);
                    break;
                }
            }
        }
        if (overshoot)
            issue(QStringLiteral("Overshoot"), QStringLiteral("Warning"), lines[e.line].fid, e.x, e.y, overshootDist);
        else if (nearestLine >= 0)
            issue(QStringLiteral("Undershoot"), QStringLiteral("Warning"), lines[e.line].fid, e.x, e.y, nearest);
        else
            issue(QStringLiteral("Dangle"), QStringLiteral("Info"), lines[e.line].fid, e.x, e.y, -1);
    }

    // --- Duplicates (identical geometries, either direction) and interior connections (T-junctions).
    // Each duplicate line is reported once, against the first copy.
    std::vector<char> isDuplicate(lines.size(), 0);
    for (int i = 0; i < int(lines.size()); ++i) {
        if (cancel.load())
            break;
        const OGREnvelope &a = lines[i].env;
        for (int j : near((a.MinX + a.MaxX) / 2, (a.MinY + a.MaxY) / 2, std::max(a.MaxX - a.MinX, a.MaxY - a.MinY) / 2 + tol)) {
            if (j <= i)
                continue;
            if (lines[i].geom->Intersects(lines[j].geom.get()))
                unite(i, j);
            const OGREnvelope &b = lines[j].env;
            if (!isDuplicate[j] && !isDuplicate[i] && std::abs(a.MinX - b.MinX) <= tol && std::abs(a.MaxX - b.MaxX) <= tol && std::abs(a.MinY - b.MinY) <= tol &&
                std::abs(a.MaxY - b.MaxY) <= tol && lines[i].geom->Equals(lines[j].geom.get())) {
                OGRPoint c;
                lines[j].geom->Centroid(&c);
                isDuplicate[j] = 1;
                issue(QStringLiteral("Duplicate"), QStringLiteral("Error"), lines[j].fid, c.getX(), c.getY(), 0);
            }
        }
    }
    if (progress)
        progress(0.95);

    // --- Connected components: everything outside the largest one is reported once per component
    QHash<int, int> componentSize;
    for (int i = 0; i < int(lines.size()); ++i)
        componentSize[findRoot(i)]++;
    int mainRoot = -1, mainSize = 0;
    for (auto it = componentSize.cbegin(); it != componentSize.cend(); ++it)
        if (it.value() > mainSize) {
            mainSize = it.value();
            mainRoot = it.key();
        }
    QSet<int> reported;
    for (int i = 0; i < int(lines.size()); ++i) {
        const int root = findRoot(i);
        if (root == mainRoot || reported.contains(root))
            continue;
        reported.insert(root);
        OGRPoint c;
        lines[i].geom->Centroid(&c);
        issue(QStringLiteral("Disconnected"), QStringLiteral("Warning"), lines[i].fid, c.getX(), c.getY(), componentSize[root]);
    }
    out.ds->CommitTransaction();

    r.fids = QVector<qint64>(flagged.begin(), flagged.end());
    r.messages << QObject::tr("Checked %1 line part(s); %2 network component(s) (largest: %3 parts).")
                      .arg(lines.size())
                      .arg(componentSize.size())
                      .arg(mainSize);
    for (auto it = counts.cbegin(); it != counts.cend(); ++it)
        r.messages << QStringLiteral("  • %1: %2").arg(it.key()).arg(it.value());
    r.messages << QObject::tr("Dangles are informational: a dead end can be a correct street end. Undershoots, "
                              "overshoots and duplicates usually need fixing.");
    return finish(r, out, output);
}

Result exportTable(const QString &source, const QString &layerName, const QString &output, const QVector<qint64> &fids)
{
    Result r;
    const QString ext = QFileInfo(output).suffix().toLower();
    const QString driver = ext == "xlsx" ? QStringLiteral("XLSX") : ext == "ods" ? QStringLiteral("ODS") : QStringLiteral("CSV");
    GDALDatasetUniquePtr src(GDALDataset::Open(gdal::openName(source).constData(), GDAL_OF_VECTOR | GDAL_OF_READONLY));
    if (!src) {
        r.messages << QObject::tr("ERROR: cannot open %1").arg(source);
        return r;
    }
    if (driver == QLatin1String("XLSX") && fids.size() > 1048575)
        r.messages << QObject::tr("WARNING: Excel holds at most 1,048,576 rows; use CSV for this many records.");
    if (QFileInfo::exists(output)) {
        QString err;
        if (!safety::keepCopyBeforeOverwrite(output, nullptr, &err)) {
            r.messages << QObject::tr("ERROR: %1 Nothing was overwritten.").arg(err);
            return r;
        }
        QFile::remove(output);
    }
    Args a;
    a << "-f" << driver << "-nlt" << "NONE"; // attributes only
    if (driver == QLatin1String("CSV"))
        a << "-lco" << "WRITE_BOM=YES"; // so Excel reads Arabic text correctly
    if (!fids.isEmpty()) {
        QStringList ids;
        for (qint64 f : fids)
            ids << QString::number(f);
        a << "-where" << QStringLiteral("FID IN (%1)").arg(ids.join(','));
    }
    a << "-nln" << sanitizeLayerName(layerName.isEmpty() ? QFileInfo(source).completeBaseName() : layerName);
    if (!layerName.isEmpty())
        a << layerName;
    GDALVectorTranslateOptions *opts = GDALVectorTranslateOptionsNew(a.data(), nullptr);
    GDALDatasetH srcH = GDALDataset::ToHandle(src.get());
    int usage = 0;
    CPLErrorReset();
    GDALDatasetH out = GDALVectorTranslate(output.toUtf8().constData(), nullptr, 1, &srcH, opts, &usage);
    GDALVectorTranslateOptionsFree(opts);
    if (!out) {
        r.messages << QObject::tr("ERROR: %1").arg(gdal::lastErrorMessage());
        return r;
    }
    GIntBig n = 0;
    if (OGRLayerH l = GDALDatasetGetLayer(out, 0))
        n = OGR_L_GetFeatureCount(l, TRUE);
    GDALClose(out);
    r.ok = true;
    r.output = output;
    r.messages << QObject::tr("Exported %1 record(s) to %2").arg(n).arg(output);
    return r;
}

double geodesicLength(const QVector<QPointF> &v, const QString &crsId)
{
    if (v.size() < 2)
        return 0;
    OGRSpatialReference srs;
    if (srs.SetFromUserInput(crsId.toUtf8().constData()) != OGRERR_NONE)
        return -1;
    srs.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    OGRLineString ls;
    for (const QPointF &p : v)
        ls.addPoint(p.x(), p.y());
    ls.assignSpatialReference(&srs);
    const double len = ls.get_GeodesicLength();
    ls.assignSpatialReference(nullptr);
    return len;
}

double geodesicArea(const QVector<QPointF> &ring, const QString &crsId)
{
    if (ring.size() < 3)
        return 0;
    OGRSpatialReference srs;
    if (srs.SetFromUserInput(crsId.toUtf8().constData()) != OGRERR_NONE)
        return -1;
    srs.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    auto *lr = new OGRLinearRing();
    for (const QPointF &p : ring)
        lr->addPoint(p.x(), p.y());
    lr->closeRings();
    OGRPolygon poly;
    poly.addRingDirectly(lr);
    poly.assignSpatialReference(&srs);
    const double area = poly.get_GeodesicArea();
    poly.assignSpatialReference(nullptr);
    return area;
}

Result buildOverviews(const QString &raster, const std::atomic_bool &cancel, const Progress &progress)
{
    Result r;
    // Read-only open: GDAL writes the pyramids to an external .ovr next to the raster.
    GDALDatasetH ds = GDALOpen(raster.toUtf8().constData(), GA_ReadOnly);
    if (!ds) {
        r.messages << QObject::tr("ERROR: cannot open %1: %2").arg(raster, gdal::lastErrorMessage());
        return r;
    }
    const int w = GDALGetRasterXSize(ds), h = GDALGetRasterYSize(ds);
    QVector<int> levels;
    for (int f = 2; std::max(w, h) / f >= 256; f *= 2)
        levels << f;
    if (levels.isEmpty()) {
        GDALClose(ds);
        r.ok = true;
        r.messages << QObject::tr("The raster is small (%1 × %2): no pyramids needed.").arg(w).arg(h);
        return r;
    }
    ProgressData pd{&progress, &cancel};
    CPLSetThreadLocalConfigOption("COMPRESS_OVERVIEW", "DEFLATE");
    const CPLErr e = GDALBuildOverviews(ds, "AVERAGE", levels.size(), levels.data(), 0, nullptr, progressCallback, &pd);
    CPLSetThreadLocalConfigOption("COMPRESS_OVERVIEW", nullptr);
    GDALClose(ds);
    if (e != CE_None) {
        r.messages << (cancel.load() ? QObject::tr("Cancelled.") : QObject::tr("ERROR: %1").arg(gdal::lastErrorMessage()));
        return r;
    }
    r.ok = true;
    QStringList lv;
    for (int l : levels)
        lv << QString::number(l);
    r.messages << QObject::tr("Built %1 pyramid level(s) (%2) in %3.ovr").arg(levels.size()).arg(lv.join(", "), raster);
    return r;
}

Result checkGeometry(const QString &source, const QString &layerName, const std::atomic_bool &cancel,
                     const Progress &progress)
{
    Result r;
    GDALDatasetUniquePtr ds(GDALDataset::Open(gdal::openName(source).constData(), GDAL_OF_VECTOR | GDAL_OF_READONLY));
    if (!ds) {
        r.messages << QObject::tr("ERROR: cannot open %1: %2").arg(source, gdal::lastErrorMessage());
        return r;
    }
    OGRLayer *lyr = layerName.isEmpty() ? ds->GetLayer(0) : ds->GetLayerByName(layerName.toUtf8().constData());
    if (!lyr) {
        r.messages << QObject::tr("ERROR: layer %1 not found").arg(layerName);
        return r;
    }
    lyr->SetIgnoredFields(nullptr);
    const GIntBig total = std::max<GIntBig>(GIntBig(1), lyr->GetFeatureCount(TRUE));
    QHash<QString, int> counts;
    qint64 n = 0;
    lyr->ResetReading();
    for (OGRFeatureUniquePtr f(lyr->GetNextFeature()); f; f.reset(lyr->GetNextFeature())) {
        if (cancel.load()) {
            r.messages << QObject::tr("Cancelled.");
            return r;
        }
        if (++n % 2000 == 0 && progress)
            progress(double(n) / total);
        QStringList problems;
        const OGRGeometry *g = f->GetGeometryRef();
        if (!g)
            problems << QObject::tr("null geometry");
        else if (g->IsEmpty())
            problems << QObject::tr("empty geometry");
        else {
            structuralProblems(g, problems);
            if (!g->IsValid())
                problems << QObject::tr("self-intersection / invalid (OGC)");
        }
        problems.removeDuplicates();
        if (problems.isEmpty())
            continue;
        r.fids << f->GetFID();
        for (const QString &p : std::as_const(problems))
            counts[p]++;
        if (r.fids.size() <= 200)
            r.messages << QObject::tr("FID %1: %2").arg(f->GetFID()).arg(problems.join(", "));
    }
    if (r.fids.size() > 200)
        r.messages << QObject::tr("... and %1 more").arg(r.fids.size() - 200);
    r.messages << QObject::tr("Checked %1 feature(s): %2 with problems.").arg(n).arg(r.fids.size());
    for (auto it = counts.cbegin(); it != counts.cend(); ++it)
        r.messages << QStringLiteral("  • %1: %2").arg(it.key()).arg(it.value());
    r.ok = true;
    return r;
}

Result projectRaster(const QString &source, const QString &output, const QString &crsId, const QString &resampling,
                     const std::atomic_bool &cancel, const Progress &progress)
{
    Result r;
    GDALDatasetH src = GDALOpenEx(source.toUtf8().constData(), GDAL_OF_RASTER | GDAL_OF_READONLY, nullptr, nullptr,
                                  nullptr);
    if (!src) {
        r.messages << QObject::tr("ERROR: cannot open %1: %2").arg(source, gdal::lastErrorMessage());
        return r;
    }
    Args a;
    a << "-t_srs" << crsId << "-r" << (resampling.isEmpty() ? QStringLiteral("bilinear") : resampling) << "-of"
      << "GTiff" << "-co" << "TILED=YES" << "-co" << "COMPRESS=DEFLATE" << "-co" << "BIGTIFF=IF_SAFER"
      << "-overwrite" << "-multi" << "-wo" << "NUM_THREADS=ALL_CPUS";
    GDALWarpAppOptions *opts = GDALWarpAppOptionsNew(a.data(), nullptr);
    ProgressData pd{&progress, &cancel};
    GDALWarpAppOptionsSetProgress(opts, progressCallback, &pd);
    int usageError = 0;
    CPLErrorReset();
    GDALDatasetH out = GDALWarp(output.toUtf8().constData(), nullptr, 1, &src, opts, &usageError);
    GDALWarpAppOptionsFree(opts);
    GDALClose(src);
    if (!out) {
        r.messages << (cancel.load() ? QObject::tr("Cancelled.") : QObject::tr("ERROR: %1").arg(gdal::lastErrorMessage()));
        return r;
    }
    const int w = GDALGetRasterXSize(out), h = GDALGetRasterYSize(out);
    GDALClose(out);
    r.ok = true;
    r.output = output;
    r.messages << QObject::tr("Wrote %1 (%2 × %3 px).").arg(output).arg(w).arg(h);
    return r;
}

} // namespace cartova::gp
