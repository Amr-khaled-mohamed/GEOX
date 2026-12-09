#pragma once

#include <QObject>
#include <QPointF>
#include <QTransform>
#include <QVector>
#include <memory>

class QPainter;

namespace cartova {

class MapDocument;
class VectorLayer;

// Edit Vertices tool (Pro: Modify ▸ Edit Vertices).
// Click a feature of an editable layer to show its vertices, then:
//   drag a vertex            -> move it
//   Ctrl+click on a segment  -> insert a vertex
//   click a vertex + Delete  -> delete it (or right-click)
//   drag a segment           -> move the edge (both of its vertices)
//   F2 / Enter               -> finish (apply), Esc -> cancel
// Map topology (Pro: Edit ▸ Map Topology): vertices of other editable features that coincide with
// the moved vertices move with them, so shared boundaries stay shared (no gaps / overlaps).
// The finished geometry is applied as one undoable operation (geometryEdited).
class VertexEditor : public QObject {
    Q_OBJECT
public:
    VertexEditor(MapDocument *doc, QObject *parent = nullptr);

    bool isEditing() const { return static_cast<bool>(m_layer.lock()); }
    enum class Mode { Select, Add, Delete };
    void setMode(Mode m) { m_mode = m; }
    Mode mode() const { return m_mode; }
    void press(const QPointF &map, double tolerance, Qt::KeyboardModifiers mods, Qt::MouseButton button);
    void move(const QPointF &map);
    void release();
    bool key(int key); // returns true when handled
    void paint(QPainter &p, const QTransform &w2s) const;
    void cancel();
    void finish();
    bool topologyEnabled() const { return m_topology; }
    void setTopologyEnabled(bool on) { m_topology = on; }
    // Programmatic drag (tests and tools): moves vertex (part, vertex) — or the edge starting at it
    // when `edge` — to `target`, with shared-boundary handling.
    bool selectFeature(const std::shared_ptr<VectorLayer> &layer, int index);
    void dragVertex(int part, int vertex, const QPointF &target, bool edge = false);

Q_SIGNALS:
    void changed();
    void geometryEdited(const std::shared_ptr<cartova::VectorLayer> &layer, int index,
                        const QVector<QVector<QPointF>> &parts, const QVector<QPointF> &points, bool polygon);
    // Several geometryEdited signals that form one operation (one undo step).
    void batchStarted(const QString &label);
    void batchFinished();
    void message(const QString &text);

private:
    bool pickFeature(const QPointF &map, double tolerance);
    bool hitVertex(const QPointF &map, double tolerance, int &part, int &vertex) const;
    bool hitSegment(const QPointF &map, double tolerance, int &part, int &after, QPointF &onSegment) const;
    void deleteSelectedVertex();
    void beginDrag(const QPointF &grab, const QVector<QPair<int, int>> &movers);
    void applyDrag(const QPointF &map);

    // One coincident vertex of another feature, moved together with dragged vertex `k`.
    struct SharedFeature {
        std::weak_ptr<VectorLayer> layer;
        int index = -1;
        bool polygon = false;
        QVector<QVector<QPointF>> parts;
        QVector<QPointF> points;
        QVector<QPair<QPair<int, int>, int>> links; // (part, vertex) -> dragged k
    };
    QVector<QPair<int, int>> m_movers; // dragged (part, vertex) of the edited feature
    QVector<QPointF> m_moverOrigin;
    QPointF m_grab;
    QVector<SharedFeature> m_shared;
    bool m_topology = true;
    Mode m_mode = Mode::Select;
    double m_tolerance = 0;

    MapDocument *m_doc;
    std::weak_ptr<VectorLayer> m_layer;
    int m_index = -1;
    bool m_polygon = false;
    QVector<QVector<QPointF>> m_parts; // rings / lines (polygon rings closed: last == first)
    QVector<QPointF> m_points;          // point / multipoint geometry
    int m_selPart = -1, m_selVertex = -1;
    bool m_dragging = false;
    bool m_modified = false;
};

} // namespace cartova
