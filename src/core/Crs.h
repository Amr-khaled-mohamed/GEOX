#pragma once

#include <QList>
#include <QPointF>
#include <QRectF>
#include <QString>

namespace cartova {

// Coordinate reference system catalogue and helpers, backed by the PROJ database
// (EPSG + ESRI authorities: the same WKIDs ArcGIS Pro uses).
struct CrsInfo {
    enum class Type { Geographic2D, Geographic3D, Geocentric, Projected, Vertical, Compound, Engineering, Other };

    QString authority;  // "EPSG" / "ESRI"
    QString code;       // "4326"
    QString name;       // "WGS 84"
    Type type = Type::Other;
    QString areaName;   // "World", "Egypt - onshore", ...
    QRectF areaBounds;  // lon/lat bounds of the area of use (may be null)
    QString method;     // projection method, e.g. "Transverse Mercator"
    bool deprecated = false;

    QString id() const { return authority + QLatin1Char(':') + code; }
    bool isGeographic() const { return type == Type::Geographic2D || type == Type::Geographic3D; }
};

namespace crs {

// All horizontal (XY) CRS from EPSG and ESRI. Cached after the first call.
const QList<CrsInfo> &catalogue();
const CrsInfo *find(const QString &id); // "EPSG:4326"

QString displayName(const QString &id); // "WGS 84 (EPSG:4326)"
bool isGeographic(const QString &id);
double metersPerUnit(const QString &id); // 1 for metres, ~111319.49 for degrees
QString wkt(const QString &id, bool esriFlavour = false);

// Group path used in the picker tree, e.g. {"Projected", "UTM", "WGS 84"}.
QStringList groupPath(const CrsInfo &info);

// Transform points between two CRS (traditional x=lon/east, y=lat/north order).
class Transformer {
public:
    Transformer(const QString &fromId, const QString &toId);
    ~Transformer();
    Transformer(const Transformer &) = delete;
    Transformer &operator=(const Transformer &) = delete;

    bool isValid() const { return m_pj != nullptr || m_identity; }
    bool isIdentity() const { return m_identity; }
    QPointF forward(const QPointF &p, bool *ok = nullptr) const;
    QRectF forward(const QRectF &r) const; // densified bounding box

private:
    void *m_ctx = nullptr;
    void *m_pj = nullptr;
    bool m_identity = false;
};

} // namespace crs
} // namespace cartova
