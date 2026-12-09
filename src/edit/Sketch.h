#pragma once

#include <QObject>
#include <QPointF>
#include <QVector>

class QPainter;
class QTransform;

namespace cartova {

// The geometry being drawn by a construction tool (Pro: the "sketch").
// Coordinates are in the map CRS. Vertices can be added, the last one removed (Backspace /
// Ctrl+Z while sketching) and the sketch finished (F2 / double-click) or cancelled (Esc).
class Sketch : public QObject {
    Q_OBJECT
public:
    enum class Type { Point, Multipoint, Line, Polygon };
    // Construction tools (Pro's Create Features pane).
    enum class Tool { Point, Multipoint, Line, Polygon, Rectangle, Circle, Freehand };

    explicit Sketch(QObject *parent = nullptr) : QObject(parent) {}

    Type type() const { return m_type; }
    Tool tool() const { return m_tool; }
    void start(Tool tool);
    bool isActive() const { return m_active; }

    const QVector<QPointF> &vertices() const { return m_vertices; }
    void addVertex(const QPointF &p);
    void addVertices(const QVector<QPointF> &points); // traced section (no auto-finish)
    void setHover(const QPointF &p) { m_hover = p; m_hasHover = true; }
    void clearHover() { m_hasHover = false; }
    bool removeLastVertex(); // undo of the sketch (Ctrl+Z while drawing)
    bool redoVertex();       // Ctrl+Y while drawing: put back the last removed vertex
    bool canRedoVertex() const { return m_active && !m_redoVertices.isEmpty(); }
    void cancel();
    // Returns false when the sketch is not valid yet (e.g. a line with one vertex).
    bool canFinish() const;
    // Finished geometry vertices (rectangle / circle expanded, polygon closed).
    QVector<QPointF> result() const;
    void finish();
    // Multipart (Pro F4 Finish Part): the current part is kept and a new part starts.
    bool finishPart();
    const QVector<QVector<QPointF>> &parts() const { return m_parts; }
    // All parts of the sketch that just finished (for multipart features); valid in finished().
    const QVector<QVector<QPointF>> &finishedParts() const { return m_finishedParts; }

    // Length / area preview for the status bar, in map units.
    double length() const;
    double area() const;

    void paint(QPainter &p, const QTransform &worldToScreen, const QColor &color) const;

Q_SIGNALS:
    void changed();
    void finished(const QVector<QPointF> &vertices, cartova::Sketch::Type type);
    void cancelled();

private:
    QVector<QPointF> previewVertices() const;

    Tool m_tool = Tool::Line;
    Type m_type = Type::Line;
    bool m_active = false;
    QVector<QPointF> m_vertices;
    QVector<QPointF> m_redoVertices;
    QVector<QVector<QPointF>> m_parts, m_finishedParts;
    QPointF m_hover;
    bool m_hasHover = false;
};

} // namespace cartova
