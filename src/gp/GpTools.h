#pragma once

#include <QString>
#include <QPointF>
#include <QStringList>
#include <QVector>
#include <atomic>
#include <functional>

namespace cartova::gp {

// Geoprocessing tools (Analysis ▸ Tools / Geoprocessing pane). All run on a worker thread.
// Inputs are never modified, except by Define Projection, which only rewrites the projection
// side-car (.prj / .aux.xml) after backing up the existing one.

struct Result {
    bool ok = false;
    QStringList messages; // shown in the pane's message list
    QString output;       // output path to add to the map, if any
    QString outputLayer;  // layer name inside the output (GDB / GPKG), if any
    QVector<qint64> fids; // features the tool flagged (Check Geometry selects them)
};

using Progress = std::function<void(double fraction)>;

// GDAL vector driver for an output path, from its extension (.shp, .gpkg, .gdb, .geojson, ...).
QString vectorDriverForPath(const QString &path);
QString outputVectorFilter();

Result defineProjection(const QString &dataset, const QString &crsId);
Result project(const QString &source, const QString &layerName, const QString &output, const QString &crsId,
               const std::atomic_bool &cancel, const Progress &progress);
Result exportFeatures(const QString &source, const QString &layerName, const QString &output,
                      const std::atomic_bool &cancel, const Progress &progress);
// Check Geometry (Pro: Data Management ▸ Features): null/empty geometry, too few points,
// duplicate consecutive vertices, self-intersections and other OGC validity problems.
Result checkGeometry(const QString &source, const QString &layerName, const std::atomic_bool &cancel,
                     const Progress &progress);
// Analysis (Pro: Analysis Tools ▸ Proximity / Overlay). Outputs are new datasets; inputs are read-only.
// Buffer distance is in the units of the input's coordinate system (metres for projected data).
Result buffer(const QString &source, const QString &layerName, const QString &output, double distance,
              const std::atomic_bool &cancel, const Progress &progress);
enum class Overlay { Clip, Intersect, Union, Erase };
Result overlay(Overlay op, const QString &source, const QString &layerName, const QString &methodSource,
               const QString &methodLayer, const QString &output, const std::atomic_bool &cancel,
               const Progress &progress);
// Dissolve by a field (empty field = dissolve everything into one feature).
Result dissolve(const QString &source, const QString &layerName, const QString &field, const QString &output,
                const std::atomic_bool &cancel, const Progress &progress);
// Road Network Integrity (spec §5.3) for a line layer. Writes an issues point layer to `output`:
//   Dangle (dead end) · Undershoot (gap shorter than searchDistance to another line) ·
//   Overshoot (line crosses another and runs on less than searchDistance) · Duplicate geometry ·
//   Disconnected part (network component smaller than the main one).
// Endpoints closer than `tolerance` are treated as connected. Dangles are warnings, not errors:
// a dead end can be a correct street end (spec §5.3).
Result checkRoadNetwork(const QString &source, const QString &layerName, double tolerance, double searchDistance,
                        const QString &output, const std::atomic_bool &cancel, const Progress &progress);
// Geodesic length (metres) of a polyline / area (m²) of a polygon given in `crsId` coordinates
// (ellipsoidal, like Pro's Measure tool). Returns -1 on failure.
double geodesicLength(const QVector<QPointF> &vertices, const QString &crsId);
double geodesicArea(const QVector<QPointF> &ring, const QString &crsId);
// Build Pyramids (overviews) for a raster, written as an external .ovr (source pixels untouched).
Result buildOverviews(const QString &raster, const std::atomic_bool &cancel, const Progress &progress);
// Export Table (Pro: Data ▸ Export Table): attributes to Excel (.xlsx), OpenDocument (.ods) or CSV.
// `fids` empty = all records, otherwise only these (e.g. the selection).
Result exportTable(const QString &source, const QString &layerName, const QString &output, const QVector<qint64> &fids);
Result projectRaster(const QString &source, const QString &output, const QString &crsId, const QString &resampling,
                     const std::atomic_bool &cancel, const Progress &progress);

} // namespace cartova::gp
