#include "core/Crs.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QObject>

#include <proj.h>

#include <cmath>
#include <limits>

namespace cartova::crs {

namespace {

constexpr double kMetersPerDegree = 111319.490793;

PJ_CONTEXT *newContext()
{
    PJ_CONTEXT *ctx = proj_context_create();
    const QString dir = QDir(QCoreApplication::applicationDirPath()).filePath("share/proj");
    if (QFileInfo::exists(dir)) {
        const QByteArray p = QDir::toNativeSeparators(dir).toUtf8();
        const char *paths[] = {p.constData()};
        proj_context_set_search_paths(ctx, 1, paths);
    }
    return ctx;
}

// Shared context for catalogue / WKT lookups (GUI thread only).
PJ_CONTEXT *sharedContext()
{
    static PJ_CONTEXT *ctx = newContext();
    return ctx;
}

CrsInfo::Type mapType(PJ_TYPE t)
{
    switch (t) {
    case PJ_TYPE_GEOGRAPHIC_2D_CRS: return CrsInfo::Type::Geographic2D;
    case PJ_TYPE_GEOGRAPHIC_3D_CRS: return CrsInfo::Type::Geographic3D;
    case PJ_TYPE_GEOCENTRIC_CRS: return CrsInfo::Type::Geocentric;
    case PJ_TYPE_PROJECTED_CRS: return CrsInfo::Type::Projected;
    case PJ_TYPE_VERTICAL_CRS: return CrsInfo::Type::Vertical;
    case PJ_TYPE_COMPOUND_CRS: return CrsInfo::Type::Compound;
    case PJ_TYPE_ENGINEERING_CRS: return CrsInfo::Type::Engineering;
    default: return CrsInfo::Type::Other;
    }
}

QString region(const QString &area)
{
    QString r = area.section(QStringLiteral(" - "), 0, 0).section(QLatin1Char(';'), 0, 0).trimmed();
    return r.isEmpty() ? QObject::tr("Other") : r;
}

} // namespace

const QList<CrsInfo> &catalogue()
{
    static QList<CrsInfo> list = [] {
        QList<CrsInfo> out;
        PJ_CONTEXT *ctx = sharedContext();
        PROJ_CRS_LIST_PARAMETERS *params = proj_get_crs_list_parameters_create();
        params->allow_deprecated = 0;
        for (const char *auth : {"EPSG", "ESRI"}) {
            int count = 0;
            PROJ_CRS_INFO **infos = proj_get_crs_info_list_from_database(ctx, auth, params, &count);
            for (int i = 0; i < count; ++i) {
                const PROJ_CRS_INFO *ci = infos[i];
                const CrsInfo::Type type = mapType(ci->type);
                // XY systems only (like Pro's "XY Coordinate Systems Available").
                if (type != CrsInfo::Type::Geographic2D && type != CrsInfo::Type::Projected)
                    continue;
                CrsInfo info;
                info.authority = QString::fromUtf8(ci->auth_name);
                info.code = QString::fromUtf8(ci->code);
                info.name = QString::fromUtf8(ci->name);
                info.type = type;
                info.deprecated = ci->deprecated != 0;
                info.areaName = QString::fromUtf8(ci->area_name ? ci->area_name : "");
                info.method = QString::fromUtf8(ci->projection_method_name ? ci->projection_method_name : "");
                if (ci->bbox_valid) {
                    double east = ci->east_lon_degree;
                    if (east < ci->west_lon_degree)
                        east += 360.0; // crosses the antimeridian
                    info.areaBounds = QRectF(QPointF(ci->west_lon_degree, ci->south_lat_degree),
                                             QPointF(east, ci->north_lat_degree));
                }
                if (ci->celestial_body_name && QString::fromUtf8(ci->celestial_body_name) != QLatin1String("Earth"))
                    info.areaName = QString::fromUtf8(ci->celestial_body_name) + QStringLiteral(" (solar system)");
                out.append(info);
            }
            proj_crs_info_list_destroy(infos);
        }
        proj_get_crs_list_parameters_destroy(params);
        return out;
    }();
    return list;
}

const CrsInfo *find(const QString &id)
{
    static QHash<QString, int> index = [] {
        QHash<QString, int> h;
        const auto &cat = catalogue();
        for (int i = 0; i < cat.size(); ++i)
            h.insert(cat[i].id().toUpper(), i);
        return h;
    }();
    auto it = index.constFind(id.toUpper());
    return it == index.constEnd() ? nullptr : &catalogue()[it.value()];
}

QString displayName(const QString &id)
{
    if (const CrsInfo *c = find(id))
        return QStringLiteral("%1 (%2)").arg(c->name, c->id());
    return id;
}

bool isGeographic(const QString &id)
{
    if (const CrsInfo *c = find(id))
        return c->isGeographic();
    PJ *pj = proj_create(sharedContext(), id.toUtf8().constData());
    if (!pj)
        return false;
    const PJ_TYPE t = proj_get_type(pj);
    proj_destroy(pj);
    return t == PJ_TYPE_GEOGRAPHIC_2D_CRS || t == PJ_TYPE_GEOGRAPHIC_3D_CRS;
}

double metersPerUnit(const QString &id)
{
    if (isGeographic(id))
        return kMetersPerDegree;
    PJ_CONTEXT *ctx = sharedContext();
    PJ *pj = proj_create(ctx, id.toUtf8().constData());
    double factor = 1.0;
    if (pj) {
        if (PJ *cs = proj_crs_get_coordinate_system(ctx, pj)) {
            double conv = 1.0;
            if (proj_cs_get_axis_info(ctx, cs, 0, nullptr, nullptr, nullptr, &conv, nullptr, nullptr, nullptr) &&
                conv > 0)
                factor = conv;
            proj_destroy(cs);
        }
        proj_destroy(pj);
    }
    return factor;
}

QString wkt(const QString &id, bool esriFlavour)
{
    PJ_CONTEXT *ctx = sharedContext();
    PJ *pj = proj_create(ctx, id.toUtf8().constData());
    if (!pj)
        return {};
    const char *opts[] = {"MULTILINE=YES", nullptr};
    const char *w = proj_as_wkt(ctx, pj, esriFlavour ? PJ_WKT1_ESRI : PJ_WKT2_2019, opts);
    const QString out = w ? QString::fromUtf8(w) : QString();
    proj_destroy(pj);
    return out;
}

QStringList groupPath(const CrsInfo &c)
{
    if (c.areaName.endsWith(QLatin1String("(solar system)")))
        return {QObject::tr("Solar System"), c.areaName.section(QLatin1String(" ("), 0, 0)};
    if (c.isGeographic()) {
        const QString r = region(c.areaName);
        return {QObject::tr("Geographic Coordinate Systems"), r == QLatin1String("World") ? QObject::tr("World") : r};
    }
    const QString datum = c.name.section(QStringLiteral(" / "), 0, 0).trimmed();
    if (c.name.contains(QLatin1String("UTM zone"), Qt::CaseInsensitive) ||
        c.name.contains(QLatin1String("UTM_Zone"), Qt::CaseInsensitive))
        return {QObject::tr("Projected Coordinate Systems"), QStringLiteral("UTM"), datum};
    if (c.name.contains(QLatin1String("Gauss"), Qt::CaseInsensitive) ||
        c.name.contains(QLatin1String("GK"), Qt::CaseSensitive))
        return {QObject::tr("Projected Coordinate Systems"), QStringLiteral("Gauss Kruger"), datum};
    if (c.name.contains(QLatin1String("State Plane"), Qt::CaseInsensitive) ||
        c.name.contains(QLatin1String("StatePlane"), Qt::CaseInsensitive) ||
        c.name.contains(QLatin1String("SPCS"), Qt::CaseInsensitive))
        return {QObject::tr("Projected Coordinate Systems"), QStringLiteral("State Plane"), region(c.areaName)};
    const QString r = region(c.areaName);
    if (r == QLatin1String("World"))
        return {QObject::tr("Projected Coordinate Systems"), QObject::tr("World")};
    return {QObject::tr("Projected Coordinate Systems"), QObject::tr("National Grids"), r};
}

// ---------------------------------------------------------------------------

Transformer::Transformer(const QString &fromId, const QString &toId)
{
    if (fromId.compare(toId, Qt::CaseInsensitive) == 0) {
        m_identity = true;
        return;
    }
    auto *ctx = newContext();
    m_ctx = ctx;
    PJ *raw = proj_create_crs_to_crs(ctx, fromId.toUtf8().constData(), toId.toUtf8().constData(), nullptr);
    if (raw) {
        m_pj = proj_normalize_for_visualization(ctx, raw); // x = lon/easting, y = lat/northing
        proj_destroy(raw);
    }
}

Transformer::~Transformer()
{
    if (m_pj)
        proj_destroy(static_cast<PJ *>(m_pj));
    if (m_ctx)
        proj_context_destroy(static_cast<PJ_CONTEXT *>(m_ctx));
}

QPointF Transformer::forward(const QPointF &p, bool *ok) const
{
    if (m_identity) {
        if (ok) *ok = true;
        return p;
    }
    if (!m_pj) {
        if (ok) *ok = false;
        return {};
    }
    const PJ_COORD out = proj_trans(static_cast<PJ *>(m_pj), PJ_FWD, proj_coord(p.x(), p.y(), 0, 0));
    const bool good = std::isfinite(out.xy.x) && std::isfinite(out.xy.y) && out.xy.x != HUGE_VAL;
    if (ok) *ok = good;
    return good ? QPointF(out.xy.x, out.xy.y) : QPointF();
}

QRectF Transformer::forward(const QRectF &r) const
{
    if (m_identity)
        return r;
    double minX = std::numeric_limits<double>::max(), minY = minX;
    double maxX = std::numeric_limits<double>::lowest(), maxY = maxX;
    constexpr int kSteps = 20;
    for (int i = 0; i <= kSteps; ++i) {
        for (int j = 0; j <= kSteps; ++j) {
            if (i != 0 && i != kSteps && j != 0 && j != kSteps)
                continue; // edges only
            bool ok = false;
            const QPointF q = forward(QPointF(r.left() + r.width() * i / kSteps, r.top() + r.height() * j / kSteps), &ok);
            if (!ok)
                continue;
            minX = std::min(minX, q.x()); maxX = std::max(maxX, q.x());
            minY = std::min(minY, q.y()); maxY = std::max(maxY, q.y());
        }
    }
    if (minX > maxX)
        return {};
    return QRectF(QPointF(minX, minY), QPointF(maxX, maxY));
}

} // namespace cartova::crs
