#include "gp/NativeTools.h"
#include "gp/Environments.h"
#include <QUuid>
#include <QJsonDocument>
#include "gp/NativeCommon.h"

#include "data/GdalEnv.h"
#include "gdb/GdbManager.h"
#include "db/Enterprise.h"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QObject>
#include <QRegularExpression>
#include <QSet>

#include <ogr_api.h>
#include <ogr_spatialref.h>

#include <cmath>

namespace cartova::gp::native {

namespace {
QString tr(const char *s) { return QObject::tr(s); }
} // namespace

// ---------------------------------------------------------------------------
// Definitions
// ---------------------------------------------------------------------------
namespace def {

Param in(const QString &name, const QString &label, const QString &type, const QStringList &geometry)
{
    Param p;
    p.name = name;
    p.label = label;
    p.type = type;
    p.geometryTypes = geometry;
    return p;
}
Param out(const QString &name, const QString &label, const QString &type)
{
    Param p = in(name, label, type);
    p.output = true;
    return p;
}
Param opt(const QString &name, const QString &label, const QString &type, const QString &defaultValue)
{
    Param p = in(name, label, type);
    p.required = false;
    p.defaultValue = defaultValue;
    return p;
}
Param req(const QString &name, const QString &label, const QString &type, const QString &defaultValue)
{
    Param p = in(name, label, type);
    p.defaultValue = defaultValue;
    return p;
}
Param codes(Param p, const QVector<QPair<QString, QString>> &values)
{
    p.codes = values;
    return p;
}
Param boolean(const QString &name, const QString &label, const QString &trueKw, const QString &falseKw, bool on)
{
    Param p = opt(name, label, QStringLiteral("GPBoolean"), on ? QStringLiteral("true") : QStringLiteral("false"));
    p.boolTrue = trueKw;
    p.boolFalse = falseKw;
    return p;
}
Param fields(Param p, const QString &dependsOn, const QStringList &types)
{
    if (p.type != QLatin1String("GPMultiValue") && !p.multi)
        p.type = QStringLiteral("Field");
    else
        p.types = {QStringLiteral("Field")};
    p.depends = {dependsOn};
    p.fieldTypes = types;
    return p;
}
Param multi(Param p)
{
    p.multi = true;
    p.types = {p.type};
    p.type = QStringLiteral("GPMultiValue");
    return p;
}
Param derived(const QString &name, const QString &dependsOn)
{
    Param p = in(name, name, QStringLiteral("GPFeatureLayer"));
    p.required = false;
    p.derived = true;
    p.output = true;
    p.depends = {dependsOn};
    return p;
}
Param category(Param p, const QString &c)
{
    p.category = c;
    return p;
}
ToolDef tool(const QString &alias, const QString &toolboxTitle, const QString &toolset, const QString &name,
             const QString &label, const QString &description, const QVector<Param> &params, RunFn fn)
{
    ToolDef d;
    d.tool.toolbox = alias;
    d.tool.toolboxTitle = toolboxTitle;
    d.tool.toolset = toolset.isEmpty() ? QStringList() : toolset.split(QLatin1Char('\\'));
    d.tool.name = name;
    d.tool.label = label;
    d.tool.description = description;
    d.tool.kind = QStringLiteral("Native");
    d.params = params;
    for (int i = 0; i < d.params.size(); ++i)
        d.params[i].order = i;
    d.run = std::move(fn);
    return d;
}

} // namespace def

const QVector<ToolDef> &registry()
{
    static const QVector<ToolDef> list = [] {
        QVector<ToolDef> out;
        registerAnalysis(out);
        registerManagement(out);
        registerConversionRaster(out);
        registerMore(out);
        std::sort(out.begin(), out.end(), [](const ToolDef &a, const ToolDef &b) {
            return a.tool.label.compare(b.tool.label, Qt::CaseInsensitive) < 0;
        });
        return out;
    }();
    return list;
}

const ToolDef *find(const QString &name)
{
    for (const ToolDef &d : registry())
        if (d.tool.callName().compare(name, Qt::CaseInsensitive) == 0)
            return &d;
    return nullptr;
}

ToolResult execute(const ToolDef &d, const QVector<ToolArg> &args, bool overwrite,
                                 const std::atomic_bool &cancel, const std::function<void(double)> &progress)
{
    ToolResult r;
    Ctx ctx;
    ctx.cancel = &cancel;
    ctx.progress = progress;
    ctx.overwrite = overwrite;
    Args a;
    for (const auto &x : args)
        a.insert(x.name, x.value);
    for (const Param &p : d.params) {
        if (!p.required || p.derived)
            continue;
        const QVariant v = a.value(p.name);
        const bool empty = v.typeId() == QMetaType::QStringList ? v.toStringList().isEmpty()
                           : v.typeId() == QMetaType::Bool      ? false
                                                                 : v.toString().trimmed().isEmpty();
        if (empty) {
            r.messages.append({2, tr("ERROR 000735: %1: Value is required").arg(p.label)});
            return r;
        }
    }
    // Environments: the global settings, or the tool's own (Environments of the tool dialog).
    Environment env = Environment::global();
    if (const QString j = a.value(QStringLiteral("__environment")).toString(); !j.isEmpty())
        env = Environment::fromJson(QJsonDocument::fromJson(j.toUtf8()).object());
    a.remove(QStringLiteral("__environment"));
    ScopedEnvironment scopedEnv(env);
    util::beginRun(d.tool.name);
    struct EndRun {
        ~EndRun() { util::endRun(); }
    } endRun;
    QElapsedTimer t;
    t.start();
    ctx.info(tr("Start Time: %1").arg(QDateTime::currentDateTime().toString(QStringLiteral("dddd, MMMM d, yyyy h:mm:ss AP"))));
    for (const QString &e : env.describe())
        ctx.info(tr("Environment ▸ %1").arg(e));
    CPLErrorReset();
    bool ok = false;
    try {
        ok = d.run(a, ctx);
    } catch (const std::exception &e) {
        ok = ctx.fail(tr("ERROR: %1").arg(QString::fromLocal8Bit(e.what())));
    }
    r.seconds = t.elapsed() / 1000.0;
    if (ok && ctx.cancelled())
        ok = ctx.fail(tr("Cancelled."));
    ctx.info(ok ? tr("Succeeded at %1 (Elapsed Time: %2 seconds)")
                      .arg(QDateTime::currentDateTime().toString(QStringLiteral("dddd, MMMM d, yyyy h:mm:ss AP")))
                      .arg(r.seconds, 0, 'f', 2)
                : tr("Failed at %1 (Elapsed Time: %2 seconds)")
                      .arg(QDateTime::currentDateTime().toString(QStringLiteral("dddd, MMMM d, yyyy h:mm:ss AP")))
                      .arg(r.seconds, 0, 'f', 2));
    r.ok = ok;
    r.messages = ctx.messages;
    r.outputs = ctx.outputs;
    for (const QString &c : std::as_const(ctx.changed))
        if (!r.outputs.contains(c))
            r.outputs << c;
    return r;
}

ToolResult execute(const QString &name, const QVariantMap &args, bool overwrite)
{
    const ToolDef *d = find(name);
    if (!d) {
        ToolResult r;
        r.messages.append({2, tr("Unknown tool %1").arg(name)});
        return r;
    }
    QVector<ToolArg> a;
    for (auto it = args.begin(); it != args.end(); ++it)
        a.append({it.key(), it.value(), QStringLiteral("str")});
    std::atomic_bool cancel{false};
    return execute(*d, a, overwrite, cancel);
}

QPair<QString, QString> splitPath(const QString &arcPath)
{
    const QString p = QDir::fromNativeSeparators(arcPath.trimmed());
    for (const QString ext : {QStringLiteral(".gdb/"), QStringLiteral(".gpkg/"), QStringLiteral(".sqlite/")}) {
        const int i = p.indexOf(ext, 0, Qt::CaseInsensitive);
        if (i >= 0) {
            QString layer = p.mid(i + ext.size()).section(QLatin1Char('/'), -1);
            if (layer.startsWith(QLatin1String("main."), Qt::CaseInsensitive))
                layer = layer.mid(5);
            return {p.left(i + ext.size() - 1), layer};
        }
    }
    return {p, QString()};
}

double linearDistance(const QString &value, const OGRSpatialReference *srs, Ctx &ctx, bool *okOut)
{
    static const QHash<QString, double> metres{
        {QStringLiteral("meters"), 1.0},       {QStringLiteral("meter"), 1.0},          {QStringLiteral("kilometers"), 1000.0},
        {QStringLiteral("centimeters"), 0.01}, {QStringLiteral("millimeters"), 0.001},  {QStringLiteral("decimeters"), 0.1},
        {QStringLiteral("feet"), 0.3048},      {QStringLiteral("internationalfeet"), 0.3048}, {QStringLiteral("usfeet"), 1200.0 / 3937.0},
        {QStringLiteral("feetus"), 1200.0 / 3937.0}, {QStringLiteral("inches"), 0.0254}, {QStringLiteral("yards"), 0.9144},
        {QStringLiteral("miles"), 1609.344},   {QStringLiteral("nauticalmiles"), 1852.0}};
    const QStringList parts = value.trimmed().split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
    bool ok = false;
    const double v = parts.value(0).toDouble(&ok);
    if (okOut)
        *okOut = ok;
    if (!ok)
        return 0;
    const QString unit = parts.value(1).toLower();
    if (unit.isEmpty() || unit == QLatin1String("unknown"))
        return v; // the data's own units
    const bool geographic = srs && srs->IsGeographic();
    if (unit == QLatin1String("decimaldegrees") || unit == QLatin1String("degrees")) {
        if (!geographic)
            ctx.warn(tr("WARNING: a distance in degrees on projected data is taken in the data's units."));
        return v;
    }
    if (!metres.contains(unit)) {
        ctx.warn(tr("WARNING: unknown unit \"%1\"; the data's units are used.").arg(parts.value(1)));
        return v;
    }
    const double m = v * metres.value(unit);
    if (geographic) {
        ctx.warn(tr("WARNING: the data is in a geographic coordinate system; %1 is converted to degrees at the "
                    "equator (about 111 km per degree). Project the data for exact distances.").arg(value));
        return m / 111319.49079327357;
    }
    const double unitMetres = srs ? srs->GetLinearUnits() : 1.0;
    return m / (unitMetres > 0 ? unitMetres : 1.0);
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------
namespace util {

namespace {
struct RunState {
    QString tool;
    QVector<GDALDataset *> inputs;  // open input datasets (domain lookup)
    GDALDataset *output = nullptr;  // dataset of the output being created
    QString outputDriver;
    struct Extra {
        QHash<int, QPair<int, QHash<QString, QString>>> descriptions; // src field -> (d_ field, code -> description)
        QSet<int> newGlobalIds;                                       // dst GlobalID fields to regenerate
    };
    QHash<const OGRFeatureDefn *, Extra> extras; // by output layer definition
};
thread_local RunState tl_run;

bool ignoresOutputCs(const QString &tool)
{
    return tool == QLatin1String("Project") || tool == QLatin1String("DefineProjection") || tool == QLatin1String("BatchProject");
}

// An environment distance ("0.001 Meters") in the units of `srs`.
double envDistance(const QString &v, const OGRSpatialReference *srs)
{
    if (v.trimmed().isEmpty())
        return 0;
    Ctx scratch;
    bool ok = false;
    const double d = linearDistance(v, srs, scratch, &ok);
    return ok && d > 0 ? d : 0;
}
} // namespace

void beginRun(const QString &toolName)
{
    tl_run = RunState();
    tl_run.tool = toolName;
}
void endRun() { tl_run = RunState(); }

bool isSystemField(const QString &n)
{
    const QString l = n.toLower();
    return l == QLatin1String("objectid") || l == QLatin1String("fid") || l == QLatin1String("shape_length") ||
           l == QLatin1String("shape_area") || l == QLatin1String("shape_leng") || l == QLatin1String("st_area(shape)") ||
           l == QLatin1String("st_length(shape)") || l == QLatin1String("ogc_fid");
}

QString str(const Args &a, const QString &name, const QString &d)
{
    const QVariant v = a.value(name);
    if (v.typeId() == QMetaType::QStringList)
        return v.toStringList().join(QLatin1Char(';'));
    if (v.typeId() == QMetaType::Bool)
        return v.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    const QString s = v.toString().trimmed();
    return s.isEmpty() ? d : s;
}
QStringList list(const Args &a, const QString &name)
{
    const QVariant v = a.value(name);
    QStringList out = v.typeId() == QMetaType::QStringList ? v.toStringList()
                                                            : v.toString().split(QLatin1Char(';'), Qt::SkipEmptyParts);
    for (QString &s : out) {
        s = s.trimmed();
        if (s.size() > 1 && (s.startsWith(QLatin1Char('\'')) || s.startsWith(QLatin1Char('"'))))
            s = s.mid(1, s.size() - 2);
    }
    out.removeAll(QString());
    return out;
}
bool flag(const Args &a, const QString &name, const QString &trueKeyword, bool d)
{
    const QVariant v = a.value(name);
    if (!v.isValid() || v.toString().isEmpty())
        return d;
    if (v.typeId() == QMetaType::Bool)
        return v.toBool();
    const QString s = v.toString().trimmed();
    return s.compare(trueKeyword, Qt::CaseInsensitive) == 0 || s.compare(QLatin1String("true"), Qt::CaseInsensitive) == 0;
}
double number(const Args &a, const QString &name, double d)
{
    bool ok = false;
    const double v = str(a, name).toDouble(&ok);
    return ok ? v : d;
}

bool tick(Ctx &ctx, GIntBig i, GIntBig total)
{
    if (ctx.cancelled())
        return false;
    if (ctx.progress && total > 0 && i % 200 == 0)
        ctx.progress(double(i) / double(total));
    return true;
}

OGRwkbGeometryType multiOf(OGRwkbGeometryType t)
{
    switch (wkbFlatten(t)) {
    case wkbPolygon:
    case wkbMultiPolygon:
    case wkbCurvePolygon:
    case wkbMultiSurface:
        return wkbMultiPolygon;
    case wkbLineString:
    case wkbMultiLineString:
    case wkbCircularString:
    case wkbCompoundCurve:
    case wkbMultiCurve:
        return wkbMultiLineString;
    case wkbMultiPoint:
        return wkbMultiPoint;
    case wkbPoint:
        return wkbPoint;
    default:
        return wkbUnknown;
    }
}

int dimensionOf(OGRwkbGeometryType t)
{
    switch (wkbFlatten(multiOf(t))) {
    case wkbPoint:
    case wkbMultiPoint:
        return 0;
    case wkbMultiLineString:
        return 1;
    case wkbMultiPolygon:
        return 2;
    default:
        return -1;
    }
}

bool openIn(const QString &arcPath, bool update, InLayer &o, Ctx &ctx)
{
    const auto [ds, layer] = splitPath(arcPath);
    o.dataset = ds;
    o.arcPath = arcPath;
    if (enterprise::isReadOnlySource(ds))
        return ctx.fail(tr("ERROR: %1 is in a read-only database.").arg(arcPath));
    if (update && ds.endsWith(QLatin1String(".gdb"), Qt::CaseInsensitive) && gdb::isLocked(ds))
        return ctx.fail(tr("ERROR 000464: Cannot get exclusive schema lock. %1 is being edited in another program.").arg(ds));
    o.ds.reset(GDALDataset::Open(gdal::openName(ds).constData(), GDAL_OF_VECTOR | (update ? GDAL_OF_UPDATE : GDAL_OF_READONLY)));
    if (!o.ds)
        return ctx.fail(tr("ERROR 000732: Dataset %1 does not exist or is not supported. %2").arg(QDir::toNativeSeparators(arcPath), gdal::lastErrorMessage()));
    o.layer = layer.isEmpty() ? o.ds->GetLayer(0) : o.ds->GetLayerByName(layer.toUtf8().constData());
    if (!o.layer)
        return ctx.fail(tr("ERROR 000732: Dataset %1 does not exist or is not supported.").arg(QDir::toNativeSeparators(arcPath)));
    o.name = QString::fromUtf8(o.layer->GetName());
    tl_run.inputs << o.ds.get();
    // Processing Extent environment: only features in the extent are read.
    const Environment &env = activeEnvironment();
    if (!update && env.hasExtent()) {
        QRectF r = env.extentRect();
        const OGRSpatialReference *ls = o.layer->GetSpatialRef();
        if (ls && !env.extentCrs.isEmpty()) {
            OGRSpatialReference es;
            if (es.SetFromUserInput(env.extentCrs.toUtf8().constData()) == OGRERR_NONE) {
                es.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
                OGRSpatialReference lsr(*ls);
                lsr.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
                if (!es.IsSame(&lsr))
                    if (std::unique_ptr<OGRCoordinateTransformation> ct(OGRCreateCoordinateTransformation(&es, &lsr)); ct) {
                        double x0, y0, x1, y1;
                        if (ct->TransformBounds(r.left(), r.top(), r.right(), r.bottom(), &x0, &y0, &x1, &y1, 21))
                            r = QRectF(QPointF(x0, y0), QPointF(x1, y1));
                    }
            }
        }
        o.layer->SetSpatialFilterRect(r.left(), r.top(), r.right(), r.bottom());
        ctx.info(tr("Processing Extent applied to %1.").arg(o.name));
    }
    return true;
}

// Overwrite safety (0.19.0): what an overwrite replaces is kept first, in a GEOX_overwrite_backups
// folder next to it: a verified backup of a File Geodatabase, or a copy of the file(s) (a shapefile
// with its side files). The overwrite does not happen when the backup fails.
bool backupBeforeOverwrite(const QString &path, Ctx &ctx)
{
    const QFileInfo fi(path);
    if (!fi.exists())
        return true;
    const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss"));
    QDir dir(fi.absolutePath());
    if (!dir.mkpath(QStringLiteral("GEOX_overwrite_backups")))
        return ctx.fail(tr("ERROR: cannot create the backup folder in %1; nothing was overwritten.").arg(QDir::toNativeSeparators(fi.absolutePath())));
    const QDir bak(dir.filePath(QStringLiteral("GEOX_overwrite_backups")));
    if (fi.isDir()) { // File Geodatabase
        QString target = bak.filePath(QStringLiteral("%1_%2.gdb").arg(fi.completeBaseName(), stamp));
        for (int n = 2; QFileInfo::exists(target); ++n)
            target = bak.filePath(QStringLiteral("%1_%2_%3.gdb").arg(fi.completeBaseName(), stamp).arg(n));
        QStringList log;
        if (!gdb::backupTo(path, target, &log))
            return ctx.fail(tr("ERROR: the backup of %1 failed; nothing was overwritten. %2")
                                .arg(QDir::toNativeSeparators(path), log.join(QLatin1Char(' '))));
        ctx.info(tr("Backup before overwrite: %1").arg(QDir::toNativeSeparators(target)));
        return true;
    }
    // A file and its side files (roads.shp, roads.dbf, roads.shx, roads.prj...).
    const QStringList same = dir.entryList({fi.completeBaseName() + QStringLiteral(".*")}, QDir::Files);
    for (const QString &name : same) {
        const QFileInfo f(dir.filePath(name));
        if (f.completeBaseName().compare(fi.completeBaseName(), Qt::CaseInsensitive) != 0)
            continue;
        QString to = bak.filePath(QStringLiteral("%1_%2.%3").arg(f.completeBaseName(), stamp, f.suffix()));
        for (int n = 2; QFileInfo::exists(to); ++n)
            to = bak.filePath(QStringLiteral("%1_%2_%3.%4").arg(f.completeBaseName(), stamp).arg(n).arg(f.suffix()));
        if (!QFile::copy(f.absoluteFilePath(), to))
            return ctx.fail(tr("ERROR: cannot back up %1; nothing was overwritten.").arg(QDir::toNativeSeparators(f.absoluteFilePath())));
    }
    ctx.info(tr("Backup before overwrite: %1").arg(QDir::toNativeSeparators(bak.absolutePath())));
    return true;
}

bool prepareOutputFile(const QString &path, Ctx &ctx)
{
    if (!QFileInfo::exists(path))
        return true;
    if (!ctx.overwrite)
        return ctx.fail(tr("ERROR 000725: Output: Dataset %1 already exists.").arg(QDir::toNativeSeparators(path)));
    if (!backupBeforeOverwrite(path, ctx))
        return false;
    if (GDALDriverH drv = GDALIdentifyDriver(path.toUtf8().constData(), nullptr))
        GDALDeleteDataset(drv, path.toUtf8().constData());
    else
        QFile::remove(path);
    return !QFileInfo::exists(path) || ctx.fail(tr("ERROR: cannot overwrite %1.").arg(path));
}

bool createOut(QString arcPath, const OGRSpatialReference *srs, OGRwkbGeometryType type, OutLayer &o, Ctx &ctx)
{
    arcPath = QDir::fromNativeSeparators(arcPath.trimmed());
    auto [ds, name] = splitPath(arcPath);
    QString driver;
    if (!name.isEmpty()) {
        driver = ds.endsWith(QLatin1String(".gdb"), Qt::CaseInsensitive) ? QStringLiteral("OpenFileGDB") : QStringLiteral("GPKG");
    } else {
        QFileInfo fi(ds);
        if (fi.suffix().isEmpty()) {
            ds += type == wkbNone ? QStringLiteral(".dbf") : QStringLiteral(".shp");
            fi.setFile(ds);
        }
        const QString ext = fi.suffix().toLower();
        driver = ext == QLatin1String("shp") || ext == QLatin1String("dbf") ? QStringLiteral("ESRI Shapefile")
                 : ext == QLatin1String("geojson") || ext == QLatin1String("json") ? QStringLiteral("GeoJSON")
                 : ext == QLatin1String("csv")                                     ? QStringLiteral("CSV")
                 : ext == QLatin1String("kml")                                     ? QStringLiteral("KML")
                 : ext == QLatin1String("gpkg")                                    ? QStringLiteral("GPKG")
                 : ext == QLatin1String("xlsx")                                    ? QStringLiteral("XLSX")
                                                                                   : QString();
        if (driver.isEmpty())
            return ctx.fail(tr("ERROR: unsupported output format: %1").arg(QDir::toNativeSeparators(ds)));
        name = fi.completeBaseName();
        if (!prepareOutputFile(ds, ctx))
            return false;
    }
    if (enterprise::isReadOnlySource(ds))
        return ctx.fail(tr("ERROR: %1 is in a read-only database.").arg(arcPath));
    GDALDriver *drv = GetGDALDriverManager()->GetDriverByName(driver.toUtf8().constData());
    if (!drv)
        return ctx.fail(tr("ERROR: the %1 driver is not available.").arg(driver));
    const bool container = driver == QLatin1String("OpenFileGDB") || driver == QLatin1String("GPKG");
    if (container && QFileInfo::exists(ds)) {
        if (driver == QLatin1String("OpenFileGDB") && gdb::isLocked(ds))
            return ctx.fail(tr("ERROR 000464: Cannot get exclusive schema lock on %1.").arg(ds));
        o.ds.reset(GDALDataset::Open(ds.toUtf8().constData(), GDAL_OF_VECTOR | GDAL_OF_UPDATE));
    } else {
        QDir().mkpath(QFileInfo(ds).absolutePath());
        o.ds.reset(drv->Create(ds.toUtf8().constData(), 0, 0, 0, GDT_Unknown, nullptr));
    }
    if (!o.ds)
        return ctx.fail(tr("ERROR: cannot create %1: %2").arg(QDir::toNativeSeparators(ds), gdal::lastErrorMessage()));
    if (container) {
        for (int i = 0; i < o.ds->GetLayerCount(); ++i)
            if (QString::fromUtf8(o.ds->GetLayer(i)->GetName()).compare(name, Qt::CaseInsensitive) == 0) {
                if (!ctx.overwrite)
                    return ctx.fail(tr("ERROR 000725: Output: Dataset %1 already exists.").arg(QDir::toNativeSeparators(arcPath)));
                // Back up the whole container before one of its layers is replaced.
                o.ds.reset();
                if (!backupBeforeOverwrite(ds, ctx))
                    return false;
                o.ds.reset(GDALDataset::Open(ds.toUtf8().constData(), GDAL_OF_VECTOR | GDAL_OF_UPDATE));
                if (!o.ds)
                    return ctx.fail(tr("ERROR: cannot open %1: %2").arg(QDir::toNativeSeparators(ds), gdal::lastErrorMessage()));
                if (o.ds->DeleteLayer(i) != OGRERR_NONE)
                    return ctx.fail(tr("ERROR: cannot overwrite %1: %2").arg(name, gdal::lastErrorMessage()));
                break;
            }
    }
    OGRwkbGeometryType t = type == wkbNone ? wkbNone : multiOf(type) == wkbUnknown ? type : multiOf(type);
    if (t != wkbNone && t != wkbUnknown) {
        // Keep Z / M of the input, then apply the Output has Z / M environments.
        t = OGR_GT_SetModifier(t, wkbHasZ(type), wkbHasM(type));
        const Environment &env = activeEnvironment();
        if (env.outputZFlag == QLatin1String("Enabled"))
            t = OGR_GT_SetZ(t);
        else if (env.outputZFlag == QLatin1String("Disabled"))
            t = OGR_GT_SetModifier(t, FALSE, wkbHasM(t));
        if (env.outputMFlag == QLatin1String("Enabled"))
            t = OGR_GT_SetM(t);
        else if (env.outputMFlag == QLatin1String("Disabled"))
            t = OGR_GT_SetModifier(t, wkbHasZ(t), FALSE);
    }
    // Output Coordinate System environment.
    OGRSpatialReference envSrs;
    const OGRSpatialReference *outSrs = srs;
    {
        const Environment &env = activeEnvironment();
        if (t != wkbNone && !env.outputCoordinateSystem.isEmpty() && !ignoresOutputCs(tl_run.tool) &&
            envSrs.SetFromUserInput(env.outputCoordinateSystem.toUtf8().constData()) == OGRERR_NONE) {
            envSrs.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
            if (srs) {
                OGRSpatialReference from(*srs);
                from.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
                if (!from.IsSame(&envSrs)) {
                    o.envTransform.reset(OGRCreateCoordinateTransformation(&from, &envSrs),
                                         [](OGRCoordinateTransformation *c) { OGRCoordinateTransformation::DestroyCT(c); });
                    if (!o.envTransform)
                        return ctx.fail(tr("ERROR: cannot project to the Output Coordinate System: %1").arg(gdal::lastErrorMessage()));
                    ctx.info(tr("Output Coordinate System: %1").arg(QString::fromUtf8(envSrs.GetName())));
                }
            }
            outSrs = &envSrs;
        }
    }
    char **opts = nullptr;
    if (driver == QLatin1String("ESRI Shapefile"))
        opts = CSLSetNameValue(opts, "ENCODING", "UTF-8");
    if (driver == QLatin1String("OpenFileGDB") && t != wkbNone) {
        // Like ArcGIS: Shape_Length / Shape_Area maintained by the geodatabase, and the XY
        // Resolution / XY Tolerance environments.
        opts = CSLSetNameValue(opts, "CREATE_SHAPE_AREA_AND_LENGTH_FIELDS", "YES");
        const Environment &env = activeEnvironment();
        if (const double res = envDistance(env.xyResolution, outSrs); res > 0)
            opts = CSLSetNameValue(opts, "XYSCALE", QByteArray::number(1.0 / res, 'g', 17).constData());
        if (const double tol = envDistance(env.xyTolerance, outSrs); tol > 0)
            opts = CSLSetNameValue(opts, "XYTOLERANCE", QByteArray::number(tol, 'g', 17).constData());
    }
    o.layer = o.ds->CreateLayer(name.toUtf8().constData(), t == wkbNone ? nullptr : outSrs, t, opts);
    CSLDestroy(opts);
    if (!o.layer)
        return ctx.fail(tr("ERROR: cannot create %1: %2").arg(name, gdal::lastErrorMessage()));
    o.dataset = ds;
    o.name = QString::fromUtf8(o.layer->GetName());
    tl_run.output = o.ds.get();
    tl_run.outputDriver = driver;
    o.arcPath = container ? QDir::toNativeSeparators(ds + QLatin1Char('/') + o.name) : QDir::toNativeSeparators(ds);
    o.ds->StartTransaction(); // GeoPackage / FileGDB: much faster in one transaction
    return true;
}

int addField(OGRLayer *to, const QString &name, OGRFieldType type, int width, int precision)
{
    OGRFieldDefn f(name.toUtf8().constData(), type);
    if (width > 0)
        f.SetWidth(width);
    if (precision > 0)
        f.SetPrecision(precision);
    if (to->CreateField(&f) != OGRERR_NONE)
        return -1;
    return to->GetLayerDefn()->GetFieldIndex(name.toUtf8().constData());
}

// The definition of a field domain from one of the open input datasets.
static const OGRFieldDomain *inputDomain(const std::string &name)
{
    for (GDALDataset *d : std::as_const(tl_run.inputs))
        if (d)
            if (const OGRFieldDomain *fd = d->GetFieldDomain(name))
                return fd;
    return nullptr;
}

QVector<int> addFields(const OGRFeatureDefn *from, OGRLayer *to)
{
    const Environment &env = activeEnvironment();
    const bool domainsOut = tl_run.output && (tl_run.outputDriver == QLatin1String("OpenFileGDB") || tl_run.outputDriver == QLatin1String("GPKG"));
    RunState::Extra &extra = tl_run.extras[to->GetLayerDefn()];
    QVector<int> map(from->GetFieldCount(), -1);
    for (int i = 0; i < from->GetFieldCount(); ++i) {
        const OGRFieldDefn *fd = from->GetFieldDefn(i);
        const QString base = QString::fromUtf8(fd->GetNameRef());
        if (isSystemField(base))
            continue;
        QString name = base;
        for (int n = 1; to->GetLayerDefn()->GetFieldIndex(name.toUtf8().constData()) >= 0; ++n)
            name = QStringLiteral("%1_%2").arg(base).arg(n);
        OGRFieldDefn copy(fd);
        copy.SetName(name.toUtf8().constData());
        copy.SetNullable(TRUE);
        // Transfer Geodatabase Field Properties: the domain (created in the output when missing),
        // the alias and the default value travel with the field.
        const std::string domainName = fd->GetDomainName();
        bool keepDomain = false;
        if (env.transferGdbFieldProperties && domainsOut && !domainName.empty()) {
            if (tl_run.output->GetFieldDomain(domainName)) {
                keepDomain = true;
            } else if (const OGRFieldDomain *src = inputDomain(domainName)) {
                std::string why;
                keepDomain = tl_run.output->AddFieldDomain(std::unique_ptr<OGRFieldDomain>(src->Clone()), why);
            }
        }
        if (!keepDomain)
            copy.SetDomainName("");
        if (!env.transferGdbFieldProperties || !domainsOut)
            copy.SetDefault(nullptr);
        const int before = to->GetLayerDefn()->GetFieldCount();
        if (to->CreateField(&copy) != OGRERR_NONE || to->GetLayerDefn()->GetFieldCount() == before)
            continue; // not created (unsupported type): its values are not copied
        // The driver may have renamed it (shapefile: 10 characters): it is the field just added.
        map[i] = to->GetLayerDefn()->GetFieldCount() - 1;
        if (base.compare(QLatin1String("GlobalID"), Qt::CaseInsensitive) == 0 && !env.preserveGlobalIds)
            extra.newGlobalIds.insert(map[i]);
        // Transfer Field Domain Descriptions: an output without domains gets d_<field>.
        if (env.transferDomainDescriptions && !keepDomain && !domainName.empty())
            if (const auto *coded = dynamic_cast<const OGRCodedFieldDomain *>(inputDomain(domainName))) {
                QHash<QString, QString> codes;
                for (const OGRCodedValue *cv = coded->GetEnumeration(); cv && cv->pszCode; ++cv)
                    codes.insert(QString::fromUtf8(cv->pszCode), QString::fromUtf8(cv->pszValue ? cv->pszValue : ""));
                const int di = addField(to, QStringLiteral("d_") + name, OFTString, 254);
                if (di >= 0)
                    extra.descriptions.insert(i, {di, codes});
            }
    }
    return map;
}

void copyValues(const OGRFeature *src, OGRFeature *dst, const QVector<int> &map)
{
    for (int i = 0; i < map.size(); ++i) {
        if (map[i] < 0 || !src->IsFieldSetAndNotNull(i))
            continue;
        const OGRFieldType st = src->GetFieldDefnRef(i)->GetType(), dt = dst->GetFieldDefnRef(map[i])->GetType();
        if (st == dt)
            dst->SetField(map[i], src->GetRawFieldRef(i));
        else if (dt == OFTInteger || dt == OFTInteger64)
            dst->SetField(map[i], GIntBig(src->GetFieldAsInteger64(i)));
        else if (dt == OFTReal)
            dst->SetField(map[i], src->GetFieldAsDouble(i));
        else
            dst->SetField(map[i], src->GetFieldAsString(i));
    }
    const auto ex = tl_run.extras.constFind(dst->GetDefnRef());
    if (ex == tl_run.extras.cend())
        return;
    for (auto d = ex->descriptions.cbegin(); d != ex->descriptions.cend(); ++d)
        if (src->IsFieldSetAndNotNull(d.key())) {
            const QString code = QString::fromUtf8(src->GetFieldAsString(d.key()));
            dst->SetField(d->first, d->second.value(code, code).toUtf8().constData());
        }
    for (int g : ex->newGlobalIds) // Preserve Global IDs off: new GlobalIDs, like ArcGIS
        dst->SetField(g, QUuid::createUuid().toString(QUuid::WithBraces).toUpper().toUtf8().constData());
}

OGRGeometry *conform(OGRGeometry *g, OGRwkbGeometryType layerType)
{
    if (!g)
        return nullptr;
    const OGRwkbGeometryType flat = wkbFlatten(layerType);
    if (flat == wkbUnknown || flat == wkbNone)
        return g;
    // Keep only the parts of the layer's dimension (e.g. polygons of an intersection).
    if (OGRGeometryCollection *gc = dynamic_cast<OGRGeometryCollection *>(g);
        gc && wkbFlatten(g->getGeometryType()) == wkbGeometryCollection) {
        auto *keep = new OGRGeometryCollection;
        for (const OGRGeometry *p : *gc)
            if (dimensionOf(p->getGeometryType()) == dimensionOf(layerType))
                keep->addGeometry(p);
        delete g;
        g = keep;
    }
    OGRGeometryH h = OGR_G_ForceTo(OGRGeometry::ToHandle(g), flat, nullptr);
    OGR_G_Set3D(h, wkbHasZ(layerType) ? TRUE : FALSE);
    OGR_G_SetMeasured(h, wkbHasM(layerType) ? TRUE : FALSE);
    return OGRGeometry::FromHandle(h);
}

bool write(OutLayer &o, OGRFeature *f, Ctx &ctx)
{
    if (OGRGeometry *g = f->StealGeometry()) {
        if (o.envTransform && g->transform(o.envTransform.get()) != OGRERR_NONE) {
            delete g;
            ctx.warn(tr("WARNING: a feature could not be projected to the Output Coordinate System."));
            return false;
        }
        f->SetGeometryDirectly(conform(g, o.layer->GetGeomType()));
    }
    if (o.layer->CreateFeature(f) != OGRERR_NONE) {
        ctx.warn(tr("WARNING: a feature could not be written: %1").arg(gdal::lastErrorMessage()));
        return false;
    }
    ++o.written;
    return true;
}

bool finish(OutLayer &o, Ctx &ctx)
{
    if (ctx.cancelled()) {
        o.ds->RollbackTransaction();
        return false;
    }
    o.ds->CommitTransaction();
    o.layer = nullptr;
    o.ds.reset();
    ctx.outputs << o.arcPath;
    ctx.info(tr("%L1 record(s) written to %2").arg(o.written).arg(o.arcPath));
    return true;
}

std::unique_ptr<OGRGeometry> unionAll(const std::vector<const OGRGeometry *> &parts)
{
    if (parts.empty())
        return {};
    if (parts.size() == 1)
        return std::unique_ptr<OGRGeometry>(parts[0]->clone());
    bool polys = true;
    for (const OGRGeometry *g : parts)
        polys = polys && dimensionOf(g->getGeometryType()) == 2;
    if (polys) {
        OGRMultiPolygon mp;
        for (const OGRGeometry *g : parts) {
            if (const auto *m = dynamic_cast<const OGRMultiPolygon *>(g))
                for (const OGRPolygon *p : *m)
                    mp.addGeometry(p);
            else if (const auto *p = dynamic_cast<const OGRPolygon *>(g))
                mp.addGeometry(p);
            else if (std::unique_ptr<OGRGeometry> lin(g->getLinearGeometry()); lin)
                if (const auto *lp = dynamic_cast<const OGRPolygon *>(lin.get()))
                    mp.addGeometry(lp);
        }
        if (std::unique_ptr<OGRGeometry> u(mp.UnionCascaded()); u)
            return u;
    }
    std::unique_ptr<OGRGeometry> acc(parts[0]->clone());
    for (size_t i = 1; i < parts.size(); ++i)
        if (std::unique_ptr<OGRGeometry> u(acc->Union(parts[i])); u)
            acc = std::move(u);
    return acc;
}

QString rasterOutput(const QString &arcPath, Ctx &ctx)
{
    QString p = QDir::fromNativeSeparators(arcPath.trimmed());
    const auto [ds, name] = splitPath(p);
    if (!name.isEmpty()) {
        p = QFileInfo(ds).absolutePath() + QLatin1Char('/') + name + QStringLiteral(".tif");
        ctx.warn(tr("WARNING: rasters are written as GeoTIFF files: %1").arg(QDir::toNativeSeparators(p)));
    } else if (QFileInfo(p).suffix().isEmpty()) {
        p += QStringLiteral(".tif");
    }
    return p;
}

} // namespace util
} // namespace cartova::gp::native
