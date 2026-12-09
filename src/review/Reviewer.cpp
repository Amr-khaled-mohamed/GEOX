#include "review/Reviewer.h"
#include "review/ReviewerInternal.h"

#include "data/AttributeSource.h"
#include "data/GdalEnv.h"
#include "data/Subtypes.h"
#include "edit/Validator.h"

#include <QCoreApplication>
#include <QHash>
#include <QSet>

#include <gdal_priv.h>
#include <ogr_geometry.h>
#include <ogr_spatialref.h>
#include <ogrsf_frmts.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <numeric>
#include <vector>

namespace cartova::review {

using namespace detail;

namespace {
QString tr(const char *s) { return QCoreApplication::translate("Reviewer", s); }

struct TypeInfo {
    RuleType type;
    const char *key;
    const char *name;
};
const TypeInfo kTypes[] = {
    {RuleType::InvalidGeometry, "invalid_geometry", QT_TRANSLATE_NOOP("Reviewer", "Invalid Geometry")},
    {RuleType::EmptyGeometry, "empty_geometry", QT_TRANSLATE_NOOP("Reviewer", "Empty / Null Geometry")},
    {RuleType::Multipart, "multipart", QT_TRANSLATE_NOOP("Reviewer", "Multipart Feature")},
    {RuleType::DuplicateGeometry, "duplicate_geometry", QT_TRANSLATE_NOOP("Reviewer", "Duplicate Geometry")},
    {RuleType::SmallFeature, "small_feature", QT_TRANSLATE_NOOP("Reviewer", "Small Area / Short Length")},
    {RuleType::RequiredField, "required_field", QT_TRANSLATE_NOOP("Reviewer", "Required Field (Null Check)")},
    {RuleType::DomainCheck, "domain_check", QT_TRANSLATE_NOOP("Reviewer", "Domain / Subtype Check")},
    {RuleType::AttributeQuery, "attribute_query", QT_TRANSLATE_NOOP("Reviewer", "Attribute Query (SQL)")},
    {RuleType::Overlap, "overlap", QT_TRANSLATE_NOOP("Reviewer", "Polygon Overlap")},
    {RuleType::Gaps, "gaps", QT_TRANSLATE_NOOP("Reviewer", "Polygon Gaps")},
    {RuleType::Dangles, "dangles", QT_TRANSLATE_NOOP("Reviewer", "Dangles (Line Ends)")},
    {RuleType::WithinDistance, "within_distance", QT_TRANSLATE_NOOP("Reviewer", "Features Within Distance")},
    {RuleType::MustBeCoveredBy, "must_be_covered_by", QT_TRANSLATE_NOOP("Reviewer", "Must Be Covered By")},
    // Topology (ArcGIS Pro rule names)
    {RuleType::PolyMustNotOverlapWith, "poly_must_not_overlap_with", QT_TRANSLATE_NOOP("Reviewer", "Polygon: Must Not Overlap With")},
    {RuleType::PolyMustBeCoveredByFeatureClassOf, "poly_must_be_covered_by_fc", QT_TRANSLATE_NOOP("Reviewer", "Polygon: Must Be Covered By Feature Class Of")},
    {RuleType::PolyMustCoverEachOther, "poly_must_cover_each_other", QT_TRANSLATE_NOOP("Reviewer", "Polygon: Must Cover Each Other")},
    {RuleType::PolyBoundaryMustBeCoveredBy, "poly_boundary_covered_by", QT_TRANSLATE_NOOP("Reviewer", "Polygon: Boundary Must Be Covered By")},
    {RuleType::PolyAreaBoundaryMustBeCoveredByBoundaryOf, "poly_area_boundary_covered_by_boundary_of", QT_TRANSLATE_NOOP("Reviewer", "Polygon: Area Boundary Must Be Covered By Boundary Of")},
    {RuleType::PolyContainsPoint, "poly_contains_point", QT_TRANSLATE_NOOP("Reviewer", "Polygon: Contains Point")},
    {RuleType::PolyContainsOnePoint, "poly_contains_one_point", QT_TRANSLATE_NOOP("Reviewer", "Polygon: Contains One Point")},
    {RuleType::LineMustNotOverlap, "line_must_not_overlap", QT_TRANSLATE_NOOP("Reviewer", "Line: Must Not Overlap")},
    {RuleType::LineMustNotIntersect, "line_must_not_intersect", QT_TRANSLATE_NOOP("Reviewer", "Line: Must Not Intersect")},
    {RuleType::LineMustNotIntersectOrTouchInterior, "line_must_not_intersect_or_touch_interior", QT_TRANSLATE_NOOP("Reviewer", "Line: Must Not Intersect Or Touch Interior")},
    {RuleType::LineMustNotSelfOverlap, "line_must_not_self_overlap", QT_TRANSLATE_NOOP("Reviewer", "Line: Must Not Self-Overlap")},
    {RuleType::LineMustNotSelfIntersect, "line_must_not_self_intersect", QT_TRANSLATE_NOOP("Reviewer", "Line: Must Not Self-Intersect")},
    {RuleType::LineMustNotHavePseudoNodes, "line_must_not_have_pseudo_nodes", QT_TRANSLATE_NOOP("Reviewer", "Line: Must Not Have Pseudo Nodes")},
    {RuleType::LineMustNotOverlapWith, "line_must_not_overlap_with", QT_TRANSLATE_NOOP("Reviewer", "Line: Must Not Overlap With")},
    {RuleType::LineMustNotIntersectWith, "line_must_not_intersect_with", QT_TRANSLATE_NOOP("Reviewer", "Line: Must Not Intersect With")},
    {RuleType::LineMustBeCoveredByFeatureClassOf, "line_must_be_covered_by_fc", QT_TRANSLATE_NOOP("Reviewer", "Line: Must Be Covered By Feature Class Of")},
    {RuleType::LineMustBeCoveredByBoundaryOf, "line_must_be_covered_by_boundary_of", QT_TRANSLATE_NOOP("Reviewer", "Line: Must Be Covered By Boundary Of")},
    {RuleType::LineMustBeInside, "line_must_be_inside", QT_TRANSLATE_NOOP("Reviewer", "Line: Must Be Inside")},
    {RuleType::LineEndpointMustBeCoveredBy, "line_endpoint_covered_by", QT_TRANSLATE_NOOP("Reviewer", "Line: Endpoint Must Be Covered By")},
    {RuleType::PointMustBeCoveredByBoundaryOf, "point_covered_by_boundary_of", QT_TRANSLATE_NOOP("Reviewer", "Point: Must Be Covered By Boundary Of")},
    {RuleType::PointMustBeProperlyInside, "point_properly_inside", QT_TRANSLATE_NOOP("Reviewer", "Point: Must Be Properly Inside")},
    {RuleType::PointMustBeCoveredByEndpointOf, "point_covered_by_endpoint_of", QT_TRANSLATE_NOOP("Reviewer", "Point: Must Be Covered By Endpoint Of")},
    {RuleType::PointMustBeCoveredByLine, "point_covered_by_line", QT_TRANSLATE_NOOP("Reviewer", "Point: Point Must Be Covered By Line")},
    {RuleType::PointMustCoincideWith, "point_coincide_with", QT_TRANSLATE_NOOP("Reviewer", "Point: Must Coincide With")},
    {RuleType::PointMustBeDisjoint, "point_disjoint", QT_TRANSLATE_NOOP("Reviewer", "Point: Must Be Disjoint")},
    // Data quality
    {RuleType::UniqueValue, "unique_value", QT_TRANSLATE_NOOP("Reviewer", "Unique Value (No Duplicates)")},
    {RuleType::SliverPolygon, "sliver_polygon", QT_TRANSLATE_NOOP("Reviewer", "Sliver Polygon")},
    {RuleType::DuplicateVertices, "duplicate_vertices", QT_TRANSLATE_NOOP("Reviewer", "Duplicate / Close Vertices")},
    {RuleType::ShortSegment, "short_segment", QT_TRANSLATE_NOOP("Reviewer", "Short Segment")},
    {RuleType::Spike, "spike", QT_TRANSLATE_NOOP("Reviewer", "Spike (Sharp Angle)")},
    {RuleType::DisconnectedLines, "disconnected_lines", QT_TRANSLATE_NOOP("Reviewer", "Disconnected Lines")},
};
QString typeKey(RuleType t)
{
    for (const TypeInfo &i : kTypes)
        if (i.type == t)
            return QString::fromLatin1(i.key);
    return {};
}

QVector<int> sweepOrder(const std::vector<Feat> &f)
{
    QVector<int> idx(f.size());
    std::iota(idx.begin(), idx.end(), 0);
    std::sort(idx.begin(), idx.end(), [&](int a, int b) { return f[a].env.MinX < f[b].env.MinX; });
    return idx;
}



} // namespace

QJsonObject Rule::toJson() const
{
    return {{"id", id},       {"name", name},           {"type", typeKey(type)}, {"layerName", layerName},
            {"source", source}, {"sourceLayer", sourceLayer}, {"otherName", otherName}, {"otherSource", otherSource},
            {"otherLayer", otherLayer}, {"field", field}, {"where", where}, {"value", value},
            {"severity", severity}, {"enabled", enabled}, {"version", version}};
}

Rule Rule::fromJson(const QJsonObject &o)
{
    Rule r;
    r.id = o.value("id").toString();
    r.name = o.value("name").toString();
    const QString k = o.value("type").toString();
    for (const TypeInfo &i : kTypes)
        if (k == QLatin1String(i.key))
            r.type = i.type;
    r.layerName = o.value("layerName").toString();
    r.source = o.value("source").toString();
    r.sourceLayer = o.value("sourceLayer").toString();
    r.otherName = o.value("otherName").toString();
    r.otherSource = o.value("otherSource").toString();
    r.otherLayer = o.value("otherLayer").toString();
    r.field = o.value("field").toString();
    r.where = o.value("where").toString();
    r.value = o.value("value").toDouble();
    r.severity = o.value("severity").toInt(3);
    r.enabled = o.value("enabled").toBool(true);
    r.version = qMax(1, o.value("version").toInt(1));
    return r;
}

QString typeName(RuleType t)
{
    for (const TypeInfo &i : kTypes)
        if (i.type == t)
            return tr(i.name);
    return {};
}

QList<RuleType> allTypes()
{
    QList<RuleType> out;
    for (const TypeInfo &i : kTypes)
        out << i.type;
    return out;
}

bool needsOtherLayer(RuleType t)
{
    switch (t) {
    case RuleType::WithinDistance:
    case RuleType::MustBeCoveredBy:
    case RuleType::PolyMustNotOverlapWith:
    case RuleType::PolyMustBeCoveredByFeatureClassOf:
    case RuleType::PolyMustCoverEachOther:
    case RuleType::PolyBoundaryMustBeCoveredBy:
    case RuleType::PolyAreaBoundaryMustBeCoveredByBoundaryOf:
    case RuleType::PolyContainsPoint:
    case RuleType::PolyContainsOnePoint:
    case RuleType::LineMustNotOverlapWith:
    case RuleType::LineMustNotIntersectWith:
    case RuleType::LineMustBeCoveredByFeatureClassOf:
    case RuleType::LineMustBeCoveredByBoundaryOf:
    case RuleType::LineMustBeInside:
    case RuleType::LineEndpointMustBeCoveredBy:
    case RuleType::PointMustBeCoveredByBoundaryOf:
    case RuleType::PointMustBeProperlyInside:
    case RuleType::PointMustBeCoveredByEndpointOf:
    case RuleType::PointMustBeCoveredByLine:
    case RuleType::PointMustCoincideWith:
        return true;
    default:
        return false;
    }
}
bool needsField(RuleType t) { return t == RuleType::RequiredField || t == RuleType::DomainCheck || t == RuleType::UniqueValue; }

RuleGroup groupOf(RuleType t)
{
    switch (t) {
    case RuleType::RequiredField:
    case RuleType::DomainCheck:
    case RuleType::AttributeQuery:
    case RuleType::UniqueValue:
        return RuleGroup::Attributes;
    case RuleType::Overlap:
    case RuleType::Gaps:
    case RuleType::MustBeCoveredBy:
    case RuleType::PolyMustNotOverlapWith:
    case RuleType::PolyMustBeCoveredByFeatureClassOf:
    case RuleType::PolyMustCoverEachOther:
    case RuleType::PolyBoundaryMustBeCoveredBy:
    case RuleType::PolyAreaBoundaryMustBeCoveredByBoundaryOf:
    case RuleType::PolyContainsPoint:
    case RuleType::PolyContainsOnePoint:
        return RuleGroup::PolygonTopology;
    case RuleType::Dangles:
    case RuleType::Multipart:
    case RuleType::LineMustNotOverlap:
    case RuleType::LineMustNotIntersect:
    case RuleType::LineMustNotIntersectOrTouchInterior:
    case RuleType::LineMustNotSelfOverlap:
    case RuleType::LineMustNotSelfIntersect:
    case RuleType::LineMustNotHavePseudoNodes:
    case RuleType::LineMustNotOverlapWith:
    case RuleType::LineMustNotIntersectWith:
    case RuleType::LineMustBeCoveredByFeatureClassOf:
    case RuleType::LineMustBeCoveredByBoundaryOf:
    case RuleType::LineMustBeInside:
    case RuleType::LineEndpointMustBeCoveredBy:
        return RuleGroup::LineTopology;
    case RuleType::PointMustBeCoveredByBoundaryOf:
    case RuleType::PointMustBeProperlyInside:
    case RuleType::PointMustBeCoveredByEndpointOf:
    case RuleType::PointMustBeCoveredByLine:
    case RuleType::PointMustCoincideWith:
    case RuleType::PointMustBeDisjoint:
        return RuleGroup::PointTopology;
    case RuleType::WithinDistance:
    case RuleType::SliverPolygon:
    case RuleType::DuplicateVertices:
    case RuleType::ShortSegment:
    case RuleType::Spike:
    case RuleType::DisconnectedLines:
        return RuleGroup::DataQuality;
    default:
        return RuleGroup::Geometry;
    }
}

QString groupName(RuleGroup g)
{
    switch (g) {
    case RuleGroup::Geometry: return tr("Geometry");
    case RuleGroup::Attributes: return tr("Attributes");
    case RuleGroup::PolygonTopology: return tr("Topology: Polygon");
    case RuleGroup::LineTopology: return tr("Topology: Line");
    case RuleGroup::PointTopology: return tr("Topology: Point");
    case RuleGroup::DataQuality: return tr("Data Quality");
    }
    return {};
}

bool isTopologyRule(RuleType t)
{
    const RuleGroup g = groupOf(t);
    return g == RuleGroup::PolygonTopology || g == RuleGroup::LineTopology || g == RuleGroup::PointTopology;
}
// Every check takes a SQL where: for Attribute Query it finds the errors, for the others it limits
// the features checked (like the filter of a Pro Data Reviewer rule).
bool needsWhere(RuleType) { return true; }

QString valueLabel(RuleType t)
{
    switch (t) {
    case RuleType::SmallFeature: return tr("Minimum area / length:");
    case RuleType::Overlap: return tr("Ignore overlaps smaller than (area):");
    case RuleType::Gaps: return tr("Ignore gaps smaller than (area):");
    case RuleType::Dangles: return tr("Connection tolerance:");
    case RuleType::WithinDistance: return tr("Distance:");
    case RuleType::MustBeCoveredBy: return tr("Tolerance:");
    case RuleType::PolyMustNotOverlapWith: return tr("Ignore overlaps smaller than (area):");
    case RuleType::PolyMustBeCoveredByFeatureClassOf:
    case RuleType::PolyMustCoverEachOther: return tr("Ignore uncovered areas smaller than (area):");
    case RuleType::SliverPolygon: return tr("Thinness below (0-1, e.g. 0.1):");
    case RuleType::DuplicateVertices: return tr("Vertices closer than:");
    case RuleType::ShortSegment: return tr("Segments shorter than:");
    case RuleType::Spike: return tr("Angles below (degrees):");
    case RuleType::UniqueValue:
    case RuleType::PolyContainsPoint:
    case RuleType::PolyContainsOnePoint: return {};
    default:
        return isTopologyRule(t) || t == RuleType::DisconnectedLines ? tr("XY tolerance:") : QString();
    }
}

QVector<Finding> run(const QVector<Rule> &rules, const RunOptions &opt, QStringList *log)
{
    QVector<Finding> out;
    int ruleNo = 0;
    const int ruleCount = int(std::count_if(rules.begin(), rules.end(), [](const Rule &r) { return r.enabled; }));
    for (const Rule &rule : rules) {
        if (!rule.enabled)
            continue;
        ++ruleNo;
        if (opt.cancel && *opt.cancel) {
            log->append(tr("Cancelled."));
            break;
        }
        if (opt.progress)
            opt.progress(ruleNo, ruleCount, rule.name);
        const int before = out.size();
        LayerData d = readLayer(rule.source, rule.sourceLayer, rule.where, opt.extent, opt.mapCrs);
        if (!d.error.isEmpty()) {
            log->append(QStringLiteral("%1: %2").arg(rule.name, d.error));
            continue;
        }
        const Output o(d.srs.get(), opt.mapCrs);
        auto addAny = [&](qint64 fid, const QString &desc, const OGRGeometry *g, const QString &place, bool onOther) {
            if (out.size() - before >= opt.maxFindingsPerRule)
                return;
            Finding f;
            f.ruleId = rule.id;
            f.ruleName = rule.name;
            f.ruleVersion = rule.version;
            f.ruleType = typeName(rule.type);
            f.severity = rule.severity;
            f.layerName = onOther ? rule.otherName : rule.layerName;
            f.source = onOther ? rule.otherSource : rule.source;
            f.sourceLayer = onOther ? rule.otherLayer : rule.sourceLayer;
            f.fid = fid;
            f.description = desc;
            f.wkt = o.wkt(g);
            f.key = QStringLiteral("%1|%2|%3|%4").arg(rule.id, f.sourceLayer).arg(fid).arg(place);
            out.append(f);
        };
        auto add = [&](qint64 fid, const QString &desc, const OGRGeometry *g, const QString &place = {}) {
            addAny(fid, desc, g, place, false);
        };
        auto cancelled = [&] { return opt.cancel && *opt.cancel; };
        const std::vector<Feat> &F = d.feats;

        switch (rule.type) {
        case RuleType::InvalidGeometry:
            for (const Feat &f : F)
                if (f.geom && !f.geom->IsEmpty()) {
                    CPLPushErrorHandler(CPLQuietErrorHandler); // GEOS prints the reason as a warning
                    CPLErrorReset();
                    const bool valid = f.geom->IsValid();
                    const QString reason = QString::fromUtf8(CPLGetLastErrorMsg());
                    CPLPopErrorHandler();
                    if (!valid)
                        add(f.fid, reason.isEmpty() ? tr("Invalid geometry") : tr("Invalid geometry: %1").arg(reason), f.geom.get());
                }
            break;
        case RuleType::EmptyGeometry:
            for (const Feat &f : F)
                if (!f.geom || f.geom->IsEmpty())
                    add(f.fid, f.geom ? tr("Empty geometry") : tr("Null geometry"), nullptr);
            break;
        case RuleType::Multipart:
            for (const Feat &f : F)
                if (f.geom && OGR_GT_IsSubClassOf(f.geom->getGeometryType(), wkbGeometryCollection) &&
                    f.geom->toGeometryCollection()->getNumGeometries() > 1)
                    add(f.fid, tr("%1 parts").arg(f.geom->toGeometryCollection()->getNumGeometries()), f.geom.get());
            break;
        case RuleType::DuplicateGeometry: {
            QHash<QByteArray, qint64> seen;
            for (const Feat &f : F) {
                if (!f.geom || f.geom->IsEmpty())
                    continue;
                QByteArray wkb(f.geom->WkbSize(), Qt::Uninitialized);
                f.geom->exportToWkb(wkbNDR, reinterpret_cast<unsigned char *>(wkb.data()));
                if (const auto it = seen.constFind(wkb); it != seen.cend())
                    add(f.fid, tr("Same shape as feature %1").arg(*it), f.geom.get());
                else
                    seen.insert(wkb, f.fid);
            }
            break;
        }
        case RuleType::SmallFeature:
            for (const Feat &f : F)
                if (f.geom && !f.geom->IsEmpty())
                    if (const double s = sizeOf(f.geom.get()); s < rule.value)
                        add(f.fid, tr("Size %1 < %2").arg(num(s), num(rule.value)), f.geom.get());
            break;
        case RuleType::AttributeQuery:
            for (const Feat &f : F)
                add(f.fid, tr("Matches: %1").arg(rule.where), f.geom.get());
            break;
        case RuleType::RequiredField:
        case RuleType::DomainCheck: {
            QString err;
            auto src = AttributeSource::open(rule.source, rule.sourceLayer, &err);
            if (!src) {
                log->append(QStringLiteral("%1: %2").arg(rule.name, err));
                break;
            }
            const SubtypeInfo st = readSubtypes(rule.source, rule.sourceLayer);
            int fieldIdx = -1;
            for (int c = 0; c < src->fields().size(); ++c)
                if (src->fields()[c].name.compare(rule.field, Qt::CaseInsensitive) == 0)
                    fieldIdx = c;
            if (rule.type == RuleType::RequiredField && fieldIdx < 0) {
                log->append(tr("%1: field %2 not found.").arg(rule.name, rule.field));
                break;
            }
            for (const Feat &f : F) {
                if (cancelled())
                    break;
                const QVariantList row = src->row(f.fid);
                if (rule.type == RuleType::RequiredField) {
                    const QVariant v = row.value(fieldIdx);
                    if (v.isNull() || v.toString().trimmed().isEmpty())
                        add(f.fid, tr("%1 is empty").arg(rule.field), f.geom.get(), rule.field);
                    continue;
                }
                QVariantMap current, nonNull;
                for (int c = 0; c < src->fields().size(); ++c) {
                    current.insert(src->fields()[c].name, row.value(c));
                    if (!row.value(c).isNull())
                        nonNull.insert(src->fields()[c].name, row.value(c)); // NULLs: RequiredField's job
                }
                for (const QString &p : validateRow(*src, st, current, nonNull)) {
                    const QString place = p.section(QLatin1Char(':'), 0, 0);
                    if (!rule.field.isEmpty() && place.trimmed().compare(rule.field, Qt::CaseInsensitive) != 0)
                        continue; // the rule checks one field only
                    add(f.fid, p, f.geom.get(), place);
                }
            }
            break;
        }
        case RuleType::Overlap: {
            const QVector<int> order = sweepOrder(F);
            for (int a = 0; a < order.size() && !cancelled(); ++a) {
                const Feat &fa = F[order[a]];
                if (!fa.geom)
                    continue;
                for (int b = a + 1; b < order.size() && F[order[b]].env.MinX <= fa.env.MaxX; ++b) {
                    const Feat &fb = F[order[b]];
                    if (!fb.geom || !envNear(fa.env, fb.env, 0))
                        continue;
                    if (!fa.geom->Intersects(fb.geom.get()))
                        continue;
                    CPLPushErrorHandler(CPLQuietErrorHandler);
                    std::unique_ptr<OGRGeometry> inter(fa.geom->Intersection(fb.geom.get()));
                    CPLPopErrorHandler();
                    if (!inter || inter->IsEmpty())
                        continue;
                    const double area = OGR_G_Area(OGRGeometry::ToHandle(inter.get()));
                    if (area > std::max(rule.value, 1e-9))
                        add(fa.fid, tr("Overlaps feature %1 (area %2)").arg(fb.fid).arg(num(area)), inter.get(),
                            QString::number(fb.fid));
                }
            }
            break;
        }
        case RuleType::Gaps: {
            OGRMultiPolygon all;
            for (const Feat &f : F)
                if (f.geom && !f.geom->IsEmpty()) {
                    const OGRwkbGeometryType t = wkbFlatten(f.geom->getGeometryType());
                    if (t == wkbPolygon)
                        all.addGeometry(f.geom.get());
                    else if (t == wkbMultiPolygon)
                        for (const OGRPolygon *p : *f.geom->toMultiPolygon())
                            all.addGeometry(p);
                }
            CPLPushErrorHandler(CPLQuietErrorHandler);
            std::unique_ptr<OGRGeometry> u(all.UnionCascaded());
            CPLPopErrorHandler();
            if (!u) {
                log->append(tr("%1: the union of the polygons failed (invalid geometries? run Invalid Geometry first).").arg(rule.name));
                break;
            }
            auto holes = [&](const OGRPolygon *p) {
                for (int r = 0; r < p->getNumInteriorRings(); ++r) {
                    OGRPolygon gap;
                    gap.addRing(p->getInteriorRing(r));
                    const double area = gap.get_Area();
                    if (area > rule.value) {
                        OGRPoint c;
                        gap.Centroid(&c);
                        add(-1, tr("Gap of area %1").arg(num(area)), &gap,
                            QStringLiteral("%1,%2").arg(std::round(c.getX())).arg(std::round(c.getY())));
                    }
                }
            };
            if (wkbFlatten(u->getGeometryType()) == wkbPolygon)
                holes(u->toPolygon());
            else if (wkbFlatten(u->getGeometryType()) == wkbMultiPolygon)
                for (const OGRPolygon *p : *u->toMultiPolygon())
                    holes(p);
            break;
        }
        case RuleType::Dangles: {
            const double tol = std::max(rule.value, 0.0);
            const QVector<int> order = sweepOrder(F);
            QVector<int> pos(F.size());
            for (int k = 0; k < order.size(); ++k)
                pos[order[k]] = k;
            for (int i = 0; i < F.size() && !cancelled(); ++i) {
                const Feat &f = F[i];
                if (!f.geom)
                    continue;
                QVector<const OGRLineString *> lines;
                const OGRwkbGeometryType t = wkbFlatten(f.geom->getGeometryType());
                if (t == wkbLineString)
                    lines << f.geom->toLineString();
                else if (t == wkbMultiLineString)
                    for (const OGRLineString *ls : *f.geom->toMultiLineString())
                        lines << ls;
                for (const OGRLineString *ls : lines) {
                    if (ls->getNumPoints() < 2 || ls->get_IsClosed())
                        continue;
                    for (int end = 0; end < 2; ++end) {
                        OGRPoint p;
                        ls->getPoint(end == 0 ? 0 : ls->getNumPoints() - 1, &p);
                        bool connected = false;
                        // The other parts of the same feature count, the end's own segment does not.
                        for (const OGRLineString *other : lines)
                            if (other != ls && other->Distance(&p) <= tol)
                                connected = true;
                        for (int k = pos[i] - 1; !connected && k >= 0; --k) {
                            const Feat &g = F[order[k]];
                            if (g.geom && p.getX() >= g.env.MinX - tol && p.getX() <= g.env.MaxX + tol &&
                                p.getY() >= g.env.MinY - tol && p.getY() <= g.env.MaxY + tol && g.geom->Distance(&p) <= tol)
                                connected = true;
                        }
                        for (int k = pos[i] + 1; !connected && k < order.size() && F[order[k]].env.MinX <= p.getX() + tol; ++k) {
                            const Feat &g = F[order[k]];
                            if (g.geom && p.getY() >= g.env.MinY - tol && p.getY() <= g.env.MaxY + tol &&
                                p.getX() <= g.env.MaxX + tol && g.geom->Distance(&p) <= tol)
                                connected = true;
                        }
                        if (!connected)
                            add(f.fid, end == 0 ? tr("Dangling start point") : tr("Dangling end point"), &p,
                                end == 0 ? QStringLiteral("start") : QStringLiteral("end"));
                    }
                }
            }
            break;
        }
        case RuleType::WithinDistance:
        case RuleType::MustBeCoveredBy: {
            const bool same = rule.otherSource.isEmpty() ||
                              (rule.otherSource == rule.source && rule.otherLayer == rule.sourceLayer);
            LayerData od = same ? LayerData{} : readLayer(rule.otherSource, rule.otherLayer, {}, opt.extent, opt.mapCrs);
            if (!od.error.isEmpty()) {
                log->append(QStringLiteral("%1: %2").arg(rule.name, od.error));
                break;
            }
            if (!same && od.srs && d.srs && !od.srs->IsSame(d.srs.get())) { // compare in the first layer's CRS
                std::unique_ptr<OGRCoordinateTransformation> ct(OGRCreateCoordinateTransformation(od.srs.get(), d.srs.get()));
                for (Feat &f : od.feats)
                    if (f.geom && ct) {
                        f.geom->transform(ct.get());
                        f.geom->getEnvelope(&f.env);
                    }
            }
            const std::vector<Feat> &G = same ? F : od.feats;
            const QVector<int> order = sweepOrder(G);
            const double tol = std::max(rule.value, 0.0);
            for (const Feat &f : F) {
                if (cancelled() || !f.geom || f.geom->IsEmpty())
                    continue;
                // First candidate whose MinX could reach f (binary search on the sorted order).
                bool hit = false; // candidates: sorted by MinX, stop once they start right of f
                for (auto it = order.begin(); it != order.end() && G[*it].env.MinX <= f.env.MaxX + tol && !hit; ++it) {
                    const Feat &g = G[*it];
                    if (!g.geom || (same && g.fid == f.fid) || !envNear(f.env, g.env, tol))
                        continue;
                    if (rule.type == RuleType::WithinDistance) {
                        const double dist = f.geom->Distance(g.geom.get());
                        if (dist < tol) {
                            add(f.fid, tr("%1 m from %2 feature %3").arg(num(dist), same ? rule.layerName : rule.otherName).arg(g.fid),
                                f.geom.get(), QString::number(g.fid));
                            if (!same)
                                hit = true; // one finding per feature against another layer
                        }
                    } else {
                        std::unique_ptr<OGRGeometry> buf(tol > 0 ? g.geom->Buffer(tol) : g.geom->clone());
                        if (buf && buf->Contains(f.geom.get()))
                            hit = true;
                    }
                }
                if (rule.type == RuleType::MustBeCoveredBy && !hit)
                    add(f.fid, tr("Not covered by %1").arg(same ? rule.layerName : rule.otherName), f.geom.get());
            }
            break;
        }
        default: {
            std::unique_ptr<LayerData> other;
            bool otherTried = false;
            TopoContext c{rule, d, opt, log, addAny, cancelled, [&]() -> LayerData * {
                              if (!otherTried) {
                                  otherTried = true;
                                  const bool same = rule.otherSource.isEmpty() ||
                                                    (rule.otherSource == rule.source && rule.otherLayer == rule.sourceLayer);
                                  if (same) {
                                      log->append(tr("%1: choose another layer for this rule.").arg(rule.name));
                                      return nullptr;
                                  }
                                  other = std::make_unique<LayerData>(readLayer(rule.otherSource, rule.otherLayer, {}, opt.extent, opt.mapCrs));
                                  if (!other->error.isEmpty()) {
                                      log->append(QStringLiteral("%1: %2").arg(rule.name, other->error));
                                      other.reset();
                                      return nullptr;
                                  }
                                  reproject(*other, d.srs.get());
                              }
                              return other.get();
                          }};
            runTopology(c);
            break;
        }
        }
        log->append(tr("%1: %2 finding(s)").arg(rule.name).arg(out.size() - before));
    }
    return out;
}

} // namespace cartova::review
