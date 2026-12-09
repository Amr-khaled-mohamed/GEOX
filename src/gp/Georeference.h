#pragma once

#include <QPointF>
#include <QString>
#include <QVector>

namespace cartova::georef {

// One control point: a location on the raster (source pixel/line) and where it belongs (target,
// in the map CRS). Like Pro's Control Point Table.
struct ControlPoint {
    QPointF pixel;   // column, row in the source raster
    QPointF target;  // map coordinates
    bool enabled = true;
    double residual = 0; // map units, computed
};

enum class Transform { Order1, Order2, Order3, Spline };

// Pro's minimum points per transformation: 1st order 3, 2nd order 6, 3rd order 10, spline 10.
int minimumPoints(Transform t);
QString name(Transform t);

// Fits the transformation and fills residuals; returns the total RMS error (map units) or -1.
double computeResiduals(QVector<ControlPoint> &points, Transform t, QString *error);

// Map position (map CRS) -> source pixel, using the raster's current georeferencing as displayed.
bool mapToPixel(const QString &raster, const QString &mapCrs, const QPointF &map, QPointF &pixel);

// Writes a georeferenced copy: an in-memory VRT with GCPs, warped to `output` (GeoTIFF) in mapCrs.
QString saveAsNew(const QString &raster, const QString &mapCrs, const QVector<ControlPoint> &points, Transform t,
                  const QString &output);
// Writes a world file + .prj next to the raster (1st order only, like Pro's "Save" for formats
// that cannot store GCPs). The previous files are backed up.
QString saveWorldFile(const QString &raster, const QString &mapCrs, const QVector<ControlPoint> &points);

// A VRT definition (XML string) of the raster with these GCPs, for live preview as a layer.
QString previewVrt(const QString &raster, const QString &mapCrs, const QVector<ControlPoint> &points, Transform t,
                   QString *error);

} // namespace cartova::georef
