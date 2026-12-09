#include "edit/Tracer.h"

#include "data/VectorLayer.h"
#include "map/MapDocument.h"

#include <QPainter>
#include <QSet>
#include <QTransform>

#include <algorithm>
#include <cmath>
#include <queue>

#include <QElapsedTimer>

namespace cartova {

namespace {
double dist(const QPointF &a, const QPointF &b) { return std::hypot(b.x() - a.x(), b.y() - a.y()); }

// Parameter of the proper crossing of segments ab and cd (on ab), or -1.
bool crossing(const QPointF &a, const QPointF &b, const QPointF &c, const QPointF &d, double *ta, double *tc)
{
    const QPointF r = b - a, s = d - c;
    const double den = r.x() * s.y() - r.y() * s.x();
    if (std::abs(den) < 1e-18)
        return false;
    const QPointF q = c - a;
    const double t = (q.x() * s.y() - q.y() * s.x()) / den;
    const double u = (q.x() * r.y() - q.y() * r.x()) / den;
    if (t < -1e-9 || t > 1 + 1e-9 || u < -1e-9 || u > 1 + 1e-9)
        return false;
    *ta = std::clamp(t, 0.0, 1.0);
    *tc = std::clamp(u, 0.0, 1.0);
    return true;
}
constexpr int kMaxSegments = 80000;

// Liang-Barsky: the part of segment ab inside r. A long edge (a parcel side of kilometres) seen
// while zoomed in would otherwise cover billions of grid cells and freeze the program.
bool clipToRect(QPointF &a, QPointF &b, const QRectF &r)
{
    double t0 = 0, t1 = 1;
    const double dx = b.x() - a.x(), dy = b.y() - a.y();
    const double p[4] = {-dx, dx, -dy, dy};
    const double q[4] = {a.x() - r.left(), r.right() - a.x(), a.y() - r.top(), r.bottom() - a.y()};
    for (int i = 0; i < 4; ++i) {
        if (p[i] == 0) {
            if (q[i] < 0)
                return false;
            continue;
        }
        const double t = q[i] / p[i];
        if (p[i] < 0)
            t0 = std::max(t0, t);
        else
            t1 = std::min(t1, t);
        if (t0 > t1)
            return false;
    }
    const QPointF a0 = a;
    if (t1 < 1)
        b = a0 + t1 * QPointF(dx, dy);
    if (t0 > 0)
        a = a0 + t0 * QPointF(dx, dy);
    return true;
}
} // namespace

void Tracer::build(const QRectF &area)
{
    m_area = area;
    // 1. Segments of every visible, snappable vector layer in the area.
    QVector<QPair<QPointF, QPointF>> segs;
    for (const MapLayerPtr &l : m_doc->layers()) {
        auto vl = std::dynamic_pointer_cast<VectorLayer>(l);
        if (!vl || !vl->drawn() || !vl->snappable)
            continue;
        for (int i : vl->featuresIntersecting(area)) {
            if (vl->isDeleted(i))
                continue;
            for (const QVector<QPointF> &part : vl->parts(i))
                for (int k = 0; k + 1 < part.size() && segs.size() < kMaxSegments; ++k) {
                    QPointF a = part[k], b = part[k + 1];
                    if (a != b && clipToRect(a, b, area) && a != b)
                        segs.append({a, b});
                }
        }
    }
    // 2. Split segments where they cross or touch another (so the trace can turn there).
    // The grid is sized to the data (dense SDE layers: thousands of segments in a few screens) and
    // each segment is entered only in the cells it passes through, so no cell holds too many.
    QElapsedTimer budget;
    budget.start();
    const int n = std::clamp(int(std::sqrt(double(segs.size())) * 1.5), 96, 1024);
    const double cell = std::max(area.width(), area.height()) / n;
    m_cell = cell > 0 ? cell : 1;
    QHash<quint64, QVector<int>> segGrid;
    for (int i = 0; i < segs.size(); ++i)
        for (const quint64 key : cellsAlong(segs[i].first, segs[i].second))
            segGrid[key].append(i);
    QVector<QVector<double>> cuts(segs.size(), QVector<double>{0.0, 1.0});
    bool complete = true;
    for (auto it = segGrid.cbegin(); it != segGrid.cend() && complete; ++it) {
        const QVector<int> &list = it.value();
        for (int a = 0; a < list.size(); ++a) {
            for (int b = a + 1; b < list.size(); ++b) {
                const int i = list[a], j = list[b];
                double ti, tj;
                if (!crossing(segs[i].first, segs[i].second, segs[j].first, segs[j].second, &ti, &tj))
                    continue;
                // Count each crossing once: in the cell that contains it.
                const QPointF x = segs[i].first + ti * (segs[i].second - segs[i].first);
                if (cellKeyOf(x) != it.key())
                    continue;
                cuts[i] << ti;
                cuts[j] << tj;
            }
            if ((a & 63) == 0 && budget.elapsed() > 1500) {
                complete = false; // very dense area: trace along shared vertices only, never freeze
                break;
            }
        }
    }
    // 3. Nodes (merged when they coincide) and edges between consecutive cut points.
    const double quantum = std::max(m_tol * 1e-3, 1e-9);
    QHash<QPair<qint64, qint64>, int> nodeIndex;
    auto nodeOf = [&](const QPointF &p, bool vertex) {
        const QPair<qint64, qint64> k(qint64(std::llround(p.x() / quantum)), qint64(std::llround(p.y() / quantum)));
        auto f = nodeIndex.constFind(k);
        if (f != nodeIndex.cend()) {
            if (vertex)
                m_vertexNode[f.value()] = true;
            return f.value();
        }
        const int n = int(m_nodes.size());
        m_nodes.append(p);
        m_vertexNode.append(vertex);
        m_adj.append(QVector<QPair<int, double>>());
        nodeIndex.insert(k, n);
        return n;
    };
    for (int i = 0; i < segs.size(); ++i) {
        QVector<double> &ts = cuts[i];
        std::sort(ts.begin(), ts.end());
        const QPointF a = segs[i].first, ab = segs[i].second - segs[i].first;
        int prev = nodeOf(a, true);
        for (int k = 1; k < ts.size(); ++k) {
            if (ts[k] - ts[k - 1] < 1e-12)
                continue;
            const int n = nodeOf(a + ts[k] * ab, ts[k] >= 1.0);
            if (n == prev)
                continue;
            const double len = dist(m_nodes[prev], m_nodes[n]);
            m_adj[prev].append({n, len});
            m_adj[n].append({prev, len});
            m_edges.append({prev, n});
            prev = n;
        }
    }
    // 4. Grid of edges for "nearest edge to the pointer".
    for (int e = 0; e < m_edges.size(); ++e)
        for (const quint64 key : cellsAlong(m_nodes[m_edges[e].u], m_nodes[m_edges[e].v]))
            m_grid[key].append(e);
}

quint64 Tracer::cellKeyOf(const QPointF &p) const
{
    const int cx = int(std::floor((p.x() - m_area.left()) / m_cell)), cy = int(std::floor((p.y() - m_area.top()) / m_cell));
    return (quint64(quint32(cx)) << 32) | quint32(cy);
}

QVector<quint64> Tracer::cellsAlong(const QPointF &a, const QPointF &b) const
{
    // The cells a segment passes through (and their touching neighbours along the way), found by
    // walking it in quarter-cell steps: a diagonal edge no longer fills its whole bounding box.
    QVector<quint64> out;
    const double len = std::hypot(b.x() - a.x(), b.y() - a.y());
    const int steps = std::max(1, int(std::ceil(len / (m_cell * 0.25))));
    quint64 last = ~quint64(0);
    for (int k = 0; k <= steps; ++k) {
        const quint64 key = cellKeyOf(a + (b - a) * (double(k) / steps));
        if (key != last && !out.contains(key))
            out.append(key);
        last = key;
    }
    return out;
}

Tracer::Hit Tracer::nearest(const QPointF &p, double maxDist) const
{
    Hit best, bestVertex;
    const int r = std::max(1, int(std::ceil(maxDist / m_cell)));
    const int cx = int(std::floor((p.x() - m_area.left()) / m_cell)), cy = int(std::floor((p.y() - m_area.top()) / m_cell));
    QSet<int> seen;
    for (int x = cx - r; x <= cx + r; ++x)
        for (int y = cy - r; y <= cy + r; ++y) {
            const auto it = m_grid.constFind((quint64(quint32(x)) << 32) | quint32(y));
            if (it == m_grid.cend())
                continue;
            for (int e : *it) {
                if (seen.contains(e))
                    continue;
                seen.insert(e);
                const QPointF a = m_nodes[m_edges[e].u], b = m_nodes[m_edges[e].v], ab = b - a;
                const double len2 = ab.x() * ab.x() + ab.y() * ab.y();
                const double t = len2 > 0 ? std::clamp(((p.x() - a.x()) * ab.x() + (p.y() - a.y()) * ab.y()) / len2, 0.0, 1.0) : 0;
                const QPointF c = a + t * ab;
                const double d = dist(p, c);
                if (d <= maxDist && d < best.dist)
                    best = {e, t, c, d};
                // A data vertex near the pointer wins (Pro snaps the trace to vertices).
                for (const int node : {m_edges[e].u, m_edges[e].v}) {
                    const double dv = dist(p, m_nodes[node]);
                    if (m_vertexNode[node] && dv <= std::min(maxDist, m_tol) && dv < bestVertex.dist)
                        bestVertex = {e, node == m_edges[e].u ? 0.0 : 1.0, m_nodes[node], dv};
                }
            }
        }
    return bestVertex.edge >= 0 ? bestVertex : best;
}

QVector<QPointF> Tracer::shortestPath(const Hit &from, const Hit &to) const
{
    if (from.edge < 0 || to.edge < 0)
        return {};
    if (from.edge == to.edge) // along the same edge
        return {from.point, to.point};
    // Dijkstra from the start point (virtual node -1) to the end point (virtual node -2).
    const int n = int(m_nodes.size());
    QVector<double> best(n, 1e300);
    QVector<int> prev(n, -1);
    using Item = std::pair<double, int>;
    std::priority_queue<Item, std::vector<Item>, std::greater<Item>> q;
    const Edge &fe = m_edges[from.edge];
    for (int node : {fe.u, fe.v}) {
        const double d = dist(from.point, m_nodes[node]);
        if (d < best[node]) {
            best[node] = d;
            prev[node] = -1;
            q.push({d + dist(m_nodes[node], to.point), node});
        }
    }
    const Edge &te = m_edges[to.edge];
    double bestEnd = 1e300;
    int endVia = -1;
    while (!q.empty()) {
        const auto [f, u] = q.top();
        q.pop();
        const double d = best[u];
        if (f > d + dist(m_nodes[u], to.point) + 1e-9 || d >= bestEnd)
            continue; // stale entry
        if (f >= bestEnd)
            break; // A*: nothing left can beat the route found
        if (u == te.u || u == te.v) {
            const double total = d + dist(m_nodes[u], to.point);
            if (total < bestEnd) {
                bestEnd = total;
                endVia = u;
            }
        }
        for (const auto &[v, w] : m_adj[u])
            if (d + w < best[v]) {
                best[v] = d + w;
                prev[v] = u;
                q.push({d + w + dist(m_nodes[v], to.point), v}); // A*: straight-line distance to the end
            }
    }
    if (endVia < 0)
        return {}; // not connected
    QVector<QPointF> path{to.point};
    QVector<bool> keep{true};
    for (int v = endVia; v >= 0; v = prev[v]) {
        path.prepend(m_nodes[v]);
        keep.prepend(m_vertexNode[v]);
    }
    path.prepend(from.point);
    keep.prepend(true);
    // A crossing in the middle of a straight run adds no vertex (Pro keeps the data's vertices only).
    for (int i = int(path.size()) - 2; i >= 1; --i) {
        if (keep[i])
            continue;
        const QPointF u = path[i] - path[i - 1], w = path[i + 1] - path[i];
        const double crossZ = u.x() * w.y() - u.y() * w.x();
        if (std::abs(crossZ) <= 1e-9 * (std::hypot(u.x(), u.y()) * std::hypot(w.x(), w.y()) + 1e-30)) {
            path.remove(i);
            keep.remove(i);
        }
    }
    // Drop repeated points (start / end on a node).
    QVector<QPointF> out;
    for (const QPointF &p : path)
        if (out.isEmpty() || dist(out.last(), p) > 1e-12)
            out.append(p);
    return out;
}

bool Tracer::begin(const QPointF &map, double tol)
{
    cancel();
    m_tol = tol;
    // The network around the start: a few screens in every direction (tol is ~8 pixels).
    const double r = tol * 250; // ~2000 px: more than a screen each way
    build(QRectF(map - QPointF(r, r), QSizeF(2 * r, 2 * r)));
    m_start = nearest(map, tol);
    if (m_start.edge < 0) {
        cancel();
        return false;
    }
    m_tracing = true;
    m_anchor = m_start;
    m_committed = {m_start.point};
    m_path = {m_start.point};
    return true;
}

void Tracer::update(const QPointF &map)
{
    if (!m_tracing)
        return;
    // The edge under (or nearest to) the pointer, on any layer; keep the last path when far away.
    const Hit end = nearest(map, m_tol * 3);
    if (end.edge < 0)
        return;
    // Moving back over the trace takes it back to that point.
    if (m_committed.size() >= 2) {
        int bestSeg = -1;
        double bestD = 1e300;
        QPointF bestQ;
        for (int i = 0; i + 1 < m_committed.size(); ++i) {
            const QPointF a = m_committed[i], ab = m_committed[i + 1] - a;
            const double len2 = ab.x() * ab.x() + ab.y() * ab.y();
            const double t = len2 > 0 ? std::clamp(((map.x() - a.x()) * ab.x() + (map.y() - a.y()) * ab.y()) / len2, 0.0, 1.0) : 0;
            const QPointF q = a + t * ab;
            const double d = dist(map, q);
            if (d < bestD) {
                bestD = d;
                bestSeg = i;
                bestQ = q;
            }
        }
        if (bestSeg >= 0 && bestD <= m_tol * 1.5 && dist(bestQ, m_committed.last()) > m_tol) {
            m_committed.resize(bestSeg + 1);
            if (dist(m_committed.last(), bestQ) > 1e-12)
                m_committed.append(bestQ);
            const Hit h = nearest(bestQ, m_tol * 0.05 + 1e-9);
            m_anchor = h.edge >= 0 ? h : m_start;
            if (h.edge < 0)
                m_committed = {m_start.point};
            m_path = m_committed;
            return;
        }
    }
    QVector<QPointF> leg = shortestPath(m_anchor, end);
    if (leg.isEmpty())
        return;
    // The pointer passed one or more junctions: keep that part of the route.
    if (leg.size() >= 3) {
        const QPointF junction = leg[leg.size() - 2];
        const Hit h = nearest(junction, m_tol * 0.05 + 1e-9);
        if (h.edge >= 0) {
            for (int i = 1; i < leg.size() - 1; ++i) {
                if (dist(m_committed.last(), leg[i]) <= 1e-12)
                    continue;
                // Going back the way it came cancels that step (no back-and-forth in the sketch).
                if (m_committed.size() >= 2 && dist(m_committed[m_committed.size() - 2], leg[i]) <= 1e-12)
                    m_committed.removeLast();
                else
                    m_committed.append(leg[i]);
            }
            m_anchor = h;
            m_anchor.point = junction;
            leg = {junction, leg.last()};
        }
    }
    m_path = m_committed;
    for (int i = 1; i < leg.size(); ++i)
        if (dist(m_path.last(), leg[i]) > 1e-12)
            m_path.append(leg[i]);
}

void Tracer::paint(QPainter &p, const QTransform &w2s) const
{
    if (!m_tracing)
        return;
    QPolygonF poly;
    for (const QPointF &pt : m_path)
        poly << w2s.map(pt);
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(QColor(255, 140, 0), 3));
    p.drawPolyline(poly);
    p.setBrush(QColor(255, 140, 0));
    if (!poly.isEmpty())
        p.drawEllipse(poly.first(), 3.5, 3.5);
    p.restore();
}

} // namespace cartova
