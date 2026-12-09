#pragma once

#include <QImage>
#include <QList>
#include <QString>
#include <QStringList>

namespace cartova {

// Online basemaps (XYZ tiles in Web Mercator), opened through GDAL's WMS/TMS driver
// with a local disk cache and drawn like any raster layer.
// Only services that work without an API key are listed; each carries the attribution that
// must stay visible on the map. Google Imagery (google.cn tiles) is the default basemap at the
// owner's request.
struct BasemapDef {
    QString id;
    QString name;
    QString category;     // "Imagery", "Streets", "Topographic", "Canvas"
    QString urlTemplate;  // with {z} {x} {y}
    QString attribution;
    QString licenseNote;  // shown in the tooltip and in docs/licenses
    int maxZoom = 19;
    QString format = QStringLiteral("png");
};

namespace basemaps {

const QList<BasemapDef> &catalogue();
const BasemapDef *find(const QString &id);

// GDAL WMS/TMS XML connection string for a tile service. `cacheDir` is used as GDAL's
// tile cache so revisiting an area does not download it again.
QString gdalSource(const BasemapDef &def, const QString &cacheDir);
// Basemap ids that make up a multi-layer basemap, bottom first ("Imagery Hybrid" = imagery + reference).
QStringList composite(const QString &id);
QString cacheDirectory();
// The basemap shown when a new map is created.
QString defaultId();
// A small picture of the basemap over a city centre for the basemap gallery (downloads a few tiles; call it
// on a worker thread). Cached on disk. Null image when the service cannot be reached.
QImage thumbnail(const QString &id, const QSize &size);

} // namespace basemaps
} // namespace cartova
