#pragma once
// Internal helpers shared by the native tool files (not part of the public API).

#include "gp/NativeTools.h"

#include <gdal_priv.h>
#include <ogrsf_frmts.h>

#include <memory>
#include <vector>

namespace cartova::gp::native::util {

// Per-run state of the environment settings (set by execute(), used by the helpers below).
void beginRun(const QString &toolName);
void endRun();

struct InLayer {
    GDALDatasetUniquePtr ds;
    OGRLayer *layer = nullptr;
    QString dataset, name, arcPath;
};
bool openIn(const QString &arcPath, bool update, InLayer &o, Ctx &ctx);

struct OutLayer {
    GDALDatasetUniquePtr ds;
    OGRLayer *layer = nullptr;
    QString arcPath, dataset, name;
    GIntBig written = 0;
    // Output Coordinate System environment: input -> output transformation applied by write().
    std::shared_ptr<OGRCoordinateTransformation> envTransform;
};
// Creates the output (File Geodatabase / GeoPackage class, shapefile, GeoJSON, CSV, dBASE table).
// A path in a folder without extension becomes a shapefile (or .dbf for tables), like ArcGIS.
bool createOut(QString arcPath, const OGRSpatialReference *srs, OGRwkbGeometryType type, OutLayer &o, Ctx &ctx);
// Adds the fields of `from` (skipping ObjectID / Shape_Length / Shape_Area) and returns, for each
// field of `from`, its index in `to` (-1 = skipped). Duplicate names get _1, _2 (ArcGIS style).
QVector<int> addFields(const OGRFeatureDefn *from, OGRLayer *to);
int addField(OGRLayer *to, const QString &name, OGRFieldType type, int width = 0, int precision = 0);
void copyValues(const OGRFeature *src, OGRFeature *dst, const QVector<int> &map);
// Converts a geometry to the output layer's type (multi, Z) — takes ownership, may return null.
OGRGeometry *conform(OGRGeometry *g, OGRwkbGeometryType layerType);
bool write(OutLayer &o, OGRFeature *f, Ctx &ctx);
bool finish(OutLayer &o, Ctx &ctx);
bool tick(Ctx &ctx, GIntBig i, GIntBig total); // false = cancelled

OGRwkbGeometryType multiOf(OGRwkbGeometryType t);
int dimensionOf(OGRwkbGeometryType t); // 0 point, 1 line, 2 polygon, -1 none
std::unique_ptr<OGRGeometry> unionAll(const std::vector<const OGRGeometry *> &parts);
bool isSystemField(const QString &name);

QString str(const Args &a, const QString &name, const QString &def = {});
QStringList list(const Args &a, const QString &name);
bool flag(const Args &a, const QString &name, const QString &trueKeyword, bool def = false);
double number(const Args &a, const QString &name, double def);

// Raster output helper: a raster cannot be written inside a File Geodatabase by GDAL, so
// C:\x.gdb\dem_slope becomes C:\dem_slope.tif (with a warning). Adds .tif when there is no extension.
QString rasterOutput(const QString &arcPath, Ctx &ctx);
bool prepareOutputFile(const QString &path, Ctx &ctx); // overwrite check / delete

} // namespace cartova::gp::native::util
