#pragma once

#include "gp/ToolTypes.h"

#include <QStringList>
#include <QVariantMap>
#include <atomic>
#include <functional>

class OGRSpatialReference;

namespace cartova::gp::native {

// Cartova's own geoprocessing tools, organised and named like ArcGIS Pro's toolboxes (same
// toolbox / toolset, same tool and parameter names, e.g. Buffer_analysis(in_features, ...))
// and run on GDAL / GEOS / PROJ inside Cartova. No ArcGIS software is needed or used.
//
// Paths follow ArcGIS conventions: C:\data\a.gdb\Roads, C:\data\roads.shp, C:\data\b.gpkg\main.Roads,
// C:\out\dem_slope.tif. Inputs are only read, except by tools that ArcGIS also runs "in place"
// (Add Field, Calculate Field, Near, ...): they declare a derived output, and the tool dialog
// confirms and backs up the geodatabase first.

struct Ctx {
    const std::atomic_bool *cancel = nullptr;
    std::function<void(double)> progress;
    bool overwrite = false;
    QVector<QPair<int, QString>> messages; // severity 0 info, 1 warning, 2 error
    QStringList outputs;                   // datasets written (added to the map)
    QStringList changed;                   // datasets changed in place (reloaded)
    void info(const QString &m) { messages.append({0, m}); }
    void warn(const QString &m) { messages.append({1, m}); }
    bool fail(const QString &m)
    {
        messages.append({2, m});
        return false;
    }
    bool cancelled() const { return cancel && cancel->load(); }
};

using Args = QVariantMap; // parameter name -> QString / QStringList / bool
using RunFn = std::function<bool(const Args &, Ctx &)>;

struct ToolDef {
    ToolInfo tool; // kind = "Native"
    QVector<Param> params;
    RunFn run;
};

const QVector<ToolDef> &registry();
const ToolDef *find(const QString &name); // Buffer_analysis
// Runs a tool synchronously (call it on a worker thread). Validates required parameters.
ToolResult execute(const ToolDef &def, const QVector<ToolArg> &args, bool overwrite,
                                 const std::atomic_bool &cancel, const std::function<void(double)> &progress = {});
// Convenience for tests: name -> value.
ToolResult execute(const QString &name, const QVariantMap &args, bool overwrite = true); // tests and scripts only; the tool dialog passes the user's choice

// "10 Meters" in the units of `srs` (distance along the data's coordinate system).
double linearDistance(const QString &value, const OGRSpatialReference *srs, Ctx &ctx, bool *ok = nullptr);
QPair<QString, QString> splitPath(const QString &arcPath); // (dataset, layer)

// Registration of the tool groups (each in its own file).
void registerAnalysis(QVector<ToolDef> &out);
void registerManagement(QVector<ToolDef> &out);
void registerConversionRaster(QVector<ToolDef> &out);
void registerMore(QVector<ToolDef> &out);
int runNewToolsTest(const QString &folder, const QString &logPath); // --tools-test // Join Field, Eliminate, Smooth, Raster Calculator, Zonal

// Parameter builders shared by the registration files.
namespace def {
Param in(const QString &name, const QString &label, const QString &type, const QStringList &geometry = {});
Param out(const QString &name, const QString &label, const QString &type);
Param opt(const QString &name, const QString &label, const QString &type, const QString &defaultValue = {});
Param req(const QString &name, const QString &label, const QString &type, const QString &defaultValue = {});
Param codes(Param p, const QVector<QPair<QString, QString>> &values);
Param boolean(const QString &name, const QString &label, const QString &trueKw, const QString &falseKw, bool on);
Param fields(Param p, const QString &dependsOn, const QStringList &types = {});
Param multi(Param p);
Param derived(const QString &name, const QString &dependsOn);
Param category(Param p, const QString &category);
ToolDef tool(const QString &alias, const QString &toolboxTitle, const QString &toolset, const QString &name,
             const QString &label, const QString &description, const QVector<Param> &params, RunFn fn);
} // namespace def

} // namespace cartova::gp::native
