#include "gp/Environments.h"

#include <QJsonDocument>
#include <QSettings>

namespace cartova::gp {

namespace {
thread_local const Environment *tl_active = nullptr;
const Environment &defaults()
{
    static const Environment d;
    return d;
}
} // namespace

QJsonObject Environment::toJson() const
{
    return {{"workspace", workspace},
            {"scratchWorkspace", scratchWorkspace},
            {"outputCoordinateSystem", outputCoordinateSystem},
            {"extent", extent},
            {"extentCrs", extentCrs},
            {"XYResolution", xyResolution},
            {"XYTolerance", xyTolerance},
            {"outputZFlag", outputZFlag},
            {"outputMFlag", outputMFlag},
            {"transferGDBAttributeProperties", transferGdbFieldProperties},
            {"transferDomains", transferDomainDescriptions},
            {"preserveGlobalIds", preserveGlobalIds},
            {"maintainAttachments", maintainAttachments}};
}

Environment Environment::fromJson(const QJsonObject &o)
{
    Environment e;
    e.workspace = o.value("workspace").toString();
    e.scratchWorkspace = o.value("scratchWorkspace").toString();
    e.outputCoordinateSystem = o.value("outputCoordinateSystem").toString();
    e.extent = o.value("extent").toString(QStringLiteral("DEFAULT"));
    e.extentCrs = o.value("extentCrs").toString();
    e.xyResolution = o.value("XYResolution").toString();
    e.xyTolerance = o.value("XYTolerance").toString();
    e.outputZFlag = o.value("outputZFlag").toString(QStringLiteral("Same As Input"));
    e.outputMFlag = o.value("outputMFlag").toString(QStringLiteral("Same As Input"));
    e.transferGdbFieldProperties = o.value("transferGDBAttributeProperties").toBool(true);
    e.transferDomainDescriptions = o.value("transferDomains").toBool(false);
    e.preserveGlobalIds = o.value("preserveGlobalIds").toBool(false);
    e.maintainAttachments = o.value("maintainAttachments").toBool(true);
    return e;
}

QStringList Environment::describe() const
{
    QStringList out;
    const Environment &d = defaults();
    auto add = [&](const QString &name, const QString &v, const QString &def) {
        if (v != def)
            out << QStringLiteral("%1: %2").arg(name, v.isEmpty() ? QStringLiteral("(none)") : v.left(80));
    };
    auto yes = [](bool b) { return b ? QStringLiteral("Yes") : QStringLiteral("No"); };
    add(QStringLiteral("Current Workspace"), workspace, d.workspace);
    add(QStringLiteral("Scratch Workspace"), scratchWorkspace, d.scratchWorkspace);
    add(QStringLiteral("Output Coordinate System"), outputCoordinateSystem, d.outputCoordinateSystem);
    add(QStringLiteral("Processing Extent"), extent, d.extent);
    add(QStringLiteral("XY Resolution"), xyResolution, d.xyResolution);
    add(QStringLiteral("XY Tolerance"), xyTolerance, d.xyTolerance);
    add(QStringLiteral("Output has Z"), outputZFlag, d.outputZFlag);
    add(QStringLiteral("Output has M"), outputMFlag, d.outputMFlag);
    add(QStringLiteral("Transfer Geodatabase Field Properties"), yes(transferGdbFieldProperties), yes(d.transferGdbFieldProperties));
    add(QStringLiteral("Transfer Field Domain Descriptions"), yes(transferDomainDescriptions), yes(d.transferDomainDescriptions));
    add(QStringLiteral("Preserve Global IDs"), yes(preserveGlobalIds), yes(d.preserveGlobalIds));
    add(QStringLiteral("Maintain Attachments"), yes(maintainAttachments), yes(d.maintainAttachments));
    return out;
}

bool Environment::hasExtent() const { return !extentRect().isNull(); }

QRectF Environment::extentRect() const
{
    const QStringList p = extent.simplified().split(QLatin1Char(' '));
    if (p.size() < 4)
        return {};
    bool ok[4];
    const double x0 = p[0].toDouble(&ok[0]), y0 = p[1].toDouble(&ok[1]), x1 = p[2].toDouble(&ok[2]), y1 = p[3].toDouble(&ok[3]);
    if (!ok[0] || !ok[1] || !ok[2] || !ok[3] || x1 <= x0 || y1 <= y0)
        return {};
    return QRectF(QPointF(x0, y0), QPointF(x1, y1));
}

Environment Environment::global()
{
    const QByteArray j = QSettings().value(QStringLiteral("gp/environments")).toByteArray();
    return j.isEmpty() ? Environment() : fromJson(QJsonDocument::fromJson(j).object());
}

void Environment::setGlobal(const Environment &e)
{
    QSettings().setValue(QStringLiteral("gp/environments"), QJsonDocument(e.toJson()).toJson(QJsonDocument::Compact));
}

const Environment &activeEnvironment() { return tl_active ? *tl_active : defaults(); }

ScopedEnvironment::ScopedEnvironment(const Environment &e) : m_prev(tl_active), m_env(e) { tl_active = &m_env; }
ScopedEnvironment::~ScopedEnvironment() { tl_active = m_prev; }

} // namespace cartova::gp
