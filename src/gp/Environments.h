#pragma once

#include <QJsonObject>
#include <QRectF>
#include <QString>
#include <QStringList>

namespace cartova::gp {

// Geoprocessing environment settings (ArcGIS Pro: Analysis ▸ Environments, and the Environments
// tab of each tool). They are additional settings that every tool honours when it reads its inputs
// and writes its outputs, so the results are made the same way across tools:
//   - Output Coordinate System: outputs are projected to it (Project / Define Projection ignore it).
//   - Processing Extent: only input features that fall in the extent are processed.
//   - XY Resolution / XY Tolerance: stored with new File Geodatabase feature classes.
//   - Output has Z / Output has M: Same As Input, Enabled or Disabled.
//   - Transfer Geodatabase Field Properties: domains, aliases and default values travel with the
//     fields into a geodatabase / GeoPackage output.
//   - Transfer Field Domain Descriptions: outputs that cannot hold domains (shapefile, CSV, Excel,
//     GeoJSON) get a d_<field> column with the coded-value description.
//   - Preserve Global IDs: the GlobalID values are kept instead of new ones being generated.
//   - Current / Scratch Workspace: default location of outputs.
// The global settings are saved per user; a tool can override them for one run.
struct Environment {
    QString workspace, scratchWorkspace;
    QString outputCoordinateSystem; // empty = same as input; "EPSG:4326" or WKT
    QString extent = QStringLiteral("DEFAULT"); // DEFAULT, MAXOF, MINOF, or "xmin ymin xmax ymax"
    QString extentCrs;                          // coordinate system of a typed extent (map's)
    QString xyResolution, xyTolerance;          // "0.0001 Meters"; empty = default
    QString outputZFlag = QStringLiteral("Same As Input"); // Same As Input, Enabled, Disabled
    QString outputMFlag = QStringLiteral("Same As Input");
    bool transferGdbFieldProperties = true;
    bool transferDomainDescriptions = false;
    bool preserveGlobalIds = false;
    bool maintainAttachments = true;

    QJsonObject toJson() const;
    static Environment fromJson(const QJsonObject &o);
    bool operator==(const Environment &o) const { return toJson() == o.toJson(); }
    // Non-default settings as "Name: value" lines (tool messages, the dialog summary).
    QStringList describe() const;
    bool hasExtent() const;
    QRectF extentRect() const; // typed extent; null when DEFAULT / MAXOF / MINOF

    static Environment global();
    static void setGlobal(const Environment &e);
};

// The environment of the tool running on this thread (set by native::execute).
const Environment &activeEnvironment();
class ScopedEnvironment {
public:
    explicit ScopedEnvironment(const Environment &e);
    ~ScopedEnvironment();

private:
    const Environment *m_prev;
    Environment m_env;
};

} // namespace cartova::gp
