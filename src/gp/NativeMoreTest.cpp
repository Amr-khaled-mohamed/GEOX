// --tools-test <folder> <log>: builds small datasets in <folder> and checks Join Field, Eliminate,
// Smooth Line / Polygon, Raster Calculator and Zonal Statistics (as Table) on them.
#include "gp/NativeTools.h"

#include <QDir>
#include <QFile>
#include <QStringList>

#include <gdal_priv.h>
#include <ogrsf_frmts.h>

#include <cmath>
#include <functional>
#include <memory>

namespace cartova::gp::native {

namespace {

OGRSpatialReference utm()
{
    OGRSpatialReference s;
    s.importFromEPSG(32639);
    s.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    return s;
}

OGRPolygon *rect(double x0, double y0, double x1, double y1)
{
    auto *r = new OGRLinearRing;
    r->addPoint(x0, y0);
    r->addPoint(x0, y1);
    r->addPoint(x1, y1);
    r->addPoint(x1, y0);
    r->addPoint(x0, y0);
    auto *p = new OGRPolygon;
    p->addRingDirectly(r);
    return p;
}

bool makeVectors(const QString &gpkg)
{
    QFile::remove(gpkg);
    GDALDriver *drv = GetGDALDriverManager()->GetDriverByName("GPKG");
    GDALDatasetUniquePtr ds(drv->Create(gpkg.toUtf8().constData(), 0, 0, 0, GDT_Unknown, nullptr));
    if (!ds)
        return false;
    OGRSpatialReference s = utm();
    OGRLayer *parcels = ds->CreateLayer("parcels", &s, wkbPolygon, nullptr);
    OGRFieldDefn id("ID", OFTInteger);
    parcels->CreateField(&id);
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) {
            OGRFeatureUniquePtr f(OGRFeature::CreateFeature(parcels->GetLayerDefn()));
            f->SetField("ID", r * 3 + c + 1);
            f->SetGeometryDirectly(rect(c * 100, r * 100, c * 100 + 100, r * 100 + 100));
            parcels->CreateFeature(f.get());
        }
    { // a 100 x 2 m sliver on top of square 8 (x 100..200, y 200..300)
        OGRFeatureUniquePtr f(OGRFeature::CreateFeature(parcels->GetLayerDefn()));
        f->SetField("ID", 10);
        f->SetGeometryDirectly(rect(100, 300, 200, 302));
        parcels->CreateFeature(f.get());
    }
    OGRLayer *lookup = ds->CreateLayer("lookup", nullptr, wkbNone, nullptr);
    OGRFieldDefn key("KEY", OFTInteger), name("NAME", OFTString);
    lookup->CreateField(&key);
    lookup->CreateField(&name);
    for (int k = 1; k <= 9; ++k) {
        OGRFeatureUniquePtr f(OGRFeature::CreateFeature(lookup->GetLayerDefn()));
        f->SetField("KEY", k);
        f->SetField("NAME", QStringLiteral("N%1").arg(k).toUtf8().constData());
        lookup->CreateFeature(f.get());
    }
    OGRLayer *lines = ds->CreateLayer("lines", &s, wkbLineString, nullptr);
    OGRFeatureUniquePtr f(OGRFeature::CreateFeature(lines->GetLayerDefn()));
    OGRLineString zig;
    for (int i = 0; i <= 10; ++i)
        zig.addPoint(i * 50.0, (i % 2) * 40.0);
    f->SetGeometry(&zig);
    lines->CreateFeature(f.get());
    return true;
}

bool makeRaster(const QString &path, int size, double cell, GDALDataType type, const std::function<double(int, int)> &fn)
{
    QFile::remove(path);
    GDALDriver *drv = GetGDALDriverManager()->GetDriverByName("GTiff");
    GDALDatasetUniquePtr ds(drv->Create(path.toUtf8().constData(), size, size, 1, type, nullptr));
    if (!ds)
        return false;
    double gt[6] = {0, cell, 0, size * cell, 0, -cell};
    ds->SetGeoTransform(gt);
    OGRSpatialReference s = utm();
    ds->SetSpatialRef(&s);
    std::vector<double> row(size);
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x)
            row[x] = fn(x, y);
        ds->GetRasterBand(1)->RasterIO(GF_Write, 0, y, size, 1, row.data(), size, 1, GDT_Float64, 0, 0);
    }
    return true;
}

double cellAt(const QString &path, double x, double y, int *w = nullptr, double *cell = nullptr, GDALDataType *type = nullptr)
{
    GDALDatasetUniquePtr ds(GDALDataset::Open(path.toUtf8().constData(), GDAL_OF_RASTER | GDAL_OF_READONLY));
    if (!ds)
        return NAN;
    double gt[6];
    ds->GetGeoTransform(gt);
    if (w)
        *w = ds->GetRasterXSize();
    if (cell)
        *cell = gt[1];
    if (type)
        *type = ds->GetRasterBand(1)->GetRasterDataType();
    const int px = int((x - gt[0]) / gt[1]), py = int((y - gt[3]) / gt[5]);
    double v = NAN;
    ds->GetRasterBand(1)->RasterIO(GF_Read, px, py, 1, 1, &v, 1, 1, GDT_Float64, 0, 0);
    int has = 0;
    const double nd = ds->GetRasterBand(1)->GetNoDataValue(&has);
    return has && v == nd ? NAN : v;
}

QString messages(const ToolResult &r)
{
    QStringList m;
    for (const auto &x : r.messages)
        m << x.second;
    return m.join(QStringLiteral(" | "));
}

} // namespace

int runNewToolsTest(const QString &folder, const QString &logPath)
{
    QStringList lines;
    int fails = 0;
    QFile log(logPath);
    log.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate);
    auto check = [&](bool ok, const QString &what) {
        lines << (ok ? QStringLiteral("PASS  ") : QStringLiteral("FAIL  ")) + what;
        fails += ok ? 0 : 1;
        log.write(lines.last().toUtf8() + '\n');
        log.flush();
    };
    QDir().mkpath(folder);
    const QString d = QDir(folder).absolutePath() + QLatin1Char('/');
    const QString gpkg = d + QStringLiteral("t.gpkg");
    check(makeVectors(gpkg), QStringLiteral("test vectors created"));
    check(makeRaster(d + QStringLiteral("dem.tif"), 300, 1, GDT_Float32, [](int x, int) { return double(x); }), QStringLiteral("dem.tif"));
    check(makeRaster(d + QStringLiteral("b.tif"), 300, 1, GDT_Float32, [](int, int y) { return double(y); }), QStringLiteral("b.tif"));
    check(makeRaster(d + QStringLiteral("c.tif"), 150, 2, GDT_Float32, [](int, int) { return 1000.0; }), QStringLiteral("c.tif (2 m cells)"));
    check(makeRaster(d + QStringLiteral("zones.tif"), 300, 1, GDT_Int16, [](int x, int) { return double(x / 100 + 1); }), QStringLiteral("zones.tif"));
    const QString P = gpkg + QStringLiteral("/main.");
    auto run = [&](const QString &tool, const QVariantMap &args) {
        const ToolResult r = execute(tool, args, true);
        check(r.ok, tool + QStringLiteral(" ran: ") + messages(r));
        return r;
    };

    // Join Field
    run(QStringLiteral("JoinField_management"), {{"in_data", P + "parcels"}, {"in_field", "ID"}, {"join_table", P + "lookup"}, {"join_field", "KEY"}, {"fields", QStringList{"NAME"}}});
    {
        GDALDatasetUniquePtr ds(GDALDataset::Open(gpkg.toUtf8().constData(), GDAL_OF_VECTOR));
        OGRLayer *l = ds ? ds->GetLayerByName("parcels") : nullptr;
        int named = 0, total = 0;
        bool right = true;
        if (l)
            for (OGRFeatureUniquePtr f(l->GetNextFeature()); f; f.reset(l->GetNextFeature())) {
                ++total;
                if (f->IsFieldSetAndNotNull(f->GetFieldIndex("NAME"))) {
                    ++named;
                    right = right && QString::fromUtf8(f->GetFieldAsString("NAME")) == QStringLiteral("N%1").arg(f->GetFieldAsInteger("ID"));
                }
            }
        check(named == 9 && total == 10 && right, QStringLiteral("Join Field: NAME filled on 9 of 10 parcels with the matching value (%1/%2)").arg(named).arg(total));
    }

    // Eliminate
    run(QStringLiteral("Eliminate_management"), {{"in_features", P + "parcels"}, {"out_feature_class", P + "elim"}, {"expression", "ID = 10"}, {"selection", "LENGTH"}});
    {
        GDALDatasetUniquePtr ds(GDALDataset::Open(gpkg.toUtf8().constData(), GDAL_OF_VECTOR));
        OGRLayer *l = ds ? ds->GetLayerByName("elim") : nullptr;
        double area8 = 0;
        int n = 0;
        if (l)
            for (OGRFeatureUniquePtr f(l->GetNextFeature()); f; f.reset(l->GetNextFeature())) {
                ++n;
                if (f->GetFieldAsInteger("ID") == 8)
                    area8 = OGR_G_Area(OGRGeometry::ToHandle(f->GetGeometryRef()));
            }
        check(n == 9 && std::abs(area8 - 10200) < 1e-6, QStringLiteral("Eliminate: sliver merged into its only neighbour (9 features, parcel 8 area %1)").arg(area8));
    }

    // Smooth Line / Smooth Polygon
    run(QStringLiteral("SmoothLine_cartography"), {{"in_features", P + "lines"}, {"out_feature_class", P + "smooth_l"}, {"algorithm", "PAEK"}, {"tolerance", "100 Meters"}});
    run(QStringLiteral("SmoothPolygon_cartography"), {{"in_features", P + "parcels"}, {"out_feature_class", P + "smooth_p"}, {"algorithm", "PAEK"}, {"tolerance", "40 Meters"}});
    {
        GDALDatasetUniquePtr ds(GDALDataset::Open(gpkg.toUtf8().constData(), GDAL_OF_VECTOR));
        OGRLayer *l = ds ? ds->GetLayerByName("smooth_l") : nullptr;
        OGRFeatureUniquePtr f(l ? l->GetNextFeature() : nullptr);
        const OGRGeometry *sg = f ? f->GetGeometryRef() : nullptr;
        if (sg && wkbFlatten(sg->getGeometryType()) == wkbMultiLineString)
            sg = sg->toMultiLineString()->getGeometryRef(0);
        const OGRLineString *s = sg && wkbFlatten(sg->getGeometryType()) == wkbLineString ? sg->toLineString() : nullptr;
        bool ends = s && s->getX(0) == 0 && s->getY(0) == 0 && s->getX(s->getNumPoints() - 1) == 500 && s->getY(s->getNumPoints() - 1) == 0;
        double maxY = 0;
        for (int i = 0; s && i < s->getNumPoints(); ++i)
            maxY = std::max(maxY, s->getY(i));
        check(ends && s->getNumPoints() > 11 && maxY < 39, QStringLiteral("Smooth Line: ends fixed, more vertices (%1), peaks lowered (max y %2)").arg(s ? s->getNumPoints() : 0).arg(maxY));
        OGRLayer *p = ds ? ds->GetLayerByName("smooth_p") : nullptr;
        int valid = 0, n = 0;
        double a = 0;
        if (p)
            for (OGRFeatureUniquePtr g(p->GetNextFeature()); g; g.reset(p->GetNextFeature())) {
                ++n;
                if (g->GetFieldAsInteger("ID") == 5)
                    a = OGR_G_Area(OGRGeometry::ToHandle(g->GetGeometryRef()));
                valid += g->GetGeometryRef() && g->GetGeometryRef()->IsValid();
            }
        check(n == 10 && valid == 10 && a > 8000 && a < 10000, QStringLiteral("Smooth Polygon: 10 valid polygons, corners rounded (square 5 area %1)").arg(a));
    }

    // Raster Calculator
    const QString dem = d + QStringLiteral("dem.tif");
    run(QStringLiteral("RasterCalculator_sa"), {{"expression", QStringLiteral("Con(\"%1\" > 150, 1, 0)").arg(dem)}, {"output_raster", d + "con.tif"}});
    {
        GDALDataType t = GDT_Unknown;
        const double hi = cellAt(d + "con.tif", 200.5, 10.5, nullptr, nullptr, &t), lo = cellAt(d + "con.tif", 10.5, 10.5);
        check(hi == 1 && lo == 0 && t == GDT_Int32, QStringLiteral("Raster Calculator Con: 1 right of x=150, 0 left, integer output (%1, %2)").arg(hi).arg(lo));
    }
    run(QStringLiteral("RasterCalculator_sa"), {{"expression", QStringLiteral("(\"%1\" + \"%2\") / 2").arg(dem, d + "b.tif")}, {"output_raster", d + "avg.tif"}});
    {
        // cell (col 40, row 100): dem 40, b 100 -> 70; the cell centre is x 40.5, y 300 - 100.5
        const double v = cellAt(d + "avg.tif", 40.5, 199.5);
        check(std::abs(v - 70) < 1e-4, QStringLiteral("Raster Calculator (a + b) / 2 = %1 (expected 70)").arg(v));
    }
    run(QStringLiteral("RasterCalculator_sa"), {{"expression", QStringLiteral("SetNull(\"%1\" < 100, \"%1\") + \"%2\"").arg(dem, d + "c.tif")}, {"output_raster", d + "mix.tif"}});
    {
        double cell = 0;
        const double nd = cellAt(d + "mix.tif", 20.5, 20.5, nullptr, &cell), v = cellAt(d + "mix.tif", 251, 101);
        check(cell == 2 && std::isnan(nd) && v > 1240 && v < 1260,
              QStringLiteral("Raster Calculator: mixed 1 m / 2 m inputs use 2 m cells (%1), SetNull gives NoData, value %2").arg(cell).arg(v));
    }
    {
        const ToolResult bad = execute(QStringLiteral("RasterCalculator_sa"), {{"expression", QStringLiteral("Con(\"%1\" > , 1)").arg(dem)}, {"output_raster", d + "bad.tif"}}, true);
        check(!bad.ok && messages(bad).contains(QStringLiteral("Invalid expression")), QStringLiteral("Raster Calculator reports a bad expression: ") + messages(bad));
    }

    // Zonal Statistics as Table / Zonal Statistics
    run(QStringLiteral("ZonalStatisticsAsTable_sa"), {{"in_zone_data", P + "parcels"}, {"zone_field", "ID"}, {"in_value_raster", dem}, {"out_table", P + "zst"}, {"statistics_type", "ALL"}});
    {
        GDALDatasetUniquePtr ds(GDALDataset::Open(gpkg.toUtf8().constData(), GDAL_OF_VECTOR));
        OGRLayer *l = ds ? ds->GetLayerByName("zst") : nullptr;
        int rows = 0;
        double mean1 = -1, min1 = -1, max1 = -1, count1 = -1, area1 = -1;
        if (l)
            for (OGRFeatureUniquePtr f(l->GetNextFeature()); f; f.reset(l->GetNextFeature())) {
                ++rows;
                if (f->GetFieldAsInteger("ID") == 1) {
                    mean1 = f->GetFieldAsDouble("MEAN");
                    min1 = f->GetFieldAsDouble("MIN");
                    max1 = f->GetFieldAsDouble("MAX");
                    count1 = f->GetFieldAsDouble("COUNT");
                    area1 = f->GetFieldAsDouble("AREA");
                }
            }
        check(rows == 9 && std::abs(mean1 - 49.5) < 1e-6 && min1 == 0 && max1 == 99 && count1 == 10000 && area1 == 10000,
              QStringLiteral("Zonal Statistics as Table: 9 zones; zone 1 mean %1 min %2 max %3 count %4 area %5").arg(mean1).arg(min1).arg(max1).arg(count1).arg(area1));
    }
    run(QStringLiteral("ZonalStatisticsAsTable_sa"), {{"in_zone_data", d + "zones.tif"}, {"zone_field", "Value"}, {"in_value_raster", d + "b.tif"}, {"out_table", P + "zst_r"}, {"statistics_type", "MEAN"}});
    {
        GDALDatasetUniquePtr ds(GDALDataset::Open(gpkg.toUtf8().constData(), GDAL_OF_VECTOR));
        OGRLayer *l = ds ? ds->GetLayerByName("zst_r") : nullptr;
        check(l && l->GetFeatureCount() == 3, QStringLiteral("Zonal Statistics as Table with raster zones: %1 zones").arg(l ? l->GetFeatureCount() : -1));
    }
    run(QStringLiteral("ZonalStatistics_sa"), {{"in_zone_data", P + "parcels"}, {"zone_field", "ID"}, {"in_value_raster", dem}, {"out_raster", d + "zmean.tif"}, {"statistics_type", "MEAN"}});
    {
        const double v = cellAt(d + "zmean.tif", 150.5, 150.5);
        check(std::abs(v - 149.5) < 1e-4, QStringLiteral("Zonal Statistics: cell in zone 5 = %1 (expected 149.5)").arg(v));
    }

    log.write(QStringLiteral("%1 failure(s)\n").arg(fails).toUtf8());
    return fails;
}

} // namespace cartova::gp::native
