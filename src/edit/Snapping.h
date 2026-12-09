#pragma once

#include <QObject>
#include <QLineF>
#include <QPointF>
#include <QString>

class QPainter;

namespace cartova {

class MapDocument;

// Snapping (spec §6; Pro's snap agents). Finds the best snap target near the pointer among
// visible, snappable vector layers. Only features whose bounding box touches the tolerance box
// are examined, so the pointer stays responsive on large layers.
class SnapEngine : public QObject {
    Q_OBJECT
public:
    enum Mode : unsigned {
        Vertex = 1u << 0,
        Endpoint = 1u << 1,
        Midpoint = 1u << 2,
        Edge = 1u << 3,
        Intersection = 1u << 4,
        Point = 1u << 5,
        Perpendicular = 1u << 6, // to an edge, from the last sketch vertex
        Parallel = 1u << 7,      // to an edge, through the last sketch vertex
    };

    struct Result {
        bool snapped = false;
        QPointF point;
        Mode mode = Vertex;
        QString layer;
        QString label() const;
    };

    explicit SnapEngine(MapDocument *doc, QObject *parent = nullptr);

    bool isEnabled() const { return m_enabled; }
    void setEnabled(bool on);
    unsigned modes() const { return m_modes; }
    void setModes(unsigned modes);
    bool hasMode(Mode m) const { return (m_modes & m) != 0; }
    int tolerancePixels() const { return m_tolerancePx; }
    void setTolerancePixels(int px) { m_tolerancePx = px; Q_EMIT settingsChanged(); }
    // Tolerance in map units (0 = use the pixel tolerance, Pro's default).
    double toleranceMapUnits() const { return m_toleranceMap; }
    void setToleranceMapUnits(double t) { m_toleranceMap = t; Q_EMIT settingsChanged(); }
    // Priority between agents when several are within tolerance (first wins).
    QList<Mode> priority() const { return m_priority; }
    void setPriority(const QList<Mode> &order) { m_priority = order; Q_EMIT settingsChanged(); }
    static QString modeName(Mode m);

    // `unitsPerPixel` converts the pixel tolerance to map units. `anchor` = last vertex of the
    // sketch (enables Perpendicular / Parallel).
    Result snap(const QPointF &map, double unitsPerPixel, const QPointF *anchor = nullptr) const;
    // The feature segment nearest to `map` within `tolerance` (map units), for the Parallel (P) and
    // Perpendicular (E) sketch constraints. Ignores the snapping on/off switch.
    bool nearestSegment(const QPointF &map, double tolerance, QLineF *segment) const;
    // Saves / restores the settings (QSettings "snapping/...").
    void saveSettings() const;
    void loadSettings();
    static void paintMarker(QPainter &p, const QPointF &screen, const Result &r);

Q_SIGNALS:
    void settingsChanged();

private:
    MapDocument *m_doc;
    bool m_enabled = true;
    unsigned m_modes = Vertex | Endpoint | Edge | Intersection | Point | Perpendicular | Parallel;
    int m_tolerancePx = 10; // Pro default
    double m_toleranceMap = 0;
    QList<Mode> m_priority{Point, Endpoint, Vertex, Intersection, Midpoint, Perpendicular, Parallel, Edge};
    int rankOf(Mode m) const { const int r = m_priority.indexOf(m); return r < 0 ? 99 : r; }
};

} // namespace cartova
