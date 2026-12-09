#pragma once

#include <QHash>
#include <QPointF>
#include <QRectF>
#include <QVector>

class QPainter;
class QTransform;

namespace cartova {

class MapDocument;

// Trace (Pro: Edit ▸ Trace) for construction tools. Click on an existing edge, move the pointer,
// click again: the sketch receives the traced vertices. Like ArcGIS Pro, the trace follows the
// edges of ALL visible, snappable layers near the pointer, crossing from one feature (or layer) to
// another where they share a vertex or where their edges cross. The trace follows the way the
// pointer moves: each junction the pointer passes is kept, so the route is the one drawn with the
// mouse (not a jump to whatever path is shortest); moving back along the trace takes it back.
class Tracer {
public:
    explicit Tracer(MapDocument *doc) : m_doc(doc) {}

    bool isEnabled() const { return m_enabled; }
    void setEnabled(bool on)
    {
        m_enabled = on;
        cancel();
    }
    bool isTracing() const { return m_tracing; }

    // Starts tracing at the edge nearest `map` (within `tol` map units). False if nothing is near.
    bool begin(const QPointF &map, double tol);
    void update(const QPointF &map);
    // The traced vertices from the start point to the current pointer projection.
    QVector<QPointF> path() const { return m_tracing ? m_path : QVector<QPointF>(); }
    void cancel()
    {
        m_tracing = false;
        m_path.clear();
        m_committed.clear();
        m_nodes.clear();
        m_vertexNode.clear();
        m_adj.clear();
        m_edges.clear();
        m_grid.clear();
    }
    void paint(QPainter &p, const QTransform &w2s) const;

private:
    struct Edge {
        int u, v;
    };
    struct Hit {
        int edge = -1;
        double t = 0;
        QPointF point;
        double dist = 1e300;
    };
    void build(const QRectF &area);
    Hit nearest(const QPointF &p, double maxDist) const;
    QVector<QPointF> shortestPath(const Hit &from, const Hit &to) const;

    MapDocument *m_doc;
    bool m_enabled = false;
    bool m_tracing = false;
    double m_tol = 0;
    QVector<QPointF> m_nodes;
    QVector<bool> m_vertexNode; // true: a vertex of the data (false: only a crossing)
    QVector<QVector<QPair<int, double>>> m_adj; // node -> (node, length)
    QVector<Edge> m_edges;
    QRectF m_area;
    double m_cell = 1;
    QHash<quint64, QVector<int>> m_grid; // cell -> edges
    quint64 cellKeyOf(const QPointF &p) const;
    QVector<quint64> cellsAlong(const QPointF &a, const QPointF &b) const;
    Hit m_start;
    Hit m_anchor;                 // the last junction the pointer passed
    QVector<QPointF> m_committed; // the trace from the start to m_anchor
    QVector<QPointF> m_path;
};

} // namespace cartova
