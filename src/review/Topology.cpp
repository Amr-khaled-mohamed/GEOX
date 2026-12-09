// Topology rules and data-quality checks of the GEOX reviewer (0.19.0).
//
// The rules follow ArcGIS Pro's geodatabase topology rules (names and meaning), but they are GEOX's
// own code on GDAL/GEOS: no Esri software or topology dataset is needed, and the data is only read.
// Each rule is evaluated on the features as the map shows them; errors become reviewer results, so
// they get the Error Inspector, statuses, exceptions, run comparison and reports.

#include "review/ReviewerInternal.h"

#include "data/GdalEnv.h"

#include <QCoreApplication>
#include <QSet>

#include <gdal_priv.h>
#include <ogrsf_frmts.h>

#include <algorithm>
#include <cmath>
#include <numeric>

namespace cartova::review::detail {

namespace {
QString tr(const char *s) { return QCoreApplication::translate("Reviewer", s); }
constexpr double kPi = 3.14159265358979323846;
} // namespace

// ---------------------------------------------------------------------------------------------
// Shared helpers
// ---------------------------------------------------------------------------------------------
LayerData readLayer(const QString &source, const QString &layer, const QString &where, const QRectF &extent,
                    const QString &extentCrs)
{
    LayerData d;
    GDALDatasetUniquePtr ds(GDALDataset::Open(gdal::openName(source).constData(), GDAL_OF_VECTOR | GDAL_OF_READONLY));
    OGRLayer *l = ds ? (layer.isEmpty() ? ds->GetLayer(0) : ds->GetLayerByName(layer.toUtf8().constData())) : nullptr;
    if (!l) {
        d.error = tr("Cannot open %1: %2").arg(layer, gdal::lastErrorMessage());
        return d;
    }
    if (!where.isEmpty() && l->SetAttributeFilter(where.toUtf8().constData()) != OGRERR_NONE) {
        d.error = tr("Invalid query: %1").arg(gdal::lastErrorMessage());
        return d;
    }
    if (const OGRSpatialReference *s = l->GetSpatialRef()) {
        d.srs.reset(s->Clone());
        d.srs->SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    }
    if (!extent.isNull() && extent.isValid()) {
        // The extent is in the map CRS: bring its corners into the layer's system first.
        double x[4] = {extent.left(), extent.right(), extent.right(), extent.left()};
        double y[4] = {extent.top(), extent.top(), extent.bottom(), extent.bottom()};
        bool ok = true;
        if (d.srs && !extentCrs.isEmpty()) {
            OGRSpatialReference from;
            from.SetFromUserInput(extentCrs.toUtf8().constData());
            from.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
            if (!from.IsSame(d.srs.get())) {
                std::unique_ptr<OGRCoordinateTransformation> ct(OGRCreateCoordinateTransformation(&from, d.srs.get()));
                ok = ct && ct->Transform(4, x, y);
            }
        }
        if (ok)
            l->SetSpatialFilterRect(*std::min_element(x, x + 4), *std::min_element(y, y + 4), *std::max_element(x, x + 4),
                                    *std::max_element(y, y + 4));
    }
    for (auto &f : *l) {
        Feat ft;
        ft.fid = f->GetFID();
        if (OGRGeometry *g = f->GetGeometryRef()) {
            // Curves (File Geodatabase arcs) are checked as straight segments, as GEOS needs them.
            ft.geom.reset(g->hasCurveGeometry() ? g->getLinearGeometry() : g->clone());
            if (ft.geom)
                ft.geom->getEnvelope(&ft.env);
        }
        d.feats.push_back(std::move(ft));
    }
    return d;
}

void reproject(LayerData &d, const OGRSpatialReference *to)
{
    if (!d.srs || !to || d.srs->IsSame(to))
        return;
    std::unique_ptr<OGRCoordinateTransformation> ct(OGRCreateCoordinateTransformation(d.srs.get(), to));
    if (!ct)
        return;
    for (Feat &f : d.feats)
        if (f.geom) {
            f.geom->transform(ct.get());
            f.geom->getEnvelope(&f.env);
        }
    d.srs.reset(to->Clone());
}

Output::Output(const OGRSpatialReference *from, const QString &mapCrs)
{
    if (!from || mapCrs.isEmpty())
        return;
    m_to.SetFromUserInput(mapCrs.toUtf8().constData());
    m_to.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    if (!from->IsSame(&m_to))
        m_ct.reset(OGRCreateCoordinateTransformation(from, &m_to));
}

QString Output::wkt(const OGRGeometry *g) const
{
    if (!g)
        return {};
    std::unique_ptr<OGRGeometry> c(g->clone());
    if (m_ct)
        c->transform(m_ct.get());
    char *w = nullptr;
    c->exportToWkt(&w);
    const QString s = QString::fromUtf8(w);
    CPLFree(w);
    return s;
}

GridIndex::GridIndex(const std::vector<Feat> &feats, double minCell) : m_feats(&feats)
{
    OGREnvelope all;
    int n = 0;
    double sumW = 0;
    for (const Feat &f : feats)
        if (f.geom) {
            all.Merge(f.env);
            sumW += std::max(f.env.MaxX - f.env.MinX, f.env.MaxY - f.env.MinY);
            ++n;
        }
    if (n == 0)
        return;
    m_x0 = all.MinX;
    m_y0 = all.MinY;
    const double span = std::max({all.MaxX - all.MinX, all.MaxY - all.MinY, 1e-9});
    // About one feature per cell, never smaller than the average feature or the tolerance.
    m_cell = std::max({span / std::max(1.0, std::sqrt(double(n))), sumW / n, minCell, span * 1e-6});
    for (int i = 0; i < int(feats.size()); ++i) {
        const Feat &f = feats[i];
        if (!f.geom)
            continue;
        const int cx0 = int(std::floor((f.env.MinX - m_x0) / m_cell)), cx1 = int(std::floor((f.env.MaxX - m_x0) / m_cell));
        const int cy0 = int(std::floor((f.env.MinY - m_y0) / m_cell)), cy1 = int(std::floor((f.env.MaxY - m_y0) / m_cell));
        if (double(cx1 - cx0 + 1) * double(cy1 - cy0 + 1) > 4096) {
            m_big << i;
            continue;
        }
        for (int cx = cx0; cx <= cx1; ++cx)
            for (int cy = cy0; cy <= cy1; ++cy)
                m_cells[key(cx, cy)] << i;
    }
}

QVector<int> GridIndex::query(const OGREnvelope &e, double tol) const
{
    QVector<int> out = m_big;
    if (!m_feats || m_cells.isEmpty())
        return out;
    const int cx0 = int(std::floor((e.MinX - tol - m_x0) / m_cell)), cx1 = int(std::floor((e.MaxX + tol - m_x0) / m_cell));
    const int cy0 = int(std::floor((e.MinY - tol - m_y0) / m_cell)), cy1 = int(std::floor((e.MaxY + tol - m_y0) / m_cell));
    if (double(cx1 - cx0 + 1) * double(cy1 - cy0 + 1) > 1e6) { // a huge query: every feature
        out.resize(int(m_feats->size()));
        std::iota(out.begin(), out.end(), 0);
        return out;
    }
    for (int cx = cx0; cx <= cx1; ++cx)
        for (int cy = cy0; cy <= cy1; ++cy)
            if (const auto it = m_cells.constFind(key(cx, cy)); it != m_cells.cend())
                out += *it;
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    // Exact envelope test.
    out.erase(std::remove_if(out.begin(), out.end(), [&](int i) { return !envNear((*m_feats)[i].env, e, tol); }), out.end());
    return out;
}

Kind kindOf(const OGRGeometry *g)
{
    if (!g || g->IsEmpty())
        return Kind::None;
    // Points / multipoints 0, lines 1, polygons 2; a mixed collection counts as its highest dimension.
    switch (g->getDimension()) {
    case 0: return Kind::Point;
    case 1: return Kind::Line;
    case 2: return Kind::Polygon;
    default: return Kind::None;
    }
}

Kind layerKind(const std::vector<Feat> &feats)
{
    for (const Feat &f : feats)
        if (const Kind k = kindOf(f.geom.get()); k != Kind::None)
            return k;
    return Kind::None;
}

void flatten(const OGRGeometry *g, std::vector<const OGRGeometry *> &out)
{
    if (!g || g->IsEmpty())
        return;
    if (OGR_GT_IsSubClassOf(wkbFlatten(g->getGeometryType()), wkbGeometryCollection)) {
        const OGRGeometryCollection *c = g->toGeometryCollection();
        for (int i = 0; i < c->getNumGeometries(); ++i)
            flatten(c->getGeometryRef(i), out);
        return;
    }
    out.push_back(g);
}

std::vector<const OGRLineString *> lineParts(const OGRGeometry *g)
{
    std::vector<const OGRGeometry *> parts;
    flatten(g, parts);
    std::vector<const OGRLineString *> out;
    for (const OGRGeometry *p : parts)
        if (OGR_GT_IsSubClassOf(wkbFlatten(p->getGeometryType()), wkbLineString))
            out.push_back(p->toLineString());
    return out;
}

std::vector<const OGRLineString *> ringsOf(const OGRGeometry *g)
{
    std::vector<const OGRGeometry *> parts;
    flatten(g, parts);
    std::vector<const OGRLineString *> out;
    for (const OGRGeometry *p : parts)
        if (wkbFlatten(p->getGeometryType()) == wkbPolygon) {
            const OGRPolygon *poly = p->toPolygon();
            if (poly->getExteriorRing())
                out.push_back(poly->getExteriorRing());
            for (int r = 0; r < poly->getNumInteriorRings(); ++r)
                out.push_back(poly->getInteriorRing(r));
        }
    return out;
}

double areaOf(const OGRGeometry *g)
{
    double a = 0;
    std::vector<const OGRGeometry *> parts;
    flatten(g, parts);
    for (const OGRGeometry *p : parts)
        if (wkbFlatten(p->getGeometryType()) == wkbPolygon)
            a += p->toPolygon()->get_Area();
    return a;
}

double lengthOf(const OGRGeometry *g)
{
    double l = 0;
    for (const OGRLineString *ls : lineParts(g))
        l += ls->get_Length();
    return l;
}

double sizeOf(const OGRGeometry *g)
{
    const Kind k = kindOf(g);
    if (k == Kind::Polygon)
        return areaOf(g);
    if (k == Kind::Line)
        return lengthOf(g);
    return 0;
}

bool envNear(const OGREnvelope &a, const OGREnvelope &b, double tol)
{
    return a.MinX <= b.MaxX + tol && b.MinX <= a.MaxX + tol && a.MinY <= b.MaxY + tol && b.MinY <= a.MaxY + tol;
}

QString num(double v) { return QString::number(v, 'f', std::abs(v) < 10 ? 3 : 2); }

std::unique_ptr<OGRGeometry> unionOf(const std::vector<const OGRGeometry *> &geoms)
{
    if (geoms.empty())
        return {};
    CPLPushErrorHandler(CPLQuietErrorHandler);
    OGRGeometryCollection all;
    for (const OGRGeometry *g : geoms)
        if (g && !g->IsEmpty())
            all.addGeometry(g);
    std::unique_ptr<OGRGeometry> u(all.UnaryUnion());
    if (!u) { // GEOS failed on the whole set (an invalid input): union them one by one
        for (const OGRGeometry *g : geoms) {
            if (!g || g->IsEmpty())
                continue;
            if (!u)
                u.reset(g->clone());
            else if (OGRGeometry *n = u->Union(g))
                u.reset(n);
        }
    }
    CPLPopErrorHandler();
    return u;
}

namespace {

// Silenced GEOS binary operation (returns null on failure).
std::unique_ptr<OGRGeometry> op(const OGRGeometry *a, const OGRGeometry *b, char what)
{
    CPLPushErrorHandler(CPLQuietErrorHandler);
    OGRGeometry *r = what == 'i' ? a->Intersection(b) : what == 'd' ? a->Difference(b) : a->Union(b);
    CPLPopErrorHandler();
    return std::unique_ptr<OGRGeometry>(r);
}

std::unique_ptr<OGRGeometry> buffered(const OGRGeometry *g, double tol)
{
    CPLPushErrorHandler(CPLQuietErrorHandler);
    std::unique_ptr<OGRGeometry> b(g->Buffer(tol, 8));
    CPLPopErrorHandler();
    return b;
}

QVector<OGRPoint> endpoints(const OGRGeometry *g)
{
    QVector<OGRPoint> out;
    for (const OGRLineString *ls : lineParts(g)) {
        if (ls->getNumPoints() < 2 || ls->get_IsClosed())
            continue;
        OGRPoint a, b;
        ls->StartPoint(&a);
        ls->EndPoint(&b);
        out << a << b;
    }
    return out;
}

bool nearAny(const OGRPoint &p, const QVector<OGRPoint> &pts, double tol)
{
    for (const OGRPoint &q : pts)
        if (std::hypot(p.getX() - q.getX(), p.getY() - q.getY()) <= tol)
            return true;
    return false;
}

QVector<OGRPoint> pointsOf(const OGRGeometry *g)
{
    std::vector<const OGRGeometry *> parts;
    flatten(g, parts);
    QVector<OGRPoint> out;
    for (const OGRGeometry *p : parts)
        if (wkbFlatten(p->getGeometryType()) == wkbPoint)
            out << *p->toPoint();
    return out;
}

QString place(const OGRPoint &p) { return QStringLiteral("%1,%2").arg(std::round(p.getX() * 100) / 100).arg(std::round(p.getY() * 100) / 100); }

// The error location as one geometry: the parts of `g` of the given dimension (0 points, 1 lines, 2 areas).
std::unique_ptr<OGRGeometry> partsOfDim(const OGRGeometry *g, int dim, double minSize)
{
    std::vector<const OGRGeometry *> parts;
    flatten(g, parts);
    auto *c = dim == 0 ? static_cast<OGRGeometryCollection *>(new OGRMultiPoint)
              : dim == 1 ? static_cast<OGRGeometryCollection *>(new OGRMultiLineString)
                         : static_cast<OGRGeometryCollection *>(new OGRMultiPolygon);
    std::unique_ptr<OGRGeometry> out(c);
    for (const OGRGeometry *p : parts)
        if (p->getDimension() == dim && (dim == 0 || sizeOf(p) > minSize))
            c->addGeometry(p);
    if (c->getNumGeometries() == 0)
        return {};
    return out;
}

bool needKinds(TopoContext &c, Kind a, Kind b, LayerData **other)
{
    const Kind ka = layerKind(c.a.feats);
    auto name = [](Kind k) {
        return k == Kind::Point ? tr("points") : k == Kind::Line ? tr("lines") : k == Kind::Polygon ? tr("polygons") : tr("features");
    };
    if (ka != Kind::None && ka != a) {
        c.log->append(tr("%1: this rule needs %2 in %3.").arg(c.rule.name, name(a), c.rule.layerName));
        return false;
    }
    if (b == Kind::None)
        return true;
    *other = c.other();
    if (!*other)
        return false;
    const Kind kb = layerKind((*other)->feats);
    if (kb != Kind::None && kb != b) {
        c.log->append(tr("%1: this rule needs %2 in %3.").arg(c.rule.name, name(b), c.rule.otherName));
        return false;
    }
    return true;
}

// Lazily buffered geometries of a layer (for "lies on" tests with a tolerance).
class BufferCache {
public:
    BufferCache(const std::vector<Feat> &f, double tol, bool boundary) : m_f(f), m_tol(tol), m_boundary(boundary), m_b(f.size()) {}
    const OGRGeometry *at(int i)
    {
        if (!m_b[i] && m_f[i].geom) {
            std::unique_ptr<OGRGeometry> src;
            const OGRGeometry *g = m_f[i].geom.get();
            if (m_boundary) {
                CPLPushErrorHandler(CPLQuietErrorHandler);
                src.reset(g->Boundary());
                CPLPopErrorHandler();
                g = src.get();
            }
            if (g)
                m_b[i] = buffered(g, m_tol);
        }
        return m_b[i].get();
    }

private:
    const std::vector<Feat> &m_f;
    double m_tol;
    bool m_boundary;
    std::vector<std::unique_ptr<OGRGeometry>> m_b;
};

// The part of `g` (lines or polygon boundary) not within `tol` of the geometries of `other`.
std::unique_ptr<OGRGeometry> uncoveredLinework(const OGRGeometry *g, const std::vector<Feat> &other, const GridIndex &idx,
                                               BufferCache &cache, double tol)
{
    OGREnvelope e;
    g->getEnvelope(&e);
    std::vector<const OGRGeometry *> near;
    for (int j : idx.query(e, tol))
        if (const OGRGeometry *b = cache.at(j))
            near.push_back(b);
    if (near.empty())
        return std::unique_ptr<OGRGeometry>(g->clone());
    std::unique_ptr<OGRGeometry> cover = unionOf(near);
    if (!cover)
        return std::unique_ptr<OGRGeometry>(g->clone());
    return op(g, cover.get(), 'd');
}

// Union-find for network connectivity.
struct DisjointSet {
    std::vector<int> p;
    explicit DisjointSet(int n) : p(n) { std::iota(p.begin(), p.end(), 0); }
    int find(int x) { return p[x] == x ? x : p[x] = find(p[x]); }
    void join(int a, int b) { p[find(a)] = find(b); }
};

} // namespace

// ---------------------------------------------------------------------------------------------
// The rules
// ---------------------------------------------------------------------------------------------
bool runTopology(TopoContext &c)
{
    const Rule &rule = c.rule;
    const std::vector<Feat> &A = c.a.feats;
    const double tol = std::max(rule.value, 0.0);
    const double eps = std::max(tol, 1e-9); // "same place" for points
    LayerData *other = nullptr;
    auto add = [&](qint64 fid, const QString &d, const OGRGeometry *g, const QString &p = {}) { c.add(fid, d, g, p, false); };

    switch (rule.type) {
    // ----------------------------------------------------------------- polygon rules
    case RuleType::PolyMustNotOverlapWith: {
        if (!needKinds(c, Kind::Polygon, Kind::Polygon, &other))
            return true;
        const GridIndex idx(other->feats);
        for (const Feat &f : A) {
            if (c.cancelled())
                break;
            if (!f.geom || f.geom->IsEmpty())
                continue;
            for (int j : idx.query(f.env)) {
                const Feat &g = other->feats[j];
                if (!g.geom || !f.geom->Intersects(g.geom.get()))
                    continue;
                if (auto inter = op(f.geom.get(), g.geom.get(), 'i'); inter && areaOf(inter.get()) > std::max(tol, 1e-9))
                    add(f.fid, tr("Overlaps %1 feature %2 (area %3)").arg(rule.otherName).arg(g.fid).arg(num(areaOf(inter.get()))),
                        partsOfDim(inter.get(), 2, 0).get(), QString::number(g.fid));
            }
        }
        return true;
    }
    case RuleType::PolyMustBeCoveredByFeatureClassOf:
    case RuleType::PolyMustCoverEachOther: {
        if (!needKinds(c, Kind::Polygon, Kind::Polygon, &other))
            return true;
        auto check = [&](const std::vector<Feat> &from, const std::vector<Feat> &by, bool onOther, const QString &byName) {
            const GridIndex idx(by);
            for (const Feat &f : from) {
                if (c.cancelled())
                    return;
                if (!f.geom || f.geom->IsEmpty())
                    continue;
                std::vector<const OGRGeometry *> near;
                for (int j : idx.query(f.env))
                    if (by[j].geom)
                        near.push_back(by[j].geom.get());
                std::unique_ptr<OGRGeometry> cover = unionOf(near);
                std::unique_ptr<OGRGeometry> rest = cover ? op(f.geom.get(), cover.get(), 'd') : std::unique_ptr<OGRGeometry>(f.geom->clone());
                if (!rest)
                    continue;
                if (const double a = areaOf(rest.get()); a > std::max(tol, 1e-9))
                    c.add(f.fid, tr("Area %1 not covered by %2").arg(num(a), byName), partsOfDim(rest.get(), 2, 0).get(), {}, onOther);
            }
        };
        check(A, other->feats, false, rule.otherName);
        if (rule.type == RuleType::PolyMustCoverEachOther)
            check(other->feats, A, true, rule.layerName);
        return true;
    }
    case RuleType::PolyBoundaryMustBeCoveredBy:
    case RuleType::PolyAreaBoundaryMustBeCoveredByBoundaryOf: {
        const bool byPolygons = rule.type == RuleType::PolyAreaBoundaryMustBeCoveredByBoundaryOf;
        if (!needKinds(c, Kind::Polygon, byPolygons ? Kind::Polygon : Kind::Line, &other))
            return true;
        const GridIndex idx(other->feats, eps);
        BufferCache cache(other->feats, eps, byPolygons);
        for (const Feat &f : A) {
            if (c.cancelled())
                break;
            if (!f.geom || f.geom->IsEmpty())
                continue;
            CPLPushErrorHandler(CPLQuietErrorHandler);
            std::unique_ptr<OGRGeometry> boundary(f.geom->Boundary());
            CPLPopErrorHandler();
            if (!boundary)
                continue;
            auto rest = uncoveredLinework(boundary.get(), other->feats, idx, cache, eps);
            if (rest && lengthOf(rest.get()) > eps)
                add(f.fid, tr("Boundary length %1 not on %2").arg(num(lengthOf(rest.get())), rule.otherName),
                    partsOfDim(rest.get(), 1, 0).get());
        }
        return true;
    }
    case RuleType::PolyContainsPoint:
    case RuleType::PolyContainsOnePoint: {
        if (!needKinds(c, Kind::Polygon, Kind::Point, &other))
            return true;
        const GridIndex idx(other->feats);
        for (const Feat &f : A) {
            if (c.cancelled())
                break;
            if (!f.geom || f.geom->IsEmpty())
                continue;
            int n = 0;
            for (int j : idx.query(f.env))
                if (other->feats[j].geom && f.geom->Contains(other->feats[j].geom.get()))
                    ++n;
            if (n == 0)
                add(f.fid, tr("Contains no point of %1").arg(rule.otherName), f.geom.get());
            else if (n > 1 && rule.type == RuleType::PolyContainsOnePoint)
                add(f.fid, tr("Contains %1 points of %2 (one expected)").arg(n).arg(rule.otherName), f.geom.get());
        }
        return true;
    }

    // ----------------------------------------------------------------- line rules, one layer
    case RuleType::LineMustNotOverlap:
    case RuleType::LineMustNotIntersect:
    case RuleType::LineMustNotIntersectOrTouchInterior:
    case RuleType::LineMustNotOverlapWith:
    case RuleType::LineMustNotIntersectWith: {
        const bool two = rule.type == RuleType::LineMustNotOverlapWith || rule.type == RuleType::LineMustNotIntersectWith;
        if (!needKinds(c, Kind::Line, two ? Kind::Line : Kind::None, &other))
            return true;
        const std::vector<Feat> &B = two ? other->feats : A;
        const bool overlapOnly = rule.type == RuleType::LineMustNotOverlap || rule.type == RuleType::LineMustNotOverlapWith;
        const bool touchInterior = rule.type == RuleType::LineMustNotIntersectOrTouchInterior;
        const GridIndex idx(B, eps);
        for (int i = 0; i < int(A.size()); ++i) {
            if (c.cancelled())
                break;
            const Feat &f = A[i];
            if (!f.geom || f.geom->IsEmpty())
                continue;
            const QVector<OGRPoint> endsA = endpoints(f.geom.get());
            for (int j : idx.query(f.env, eps)) {
                if (!two && j <= i) // each pair once
                    continue;
                const Feat &g = B[j];
                if (!g.geom || g.geom->IsEmpty() || f.geom->Distance(g.geom.get()) > eps)
                    continue;
                std::unique_ptr<OGRGeometry> inter = op(f.geom.get(), g.geom.get(), 'i');
                if (!inter || inter->IsEmpty())
                    continue;
                const QString who = two ? tr("%1 feature %2").arg(rule.otherName).arg(g.fid) : tr("feature %1").arg(g.fid);
                // Shared segments: always an error for these rules.
                if (auto lines = partsOfDim(inter.get(), 1, eps)) {
                    add(f.fid, tr("Overlaps %1 (length %2)").arg(who, num(lengthOf(lines.get()))), lines.get(),
                        QStringLiteral("o%1").arg(g.fid));
                }
                if (overlapOnly)
                    continue;
                const QVector<OGRPoint> endsB = endpoints(g.geom.get());
                for (const OGRPoint &p : pointsOf(inter.get())) {
                    const bool endA = nearAny(p, endsA, eps), endB = nearAny(p, endsB, eps);
                    // Must Not Intersect: crossing (interior of both) is an error; touching at an end is not.
                    // Must Not Intersect Or Touch Interior: lines may only meet where both end.
                    const bool error = touchInterior ? !(endA && endB) : (!endA && !endB);
                    if (error)
                        add(f.fid, endA || endB ? tr("Touches the interior of %1").arg(who) : tr("Crosses %1").arg(who), &p,
                            QStringLiteral("%1@%2").arg(g.fid).arg(place(p)));
                }
            }
        }
        return true;
    }
    case RuleType::LineMustNotSelfOverlap:
    case RuleType::LineMustNotSelfIntersect: {
        if (!needKinds(c, Kind::Line, Kind::None, &other))
            return true;
        for (const Feat &f : A) {
            if (c.cancelled())
                break;
            if (!f.geom || f.geom->IsEmpty())
                continue;
            const double len = lengthOf(f.geom.get());
            CPLPushErrorHandler(CPLQuietErrorHandler);
            std::unique_ptr<OGRGeometry> noded(f.geom->UnaryUnion());
            const bool simple = f.geom->IsSimple();
            CPLPopErrorHandler();
            const double overlap = noded ? len - lengthOf(noded.get()) : 0;
            if (overlap > eps)
                add(f.fid, tr("Overlaps itself (length %1)").arg(num(overlap)), f.geom.get(), QStringLiteral("self-overlap"));
            else if (rule.type == RuleType::LineMustNotSelfIntersect && !simple) {
                // Self-crossing points: vertices of the noded line used by more than two segments.
                QHash<QString, int> degree;
                QHash<QString, OGRPoint> at;
                if (noded)
                    for (const OGRLineString *ls : lineParts(noded.get()))
                        for (int k : {0, ls->getNumPoints() - 1}) {
                            OGRPoint p;
                            ls->getPoint(k, &p);
                            const QString key = place(p);
                            degree[key] += 1;
                            at.insert(key, p);
                        }
                // An end touching the line's own interior is allowed (as in Pro); a crossing is not.
                const QVector<OGRPoint> ends = endpoints(f.geom.get());
                for (auto it = degree.cbegin(); it != degree.cend(); ++it)
                    if (it.value() > 2 && !nearAny(at[it.key()], ends, eps))
                        add(f.fid, tr("Crosses itself"), &at[it.key()], it.key());
            }
        }
        return true;
    }
    case RuleType::LineMustNotHavePseudoNodes: {
        if (!needKinds(c, Kind::Line, Kind::None, &other))
            return true;
        struct End {
            int feat;
            OGRPoint p;
        };
        std::vector<End> ends;
        for (int i = 0; i < int(A.size()); ++i)
            if (A[i].geom)
                for (const OGRPoint &p : endpoints(A[i].geom.get()))
                    ends.push_back({i, p});
        // Index the end points through tiny envelopes.
        std::vector<Feat> endFeats(ends.size());
        for (size_t k = 0; k < ends.size(); ++k) {
            endFeats[k].geom.reset(ends[k].p.clone());
            endFeats[k].env.MinX = endFeats[k].env.MaxX = ends[k].p.getX();
            endFeats[k].env.MinY = endFeats[k].env.MaxY = ends[k].p.getY();
        }
        const GridIndex endIdx(endFeats, eps);
        const GridIndex lineIdx(A, eps);
        QSet<QString> reported;
        for (size_t k = 0; k < ends.size(); ++k) {
            if (c.cancelled())
                break;
            const End &e = ends[k];
            QVector<int> same;
            for (int m : endIdx.query(endFeats[k].env, eps))
                if (m != int(k) && std::hypot(ends[m].p.getX() - e.p.getX(), ends[m].p.getY() - e.p.getY()) <= eps)
                    same << m;
            if (same.size() != 1 || ends[same[0]].feat == e.feat) // a node of 3+ lines, a dangle, or a loop's own ends
                continue;
            // No third line passes through the node.
            bool third = false;
            for (int j : lineIdx.query(endFeats[k].env, eps))
                if (j != e.feat && j != ends[same[0]].feat && A[j].geom && A[j].geom->Distance(&e.p) <= eps)
                    third = true;
            if (third || reported.contains(place(e.p)))
                continue;
            reported.insert(place(e.p));
            add(A[e.feat].fid, tr("Pseudo node: only feature %1 joins here").arg(A[ends[same[0]].feat].fid), &e.p, place(e.p));
        }
        return true;
    }

    // ----------------------------------------------------------------- line rules, two layers
    case RuleType::LineMustBeCoveredByFeatureClassOf:
    case RuleType::LineMustBeCoveredByBoundaryOf:
    case RuleType::LineMustBeInside: {
        const bool byLines = rule.type == RuleType::LineMustBeCoveredByFeatureClassOf;
        const bool inside = rule.type == RuleType::LineMustBeInside;
        if (!needKinds(c, Kind::Line, byLines ? Kind::Line : Kind::Polygon, &other))
            return true;
        const GridIndex idx(other->feats, eps);
        // Inside: the polygons themselves (no tolerance needed); otherwise their lines / boundaries, buffered.
        BufferCache cache(other->feats, inside ? 0.0 : eps, !byLines && !inside);
        for (const Feat &f : A) {
            if (c.cancelled())
                break;
            if (!f.geom || f.geom->IsEmpty())
                continue;
            std::unique_ptr<OGRGeometry> rest;
            if (inside) {
                std::vector<const OGRGeometry *> near;
                for (int j : idx.query(f.env))
                    if (other->feats[j].geom)
                        near.push_back(other->feats[j].geom.get());
                std::unique_ptr<OGRGeometry> cover = unionOf(near);
                rest = cover ? op(f.geom.get(), cover.get(), 'd') : std::unique_ptr<OGRGeometry>(f.geom->clone());
            } else
                rest = uncoveredLinework(f.geom.get(), other->feats, idx, cache, eps);
            if (rest && lengthOf(rest.get()) > eps)
                add(f.fid,
                    inside ? tr("Length %1 outside %2").arg(num(lengthOf(rest.get())), rule.otherName)
                           : tr("Length %1 not on %2").arg(num(lengthOf(rest.get())), rule.otherName),
                    partsOfDim(rest.get(), 1, 0).get());
        }
        return true;
    }
    case RuleType::LineEndpointMustBeCoveredBy: {
        if (!needKinds(c, Kind::Line, Kind::Point, &other))
            return true;
        const GridIndex idx(other->feats, eps);
        for (const Feat &f : A) {
            if (c.cancelled())
                break;
            if (!f.geom)
                continue;
            for (const OGRPoint &p : endpoints(f.geom.get())) {
                OGREnvelope e;
                p.getEnvelope(&e);
                bool hit = false;
                for (int j : idx.query(e, eps))
                    if (other->feats[j].geom && other->feats[j].geom->Distance(&p) <= eps)
                        hit = true;
                if (!hit)
                    add(f.fid, tr("End point without a %1 point").arg(rule.otherName), &p, place(p));
            }
        }
        return true;
    }

    // ----------------------------------------------------------------- point rules
    case RuleType::PointMustBeCoveredByBoundaryOf:
    case RuleType::PointMustBeProperlyInside:
    case RuleType::PointMustBeCoveredByEndpointOf:
    case RuleType::PointMustBeCoveredByLine:
    case RuleType::PointMustCoincideWith: {
        const Kind kb = rule.type == RuleType::PointMustCoincideWith                                                        ? Kind::Point
                        : rule.type == RuleType::PointMustBeCoveredByEndpointOf || rule.type == RuleType::PointMustBeCoveredByLine ? Kind::Line
                                                                                                                                 : Kind::Polygon;
        if (!needKinds(c, Kind::Point, kb, &other))
            return true;
        const GridIndex idx(other->feats, eps);
        for (const Feat &f : A) {
            if (c.cancelled())
                break;
            if (!f.geom)
                continue;
            for (const OGRPoint &p : pointsOf(f.geom.get())) {
                OGREnvelope e;
                p.getEnvelope(&e);
                bool ok = false;
                for (int j : idx.query(e, eps)) {
                    const OGRGeometry *g = other->feats[j].geom.get();
                    if (!g)
                        continue;
                    switch (rule.type) {
                    case RuleType::PointMustBeCoveredByBoundaryOf: {
                        CPLPushErrorHandler(CPLQuietErrorHandler);
                        std::unique_ptr<OGRGeometry> b(g->Boundary());
                        CPLPopErrorHandler();
                        ok = ok || (b && b->Distance(&p) <= eps);
                        break;
                    }
                    case RuleType::PointMustBeProperlyInside: {
                        CPLPushErrorHandler(CPLQuietErrorHandler);
                        std::unique_ptr<OGRGeometry> b(g->Boundary());
                        CPLPopErrorHandler();
                        ok = ok || (g->Contains(&p) && (!b || b->Distance(&p) > eps));
                        break;
                    }
                    case RuleType::PointMustBeCoveredByEndpointOf: ok = ok || nearAny(p, endpoints(g), eps); break;
                    default: ok = ok || g->Distance(&p) <= eps; break; // on a line / on a point
                    }
                    if (ok)
                        break;
                }
                if (!ok) {
                    const QString what = rule.type == RuleType::PointMustBeCoveredByBoundaryOf   ? tr("Not on a boundary of %1")
                                         : rule.type == RuleType::PointMustBeProperlyInside      ? tr("Not inside %1")
                                         : rule.type == RuleType::PointMustBeCoveredByEndpointOf ? tr("Not on an end of %1")
                                         : rule.type == RuleType::PointMustBeCoveredByLine       ? tr("Not on %1")
                                                                                                 : tr("No %1 point here");
                    add(f.fid, what.arg(rule.otherName), &p, place(p));
                }
            }
        }
        return true;
    }
    case RuleType::PointMustBeDisjoint: {
        if (!needKinds(c, Kind::Point, Kind::None, &other))
            return true;
        const GridIndex idx(A, eps);
        for (int i = 0; i < int(A.size()); ++i) {
            if (c.cancelled())
                break;
            if (!A[i].geom)
                continue;
            for (int j : idx.query(A[i].env, eps))
                if (j > i && A[j].geom && A[i].geom->Distance(A[j].geom.get()) <= eps)
                    add(A[i].fid, tr("Same place as feature %1").arg(A[j].fid), A[i].geom.get(), QString::number(A[j].fid));
        }
        return true;
    }

    // ----------------------------------------------------------------- data quality
    case RuleType::UniqueValue: {
        if (rule.field.isEmpty()) {
            c.log->append(tr("%1: choose the field that must be unique.").arg(rule.name));
            return true;
        }
        // Count over the whole layer (a duplicate outside the extent still counts); report what was read.
        GDALDatasetUniquePtr ds(GDALDataset::Open(gdal::openName(rule.source).constData(), GDAL_OF_VECTOR | GDAL_OF_READONLY));
        OGRLayer *l = ds ? (rule.sourceLayer.isEmpty() ? ds->GetLayer(0) : ds->GetLayerByName(rule.sourceLayer.toUtf8().constData())) : nullptr;
        const int fi = l ? l->GetLayerDefn()->GetFieldIndex(rule.field.toUtf8().constData()) : -1;
        if (fi < 0) {
            c.log->append(tr("%1: field %2 not found.").arg(rule.name, rule.field));
            return true;
        }
        if (!rule.where.isEmpty())
            l->SetAttributeFilter(rule.where.toUtf8().constData());
        QHash<QString, QVector<qint64>> byValue;
        QHash<qint64, QString> valueOf;
        for (auto &feat : *l) {
            if (!feat->IsFieldSetAndNotNull(fi))
                continue;
            const QString v = QString::fromUtf8(feat->GetFieldAsString(fi)).trimmed();
            if (v.isEmpty())
                continue;
            byValue[v] << feat->GetFID();
            valueOf.insert(feat->GetFID(), v);
        }
        for (const Feat &f : A) {
            const auto it = valueOf.constFind(f.fid);
            if (it == valueOf.cend())
                continue;
            const QVector<qint64> &same = byValue[*it];
            if (same.size() < 2)
                continue;
            QStringList others;
            for (qint64 o : same)
                if (o != f.fid && others.size() < 5)
                    others << QString::number(o);
            add(f.fid, tr("%1 = \"%2\" also in feature(s) %3%4").arg(rule.field, *it, others.join(QStringLiteral(", ")),
                                                                 same.size() > 6 ? QStringLiteral("...") : QString()),
                f.geom.get(), rule.field);
        }
        return true;
    }
    case RuleType::SliverPolygon: {
        if (!needKinds(c, Kind::Polygon, Kind::None, &other))
            return true;
        for (const Feat &f : A) {
            if (!f.geom || f.geom->IsEmpty())
                continue;
            double perimeter = 0;
            for (const OGRLineString *r : ringsOf(f.geom.get()))
                perimeter += r->get_Length();
            const double area = areaOf(f.geom.get());
            const double thinness = perimeter > 0 ? 4 * kPi * area / (perimeter * perimeter) : 1;
            if (thinness < rule.value)
                add(f.fid, tr("Sliver: thinness %1 (area %2)").arg(QString::number(thinness, 'f', 4), num(area)), f.geom.get());
        }
        return true;
    }
    case RuleType::DuplicateVertices:
    case RuleType::ShortSegment:
    case RuleType::Spike: {
        for (const Feat &f : A) {
            if (c.cancelled())
                break;
            if (!f.geom || f.geom->IsEmpty())
                continue;
            std::vector<const OGRLineString *> parts = lineParts(f.geom.get());
            if (parts.empty())
                parts = ringsOf(f.geom.get());
            int found = 0;
            for (const OGRLineString *ls : parts) {
                const int n = ls->getNumPoints();
                const bool ring = ls->get_IsClosed() && n > 3;
                for (int k = 0; k + 1 < n && found < 20; ++k) {
                    const double dx = ls->getX(k + 1) - ls->getX(k), dy = ls->getY(k + 1) - ls->getY(k);
                    const double seg = std::hypot(dx, dy);
                    if (rule.type == RuleType::DuplicateVertices && seg <= rule.value) {
                        OGRPoint p(ls->getX(k), ls->getY(k));
                        add(f.fid, seg == 0 ? tr("Duplicate vertex") : tr("Vertices %1 apart").arg(num(seg)), &p, place(p));
                        ++found;
                    } else if (rule.type == RuleType::ShortSegment && seg < rule.value && seg > 0) {
                        OGRLineString s;
                        s.addPoint(ls->getX(k), ls->getY(k));
                        s.addPoint(ls->getX(k + 1), ls->getY(k + 1));
                        OGRPoint mid((ls->getX(k) + ls->getX(k + 1)) / 2, (ls->getY(k) + ls->getY(k + 1)) / 2);
                        add(f.fid, tr("Segment length %1").arg(num(seg)), &s, place(mid));
                        ++found;
                    }
                }
                if (rule.type != RuleType::Spike)
                    continue;
                // Angle at each vertex between its two segments (rings: the closing vertex too).
                // Vertices 1..n-2 of a line; 0..n-2 of a ring (its last vertex repeats the first).
                for (int k = ring ? 0 : 1; k < n - 1 && found < 20; ++k) {
                    const int prev = k == 0 ? n - 2 : k - 1, next = k + 1;
                    const double ax = ls->getX(prev) - ls->getX(k), ay = ls->getY(prev) - ls->getY(k);
                    const double bx = ls->getX(next) - ls->getX(k), by = ls->getY(next) - ls->getY(k);
                    const double la = std::hypot(ax, ay), lb = std::hypot(bx, by);
                    if (la == 0 || lb == 0)
                        continue;
                    const double deg = std::acos(std::clamp((ax * bx + ay * by) / (la * lb), -1.0, 1.0)) * 180 / kPi;
                    if (deg < rule.value) {
                        OGRPoint p(ls->getX(k), ls->getY(k));
                        add(f.fid, tr("Spike: angle %1°").arg(QString::number(deg, 'f', 1)), &p, place(p));
                        ++found;
                    }
                }
            }
        }
        return true;
    }
    case RuleType::DisconnectedLines: {
        if (!needKinds(c, Kind::Line, Kind::None, &other))
            return true;
        const GridIndex idx(A, eps);
        DisjointSet sets(int(A.size()));
        for (int i = 0; i < int(A.size()); ++i) {
            if (c.cancelled())
                return true;
            if (!A[i].geom)
                continue;
            for (int j : idx.query(A[i].env, eps))
                if (j > i && A[j].geom && sets.find(i) != sets.find(j) && A[i].geom->Distance(A[j].geom.get()) <= eps)
                    sets.join(i, j);
        }
        QHash<int, int> size;
        for (int i = 0; i < int(A.size()); ++i)
            if (A[i].geom && !A[i].geom->IsEmpty())
                size[sets.find(i)] += 1;
        int mainSet = -1, best = 0;
        for (auto it = size.cbegin(); it != size.cend(); ++it)
            if (it.value() > best) {
                best = it.value();
                mainSet = it.key();
            }
        for (int i = 0; i < int(A.size()); ++i)
            if (A[i].geom && !A[i].geom->IsEmpty() && sets.find(i) != mainSet)
                add(A[i].fid, tr("Not connected to the main network (%1 line(s) in this group, %2 in the main one)")
                                  .arg(size[sets.find(i)]).arg(best),
                    A[i].geom.get());
        return true;
    }
    default:
        return false;
    }
}

} // namespace cartova::review::detail
