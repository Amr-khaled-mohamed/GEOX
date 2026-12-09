#pragma once

#include <QJsonObject>
#include <QRectF>
#include <QString>
#include <QStringList>
#include <QVector>
#include <atomic>
#include <functional>

namespace cartova::review {

// Cartova's own data-review engine (CR2 §6). It is independent of Esri Data Reviewer: rules are
// evaluated with GDAL/GEOS on the data as it is stored, nothing is written to the data, and the
// results live in a per-project store (see ReviewStore).

enum class RuleType {
    InvalidGeometry,   // self-intersections, bad rings... (GEOS IsValid)
    EmptyGeometry,     // NULL or empty shape
    Multipart,         // more than one part
    DuplicateGeometry, // identical shapes in one layer
    SmallFeature,      // area (polygons) / length (lines) below `value`
    RequiredField,     // `field` is NULL or empty
    DomainCheck,       // every value checked against its domain (subtype-specific) and field type
    AttributeQuery,    // features matching the SQL WHERE `where` are errors
    Overlap,           // polygons of one layer overlapping by more than `value` (area)
    Gaps,              // holes between polygons of one layer larger than `value` (area)
    Dangles,           // line ends not connected to another line within `value`
    WithinDistance,    // features closer than `value` to features of the other layer (or the same layer)
    MustBeCoveredBy,   // features not covered by a feature of the other layer

    // --- Topology rules (0.19.0), named and behaving like ArcGIS Pro's geodatabase topology rules.
    // `value` is the cluster / XY tolerance (or the minimum size of an error area) in layer units.
    // Polygon rules
    PolyMustNotOverlapWith,            // A and B polygons must not overlap
    PolyMustBeCoveredByFeatureClassOf, // A must be covered by the union of B
    PolyMustCoverEachOther,            // A and B must cover the same area
    PolyBoundaryMustBeCoveredBy,       // A's boundary must lie on lines of B
    PolyAreaBoundaryMustBeCoveredByBoundaryOf, // A's boundary must lie on boundaries of B polygons
    PolyContainsPoint,                 // each A contains at least one point of B
    PolyContainsOnePoint,              // each A contains exactly one point of B
    // Line rules
    LineMustNotOverlap,                // lines of A must not share segments
    LineMustNotIntersect,              // lines of A must not cross or overlap (touching at an end is allowed)
    LineMustNotIntersectOrTouchInterior, // lines of A may only meet at their ends
    LineMustNotSelfOverlap,
    LineMustNotSelfIntersect,
    LineMustNotHavePseudoNodes,        // an end shared with exactly one other line
    LineMustNotOverlapWith,            // A lines must not share segments with B lines
    LineMustNotIntersectWith,          // A lines must not cross or overlap B lines
    LineMustBeCoveredByFeatureClassOf, // A lines must lie on B lines
    LineMustBeCoveredByBoundaryOf,     // A lines must lie on boundaries of B polygons
    LineMustBeInside,                  // A lines must be inside B polygons
    LineEndpointMustBeCoveredBy,       // A line ends must have a B point
    // Point rules
    PointMustBeCoveredByBoundaryOf,    // on the boundary of a B polygon
    PointMustBeProperlyInside,         // inside (not on the boundary of) a B polygon
    PointMustBeCoveredByEndpointOf,    // on an end of a B line
    PointMustBeCoveredByLine,          // on a B line
    PointMustCoincideWith,             // on a B point
    PointMustBeDisjoint,               // no two points of A at the same place

    // --- Data quality checks (0.19.0)
    UniqueValue,                       // `field` must not repeat
    SliverPolygon,                     // thinness 4πA/P² below `value` (0..1)
    DuplicateVertices,                 // consecutive vertices closer than `value`
    ShortSegment,                      // segments shorter than `value`
    Spike,                             // angle at a vertex below `value` degrees
    DisconnectedLines,                 // lines not connected (within `value`) to the main network
};

// Rule groups, for menus and for "Validate Topology" (which runs only topology rules).
enum class RuleGroup { Geometry, Attributes, PolygonTopology, LineTopology, PointTopology, DataQuality };
RuleGroup groupOf(RuleType t);
QString groupName(RuleGroup g);
bool isTopologyRule(RuleType t);

struct Rule {
    QString id;
    QString name;
    RuleType type = RuleType::InvalidGeometry;
    QString layerName;              // display name (the map layer)
    QString source, sourceLayer;    // dataset + layer read by the engine
    QString otherName, otherSource, otherLayer; // second layer of spatial rules
    QString field;
    QString where;
    double value = 0;               // threshold / tolerance / distance, in the layer's units
    int severity = 3;               // 1 (highest) .. 5
    bool enabled = true;
    int version = 1;                // raised when the definition changes (results keep the version that found them)

    QJsonObject toJson() const;
    static Rule fromJson(const QJsonObject &o);
};

QString typeName(RuleType t);
QList<RuleType> allTypes();
bool needsOtherLayer(RuleType t);
bool needsField(RuleType t);
bool needsWhere(RuleType t);
QString valueLabel(RuleType t); // empty when the rule has no value

struct Finding {
    QString ruleId, ruleName, ruleType;
    int ruleVersion = 1;
    int severity = 3;
    QString layerName, source, sourceLayer;
    qint64 fid = -1;                // -1: not one feature (gap, overlap between two)
    QString description;
    QString wkt;                    // error location in the map coordinate system
    QString key;                    // stable identity across runs (rule + layer + feature / place)
};

struct RunOptions {
    QString mapCrs;                 // results are stored in this CRS (for zooming)
    const std::atomic_bool *cancel = nullptr;
    std::function<void(int rule, int rules, const QString &text)> progress;
    int maxFindingsPerRule = 50000;
    QRectF extent;                  // in mapCrs; empty = whole layers (Validate Current Extent)
};

// Evaluates the enabled rules. `log` receives one line per rule (count / error).
QVector<Finding> run(const QVector<Rule> &rules, const RunOptions &options, QStringList *log);

} // namespace cartova::review
