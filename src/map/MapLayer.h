#pragma once

#include <QRectF>
#include <QSize>
#include <QString>
#include <QTransform>
#include <atomic>
#include <memory>

class QPainter;

namespace cartova {

// Everything a layer needs to draw one frame, in the map's coordinate system
// (x = easting/longitude, y = northing/latitude; y grows northwards).
struct RenderContext {
    QRectF extent;          // visible map extent (map units)
    double unitsPerPixel = 1.0;
    QSize sizePx;
    QTransform worldToScreen;
    const std::atomic_bool *cancel = nullptr;
};

class MapLayer {
public:
    enum class Kind { Vector, Raster };

    virtual ~MapLayer() = default;
    virtual Kind kind() const = 0;
    virtual void render(QPainter &painter, const RenderContext &ctx) = 0;
    // Short human description for the properties box (driver, CRS, counts...).
    virtual QString details() const = 0;
    virtual int selectedCount() const { return 0; }

    QString name;          // display name in Contents
    QString source;        // dataset path / connection string
    QString subLayer;      // layer name inside the dataset (GDB feature class, GPKG table...)
    // Where the data came from when this layer is a working copy (subtypes, domains of the original).
    QString originSource, originLayer;
    QString catalogSource() const { return originSource.isEmpty() ? source : originSource; }
    QString catalogLayer() const { return originSource.isEmpty() ? (subLayer.isEmpty() ? name : subLayer) : originLayer; }
    QString driver;        // GDAL driver short name
    QString crsName;       // source CRS description
    QString crsId;         // source CRS id ("EPSG:22992") or WKT when it has no code; empty = unknown
    QRectF extent;         // in the map CRS
    bool visible = true;
    // Group layer (Pro): layers of one group sit together in the drawing order and share this tag;
    // the group's own check box is mirrored in groupVisible on each member.
    QString group;
    bool groupVisible = true;
    bool drawn() const { return visible && groupVisible; } // what the map actually shows
    bool selectable = true; // Contents ▸ List By Selection / layer context menu
    bool snappable = true;  // Contents ▸ List By Snapping / layer context menu
    double opacity = 1.0;  // 1 - transparency (Symbology / Appearance)
    QString warning;       // non-fatal issue to show in Contents (e.g. unknown CRS)
    QString basemapId;     // set for online basemap layers (kept at the bottom, one basemap at a time)
    QString attribution;   // data credit that must stay visible on the map
};

using MapLayerPtr = std::shared_ptr<MapLayer>;

} // namespace cartova
