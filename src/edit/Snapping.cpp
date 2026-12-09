#include "edit/Snapping.h"

#include "data/VectorLayer.h"
#include "map/MapDocument.h"

#include <QLineF>
#include <QPainter>
#include <QSettings>

#include <cmath>

namespace cartova {

namespace {
double dist(const QPointF &a, const QPointF &b) { return std::hypot(a.x() - b.x(), a.y() - b.y()); }

QPointF closestOnSegment(const QPointF &p, const QPointF &a, const QPointF &b)
{
    const QPointF ab = b - a;
    const double len2 = ab.x() * ab.x() + ab.y() * ab.y();
    const double t = len2 > 0 ? std::clamp(((p.x() - a.x()) * ab.x() + (p.y() - a.y()) * ab.y()) / len2, 0.0, 1.0) : 0.0;
    return a + t * ab;
}

// Foot of the perpendicular from p onto the infinite line a-b; t = position along a-b.
QPointF footOnLine(const QPointF &p, const QPointF &a, const QPointF &b, double *t)
{
    const QPointF ab = b - a;
    const double len2 = ab.x() * ab.x() + ab.y() * ab.y();
    *t = len2 > 0 ? ((p.x() - a.x()) * ab.x() + (p.y() - a.y()) * ab.y()) / len2 : 0.0;
    return a + *t * ab;
}
} // namespace

QString SnapEngine::modeName(Mode m)
{
    switch (m) {
    case Vertex: return QObject::tr("Vertex");
    case Endpoint: return QObject::tr("Endpoint");
    case Midpoint: return QObject::tr("Midpoint");
    case Edge: return QObject::tr("Edge");
    case Intersection: return QObject::tr("Intersection");
    case Point: return QObject::tr("Point");
    case Perpendicular: return QObject::tr("Perpendicular");
    case Parallel: return QObject::tr("Parallel");
    }
    return {};
}

void SnapEngine::saveSettings() const
{
    QSettings s;
    s.setValue("snapping/enabled", m_enabled);
    s.setValue("snapping/modes", m_modes);
    s.setValue("snapping/tolerancePx", m_tolerancePx);
    s.setValue("snapping/toleranceMap", m_toleranceMap);
    QVariantList order;
    for (Mode m : m_priority)
        order << unsigned(m);
    s.setValue("snapping/priority", order);
}

void SnapEngine::loadSettings()
{
    QSettings s;
    m_enabled = s.value("snapping/enabled", m_enabled).toBool();
    m_modes = s.value("snapping/modes", m_modes).toUInt();
    m_tolerancePx = s.value("snapping/tolerancePx", m_tolerancePx).toInt();
    m_toleranceMap = s.value("snapping/toleranceMap", m_toleranceMap).toDouble();
    const QVariantList order = s.value("snapping/priority").toList();
    if (order.size() == m_priority.size()) {
        QList<Mode> p;
        for (const QVariant &v : order)
            p << Mode(v.toUInt());
        m_priority = p;
    }
    Q_EMIT settingsChanged();
}

QString SnapEngine::Result::label() const
{
    QString m;
    switch (mode) {
    case Vertex: m = QObject::tr("Vertex"); break;
    case Endpoint: m = QObject::tr("End"); break;
    case Midpoint: m = QObject::tr("Midpoint"); break;
    case Edge: m = QObject::tr("Edge"); break;
    case Intersection: m = QObject::tr("Intersection"); break;
    case Point: m = QObject::tr("Point"); break;
    case Perpendicular: m = QObject::tr("Perpendicular"); break;
    case Parallel: m = QObject::tr("Parallel"); break;
    }
    return layer.isEmpty() ? m : QStringLiteral("%1: %2").arg(layer, m);
}

SnapEngine::SnapEngine(MapDocument *doc, QObject *parent) : QObject(parent), m_doc(doc) {}

void SnapEngine::setEnabled(bool on)
{
    m_enabled = on;
    Q_EMIT settingsChanged();
}

void SnapEngine::setModes(unsigned modes)
{
    m_modes = modes;
    Q_EMIT settingsChanged();
}

SnapEngine::Result SnapEngine::snap(const QPointF &map, double upp, const QPointF *anchor) const
{
    Result best;
    if (!m_enabled)
        return best;
    const double tol = m_toleranceMap > 0 ? m_toleranceMap : m_tolerancePx * upp;
    const QRectF box(map - QPointF(tol, tol), QSizeF(2 * tol, 2 * tol));
    double bestDist = tol;
    auto consider = [&](const QPointF &p, Mode mode, const QString &layer) {
        if (!hasMode(mode))
            return;
        const double d = dist(map, p);
        if (d > tol)
            return;
        // Point, end point and vertex are all vertices of the data: the nearest one wins among them.
        auto rank = [this](Mode m) {
            return (m == Point || m == Endpoint || m == Vertex) ? std::min({rankOf(Point), rankOf(Endpoint), rankOf(Vertex)})
                                                                : rankOf(m);
        };
        if (!best.snapped || rank(mode) < rank(best.mode) || (rank(mode) == rank(best.mode) && d < bestDist)) {
            best = {true, p, mode, layer};
            bestDist = d;
        }
    };

    const QRectF near = box.adjusted(-4 * tol, -4 * tol, 4 * tol, 4 * tol); // perpendicular / parallel reach
    QVector<QLineF> segments; // for intersection snapping
    for (const MapLayerPtr &l : m_doc->layers()) {
        auto vl = std::dynamic_pointer_cast<VectorLayer>(l);
        if (!vl || !vl->drawn() || !vl->snappable)
            continue;
        for (int i : vl->featuresIntersecting(box)) {
            for (const QPointF &p : vl->points(i))
                consider(p, Point, vl->name);
            const auto parts = vl->parts(i);
            for (const QVector<QPointF> &part : parts) {
                if (part.isEmpty())
                    continue;
                const bool closed = part.size() > 2 && part.first() == part.last();
                for (int k = 0; k < part.size(); ++k) {
                    const bool end = !vl->isPolygon(i) && !closed && (k == 0 || k == part.size() - 1);
                    if (std::abs(part[k].x() - map.x()) <= tol && std::abs(part[k].y() - map.y()) <= tol)
                        consider(part[k], end ? Endpoint : Vertex, vl->name);
                    // Far segments of a large feature (a long boundary): skip the edge work.
                    if (k + 1 < part.size() &&
                        std::max(part[k].x(), part[k + 1].x()) >= near.left() && std::min(part[k].x(), part[k + 1].x()) <= near.right() &&
                        std::max(part[k].y(), part[k + 1].y()) >= near.top() && std::min(part[k].y(), part[k + 1].y()) <= near.bottom()) {
                        const QPointF a = part[k], b = part[k + 1];
                        consider((a + b) / 2.0, Midpoint, vl->name);
                        consider(closestOnSegment(map, a, b), Edge, vl->name);
                        if (anchor && dist(closestOnSegment(map, a, b), map) <= tol * 4) {
                            // Perpendicular: the foot of the perpendicular from the anchor onto this edge.
                            double t = 0;
                            const QPointF foot = footOnLine(*anchor, a, b, &t);
                            if (t >= 0 && t <= 1 && dist(foot, *anchor) > tol)
                                consider(foot, Perpendicular, vl->name);
                        }
                        if (anchor && hasMode(Parallel) && dist(closestOnSegment(map, a, b), map) <= tol * 4 &&
                            dist(map, *anchor) > tol) {
                            // Parallel: project the pointer onto the line through the anchor parallel to this edge.
                            double t = 0;
                            const QPointF p = footOnLine(map, *anchor, *anchor + (b - a), &t);
                            if (dist(p, map) <= tol && dist(p, closestOnSegment(map, a, b)) > tol)
                                consider(p, Parallel, vl->name);
                        }
                        if (hasMode(Intersection) && dist(closestOnSegment(map, a, b), map) <= tol)
                            segments.append(QLineF(a, b));
                    }
                }
            }
        }
    }
    if (hasMode(Intersection) && segments.size() < 400) {
        for (int a = 0; a < segments.size(); ++a)
            for (int b = a + 1; b < segments.size(); ++b) {
                QPointF x;
                if (segments[a].intersects(segments[b], &x) == QLineF::BoundedIntersection &&
                    segments[a].p1() != x && segments[a].p2() != x)
                    consider(x, Intersection, QString());
            }
    }
    return best;
}

bool SnapEngine::nearestSegment(const QPointF &map, double tolerance, QLineF *segment) const
{
    const QRectF box(map.x() - tolerance, map.y() - tolerance, 2 * tolerance, 2 * tolerance);
    double best = tolerance;
    bool found = false;
    for (const MapLayerPtr &l : m_doc->layers()) {
        auto vl = std::dynamic_pointer_cast<VectorLayer>(l);
        if (!vl || !vl->drawn())
            continue;
        for (int i : vl->featuresIntersecting(box))
            for (const QVector<QPointF> &part : vl->parts(i))
                for (int k = 0; k + 1 < part.size(); ++k) {
                    const double d = dist(closestOnSegment(map, part[k], part[k + 1]), map);
                    if (d <= best && part[k] != part[k + 1]) {
                        best = d;
                        *segment = QLineF(part[k], part[k + 1]);
                        found = true;
                    }
                }
    }
    return found;
}

void SnapEngine::paintMarker(QPainter &p, const QPointF &s, const Result &r)
{
    if (!r.snapped)
        return;
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    const QColor c(255, 0, 170); // magenta, distinct from data and selection colours
    p.setPen(QPen(c, 2));
    p.setBrush(Qt::NoBrush);
    switch (r.mode) {
    case Vertex:
    case Point: p.drawRect(QRectF(s - QPointF(5, 5), QSizeF(10, 10))); break;
    case Endpoint: p.setBrush(c); p.drawRect(QRectF(s - QPointF(4, 4), QSizeF(8, 8))); break;
    case Midpoint: {
        QPolygonF tri{s + QPointF(0, -6), s + QPointF(6, 5), s + QPointF(-6, 5)};
        p.drawPolygon(tri);
        break;
    }
    case Edge: p.drawLine(s + QPointF(-6, 6), s + QPointF(6, -6)); p.drawEllipse(s, 3, 3); break;
    case Intersection: p.drawLine(s + QPointF(-6, -6), s + QPointF(6, 6)); p.drawLine(s + QPointF(-6, 6), s + QPointF(6, -6)); break;
    case Perpendicular: // right-angle symbol
        p.drawLine(s + QPointF(-6, 6), s + QPointF(6, 6));
        p.drawLine(s + QPointF(-6, 6), s + QPointF(-6, -6));
        p.drawRect(QRectF(s + QPointF(-6, 1), QSizeF(5, 5)));
        break;
    case Parallel:
        p.drawLine(s + QPointF(-7, 4), s + QPointF(3, -6));
        p.drawLine(s + QPointF(-3, 6), s + QPointF(7, -4));
        break;
    }
    // Snap tip next to the pointer (Pro shows the layer and agent).
    QFont f = p.font();
    f.setPointSizeF(8);
    p.setFont(f);
    const QString text = r.label();
    const QRectF tip(s + QPointF(12, 8), QSizeF(QFontMetricsF(f).horizontalAdvance(text) + 10, QFontMetricsF(f).height() + 4));
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(255, 255, 255, 230));
    p.drawRoundedRect(tip, 3, 3);
    p.setPen(QColor(30, 30, 30));
    p.drawText(tip, Qt::AlignCenter, text);
    p.restore();
}

} // namespace cartova
