#pragma once

#include "data/Basemaps.h"
#include "map/MapLayer.h"

#include <QCache>
#include <QHash>
#include <QImage>
#include <QMutex>
#include <QObject>
#include <QSet>
#include <atomic>
#include <memory>

class QThreadPool;

namespace cartova {

namespace crs {
class Transformer;
}

// Downloads XYZ tiles on worker threads (GDAL's HTTP client), keeps them on disk and in memory,
// and says when new tiles are ready so the map can redraw. Nothing here blocks the UI thread.
class TileFetcher : public QObject {
    Q_OBJECT
public:
    static TileFetcher *instance();
    ~TileFetcher() override;

    // The tile if it is in memory; otherwise queues it (once) and returns a null image.
    QImage tile(const BasemapDef &def, int z, int x, int y, bool request = true);
    // Marks tiles as needed now. Queued tiles that no view has needed for a few seconds are
    // dropped (the view moved on). Several map views can draw the same basemap.
    void markWanted(const QString &basemapId, const QSet<quint64> &keys);
    int pendingCount();
    // Downloads the tiles of a lon/lat box for zoom levels z0..z1 in the background (start-up warm-up).
    void prefetch(const BasemapDef &def, const QRectF &lonLat, int z0, int z1);
    static quint64 key(int z, int x, int y) { return (quint64(z) << 58) | (quint64(x) << 29) | quint64(y); }

Q_SIGNALS:
    void tileReady();

private:
    explicit TileFetcher(QObject *parent);
    void fetch(const BasemapDef &def, int z, int x, int y);

    QThreadPool *m_pool;
    QMutex m_mutex;
    QCache<QString, QImage> m_memory; // "id/z/x/y" -> tile (cost in KB)
    QSet<QString> m_pending;
    QHash<QString, qint64> m_failedAt; // retry a failed tile after a while
    QHash<QString, QHash<quint64, qint64>> m_wanted; // basemap -> tile -> last time needed (ms)
    std::atomic_bool m_closing{false};
};

// An online basemap drawn from XYZ tiles (Web Mercator). Tiles that are not loaded yet are shown
// from a lower zoom level, so panning and zooming stay smooth; the map redraws as tiles arrive.
// Works in any map coordinate system (tiles are placed by their projected corners).
class TileLayer : public MapLayer {
public:
    TileLayer(const BasemapDef &def, const QString &mapCrs);
    ~TileLayer() override;
    Kind kind() const override { return Kind::Raster; }
    void render(QPainter &painter, const RenderContext &ctx) override;
    QString details() const override;
    const BasemapDef &definition() const { return m_def; }

private:
    QPolygonF tileQuad(int z, int x, int y, const QTransform &w2s) const;

    BasemapDef m_def;
    QString m_mapCrs;
    bool m_mercatorMap = false;
    std::unique_ptr<crs::Transformer> m_toMerc, m_fromMerc;
};

} // namespace cartova
