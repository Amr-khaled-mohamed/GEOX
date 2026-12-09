#pragma once

#include <QImage>
#include <QPointF>
#include <QRectF>
#include <QVector>
#include <QTransform>
#include <QWidget>
#include <functional>

class QTimer;

namespace cartova {

class MapDocument;
class Sketch;
class SnapEngine;
class Tracer;
class VertexEditor;

// Interactive map canvas.
// Phase-3 scope: real navigation (pan, wheel zoom, extent history, scale),
// rendering a geographic graticule in WGS 84 degrees. Data layers are drawn
// once the GDAL data engine and the tiled renderer land (Phase 4–5).
class MapCanvas : public QWidget {
    Q_OBJECT
public:
    // Active map tool. The middle button always pans and the wheel always zooms.
    enum class Tool { Explore, Select, Identify, Sketch, MoveFeatures, Vertices, PickPoint, RotateFeatures };

    explicit MapCanvas(QWidget *parent = nullptr);

    Tool tool() const { return m_tool; }
    void setTool(Tool tool);
    // Pro's interactive selection shapes (Map tab > Select drop-down).
    // Polygon / Line: click vertices, double-click to finish. Lasso: drag a free shape.
    // Circle: drag from the centre. Trace: click an edge, follow it, click to finish.
    enum class SelectShape { Rectangle, Polygon, Lasso, Circle, Line, Trace };
    SelectShape selectShape() const { return m_selShape; }
    void setSelectShape(SelectShape shape);
    // Pro's Flash: the feature blinks a few times on the map (map units).
    void flash(const QVector<QVector<QPointF>> &parts, const QVector<QPointF> &points, bool polygon);

    void setDocument(MapDocument *doc);
    void setSketch(class Sketch *sketch);
    void setVertexEditor(class VertexEditor *editor);
    void setSnapEngine(class SnapEngine *snap);
    void setTracer(class Tracer *tracer) { m_tracer = tracer; }
    // Extra drawing on top of the map (e.g. georeference links); called with the world->screen transform.
    void setOverlay(std::function<void(QPainter &, const QTransform &)> overlay) { m_overlay = std::move(overlay); update(); }
    QTransform worldToScreen() const;
    void refresh(); // re-render all layers

    static QRectF worldLonLat() { return {QPointF(-180, -90), QPointF(180, 90)}; }

    // Map coordinate system. `newExtent` is the extent to show in the new CRS.
    void setCrs(const QString &crsId, const QRectF &newExtent);
    QString crs() const { return m_crsId; }
    bool isGeographic() const { return m_geographic; }

    QRectF extent() const;
    void setExtent(const QRectF &extent, bool recordHistory = true);

    double scaleDenominator() const;
    void setScaleDenominator(double denominator);

    void zoomBy(double factor);                        // around the view centre
    void zoomBy(double factor, const QPointF &screen); // around a screen point
    void panPixels(double dx, double dy);

    bool canGoPrevious() const { return m_historyIndex > 0; }
    bool canGoNext() const { return m_historyIndex >= 0 && m_historyIndex < m_history.size() - 1; }
    void previousExtent();
    void nextExtent();

    QPointF toMap(const QPointF &screen) const;
    QPointF toScreen(const QPointF &map) const;

Q_SIGNALS:
    void statusMessage(const QString &text);
    void copyFeaturesRequested();          // Ctrl+C on the map
    void pasteFeaturesRequested(bool special); // Ctrl+V / Ctrl+Shift+V
    void extentChanged(const QRectF &extent);
    void scaleChanged(double denominator);
    void cursorMoved(const QPointF &mapPoint);
    void cursorLeft();
    void historyChanged();
    void toolChanged(Tool tool);
    // Select tool: a dragged box, or a small box around a click. Modifiers pick the mode.
    void selectRequested(const QRectF &mapRect, Qt::KeyboardModifiers modifiers);
    // Select tool with a shape: an area (closed ring) or a line (Line / Trace), in map units.
    void selectShapeRequested(const QVector<QPointF> &mapPoints, bool area, Qt::KeyboardModifiers modifiers);
    // Identify tool: click position and a tolerance box around it.
    void identifyRequested(const QPointF &mapPoint, const QRectF &mapRect);
    void contextMenuRequested(const QPoint &globalPos, const QPointF &mapPoint);
    // Move tool: selected features dragged by `delta` map units.
    void moveRequested(const QPointF &delta);
    // Rotate tool: selected features turned by `degrees` (counter-clockwise) about their centre.
    void rotateRequested(double degrees);
    // PickPoint tool: a click on the map (snapped when snapping is on).
    void pointPicked(const QPointF &mapPoint);

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    void keyReleaseEvent(QKeyEvent *event) override;

public:
    // Segment type of the next sketch segment (Pro's construction toolbar).
    // Arc (Pro "Arc Segment"): a point on the arc, then its end.
    // EndpointArc (Pro "Endpoint Arc Segment"): the end point, then a point that sets the curve.
    // TangentArc (Pro "Tangent Curve Segment"): tangent to the previous segment; click the end.
    enum class Segment { Line, Arc, RightAngle, EndpointArc, TangentArc };
    void setSegment(Segment s);
    Segment segment() const { return m_segment; }
    // Points of the circular arc from `a` through `b` to `c` (excluding `a`), densified every ~4 degrees.
    static QVector<QPointF> arcPoints(const QPointF &a, const QPointF &b, const QPointF &c);
    // Arc from `a` to `c` leaving `a` in direction `tangent` (excluding `a`).
    static QVector<QPointF> tangentArcPoints(const QPointF &a, const QPointF &tangent, const QPointF &c);

private:
    Segment m_segment = Segment::Line;
    bool m_hasArcThrough = false;
    QPointF m_arcThrough;  // Arc: the point on the arc; EndpointArc: the end point
    QPointF m_pointer;     // last pointer position (map), for the arc previews
    bool m_hasPointer = false;
    QVector<QPointF> arcPreview() const; // the arc that the next click would make
    // Sketch constraints (Pro): the next vertex follows a fixed direction and / or distance.
    void showSketchMenu(const QPoint &global, const QPointF &map);
    bool sketchKey(QKeyEvent *event);
    QPointF constrained(const QPointF &p) const;
    void addSketchVertex(const QPointF &p);
    void askDirection();
    void askDistance();
    void askDirectionDistance();
    void askDeflection();
    void askAbsolute();
    void askDelta();
    void constrainToSegment(bool perpendicular);
    void squareAndFinish();
    bool m_hasDirection = false;
    double m_direction = 0;     // radians, polar (counter-clockwise from east)
    bool m_hasDistance = false;
    double m_distance = 0;

    void viewChanged();
    void scheduleHistory();
    void commitHistory();
    double clampUpp(double upp) const;
    double metersPerPixelFactor() const;
public:
    double unitsPerPixel() const { return m_upp; }
    double metersPerUnit() const { return m_metersPerUnit; }
private:
    void drawGraticule(QPainter &p);
    void renderCache();

    QString m_crsId = QStringLiteral("EPSG:4326");
    bool m_geographic = true;
    double m_metersPerUnit = 111319.490793;

    MapDocument *m_doc = nullptr;
    QImage m_cache;           // last rendered frame (graticule + layers)
    QPointF m_cacheCenter;
    double m_cacheUpp = 0;
    bool m_cacheValid = false;

    QPointF m_center{0, 20};
    double m_upp = 0.25; // map units (degrees) per screen pixel
    bool m_initialised = false;
    bool m_userNavigated = false;
    QRectF m_startExtent{QPointF(24.0, 21.5), QPointF(37.0, 32.0)}; // Egypt

    bool m_panning = false;
    QPointF m_lastMouse;
    Tool m_tool = Tool::Explore;
    bool m_rubber = false;
    QPointF m_rubberStart, m_rubberEnd;
    SelectShape m_selShape = SelectShape::Rectangle;
    QVector<QVector<QPointF>> m_flashParts;
    QVector<QPointF> m_flashPoints;
    bool m_flashPolygon = false;
    int m_flashTicks = 0; // odd: drawn
    class QTimer *m_flashTimer = nullptr;
    QVector<QPointF> m_selPts;  // map units: the shape being drawn
    bool m_selDrag = false;     // Lasso / Circle: button held
    bool m_selTracing = false;  // Trace: started on an edge
    void finishSelectShape(Qt::KeyboardModifiers mods);
    void cancelSelectShape();
    class Sketch *m_sketch = nullptr;
    class VertexEditor *m_vertexEditor = nullptr;
    class SnapEngine *m_snap = nullptr;
    class Tracer *m_tracer = nullptr;
    std::function<void(QPainter &, const QTransform &)> m_overlay;
    bool m_tempPan = false;       // C held: temporary Explore (Pro)
    Tool m_tempPanTool = Tool::Explore;
    bool m_snapSuspended = false; // Space held: temporary snapping off (Pro)
    bool m_hasSnap = false;
    QPointF m_snapPoint;
    int m_snapMode = 0;
    QString m_snapLabel;
    QPointF snapped(const QPointF &screen); // map point, snapped when an edit tool is active
    bool m_freehandDown = false;
    bool m_moving = false;
    // Rotate tool: dragging around the selection centre.
    bool m_rotating = false;
    QPointF m_rotCenter;      // map units
    double m_rotStart = 0;    // pointer angle at press (radians, counter-clockwise)
    double m_rotAngle = 0;    // current rotation (radians)
    QRectF selectionBoundsMap(bool *has = nullptr) const;
    void paintSelectionGhost(QPainter &p, const std::function<QPointF(const QPointF &)> &xf) const;
    QPointF m_moveStart, m_moveCurrent; // screen positions

    QVector<QRectF> m_history;
    int m_historyIndex = -1;
    QTimer *m_historyTimer;
};

} // namespace cartova
