#include "map/TileLayer.h"

#include "core/Crs.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLineF>
#include <QPainter>
#include <QThreadPool>
#include <QDateTime>

#include <cpl_http.h>
#include <cpl_string.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace cartova {

namespace {
constexpr double kHalfWorld = 20037508.342789244;
constexpr int kMaxTilesPerView = 160;

QString tileKey(const QString &id, int z, int x, int y) { return QStringLiteral("%1/%2/%3/%4").arg(id).arg(z).arg(x).arg(y); }

QString tileUrl(const BasemapDef &def, int z, int x, int y)
{
    QString u = def.urlTemplate;
    u.replace(QLatin1String("{z}"), QString::number(z)).replace(QLatin1String("{level}"), QString::number(z));
    u.replace(QLatin1String("{x}"), QString::number(x)).replace(QLatin1String("{col}"), QString::number(x));
    u.replace(QLatin1String("{y}"), QString::number(y)).replace(QLatin1String("{row}"), QString::number(y));
    return u;
}

QRectF tileMercator(int z, int x, int y)
{
    const double size = 2 * kHalfWorld / double(1 << z);
    const double x0 = -kHalfWorld + x * size, y1 = kHalfWorld - y * size;
    return QRectF(QPointF(x0, y1 - size), QPointF(x0 + size, y1)); // top() = south, bottom() = north
}
} // namespace

// ---------------------------------------------------------------------------
TileFetcher *TileFetcher::instance()
{
    static TileFetcher *f = new TileFetcher(QCoreApplication::instance());
    return f;
}

TileFetcher::TileFetcher(QObject *parent) : QObject(parent), m_pool(new QThreadPool(this))
{
    m_pool->setMaxThreadCount(6);
    m_memory.setMaxCost(256 * 1024); // ~256 MB of decoded tiles
}

TileFetcher::~TileFetcher()
{
    m_closing = true;
    m_pool->clear();
    m_pool->waitForDone(3000);
}

QImage TileFetcher::tile(const BasemapDef &def, int z, int x, int y, bool request)
{
    const QString k = tileKey(def.id, z, x, y);
    QMutexLocker lock(&m_mutex);
    if (QImage *img = m_memory.object(k))
        return *img;
    if (!request || m_pending.contains(k))
        return {};
    if (const auto f = m_failedAt.constFind(k); f != m_failedAt.cend() && QDateTime::currentSecsSinceEpoch() - *f < 30)
        return {};
    m_pending.insert(k);
    lock.unlock();
    fetch(def, z, x, y);
    return {};
}

int TileFetcher::pendingCount()
{
    QMutexLocker lock(&m_mutex);
    return int(m_pending.size());
}

void TileFetcher::prefetch(const BasemapDef &def, const QRectF &lonLat, int z0, int z1)
{
    QSet<quint64> keys;
    QVector<std::array<int, 3>> list;
    for (int z = z0; z <= z1; ++z) {
        const int n = 1 << z;
        auto tx = [n](double lon) { return std::clamp(int((lon + 180.0) / 360.0 * n), 0, n - 1); };
        auto ty = [n](double lat) {
            const double r = lat * M_PI / 180.0;
            return std::clamp(int((1.0 - std::log(std::tan(r) + 1.0 / std::cos(r)) / M_PI) / 2.0 * n), 0, n - 1);
        };
        for (int x = tx(lonLat.left()); x <= tx(lonLat.right()); ++x)
            for (int y = ty(lonLat.bottom()); y <= ty(lonLat.top()); ++y) {
                keys.insert(key(z, x, y));
                list.append({z, x, y});
            }
    }
    markWanted(def.id, keys);
    for (const auto &t : list)
        tile(def, t[0], t[1], t[2]);
}

void TileFetcher::markWanted(const QString &basemapId, const QSet<quint64> &keys)
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QMutexLocker lock(&m_mutex);
    auto &w = m_wanted[basemapId];
    for (quint64 k : keys)
        w.insert(k, now);
    if (w.size() > 5000) // forget old entries
        for (auto it = w.begin(); it != w.end();)
            it = now - it.value() > 10000 ? w.erase(it) : std::next(it);
}

void TileFetcher::fetch(const BasemapDef &def, int z, int x, int y)
{
    m_pool->start([this, def, z, x, y] {
        const QString k = tileKey(def.id, z, x, y);
        auto done = [&](const QImage &img) {
            QMutexLocker lock(&m_mutex);
            m_pending.remove(k);
            if (img.isNull()) {
                m_failedAt.insert(k, QDateTime::currentSecsSinceEpoch());
                return;
            }
            m_memory.insert(k, new QImage(img), std::max<qsizetype>(1, img.sizeInBytes() / 1024));
            lock.unlock();
            if (!m_closing)
                QMetaObject::invokeMethod(this, &TileFetcher::tileReady, Qt::QueuedConnection);
        };
        if (m_closing) {
            done({});
            return;
        }
        {
            // The view moved on: skip tiles nobody needs any more.
            QMutexLocker lock(&m_mutex);
            const auto w = m_wanted.constFind(def.id);
            if (w != m_wanted.cend() && QDateTime::currentMSecsSinceEpoch() - w->value(key(z, x, y), 0) > 4000) {
                m_pending.remove(k);
                return;
            }
        }
        const QString file = basemaps::cacheDirectory() + QStringLiteral("/xyz/") + k + QStringLiteral(".tile");
        QImage img;
        if (QFile f(file); f.open(QIODevice::ReadOnly))
            img = QImage::fromData(f.readAll());
        if (img.isNull()) {
            const QByteArray url = tileUrl(def, z, x, y).toUtf8();
            const char *opts[] = {"TIMEOUT=20", "CONNECTTIMEOUT=8", "USERAGENT=GEOX/0.15 (GIS desktop)", "MAX_RETRY=1", nullptr};
            CPLPushErrorHandler(CPLQuietErrorHandler);
            CPLHTTPResult *r = CPLHTTPFetch(url.constData(), const_cast<char **>(opts));
            CPLPopErrorHandler();
            if (r && r->nStatus == 0 && r->pabyData && r->nDataLen > 0) {
                const QByteArray bytes(reinterpret_cast<const char *>(r->pabyData), r->nDataLen);
                img = QImage::fromData(bytes);
                if (!img.isNull()) {
                    QDir().mkpath(QFileInfo(file).absolutePath());
                    if (QFile out(file); out.open(QIODevice::WriteOnly))
                        out.write(bytes);
                }
            }
            if (qEnvironmentVariableIsSet("GEOX_TILE_LOG")) {
                QFile log(qEnvironmentVariable("GEOX_TILE_LOG"));
                if (log.open(QIODevice::Append))
                    log.write(QStringLiteral("%1 status=%2 http=%3 bytes=%4 img=%5\n").arg(QString::fromUtf8(url)).arg(r ? r->nStatus : -1)
                                  .arg(r && r->pszContentType ? r->pszContentType : "-").arg(r ? r->nDataLen : -1).arg(img.isNull() ? "null" : "ok").toUtf8());
            }
            if (r)
                CPLHTTPDestroyResult(r);
        }
        if (!img.isNull())
            img = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        done(img);
    });
}

// ---------------------------------------------------------------------------
TileLayer::TileLayer(const BasemapDef &def, const QString &mapCrs) : m_def(def), m_mapCrs(mapCrs)
{
    name = def.name;
    attribution = def.attribution;
    source = def.urlTemplate;
    driver = QStringLiteral("XYZ tiles");
    crsId = QStringLiteral("EPSG:3857");
    crsName = QStringLiteral("WGS 84 / Pseudo-Mercator");
    m_mercatorMap = mapCrs == QLatin1String("EPSG:3857") || mapCrs == QLatin1String("EPSG:900913");
    if (!m_mercatorMap) {
        m_toMerc = std::make_unique<crs::Transformer>(mapCrs, QStringLiteral("EPSG:3857"));
        m_fromMerc = std::make_unique<crs::Transformer>(QStringLiteral("EPSG:3857"), mapCrs);
    }
    // Extent in the map coordinate system (Web Mercator covers +-85 degrees).
    const QRectF world(QPointF(-kHalfWorld, -kHalfWorld), QPointF(kHalfWorld, kHalfWorld));
    extent = m_mercatorMap ? world : (m_fromMerc && m_fromMerc->isValid() ? m_fromMerc->forward(world) : world);
}

TileLayer::~TileLayer() = default;

QString TileLayer::details() const
{
    return QObject::tr("Online basemap (XYZ tiles, Web Mercator), up to zoom %1.\n%2\n%3")
        .arg(m_def.maxZoom)
        .arg(m_def.attribution, m_def.licenseNote);
}

QPolygonF TileLayer::tileQuad(int z, int x, int y, const QTransform &w2s) const
{
    const QRectF r = tileMercator(z, x, y);
    QPolygonF q{QPointF(r.left(), r.bottom()), QPointF(r.right(), r.bottom()), QPointF(r.right(), r.top()), QPointF(r.left(), r.top())};
    for (QPointF &p : q) {
        if (!m_mercatorMap) {
            bool ok = true;
            p = m_fromMerc->forward(p, &ok);
            if (!ok)
                return {};
        }
        p = w2s.map(p);
    }
    return q; // NW, NE, SE, SW on screen
}

void TileLayer::render(QPainter &p, const RenderContext &ctx)
{
    if (!m_mercatorMap && (!m_toMerc || !m_toMerc->isValid() || !m_fromMerc || !m_fromMerc->isValid()))
        return;
    // Visible area and resolution in Web Mercator.
    QRectF view = m_mercatorMap ? ctx.extent : m_toMerc->forward(ctx.extent);
    view = view.intersected(QRectF(QPointF(-kHalfWorld, -kHalfWorld), QPointF(kHalfWorld, kHalfWorld)));
    if (view.isEmpty() || ctx.sizePx.width() <= 0)
        return;
    const double mercPerPixel = view.width() / ctx.sizePx.width();
    const double z0 = std::log2(2 * kHalfWorld / 256.0 / std::max(mercPerPixel, 1e-6));
    const int z = std::clamp(int(std::round(z0)), 0, m_def.maxZoom);
    const double size = 2 * kHalfWorld / double(1 << z);
    const int n = 1 << z;
    int x0 = std::clamp(int(std::floor((view.left() + kHalfWorld) / size)), 0, n - 1);
    int x1 = std::clamp(int(std::floor((view.right() + kHalfWorld) / size)), 0, n - 1);
    int y0 = std::clamp(int(std::floor((kHalfWorld - view.bottom()) / size)), 0, n - 1);
    int y1 = std::clamp(int(std::floor((kHalfWorld - view.top()) / size)), 0, n - 1);
    if ((x1 - x0 + 1) * (y1 - y0 + 1) > kMaxTilesPerView)
        return; // view far too large for this zoom (should not happen)

    if (qEnvironmentVariableIsSet("GEOX_TILE_LOG")) {
        QFile log(qEnvironmentVariable("GEOX_TILE_LOG"));
        if (log.open(QIODevice::Append))
            log.write(QStringLiteral("render crs=%1 merc=%2 ext=%3,%4,%5,%6 view=%7,%8 z=%9 x=%10-%11 y=%12-%13\n")
                          .arg(m_mapCrs.left(20)).arg(m_mercatorMap).arg(ctx.extent.left()).arg(ctx.extent.top()).arg(ctx.extent.right())
                          .arg(ctx.extent.bottom()).arg(view.left()).arg(view.top()).arg(z).arg(x0).arg(x1).arg(y0).arg(y1).toUtf8());
    }
    TileFetcher *fetcher = TileFetcher::instance();
    QSet<quint64> wanted;
    for (int ty = y0; ty <= y1; ++ty)
        for (int tx = x0; tx <= x1; ++tx)
        {
            wanted.insert(TileFetcher::key(z, tx, ty));
            if (z > 0)
                wanted.insert(TileFetcher::key(z - 1, tx >> 1, ty >> 1)); // stand-ins while loading
        }
    fetcher->markWanted(m_def.id, wanted);

    p.save();
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    p.setRenderHint(QPainter::Antialiasing, false);
    // Centre tiles first, so the middle of the screen loads first.
    struct T {
        int x, y;
        double d;
    };
    QVector<T> order;
    const double cx = (x0 + x1) / 2.0, cy = (y0 + y1) / 2.0;
    for (int ty = y0; ty <= y1; ++ty)
        for (int tx = x0; tx <= x1; ++tx)
            order.append({tx, ty, (tx - cx) * (tx - cx) + (ty - cy) * (ty - cy)});
    std::sort(order.begin(), order.end(), [](const T &a, const T &b) { return a.d < b.d; });

    for (const T &t : order) {
        if (ctx.cancel && ctx.cancel->load())
            break;
        const QPolygonF quad = tileQuad(z, t.x, t.y, ctx.worldToScreen);
        if (quad.size() != 4)
            continue;
        QImage img = fetcher->tile(m_def, z, t.x, t.y);
        QRectF srcRect(0, 0, 256, 256);
        if (img.isNull()) {
            // Not loaded yet: the part of a lower-zoom tile that covers it (no request for it).
            for (int up = 1; up <= 6 && z - up >= 0; ++up) {
                const int px = t.x >> up, py = t.y >> up;
                const QImage parent = fetcher->tile(m_def, z - up, px, py, up == 1);
                if (parent.isNull())
                    continue;
                const double part = parent.width() / double(1 << up);
                srcRect = QRectF((t.x - (px << up)) * part, (t.y - (py << up)) * part, part, part);
                img = parent;
                break;
            }
            if (img.isNull())
                continue;
        } else {
            srcRect = QRectF(0, 0, img.width(), img.height());
        }
        // Place the tile by its four projected corners (exact in Web Mercator, close in other systems).
        QTransform t2s;
        const QPolygonF src{srcRect.topLeft(), srcRect.topRight(), srcRect.bottomRight(), srcRect.bottomLeft()};
        if (!QTransform::quadToQuad(src, quad, t2s))
            continue;
        p.setTransform(t2s);
        // Overlap neighbours by ~0.75 screen pixel so no seams show (antialiased edges otherwise leave gaps).
        const double screenW = std::max(1.0, QLineF(quad[0], quad[1]).length());
        const double pad = 0.75 * srcRect.width() / screenW;
        const QRectF padded = srcRect.adjusted(-pad, -pad, pad, pad);
        p.drawImage(padded, img, padded.intersected(QRectF(0, 0, img.width(), img.height())));
    }
    p.restore();
}

} // namespace cartova
