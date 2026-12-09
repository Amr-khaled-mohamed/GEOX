#include "edit/Sketch.h"

#include <QPainter>
#include <QPainterPath>
#include <QTransform>

#include <cmath>
#include <numbers>

namespace cartova {

namespace {
constexpr int kCircleSegments = 72;

QVector<QPointF> rectangleFrom(const QPointF &a, const QPointF &b)
{
    return {a, QPointF(b.x(), a.y()), b, QPointF(a.x(), b.y()), a};
}

QVector<QPointF> circleFrom(const QPointF &centre, const QPointF &edge)
{
    const double r = std::hypot(edge.x() - centre.x(), edge.y() - centre.y());
    QVector<QPointF> ring;
    for (int i = 0; i <= kCircleSegments; ++i) {
        const double t = 2 * std::numbers::pi * i / kCircleSegments;
        ring.append(centre + QPointF(r * std::cos(t), r * std::sin(t)));
    }
    return ring;
}
} // namespace

void Sketch::start(Tool tool)
{
    m_tool = tool;
    switch (tool) {
    case Tool::Point: m_type = Type::Point; break;
    case Tool::Multipoint: m_type = Type::Multipoint; break;
    case Tool::Line:
    case Tool::Freehand: m_type = Type::Line; break;
    default: m_type = Type::Polygon; break;
    }
    m_vertices.clear();
    m_redoVertices.clear();
    m_parts.clear();
    m_hasHover = false;
    m_active = true;
    Q_EMIT changed();
}

bool Sketch::finishPart()
{
    if (!m_active || (m_type != Type::Line && m_type != Type::Polygon) || !canFinish())
        return false;
    m_parts.append(result());
    m_vertices.clear();
    Q_EMIT changed();
    return true;
}

void Sketch::addVertex(const QPointF &p)
{
    if (!m_active)
        return;
    // Two-click tools: rectangle (corner, corner) and circle (centre, radius).
    if ((m_tool == Tool::Rectangle || m_tool == Tool::Circle) && m_vertices.size() >= 2)
        return;
    if (!m_vertices.isEmpty() && m_vertices.last() == p)
        return; // ignore duplicate clicks
    m_redoVertices.clear(); // a new vertex ends the redo chain (like any undo history)
    m_vertices.append(p);
    Q_EMIT changed();
    if (m_tool == Tool::Point || ((m_tool == Tool::Rectangle || m_tool == Tool::Circle) && m_vertices.size() == 2))
        finish();
}

void Sketch::addVertices(const QVector<QPointF> &points)
{
    if (!m_active || m_tool == Tool::Point || m_tool == Tool::Rectangle || m_tool == Tool::Circle)
        return;
    m_redoVertices.clear();
    for (const QPointF &p : points)
        if (m_vertices.isEmpty() || m_vertices.last() != p)
            m_vertices.append(p);
    Q_EMIT changed();
}

bool Sketch::removeLastVertex()
{
    if (!m_active || m_vertices.isEmpty())
        return false;
    m_redoVertices.append(m_vertices.takeLast());
    Q_EMIT changed();
    return true;
}

bool Sketch::redoVertex()
{
    if (!m_active || m_redoVertices.isEmpty())
        return false;
    m_vertices.append(m_redoVertices.takeLast());
    Q_EMIT changed();
    return true;
}

void Sketch::cancel()
{
    if (!m_active)
        return;
    m_vertices.clear();
    m_redoVertices.clear();
    m_parts.clear();
    m_hasHover = false;
    Q_EMIT cancelled();
    Q_EMIT changed();
}

bool Sketch::canFinish() const
{
    switch (m_tool) {
    case Tool::Point:
    case Tool::Multipoint: return m_vertices.size() >= 1;
    case Tool::Line:
    case Tool::Freehand: return m_vertices.size() >= 2;
    case Tool::Polygon: return m_vertices.size() >= 3;
    case Tool::Rectangle:
    case Tool::Circle: return m_vertices.size() == 2 && m_vertices[0] != m_vertices[1];
    }
    return false;
}

QVector<QPointF> Sketch::result() const
{
    switch (m_tool) {
    case Tool::Rectangle: return rectangleFrom(m_vertices[0], m_vertices[1]);
    case Tool::Circle: return circleFrom(m_vertices[0], m_vertices[1]);
    case Tool::Polygon: {
        QVector<QPointF> ring = m_vertices;
        if (ring.first() != ring.last())
            ring.append(ring.first());
        return ring;
    }
    default: return m_vertices;
    }
}

void Sketch::finish()
{
    if (!m_active)
        return;
    if (!canFinish()) {
        if (m_parts.isEmpty())
            return;
        m_vertices.clear(); // finish with the parts already completed
    }
    m_finishedParts = m_parts;
    if (canFinish())
        m_finishedParts.append(result());
    const QVector<QPointF> geom = m_finishedParts.isEmpty() ? result() : m_finishedParts.last();
    const Type type = m_type;
    m_vertices.clear();
    m_redoVertices.clear();
    m_parts.clear();
    m_hasHover = false;
    Q_EMIT finished(geom, type);
    Q_EMIT changed();
}

QVector<QPointF> Sketch::previewVertices() const
{
    QVector<QPointF> v = m_vertices;
    if (m_hasHover && m_type != Type::Point && m_type != Type::Multipoint)
        v.append(m_hover);
    if (v.size() == 2 && m_tool == Tool::Rectangle)
        return rectangleFrom(v[0], v[1]);
    if (v.size() == 2 && m_tool == Tool::Circle)
        return circleFrom(v[0], v[1]);
    return v;
}

double Sketch::length() const
{
    const QVector<QPointF> v = previewVertices();
    double len = 0;
    for (int i = 1; i < v.size(); ++i)
        len += std::hypot(v[i].x() - v[i - 1].x(), v[i].y() - v[i - 1].y());
    return len;
}

double Sketch::area() const
{
    const QVector<QPointF> v = previewVertices();
    if (v.size() < 3)
        return 0;
    double a = 0; // shoelace
    for (int i = 0; i < v.size(); ++i) {
        const QPointF &p = v[i], &q = v[(i + 1) % v.size()];
        a += p.x() * q.y() - q.x() * p.y();
    }
    return std::abs(a) / 2.0;
}

void Sketch::paint(QPainter &p, const QTransform &w2s, const QColor &color) const
{
    if (!m_active)
        return;
    const QVector<QPointF> v = previewVertices();
    if (v.isEmpty() && m_parts.isEmpty())
        return;
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    // Completed parts of a multipart sketch.
    for (const QVector<QPointF> &part : m_parts) {
        QPolygonF sp;
        for (const QPointF &pt : part)
            sp << w2s.map(pt);
        QColor fill = color;
        fill.setAlpha(45);
        p.setPen(QPen(color, 2.0));
        p.setBrush(m_type == Type::Polygon ? QBrush(fill) : QBrush(Qt::NoBrush));
        if (m_type == Type::Polygon)
            p.drawPolygon(sp);
        else
            p.drawPolyline(sp);
    }
    if (v.isEmpty()) {
        p.restore();
        return;
    }
    QPolygonF screen;
    for (const QPointF &pt : v)
        screen << w2s.map(pt);

    // GEOX sketch (Pro-like): light-green fill, a white halo under every edge so it reads on any
    // basemap, the closing edge and the edge to the pointer dashed, square vertices.
    if (m_type == Type::Polygon && screen.size() >= 3) {
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(123, 196, 14, 52));
        p.drawPolygon(screen);
    }
    if (m_type == Type::Line || m_type == Type::Polygon) {
        const int placed = int(qMin(m_vertices.size(), qsizetype(screen.size())));
        QPolygonF fixedPart = screen.mid(0, placed);
        QPolygonF live = screen.mid(qMax(0, placed - 1));
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(255, 255, 255, 220), 4.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPolyline(screen);
        p.setPen(QPen(color, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPolyline(fixedPart);
        p.setPen(QPen(color, 1.6, Qt::DashLine, Qt::RoundCap));
        if (live.size() >= 2)
            p.drawPolyline(live);
        if (m_type == Type::Polygon && screen.size() >= 3)
            p.drawLine(screen.last(), screen.first());
    }
    // Vertices: green, the last one red (Pro colours), dark outline.
    for (int i = 0; i < m_vertices.size(); ++i) {
        const QPointF s = w2s.map(m_vertices[i]);
        const bool last = i == m_vertices.size() - 1;
        p.setPen(QPen(QColor(QStringLiteral("#0A1424")), 1.1));
        p.setBrush(last ? QColor(QStringLiteral("#E5484D")) : QColor(QStringLiteral("#54A207")));
        p.drawRect(QRectF(s - QPointF(4, 4), QSizeF(8, 8)));
    }
    p.restore();
}

} // namespace cartova
