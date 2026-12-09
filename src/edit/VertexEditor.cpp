#include "edit/VertexEditor.h"

#include "data/VectorLayer.h"
#include "map/MapDocument.h"

#include <QLineF>
#include <QPainter>

#include <cmath>

namespace cartova {

namespace {
double distToSegment(const QPointF &p, const QPointF &a, const QPointF &b, QPointF *closest)
{
    const QPointF ab = b - a;
    const double len2 = ab.x() * ab.x() + ab.y() * ab.y();
    double t = len2 > 0 ? ((p.x() - a.x()) * ab.x() + (p.y() - a.y()) * ab.y()) / len2 : 0;
    t = std::clamp(t, 0.0, 1.0);
    const QPointF c = a + t * ab;
    if (closest)
        *closest = c;
    return std::hypot(p.x() - c.x(), p.y() - c.y());
}
} // namespace

VertexEditor::VertexEditor(MapDocument *doc, QObject *parent) : QObject(parent), m_doc(doc) {}

bool VertexEditor::pickFeature(const QPointF &map, double tol)
{
    const QRectF box(map - QPointF(tol, tol), QSizeF(2 * tol, 2 * tol));
    for (const MapLayerPtr &l : m_doc->layers()) {
        auto vl = std::dynamic_pointer_cast<VectorLayer>(l);
        if (!vl || !vl->isEditable() || !vl->drawn() || !vl->selectable)
            continue;
        const QVector<int> hits = vl->featuresIntersecting(box);
        if (hits.isEmpty())
            continue;
        m_layer = vl;
        m_index = hits.last(); // top-most drawn
        m_polygon = vl->isPolygon(m_index);
        m_parts = vl->parts(m_index);
        m_points = vl->points(m_index);
        m_selPart = m_selVertex = -1;
        m_modified = false;
        Q_EMIT message(tr("Editing vertices of feature %1 in %2. Drag to move, Ctrl+click to add, Delete to "
                          "remove, F2 to finish, Esc to cancel.")
                           .arg(vl->fid(m_index))
                           .arg(vl->name));
        Q_EMIT changed();
        return true;
    }
    return false;
}

bool VertexEditor::hitVertex(const QPointF &map, double tol, int &part, int &vertex) const
{
    double best = tol;
    bool found = false;
    for (int p = 0; p < m_parts.size(); ++p) {
        for (int v = 0; v < m_parts[p].size(); ++v) {
            const double d = std::hypot(map.x() - m_parts[p][v].x(), map.y() - m_parts[p][v].y());
            if (d <= best) {
                best = d;
                part = p;
                vertex = v;
                found = true;
            }
        }
    }
    for (int v = 0; v < m_points.size(); ++v) {
        const double d = std::hypot(map.x() - m_points[v].x(), map.y() - m_points[v].y());
        if (d <= best) {
            best = d;
            part = -2; // points
            vertex = v;
            found = true;
        }
    }
    return found;
}

bool VertexEditor::hitSegment(const QPointF &map, double tol, int &part, int &after, QPointF &onSegment) const
{
    double best = tol;
    bool found = false;
    for (int p = 0; p < m_parts.size(); ++p) {
        for (int v = 0; v + 1 < m_parts[p].size(); ++v) {
            QPointF c;
            const double d = distToSegment(map, m_parts[p][v], m_parts[p][v + 1], &c);
            if (d <= best) {
                best = d;
                part = p;
                after = v;
                onSegment = c;
                found = true;
            }
        }
    }
    return found;
}

void VertexEditor::press(const QPointF &map, double tol, Qt::KeyboardModifiers mods, Qt::MouseButton button)
{
    if (!isEditing()) {
        if (!pickFeature(map, tol))
            Q_EMIT message(tr("Click a feature of an editable layer."));
        return;
    }
    int part = -1, vertex = -1;
    m_tolerance = tol;
    if (hitVertex(map, tol, part, vertex)) {
        m_selPart = part;
        m_selVertex = vertex;
        if (button == Qt::RightButton || m_mode == Mode::Delete) {
            deleteSelectedVertex();
            return;
        }
        m_dragging = true;
        beginDrag(m_selPart == -2 ? m_points[vertex] : m_parts[part][vertex], {{part, vertex}});
        Q_EMIT changed();
        return;
    }
    int after = -1;
    QPointF onSeg;
    if (((mods & Qt::ControlModifier) || m_mode == Mode::Add) && hitSegment(map, tol, part, after, onSeg)) {
        m_parts[part].insert(after + 1, onSeg);
        m_selPart = part;
        m_selVertex = after + 1;
        m_modified = true;
        m_dragging = true;
        beginDrag(onSeg, {{part, after + 1}});
        Q_EMIT changed();
        return;
    }
    // Pro: dragging a segment moves the whole edge (both of its vertices).
    if (button == Qt::LeftButton && hitSegment(map, tol, part, after, onSeg)) {
        m_selPart = part;
        m_selVertex = after;
        m_dragging = true;
        beginDrag(onSeg, {{part, after}, {part, after + 1}});
        Q_EMIT changed();
        return;
    }
    // Clicked elsewhere: finish this feature and try to pick another one.
    finish();
    pickFeature(map, tol);
}

void VertexEditor::move(const QPointF &map)
{
    if (!m_dragging || m_movers.isEmpty())
        return;
    applyDrag(map);
}

void VertexEditor::release()
{
    m_dragging = false;
}

// Records what moves: the dragged vertices of this feature and, with map topology on, every
// coincident vertex of other visible editable features (shared boundaries).
void VertexEditor::beginDrag(const QPointF &grab, const QVector<QPair<int, int>> &movers)
{
    m_grab = grab;
    m_movers = movers;
    m_moverOrigin.clear();
    for (const auto &mv : movers)
        m_moverOrigin << (mv.first == -2 ? m_points[mv.second] : m_parts[mv.first][mv.second]);
    if (!m_topology)
        return;
    auto self = m_layer.lock();
    const double eps = std::max(m_tolerance * 1e-3, 1e-9);
    auto same = [eps](const QPointF &a, const QPointF &b) { return std::abs(a.x() - b.x()) <= eps && std::abs(a.y() - b.y()) <= eps; };
    QRectF box;
    for (const QPointF &o : std::as_const(m_moverOrigin))
        box = box.isNull() ? QRectF(o - QPointF(eps, eps), QSizeF(2 * eps, 2 * eps)) : box.united(QRectF(o - QPointF(eps, eps), QSizeF(2 * eps, 2 * eps)));
    for (const MapLayerPtr &l : m_doc->layers()) {
        auto vl = std::dynamic_pointer_cast<VectorLayer>(l);
        if (!vl || !vl->drawn() || !vl->isEditable())
            continue;
        for (int i : vl->featuresIntersecting(box)) {
            if (vl == self && i == m_index)
                continue;
            SharedFeature sf;
            sf.layer = vl;
            sf.index = i;
            sf.polygon = vl->isPolygon(i);
            sf.parts = vl->parts(i);
            sf.points = vl->points(i);
            for (int p = 0; p < sf.parts.size(); ++p)
                for (int v = 0; v < sf.parts[p].size(); ++v)
                    for (int k = 0; k < m_moverOrigin.size(); ++k)
                        if (same(sf.parts[p][v], m_moverOrigin[k]))
                            sf.links.append({{p, v}, k});
            for (int v = 0; v < sf.points.size(); ++v)
                for (int k = 0; k < m_moverOrigin.size(); ++k)
                    if (same(sf.points[v], m_moverOrigin[k]))
                        sf.links.append({{-2, v}, k});
            if (!sf.links.isEmpty())
                m_shared.append(sf);
        }
    }
    if (!m_shared.isEmpty())
        Q_EMIT message(tr("Map topology: %n shared feature(s) move with this edit.", nullptr, int(m_shared.size())));
}

void VertexEditor::applyDrag(const QPointF &map)
{
    const QPointF delta = map - m_grab;
    auto setVertex = [](QVector<QVector<QPointF>> &parts, QVector<QPointF> &points, bool polygon, int p, int v, const QPointF &to) {
        if (p == -2) {
            points[v] = to;
            return;
        }
        QVector<QPointF> &ring = parts[p];
        ring[v] = to;
        if (polygon && ring.size() > 1) { // keep rings closed
            if (v == 0)
                ring.last() = to;
            else if (v == ring.size() - 1)
                ring.first() = to;
        }
    };
    for (int k = 0; k < m_movers.size(); ++k)
        setVertex(m_parts, m_points, m_polygon, m_movers[k].first, m_movers[k].second, m_moverOrigin[k] + delta);
    for (SharedFeature &sf : m_shared)
        for (const auto &ln : std::as_const(sf.links))
            setVertex(sf.parts, sf.points, sf.polygon, ln.first.first, ln.first.second, m_moverOrigin[ln.second] + delta);
    m_modified = true;
    Q_EMIT changed();
}

bool VertexEditor::selectFeature(const std::shared_ptr<VectorLayer> &layer, int index)
{
    cancel();
    if (!layer || index < 0 || index >= layer->featureCount() || !layer->isEditable())
        return false;
    m_layer = layer;
    m_index = index;
    m_polygon = layer->isPolygon(index);
    m_parts = layer->parts(index);
    m_points = layer->points(index);
    m_modified = false;
    return true;
}

void VertexEditor::dragVertex(int part, int vertex, const QPointF &target, bool edge)
{
    if (!isEditing())
        return;
    QVector<QPair<int, int>> movers{{part, vertex}};
    if (edge)
        movers.append({part, vertex + 1});
    const QPointF grab = part == -2 ? m_points[vertex] : m_parts[part][vertex];
    beginDrag(grab, movers);
    applyDrag(target);
}

void VertexEditor::deleteSelectedVertex()
{
    if (m_selVertex < 0)
        return;
    if (m_selPart == -2) {
        if (m_points.size() <= 1) {
            Q_EMIT message(tr("A point needs at least one vertex — use Delete on the feature instead."));
            return;
        }
        m_points.removeAt(m_selVertex);
    } else {
        QVector<QPointF> &ring = m_parts[m_selPart];
        const int minimum = m_polygon ? 4 : 2; // closed triangle / two-point line
        if (ring.size() <= minimum) {
            Q_EMIT message(tr("Cannot remove more vertices from this part."));
            return;
        }
        const bool endpoint = m_polygon && (m_selVertex == 0 || m_selVertex == ring.size() - 1);
        ring.removeAt(m_selVertex);
        if (endpoint) { // re-close the ring
            if (m_selVertex == 0)
                ring.last() = ring.first();
            else
                ring.first() = ring.last();
        }
    }
    m_selVertex = -1;
    m_modified = true;
    Q_EMIT changed();
}

bool VertexEditor::key(int key)
{
    if (!isEditing())
        return false;
    switch (key) {
    case Qt::Key_Delete:
    case Qt::Key_Backspace: deleteSelectedVertex(); return true;
    case Qt::Key_F2:
    case Qt::Key_Return:
    case Qt::Key_Enter: finish(); return true;
    case Qt::Key_Escape: cancel(); return true;
    default: return false;
    }
}

void VertexEditor::cancel()
{
    m_layer.reset();
    m_index = -1;
    m_parts.clear();
    m_points.clear();
    m_dragging = false;
    m_movers.clear();
    m_shared.clear();
    Q_EMIT changed();
}

void VertexEditor::finish()
{
    auto layer = m_layer.lock();
    if (layer && m_modified) {
        // The edited feature and every shared-boundary neighbour: one undoable operation.
        const bool batch = !m_shared.isEmpty();
        if (batch)
            Q_EMIT batchStarted(tr("Edit Vertices (map topology)"));
        Q_EMIT geometryEdited(layer, m_index, m_parts, m_points, m_polygon);
        for (const SharedFeature &sf : std::as_const(m_shared))
            if (auto sl = sf.layer.lock())
                Q_EMIT geometryEdited(sl, sf.index, sf.parts, sf.points, sf.polygon);
        if (batch)
            Q_EMIT batchFinished();
    }
    cancel();
}

void VertexEditor::paint(QPainter &p, const QTransform &w2s) const
{
    if (!isEditing())
        return;
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(QColor(0, 160, 255), 2));
    p.setBrush(Qt::NoBrush);
    for (const QVector<QPointF> &part : m_parts) {
        QPolygonF poly;
        for (const QPointF &pt : part)
            poly << w2s.map(pt);
        p.drawPolyline(poly);
    }
    auto drawVertex = [&](const QPointF &pt, bool selected, bool first) {
        p.setPen(QPen(Qt::black, 1));
        p.setBrush(selected ? QColor(0, 200, 255) : first ? QColor(0, 170, 0) : QColor(Qt::white));
        p.drawRect(QRectF(w2s.map(pt) - QPointF(4, 4), QSizeF(8, 8)));
    };
    for (int pi = 0; pi < m_parts.size(); ++pi)
        for (int v = 0; v < m_parts[pi].size(); ++v)
            drawVertex(m_parts[pi][v], pi == m_selPart && v == m_selVertex, v == 0);
    for (int v = 0; v < m_points.size(); ++v)
        drawVertex(m_points[v], m_selPart == -2 && v == m_selVertex, false);
    // Shared-boundary neighbours being reshaped with this edit (dashed, Pro-like preview).
    p.setPen(QPen(QColor(255, 120, 0), 1.5, Qt::DashLine));
    p.setBrush(Qt::NoBrush);
    for (const SharedFeature &sf : m_shared)
        for (const QVector<QPointF> &part : sf.parts) {
            QPolygonF poly;
            for (const QPointF &pt : part)
                poly << w2s.map(pt);
            p.drawPolyline(poly);
        }
    p.restore();
}

} // namespace cartova
