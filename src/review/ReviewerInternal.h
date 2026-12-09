#pragma once

// Internal helpers shared by the reviewer engine files (Reviewer.cpp, Topology.cpp). Not a public API.

#include "review/Reviewer.h"

#include <QHash>
#include <QRectF>
#include <QString>
#include <QVector>

#include <ogr_geometry.h>
#include <ogr_spatialref.h>

#include <functional>
#include <memory>
#include <vector>

namespace cartova::review::detail {

struct Feat {
    qint64 fid = -1;
    std::unique_ptr<OGRGeometry> geom;
    OGREnvelope env;
};

struct LayerData {
    std::vector<Feat> feats;
    std::unique_ptr<OGRSpatialReference> srs;
    QString error;
};

// Reads a layer's geometries. `where` filters features; `extent` (in `extentCrs`, empty = none) limits
// the read to features that intersect it.
LayerData readLayer(const QString &source, const QString &layer, const QString &where = {}, const QRectF &extent = {},
                    const QString &extentCrs = {});

// Reprojects `d` into `to` (no-op when the systems are the same or unknown).
void reproject(LayerData &d, const OGRSpatialReference *to);

// Writes error locations in the map CRS.
class Output {
public:
    Output(const OGRSpatialReference *from, const QString &mapCrs);
    QString wkt(const OGRGeometry *g) const;

private:
    OGRSpatialReference m_to;
    std::unique_ptr<OGRCoordinateTransformation> m_ct;
};

// Uniform grid over feature envelopes, for candidate searches (much faster than all pairs).
class GridIndex {
public:
    explicit GridIndex(const std::vector<Feat> &feats, double minCell = 0);
    // Indexes (into the feature vector) whose envelope comes within `tol` of `e`, each once, ascending.
    QVector<int> query(const OGREnvelope &e, double tol = 0) const;

private:
    qint64 key(int cx, int cy) const { return (qint64(cx) << 32) ^ qint64(quint32(cy)); }
    double m_x0 = 0, m_y0 = 0, m_cell = 1;
    QHash<qint64, QVector<int>> m_cells;
    QVector<int> m_big; // features covering too many cells: always candidates
    const std::vector<Feat> *m_feats = nullptr;
};

enum class Kind { None, Point, Line, Polygon };
Kind kindOf(const OGRGeometry *g);
Kind layerKind(const std::vector<Feat> &feats); // first non-empty geometry

// Flattens collections into their simple parts (points, line strings, polygons).
void flatten(const OGRGeometry *g, std::vector<const OGRGeometry *> &out);
// Line parts of a line / multiline (empty for other types).
std::vector<const OGRLineString *> lineParts(const OGRGeometry *g);
// Exterior and interior rings of a polygon / multipolygon.
std::vector<const OGRLineString *> ringsOf(const OGRGeometry *g);
double sizeOf(const OGRGeometry *g);
double lengthOf(const OGRGeometry *g); // total length of the linear parts
double areaOf(const OGRGeometry *g);   // total area of the polygonal parts
bool envNear(const OGREnvelope &a, const OGREnvelope &b, double tol);
QString num(double v);

// Union of geometries (GEOS unary union), with GDAL's error printing silenced.
std::unique_ptr<OGRGeometry> unionOf(const std::vector<const OGRGeometry *> &geoms);

// Reports one finding. `onOther` = the feature belongs to the rule's other layer.
using AddFn = std::function<void(qint64 fid, const QString &desc, const OGRGeometry *where, const QString &place, bool onOther)>;

struct TopoContext {
    const Rule &rule;
    LayerData &a;
    const RunOptions &opt;
    QStringList *log;
    AddFn add;
    std::function<bool()> cancelled;
    std::function<LayerData *()> other; // the other layer, read and projected on first use (nullptr: error logged)
};

// Topology and data-quality rules (Topology.cpp). Returns false when the rule type is not one of them.
bool runTopology(TopoContext &c);

} // namespace cartova::review::detail
