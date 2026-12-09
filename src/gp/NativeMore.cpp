// More GEOX tools with ArcGIS Pro's names and parameters, on GDAL / GEOS:
//   Join Field (management), Eliminate (management), Smooth Line / Smooth Polygon (cartography),
//   Raster Calculator, Zonal Statistics, Zonal Statistics as Table (sa).
#include "gp/NativeCommon.h"

#include "data/GdalEnv.h"

#include <QDir>
#include <QHash>
#include <QObject>
#include <QRegularExpression>
#include <QSet>

#include <gdal_alg.h>
#include <gdal_utils.h>
#include <ogr_api.h>
#include <ogr_geometry.h>
#include <ogr_spatialref.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <numbers>
#include <vector>

namespace cartova::gp::native {

using namespace def;
using namespace util;

namespace {

QString tr(const char *s) { return QObject::tr(s); }
const QString kDM = QStringLiteral("Data Management Tools");
const QString kCarto = QStringLiteral("Cartography Tools");
const QString kSA = QStringLiteral("Spatial Analyst Tools");
const QStringList kPolygon{QStringLiteral("Polygon")};
const QStringList kLine{QStringLiteral("Polyline")};
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr float kFloatNoData = -3.4028234663852886e+38f; // ArcGIS's NoData for 32-bit float rasters

int CPL_STDCALL gdalProgress(double complete, const char *, void *user)
{
    auto *ctx = static_cast<Ctx *>(user);
    if (ctx->progress)
        ctx->progress(complete);
    return ctx->cancelled() ? FALSE : TRUE;
}

GDALDatasetUniquePtr openRaster(const QString &path, Ctx &ctx)
{
    const QString p = QDir::fromNativeSeparators(path.trimmed());
    GDALDatasetUniquePtr ds(GDALDataset::Open(gdal::openName(p).constData(), GDAL_OF_RASTER | GDAL_OF_READONLY));
    if (!ds)
        ctx.fail(tr("ERROR 000865: Input raster %1 does not exist or is not supported. %2").arg(QDir::toNativeSeparators(path), gdal::lastErrorMessage()));
    return ds;
}

QString keyOf(const OGRFeature *f, int field)
{
    if (field < 0 || !f->IsFieldSetAndNotNull(field))
        return {};
    const OGRFieldType t = f->GetFieldDefnRef(field)->GetType();
    if (t == OFTInteger || t == OFTInteger64)
        return QString::number(f->GetFieldAsInteger64(field));
    if (t == OFTReal) {
        const double v = f->GetFieldAsDouble(field);
        return v == std::floor(v) && std::abs(v) < 9e15 ? QString::number(qint64(v)) : QString::number(v, 'g', 15);
    }
    return QString::fromUtf8(f->GetFieldAsString(field)).trimmed();
}

// =============================================================================================
// Join Field: adds fields of a table to a layer by a common key (in place, like Pro).
// =============================================================================================
bool joinField(const Args &a, Ctx &ctx)
{
    InLayer join;
    if (!openIn(str(a, "join_table"), false, join, ctx))
        return false;
    const OGRFeatureDefn *jd = join.layer->GetLayerDefn();
    const int jKey = jd->GetFieldIndex(str(a, "join_field").toUtf8().constData());
    if (jKey < 0)
        return ctx.fail(tr("ERROR 000728: Field %1 does not exist within table").arg(str(a, "join_field")));
    QVector<int> jFields;
    const QStringList wanted = list(a, "fields");
    for (int i = 0; i < jd->GetFieldCount(); ++i) {
        const QString n = QString::fromUtf8(jd->GetFieldDefn(i)->GetNameRef());
        if (i == jKey && wanted.isEmpty())
            continue; // the key is already in the input (Pro skips it when all fields are transferred)
        if (isSystemField(n))
            continue;
        if (wanted.isEmpty() || wanted.contains(n, Qt::CaseInsensitive))
            jFields << i;
    }
    for (const QString &w : wanted)
        if (jd->GetFieldIndex(w.toUtf8().constData()) < 0)
            return ctx.fail(tr("ERROR 000728: Field %1 does not exist within table").arg(w));
    if (jFields.isEmpty())
        return ctx.fail(tr("ERROR: there are no fields to transfer."));

    // Key -> values of the first matching row (Pro: the first match is used).
    QHash<QString, std::shared_ptr<OGRFeature>> rows;
    join.layer->ResetReading();
    for (OGRFeature *raw = join.layer->GetNextFeature(); raw; raw = join.layer->GetNextFeature()) {
        std::shared_ptr<OGRFeature> f(raw, [](OGRFeature *p) { OGRFeature::DestroyFeature(p); });
        const QString k = keyOf(f.get(), jKey);
        if (!k.isEmpty() && !rows.contains(k))
            rows.insert(k, f);
    }

    InLayer in;
    if (!openIn(str(a, "in_data"), true, in, ctx))
        return false;
    const int iKey = in.layer->GetLayerDefn()->GetFieldIndex(str(a, "in_field").toUtf8().constData());
    if (iKey < 0)
        return ctx.fail(tr("ERROR 000728: Field %1 does not exist within table").arg(str(a, "in_field")));

    // New fields: same type and length; a name that exists gets _1, _2 (Pro).
    QVector<QPair<int, int>> map; // join index -> input index
    for (int j : std::as_const(jFields)) {
        const OGRFieldDefn *src = jd->GetFieldDefn(j);
        QString name = QString::fromUtf8(src->GetNameRef());
        for (int n = 1; in.layer->GetLayerDefn()->GetFieldIndex(name.toUtf8().constData()) >= 0; ++n)
            name = QString::fromUtf8(src->GetNameRef()) + QLatin1Char('_') + QString::number(n);
        OGRFieldDefn fd(src);
        fd.SetName(name.toUtf8().constData());
        fd.SetNullable(TRUE);
        fd.SetDefault(nullptr);
        fd.SetUnique(FALSE);
        if (in.layer->CreateField(&fd) != OGRERR_NONE)
            return ctx.fail(tr("ERROR: cannot add field %1: %2").arg(name, gdal::lastErrorMessage()));
        map.append({j, in.layer->GetLayerDefn()->GetFieldIndex(name.toUtf8().constData())});
        ctx.info(tr("Field %1 added.").arg(name));
    }

    std::vector<std::unique_ptr<OGRFeature>> updates;
    const GIntBig total = in.layer->GetFeatureCount();
    GIntBig n = 0, matched = 0;
    in.layer->ResetReading();
    for (OGRFeature *raw = in.layer->GetNextFeature(); raw; raw = in.layer->GetNextFeature()) {
        std::unique_ptr<OGRFeature> f(raw);
        if (!tick(ctx, ++n, total))
            return false;
        const auto it = rows.constFind(keyOf(f.get(), iKey));
        if (it == rows.cend())
            continue;
        for (const auto &[j, i] : std::as_const(map)) {
            if (!(*it)->IsFieldSetAndNotNull(j))
                continue;
            if (const OGRField *raw = (*it)->GetRawFieldRef(j))
                f->SetField(i, raw);
        }
        ++matched;
        updates.push_back(std::move(f));
    }
    in.ds->StartTransaction();
    for (auto &f : updates)
        if (in.layer->SetFeature(f.get()) != OGRERR_NONE) {
            in.ds->RollbackTransaction();
            return ctx.fail(tr("ERROR: cannot update ObjectID %1: %2").arg(f->GetFID()).arg(gdal::lastErrorMessage()));
        }
    in.ds->CommitTransaction();
    ctx.changed << in.arcPath;
    ctx.info(tr("%L1 of %L2 record(s) matched a row of the join table.").arg(matched).arg(total));
    return true;
}

// =============================================================================================
// Eliminate: merges the chosen (sliver) polygons into the neighbour with the largest area or the
// longest shared border. Pro uses the layer's selection; GEOX takes the same choice as an
// expression ("Shape_Area < 5").
// =============================================================================================
double curveLength(const OGRGeometry *g)
{
    if (!g || g->IsEmpty())
        return 0;
    const OGRwkbGeometryType t = wkbFlatten(g->getGeometryType());
    if (OGR_GT_IsCurve(t))
        return g->toCurve()->get_Length();
    if (OGR_GT_IsSubClassOf(t, wkbGeometryCollection)) {
        double sum = 0;
        for (const OGRGeometry *p : *g->toGeometryCollection())
            sum += curveLength(p);
        return sum;
    }
    return 0; // points: the polygons only touch at a corner
}

double sharedLength(const OGRGeometry *a, const OGRGeometry *b)
{
    std::unique_ptr<OGRGeometry> ba(a->Boundary()), bb(b->Boundary());
    if (!ba || !bb)
        return 0;
    std::unique_ptr<OGRGeometry> x(ba->Intersection(bb.get()));
    return curveLength(x.get());
}

bool eliminate(const Args &a, Ctx &ctx)
{
    InLayer in;
    if (!openIn(str(a, "in_features"), false, in, ctx))
        return false;
    if (util::dimensionOf(in.layer->GetGeomType()) != 2)
        return ctx.fail(tr("ERROR 000365: Invalid geometry type: the input must be polygons."));
    const QString expr = str(a, "expression");
    if (expr.isEmpty())
        return ctx.fail(tr("ERROR 000735: Expression (polygons to eliminate): Value is required"));
    const bool byLength = str(a, "selection", QStringLiteral("AREA")).compare(QLatin1String("LENGTH"), Qt::CaseInsensitive) == 0;

    auto fidsWhere = [&](const QString &where, QSet<GIntBig> &out) {
        if (where.isEmpty())
            return true;
        if (in.layer->SetAttributeFilter(where.toUtf8().constData()) != OGRERR_NONE)
            return ctx.fail(tr("ERROR 000358: Invalid expression %1").arg(where));
        in.layer->ResetReading();
        for (OGRFeatureUniquePtr f(in.layer->GetNextFeature()); f; f.reset(in.layer->GetNextFeature()))
            out.insert(f->GetFID());
        in.layer->SetAttributeFilter(nullptr);
        return true;
    };
    QSet<GIntBig> chosen, excluded;
    if (!fidsWhere(expr, chosen) || !fidsWhere(str(a, "ex_where_clause"), excluded))
        return false;

    struct Poly {
        std::unique_ptr<OGRFeature> f;
        std::unique_ptr<OGRGeometry> g;
        OGREnvelope env;
        bool sliver = false, keep = true, fixed = false;
    };
    std::vector<Poly> polys;
    in.layer->ResetReading();
    for (OGRFeature *raw = in.layer->GetNextFeature(); raw; raw = in.layer->GetNextFeature()) {
        Poly p;
        p.f.reset(raw);
        if (const OGRGeometry *g = raw->GetGeometryRef()) {
            p.g.reset(g->clone());
            p.g->getEnvelope(&p.env);
        }
        p.sliver = p.g && chosen.contains(raw->GetFID()) && !excluded.contains(raw->GetFID());
        p.fixed = excluded.contains(raw->GetFID());
        polys.push_back(std::move(p));
    }
    // Exclusion features: polygons whose boundary touches them are not merged across.
    std::vector<std::unique_ptr<OGRGeometry>> exclusion;
    if (const QString ex = str(a, "ex_features"); !ex.isEmpty()) {
        InLayer el;
        if (!openIn(ex, false, el, ctx))
            return false;
        el.layer->ResetReading();
        for (OGRFeatureUniquePtr f(el.layer->GetNextFeature()); f; f.reset(el.layer->GetNextFeature()))
            if (const OGRGeometry *g = f->GetGeometryRef())
                exclusion.emplace_back(g->getDimension() == 2 ? g->Boundary() : g->clone());
    }

    // Smallest slivers first, as Pro does.
    std::vector<size_t> order;
    for (size_t i = 0; i < polys.size(); ++i)
        if (polys[i].sliver)
            order.push_back(i);
    std::sort(order.begin(), order.end(), [&](size_t x, size_t y) {
        return OGR_G_Area(OGRGeometry::ToHandle(polys[x].g.get())) < OGR_G_Area(OGRGeometry::ToHandle(polys[y].g.get()));
    });
    GIntBig merged = 0, left = 0, done = 0;
    for (size_t si : order) {
        if (!tick(ctx, ++done, GIntBig(order.size())))
            return false;
        Poly &s = polys[si];
        if (!s.keep)
            continue;
        size_t best = SIZE_MAX;
        double bestScore = 0;
        for (size_t j = 0; j < polys.size(); ++j) {
            Poly &n = polys[j];
            if (j == si || !n.keep || !n.g || n.sliver || !n.env.Intersects(s.env))
                continue;
            const double shared = sharedLength(s.g.get(), n.g.get());
            if (shared <= 0)
                continue;
            if (!exclusion.empty()) {
                std::unique_ptr<OGRGeometry> bs(s.g->Boundary()), bn(n.g->Boundary());
                std::unique_ptr<OGRGeometry> border(bs && bn ? bs->Intersection(bn.get()) : nullptr);
                bool blocked = false;
                for (const auto &e : exclusion)
                    if (border && e && border->Intersects(e.get())) {
                        std::unique_ptr<OGRGeometry> on(border->Intersection(e.get()));
                        blocked = curveLength(on.get()) > 0;
                        if (blocked)
                            break;
                    }
                if (blocked)
                    continue;
            }
            const double score = byLength ? shared : OGR_G_Area(OGRGeometry::ToHandle(n.g.get()));
            if (best == SIZE_MAX || score > bestScore) {
                best = j;
                bestScore = score;
            }
        }
        if (best == SIZE_MAX) {
            ++left;
            continue;
        }
        std::unique_ptr<OGRGeometry> u(polys[best].g->Union(s.g.get()));
        if (!u) {
            ++left;
            continue;
        }
        polys[best].g = std::move(u);
        polys[best].g->getEnvelope(&polys[best].env);
        s.keep = false;
        ++merged;
    }

    OutLayer out;
    if (!createOut(str(a, "out_feature_class"), in.layer->GetSpatialRef(), in.layer->GetGeomType(), out, ctx))
        return false;
    const QVector<int> map = addFields(in.layer->GetLayerDefn(), out.layer);
    for (Poly &p : polys) {
        if (!p.keep)
            continue;
        OGRFeatureUniquePtr o(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
        copyValues(p.f.get(), o.get(), map);
        if (p.g)
            o->SetGeometryDirectly(p.g.release());
        write(out, o.get(), ctx);
    }
    ctx.info(tr("%L1 polygon(s) eliminated.").arg(merged));
    if (left)
        ctx.warn(tr("%L1 chosen polygon(s) had no neighbour to merge into and were kept.").arg(left));
    return finish(out, ctx);
}

// =============================================================================================
// Smooth Line / Smooth Polygon: PAEK (Polynomial Approximation with Exponential Kernel).
// The line is resampled, then each point is replaced by the Gaussian-weighted average of the
// points within the smoothing tolerance along the line; the ends of open lines stay fixed.
// =============================================================================================
struct XY {
    double x, y;
};

std::vector<XY> resample(const std::vector<XY> &pts, double step, bool closed)
{
    std::vector<XY> out;
    if (pts.size() < 2)
        return pts;
    out.push_back(pts.front());
    double carry = 0;
    for (size_t i = 1; i < pts.size(); ++i) {
        const XY a = pts[i - 1], b = pts[i];
        const double len = std::hypot(b.x - a.x, b.y - a.y);
        double t = step - carry;
        while (t < len) {
            out.push_back({a.x + (b.x - a.x) * t / len, a.y + (b.y - a.y) * t / len});
            t += step;
        }
        carry = len - (t - step);
    }
    if (closed) {
        if (std::hypot(out.back().x - pts.back().x, out.back().y - pts.back().y) < step * 0.3)
            out.pop_back(); // drop the near-duplicate of the start
    } else {
        if (std::hypot(out.back().x - pts.back().x, out.back().y - pts.back().y) > step * 1e-6)
            out.push_back(pts.back());
    }
    return out;
}

std::vector<XY> paek(const std::vector<XY> &pts, double tol, bool closed, bool fixEnds)
{
    if (pts.size() < 3 || tol <= 0)
        return pts;
    double length = 0;
    for (size_t i = 1; i < pts.size(); ++i)
        length += std::hypot(pts[i].x - pts[i - 1].x, pts[i].y - pts[i - 1].y);
    const double step = std::max(tol / 10.0, length / 200000.0);
    std::vector<XY> r = resample(pts, step, closed);
    const int n = int(r.size());
    if (n < 3)
        return pts;
    const int half = std::max(1, int(std::round(tol / 2.0 / step)));
    const double sigma = tol / 6.0; // the kernel reaches ~0 at tol/2
    std::vector<double> w(half + 1);
    for (int k = 0; k <= half; ++k)
        w[k] = std::exp(-0.5 * std::pow(k * step / sigma, 2));
    std::vector<XY> s(n);
    for (int i = 0; i < n; ++i) {
        if (!closed && fixEnds && (i == 0 || i == n - 1)) {
            s[i] = r[i];
            continue;
        }
        double sx = 0, sy = 0, sw = 0;
        for (int k = -half; k <= half; ++k) {
            int j = i + k;
            if (closed)
                j = ((j % n) + n) % n;
            else if (j < 0 || j >= n)
                continue;
            sx += r[j].x * w[std::abs(k)];
            sy += r[j].y * w[std::abs(k)];
            sw += w[std::abs(k)];
        }
        s[i] = {sx / sw, sy / sw};
    }
    if (!closed && fixEnds) {
        // Blend the first and last half window so the fixed ends join smoothly.
        for (int i = 1; i < std::min(half, n / 2); ++i) {
            const double t = double(i) / half;
            s[i] = {r[i].x * (1 - t) + s[i].x * t, r[i].y * (1 - t) + s[i].y * t};
            const int e = n - 1 - i;
            s[e] = {r[e].x * (1 - t) + s[e].x * t, r[e].y * (1 - t) + s[e].y * t};
        }
    }
    if (closed)
        s.push_back(s.front());
    return s;
}

std::vector<XY> pointsOf(const OGRLineString *l)
{
    std::vector<XY> p;
    p.reserve(l->getNumPoints());
    for (int i = 0; i < l->getNumPoints(); ++i)
        p.push_back({l->getX(i), l->getY(i)});
    return p;
}

void setPoints(OGRLineString *l, const std::vector<XY> &p)
{
    l->empty();
    l->setNumPoints(int(p.size()), FALSE);
    for (size_t i = 0; i < p.size(); ++i)
        l->setPoint(int(i), p[i].x, p[i].y);
}

OGRGeometry *smoothGeometry(const OGRGeometry *g, double tol, bool fixEnds)
{
    const OGRwkbGeometryType t = wkbFlatten(g->getGeometryType());
    if (t == wkbLineString) {
        const auto *l = g->toLineString();
        auto *o = new OGRLineString;
        const bool closed = l->get_IsClosed() && !fixEnds;
        std::vector<XY> p = pointsOf(l);
        if (closed && p.size() > 1)
            p.pop_back();
        setPoints(o, paek(p, tol, closed, fixEnds));
        return o;
    }
    if (t == wkbPolygon) {
        auto *o = new OGRPolygon;
        for (const OGRLinearRing *ring : *g->toPolygon()) {
            std::vector<XY> p = pointsOf(ring);
            if (p.size() > 1)
                p.pop_back();
            auto *r = new OGRLinearRing;
            const std::vector<XY> sm = paek(p, tol, true, false);
            if (sm.size() >= 4)
                setPoints(r, sm);
            else
                setPoints(r, pointsOf(ring));
            o->addRingDirectly(r);
        }
        return o;
    }
    if (OGR_GT_IsSubClassOf(t, wkbGeometryCollection)) {
        auto *c = OGRGeometryFactory::createGeometry(t)->toGeometryCollection();
        for (const OGRGeometry *part : *g->toGeometryCollection())
            c->addGeometryDirectly(smoothGeometry(part, tol, fixEnds));
        return c;
    }
    return g->clone();
}

bool smoothTool(const Args &a, Ctx &ctx, bool polygons)
{
    InLayer in;
    if (!openIn(str(a, "in_features"), false, in, ctx))
        return false;
    bool ok = false;
    const double tol = linearDistance(str(a, "tolerance"), in.layer->GetSpatialRef(), ctx, &ok);
    if (!ok || tol <= 0)
        return ctx.fail(tr("ERROR 000735: Smoothing Tolerance: Value is required"));
    const QString algorithm = str(a, "algorithm", QStringLiteral("PAEK")).toUpper();
    if (algorithm != QLatin1String("PAEK"))
        ctx.warn(tr("Only the PAEK algorithm is available; it was used."));
    const bool fixEnds = polygons || str(a, "endpoint_option", QStringLiteral("FIXED_ENDPOINT")).compare(QLatin1String("NO_FIXED"), Qt::CaseInsensitive) != 0;
    OutLayer out;
    if (!createOut(str(a, "out_feature_class"), in.layer->GetSpatialRef(), in.layer->GetGeomType(), out, ctx))
        return false;
    const QVector<int> map = addFields(in.layer->GetLayerDefn(), out.layer);
    const GIntBig total = in.layer->GetFeatureCount();
    GIntBig n = 0, invalid = 0;
    in.layer->ResetReading();
    for (OGRFeatureUniquePtr f(in.layer->GetNextFeature()); f; f.reset(in.layer->GetNextFeature())) {
        if (!tick(ctx, ++n, total))
            return false;
        OGRFeatureUniquePtr o(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
        copyValues(f.get(), o.get(), map);
        if (const OGRGeometry *g = f->GetGeometryRef()) {
            std::unique_ptr<OGRGeometry> s(smoothGeometry(g, tol, fixEnds));
            if (polygons && s && !s->IsValid()) {
                ++invalid;
                if (OGRGeometry *fixed = s->MakeValid())
                    s.reset(fixed);
            }
            o->SetGeometryDirectly(s.release());
        }
        write(out, o.get(), ctx);
    }
    if (invalid)
        ctx.warn(tr("%L1 smoothed polygon(s) crossed themselves and were repaired.").arg(invalid));
    return finish(out, ctx);
}

// =============================================================================================
// Raster grids: rasters aligned to a reference grid (warped when their grid differs).
// =============================================================================================
struct Grid {
    int w = 0, h = 0;
    double gt[6] = {0, 1, 0, 0, 0, -1};
    OGRSpatialReference srs;
    bool hasSrs = false;
};

bool sameGrid(GDALDataset *ds, const Grid &g)
{
    double gt[6];
    if (ds->GetRasterXSize() != g.w || ds->GetRasterYSize() != g.h || ds->GetGeoTransform(gt) != CE_None)
        return false;
    for (int i = 0; i < 6; ++i)
        if (std::abs(gt[i] - g.gt[i]) > 1e-9 * std::max(1.0, std::abs(g.gt[i])))
            return false;
    const OGRSpatialReference *s = ds->GetSpatialRef();
    return !g.hasSrs || !s || s->IsSame(&g.srs);
}

// A view of `ds` on grid `g`: the dataset itself, or a warped VRT (nearest for integers,
// bilinear for continuous data).
GDALDatasetUniquePtr alignTo(GDALDatasetUniquePtr ds, const Grid &g, std::vector<GDALDatasetUniquePtr> &keep, Ctx &ctx)
{
    if (sameGrid(ds.get(), g))
        return ds;
    const GDALDataType dt = ds->GetRasterBand(1)->GetRasterDataType();
    const bool integer = GDALDataTypeIsInteger(dt);
    QStringList opts{QStringLiteral("-of"), QStringLiteral("VRT"), QStringLiteral("-ts"), QString::number(g.w), QString::number(g.h),
                     QStringLiteral("-te"), QString::number(g.gt[0], 'g', 17), QString::number(g.gt[3] + g.gt[5] * g.h, 'g', 17),
                     QString::number(g.gt[0] + g.gt[1] * g.w, 'g', 17), QString::number(g.gt[3], 'g', 17),
                     QStringLiteral("-r"), integer ? QStringLiteral("near") : QStringLiteral("bilinear")};
    if (g.hasSrs) {
        char *wkt = nullptr;
        g.srs.exportToWkt(&wkt);
        opts << QStringLiteral("-t_srs") << QString::fromUtf8(wkt);
        CPLFree(wkt);
    }
    QList<QByteArray> args;
    for (const QString &s : opts)
        args << s.toUtf8();
    std::vector<char *> argv;
    for (QByteArray &b : args)
        argv.push_back(b.data());
    argv.push_back(nullptr);
    GDALWarpAppOptions *o = GDALWarpAppOptionsNew(argv.data(), nullptr);
    GDALDatasetH h = GDALDataset::ToHandle(ds.get());
    int usage = 0;
    GDALDatasetH r = GDALWarp("", nullptr, 1, &h, o, &usage);
    GDALWarpAppOptionsFree(o);
    if (!r) {
        ctx.fail(tr("ERROR: cannot align %1 to the analysis grid: %2").arg(QString::fromUtf8(ds->GetDescription()), gdal::lastErrorMessage()));
        return nullptr;
    }
    keep.push_back(std::move(ds)); // the warped view reads from it: keep it open until the view is closed
    return GDALDatasetUniquePtr(GDALDataset::FromHandle(r));
}

Grid gridOf(GDALDataset *ds)
{
    Grid g;
    g.w = ds->GetRasterXSize();
    g.h = ds->GetRasterYSize();
    ds->GetGeoTransform(g.gt);
    if (const OGRSpatialReference *s = ds->GetSpatialRef()) {
        g.srs = *s;
        g.hasSrs = true;
    }
    return g;
}

// Reads row y of band 1 as doubles with NoData as NaN.
void readRow(GDALRasterBand *b, int y, int w, std::vector<double> &row)
{
    row.resize(w);
    b->RasterIO(GF_Read, 0, y, w, 1, row.data(), w, 1, GDT_Float64, 0, 0);
    int has = 0;
    const double nd = b->GetNoDataValue(&has);
    if (has)
        for (double &v : row)
            if (v == nd || (std::isnan(nd) && std::isnan(v)))
                v = kNaN;
}

GDALDatasetUniquePtr createFloatRaster(const QString &path, const Grid &g, Ctx &ctx)
{
    GDALDriver *drv = GetGDALDriverManager()->GetDriverByName("GTiff");
    const char *co[] = {"COMPRESS=LZW", "TILED=YES", "BIGTIFF=IF_SAFER", nullptr};
    GDALDatasetUniquePtr dst(drv->Create(path.toUtf8().constData(), g.w, g.h, 1, GDT_Float32, const_cast<char **>(co)));
    if (!dst) {
        ctx.fail(gdal::lastErrorMessage());
        return nullptr;
    }
    dst->SetGeoTransform(const_cast<double *>(g.gt));
    if (g.hasSrs)
        dst->SetSpatialRef(&g.srs);
    dst->GetRasterBand(1)->SetNoDataValue(double(kFloatNoData));
    return dst;
}

void writeRow(GDALRasterBand *b, int y, const std::vector<double> &row)
{
    std::vector<float> f(row.size());
    for (size_t i = 0; i < row.size(); ++i)
        f[i] = std::isfinite(row[i]) ? float(row[i]) : kFloatNoData;
    b->RasterIO(GF_Write, 0, y, int(f.size()), 1, f.data(), int(f.size()), 1, GDT_Float32, 0, 0);
}

bool finishRaster(const QString &out, Ctx &ctx)
{
    ctx.outputs << QDir::toNativeSeparators(out);
    ctx.info(tr("Raster written: %1").arg(QDir::toNativeSeparators(out)));
    return true;
}

// =============================================================================================
// Raster Calculator (Map Algebra). Expression syntax as in Pro's Raster Calculator:
//   "dem" * 0.3048      Con("slope" > 30, 1, 0)      SetNull("dem" < 0, "dem")
//   ("a" + "b") / 2     Sqrt("x")  Abs  Exp  Ln  Log10  Log2  Sin Cos Tan ASin ACos ATan
//   Int  Float  RoundUp  RoundDown  Square  Power(x, y)  Mod(x, y)  IsNull(x)  Min/Max(x, y)
//   + - * / // % **   == != < <= > >=   & | ~ (also and, or, not)
// Rasters are written in double quotes: a file path, or (from the tool dialog) a map layer name
// that the dialog turns into its path. NoData stays NoData through every operation.
// =============================================================================================
struct Node {
    enum Kind { Num, Ras, Neg, Not, Bin, Fn } kind = Num;
    double value = 0;
    int raster = -1;
    QString op;
    std::vector<std::unique_ptr<Node>> kids;
};

class Parser
{
public:
    Parser(const QString &s, QStringList &rasters) : m_s(s), m_rasters(rasters) {}
    std::unique_ptr<Node> parse(QString *error)
    {
        std::unique_ptr<Node> n = orExpr();
        skip();
        if (m_error.isEmpty() && m_i < m_s.size())
            m_error = tr("unexpected '%1' at position %2").arg(m_s.mid(m_i, 10)).arg(m_i + 1);
        if (!m_error.isEmpty()) {
            *error = m_error;
            return nullptr;
        }
        return n;
    }

private:
    void skip()
    {
        while (m_i < m_s.size() && m_s[m_i].isSpace())
            ++m_i;
    }
    bool eat(const QString &t)
    {
        skip();
        if (m_s.mid(m_i, t.size()).compare(t, Qt::CaseInsensitive) != 0)
            return false;
        // Word operators must be whole words.
        if (t[0].isLetter() && m_i + t.size() < m_s.size() && (m_s[m_i + t.size()].isLetterOrNumber() || m_s[m_i + t.size()] == QLatin1Char('_')))
            return false;
        m_i += t.size();
        return true;
    }
    std::unique_ptr<Node> bin(const QString &op, std::unique_ptr<Node> l, std::unique_ptr<Node> r)
    {
        auto n = std::make_unique<Node>();
        n->kind = Node::Bin;
        n->op = op;
        n->kids.push_back(std::move(l));
        n->kids.push_back(std::move(r));
        return n;
    }
    std::unique_ptr<Node> orExpr()
    {
        auto l = andExpr();
        while (m_error.isEmpty() && (eat(QStringLiteral("|")) || eat(QStringLiteral("or"))))
            l = bin(QStringLiteral("|"), std::move(l), andExpr());
        return l;
    }
    std::unique_ptr<Node> andExpr()
    {
        auto l = notExpr();
        while (m_error.isEmpty() && (eat(QStringLiteral("&")) || eat(QStringLiteral("and"))))
            l = bin(QStringLiteral("&"), std::move(l), notExpr());
        return l;
    }
    std::unique_ptr<Node> notExpr()
    {
        if (eat(QStringLiteral("~")) || eat(QStringLiteral("not"))) {
            auto n = std::make_unique<Node>();
            n->kind = Node::Not;
            n->kids.push_back(notExpr());
            return n;
        }
        return cmpExpr();
    }
    std::unique_ptr<Node> cmpExpr()
    {
        auto l = addExpr();
        for (const char *op : {"==", "!=", "<>", "<=", ">=", "<", ">", "="}) {
            if (eat(QString::fromLatin1(op))) {
                QString o = QString::fromLatin1(op);
                if (o == QLatin1String("<>"))
                    o = QStringLiteral("!=");
                if (o == QLatin1String("="))
                    o = QStringLiteral("==");
                return bin(o, std::move(l), addExpr());
            }
        }
        return l;
    }
    std::unique_ptr<Node> addExpr()
    {
        auto l = mulExpr();
        while (m_error.isEmpty()) {
            if (eat(QStringLiteral("+")))
                l = bin(QStringLiteral("+"), std::move(l), mulExpr());
            else if (eat(QStringLiteral("-")))
                l = bin(QStringLiteral("-"), std::move(l), mulExpr());
            else
                break;
        }
        return l;
    }
    std::unique_ptr<Node> mulExpr()
    {
        auto l = unary();
        while (m_error.isEmpty()) {
            skip();
            if (m_s.mid(m_i, 2) == QLatin1String("**"))
                break;
            if (eat(QStringLiteral("//")))
                l = bin(QStringLiteral("//"), std::move(l), unary());
            else if (eat(QStringLiteral("*")))
                l = bin(QStringLiteral("*"), std::move(l), unary());
            else if (eat(QStringLiteral("/")))
                l = bin(QStringLiteral("/"), std::move(l), unary());
            else if (eat(QStringLiteral("%")))
                l = bin(QStringLiteral("%"), std::move(l), unary());
            else
                break;
        }
        return l;
    }
    std::unique_ptr<Node> unary()
    {
        if (eat(QStringLiteral("-"))) {
            auto n = std::make_unique<Node>();
            n->kind = Node::Neg;
            n->kids.push_back(unary());
            return n;
        }
        if (eat(QStringLiteral("+")))
            return unary();
        return power();
    }
    std::unique_ptr<Node> power()
    {
        auto base = primary();
        if (m_error.isEmpty() && eat(QStringLiteral("**")))
            return bin(QStringLiteral("**"), std::move(base), unary()); // right associative
        return base;
    }
    std::unique_ptr<Node> primary()
    {
        skip();
        auto n = std::make_unique<Node>();
        if (m_i >= m_s.size()) {
            m_error = tr("the expression ends too early");
            return n;
        }
        const QChar c = m_s[m_i];
        if (c == QLatin1Char('(')) {
            ++m_i;
            n = orExpr();
            if (!eat(QStringLiteral(")")))
                m_error = tr("missing ')'");
            return n;
        }
        if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
            const int end = m_s.indexOf(c, m_i + 1);
            if (end < 0) {
                m_error = tr("missing closing quote");
                return n;
            }
            const QString name = m_s.mid(m_i + 1, end - m_i - 1);
            m_i = end + 1;
            int idx = -1;
            for (int k = 0; k < m_rasters.size(); ++k)
                if (m_rasters[k].compare(name, Qt::CaseInsensitive) == 0)
                    idx = k;
            if (idx < 0) {
                idx = int(m_rasters.size());
                m_rasters << name;
            }
            n->kind = Node::Ras;
            n->raster = idx;
            return n;
        }
        if (c.isDigit() || c == QLatin1Char('.')) {
            static const QRegularExpression num(QStringLiteral("^(\\d+\\.?\\d*|\\.\\d+)([eE][+-]?\\d+)?"));
            const auto m = num.match(m_s.mid(m_i));
            if (!m.hasMatch()) {
                m_error = tr("bad number at position %1").arg(m_i + 1);
                return n;
            }
            n->value = m.captured(0).toDouble();
            m_i += m.capturedLength(0);
            return n;
        }
        if (c.isLetter()) {
            int j = m_i;
            while (j < m_s.size() && (m_s[j].isLetterOrNumber() || m_s[j] == QLatin1Char('_') || m_s[j] == QLatin1Char('.')))
                ++j;
            QString fn = m_s.mid(m_i, j - m_i);
            m_i = j;
            if (fn.contains(QLatin1Char('.')))
                fn = fn.section(QLatin1Char('.'), -1); // arcpy.sa.Con -> Con
            if (fn.compare(QLatin1String("pi"), Qt::CaseInsensitive) == 0) {
                n->value = std::numbers::pi;
                return n;
            }
            if (!eat(QStringLiteral("("))) {
                m_error = tr("unknown name %1 (put raster names in double quotes)").arg(fn);
                return n;
            }
            n->kind = Node::Fn;
            n->op = fn.toLower();
            skip();
            if (!eat(QStringLiteral(")"))) {
                do
                    n->kids.push_back(orExpr());
                while (m_error.isEmpty() && eat(QStringLiteral(",")));
                if (m_error.isEmpty() && !eat(QStringLiteral(")")))
                    m_error = tr("missing ')' after the arguments of %1").arg(fn);
            }
            static const QHash<QString, QPair<int, int>> arity{
                {QStringLiteral("con"), {2, 3}},       {QStringLiteral("setnull"), {2, 2}}, {QStringLiteral("isnull"), {1, 1}},
                {QStringLiteral("abs"), {1, 1}},       {QStringLiteral("sqrt"), {1, 1}},    {QStringLiteral("square"), {1, 1}},
                {QStringLiteral("exp"), {1, 1}},       {QStringLiteral("exp10"), {1, 1}},   {QStringLiteral("exp2"), {1, 1}},
                {QStringLiteral("ln"), {1, 1}},        {QStringLiteral("log10"), {1, 1}},   {QStringLiteral("log2"), {1, 1}},
                {QStringLiteral("sin"), {1, 1}},       {QStringLiteral("cos"), {1, 1}},     {QStringLiteral("tan"), {1, 1}},
                {QStringLiteral("asin"), {1, 1}},      {QStringLiteral("acos"), {1, 1}},    {QStringLiteral("atan"), {1, 1}},
                {QStringLiteral("atan2"), {2, 2}},     {QStringLiteral("int"), {1, 1}},     {QStringLiteral("float"), {1, 1}},
                {QStringLiteral("roundup"), {1, 1}},   {QStringLiteral("rounddown"), {1, 1}}, {QStringLiteral("power"), {2, 2}},
                {QStringLiteral("mod"), {2, 2}},       {QStringLiteral("min"), {2, 9}},     {QStringLiteral("max"), {2, 9}},
                {QStringLiteral("negate"), {1, 1}}};
            const auto it = arity.constFind(n->op);
            if (m_error.isEmpty() && it == arity.cend())
                m_error = tr("the function %1 is not available").arg(fn);
            else if (m_error.isEmpty() && (int(n->kids.size()) < it->first || int(n->kids.size()) > it->second))
                m_error = tr("%1 takes %2 argument(s)").arg(fn).arg(it->first == it->second ? QString::number(it->first)
                                                                                             : QStringLiteral("%1 to %2").arg(it->first).arg(it->second));
            return n;
        }
        m_error = tr("unexpected '%1' at position %2").arg(c).arg(m_i + 1);
        return n;
    }

    QString m_s;
    int m_i = 0;
    QString m_error;
    QStringList &m_rasters;
};

using Row = std::vector<double>;

Row evalNode(const Node &n, const std::vector<Row> &rows, int w)
{
    switch (n.kind) {
    case Node::Num:
        return Row(w, n.value);
    case Node::Ras:
        return rows[n.raster];
    case Node::Neg: {
        Row r = evalNode(*n.kids[0], rows, w);
        for (double &v : r)
            v = -v;
        return r;
    }
    case Node::Not: {
        Row r = evalNode(*n.kids[0], rows, w);
        for (double &v : r)
            v = std::isnan(v) ? v : (v == 0 ? 1 : 0);
        return r;
    }
    case Node::Bin: {
        Row a = evalNode(*n.kids[0], rows, w);
        const Row b = evalNode(*n.kids[1], rows, w);
        const QString &op = n.op;
        for (int i = 0; i < w; ++i) {
            const double x = a[i], y = b[i];
            if (std::isnan(x) || std::isnan(y)) {
                a[i] = kNaN;
                continue;
            }
            double r;
            if (op == QLatin1String("+")) r = x + y;
            else if (op == QLatin1String("-")) r = x - y;
            else if (op == QLatin1String("*")) r = x * y;
            else if (op == QLatin1String("/")) r = y == 0 ? kNaN : x / y;
            else if (op == QLatin1String("//")) r = y == 0 ? kNaN : std::floor(x / y);
            else if (op == QLatin1String("%")) r = y == 0 ? kNaN : x - y * std::floor(x / y);
            else if (op == QLatin1String("**")) r = std::pow(x, y);
            else if (op == QLatin1String("==")) r = x == y;
            else if (op == QLatin1String("!=")) r = x != y;
            else if (op == QLatin1String("<")) r = x < y;
            else if (op == QLatin1String("<=")) r = x <= y;
            else if (op == QLatin1String(">")) r = x > y;
            else if (op == QLatin1String(">=")) r = x >= y;
            else if (op == QLatin1String("&")) r = (x != 0 && y != 0);
            else r = (x != 0 || y != 0); // |
            a[i] = std::isfinite(r) ? r : kNaN;
        }
        return a;
    }
    case Node::Fn:
        break;
    }
    std::vector<Row> args;
    for (const auto &k : n.kids)
        args.push_back(evalNode(*k, rows, w));
    const QString &f = n.op;
    Row r(w, kNaN);
    if (f == QLatin1String("con")) {
        for (int i = 0; i < w; ++i) {
            const double c = args[0][i];
            if (std::isnan(c))
                continue;
            r[i] = c != 0 ? args[1][i] : (args.size() > 2 ? args[2][i] : kNaN);
        }
        return r;
    }
    if (f == QLatin1String("setnull")) {
        for (int i = 0; i < w; ++i)
            r[i] = std::isnan(args[0][i]) || args[0][i] != 0 ? kNaN : args[1][i];
        return r;
    }
    if (f == QLatin1String("isnull")) {
        for (int i = 0; i < w; ++i)
            r[i] = std::isnan(args[0][i]) ? 1 : 0;
        return r;
    }
    if (f == QLatin1String("min") || f == QLatin1String("max")) {
        const bool mn = f == QLatin1String("min");
        for (int i = 0; i < w; ++i) {
            double v = args[0][i];
            for (size_t k = 1; k < args.size() && !std::isnan(v); ++k)
                v = std::isnan(args[k][i]) ? kNaN : (mn ? std::min(v, args[k][i]) : std::max(v, args[k][i]));
            r[i] = v;
        }
        return r;
    }
    for (int i = 0; i < w; ++i) {
        const double x = args[0][i];
        const double y = args.size() > 1 ? args[1][i] : 0;
        if (std::isnan(x) || std::isnan(y))
            continue;
        double v;
        if (f == QLatin1String("abs")) v = std::abs(x);
        else if (f == QLatin1String("sqrt")) v = x < 0 ? kNaN : std::sqrt(x);
        else if (f == QLatin1String("square")) v = x * x;
        else if (f == QLatin1String("exp")) v = std::exp(x);
        else if (f == QLatin1String("exp10")) v = std::pow(10.0, x);
        else if (f == QLatin1String("exp2")) v = std::exp2(x);
        else if (f == QLatin1String("ln")) v = x <= 0 ? kNaN : std::log(x);
        else if (f == QLatin1String("log10")) v = x <= 0 ? kNaN : std::log10(x);
        else if (f == QLatin1String("log2")) v = x <= 0 ? kNaN : std::log2(x);
        else if (f == QLatin1String("sin")) v = std::sin(x);
        else if (f == QLatin1String("cos")) v = std::cos(x);
        else if (f == QLatin1String("tan")) v = std::tan(x);
        else if (f == QLatin1String("asin")) v = std::asin(x);
        else if (f == QLatin1String("acos")) v = std::acos(x);
        else if (f == QLatin1String("atan")) v = std::atan(x);
        else if (f == QLatin1String("atan2")) v = std::atan2(x, y);
        else if (f == QLatin1String("int")) v = std::trunc(x);
        else if (f == QLatin1String("float")) v = x;
        else if (f == QLatin1String("roundup")) v = std::ceil(x);
        else if (f == QLatin1String("rounddown")) v = std::floor(x);
        else if (f == QLatin1String("power")) v = std::pow(x, y);
        else if (f == QLatin1String("mod")) v = y == 0 ? kNaN : std::fmod(x, y);
        else v = -x; // negate
        r[i] = std::isfinite(v) ? v : kNaN;
    }
    return r;
}

bool usesOnlyIntegers(const Node &n, const std::vector<bool> &intRasters)
{
    switch (n.kind) {
    case Node::Num:
        return n.value == std::floor(n.value);
    case Node::Ras:
        return intRasters[n.raster];
    case Node::Bin:
        if (n.op == QLatin1String("/") || n.op == QLatin1String("**"))
            return false;
        break;
    case Node::Fn: {
        static const QSet<QString> whole{QStringLiteral("int"), QStringLiteral("roundup"), QStringLiteral("rounddown"), QStringLiteral("isnull")};
        static const QSet<QString> sameAsArgs{QStringLiteral("abs"), QStringLiteral("negate"), QStringLiteral("min"), QStringLiteral("max"),
                                              QStringLiteral("con"), QStringLiteral("setnull"), QStringLiteral("mod"), QStringLiteral("square")};
        if (whole.contains(n.op))
            return true;
        if (!sameAsArgs.contains(n.op))
            return false; // float, sqrt, exp, ln, log, trigonometry, power: decimal results
        if (n.op == QLatin1String("setnull"))
            return usesOnlyIntegers(*n.kids[1], intRasters);
        if (n.op == QLatin1String("con")) {
            for (size_t k = 1; k < n.kids.size(); ++k)
                if (!usesOnlyIntegers(*n.kids[k], intRasters))
                    return false;
            return true;
        }
        break;
    }
    default:
        break;
    }
    for (const auto &k : n.kids)
        if (!usesOnlyIntegers(*k, intRasters))
            return false;
    return true;
}

bool rasterCalculator(const Args &a, Ctx &ctx)
{
    const QString expr = str(a, "expression");
    if (expr.trimmed().isEmpty())
        return ctx.fail(tr("ERROR 000735: Map Algebra expression: Value is required"));
    QStringList names;
    QString error;
    Parser p(expr, names);
    std::unique_ptr<Node> root = p.parse(&error);
    if (!root)
        return ctx.fail(tr("ERROR 000539: Invalid expression: %1").arg(error));

    std::vector<GDALDatasetUniquePtr> keep; // declared first: closed after the aligned views
    std::vector<GDALDatasetUniquePtr> rasters;
    std::vector<bool> intRasters;
    Grid g;
    bool haveGrid = false;
    double bestCell = 0;
    // Pro's defaults: the extent is the intersection of the inputs and the cell size the largest
    // of them; the grid is laid on the raster with that cell size.
    OGREnvelope inter;
    for (const QString &n : std::as_const(names)) {
        GDALDatasetUniquePtr ds = openRaster(n, ctx);
        if (!ds)
            return false;
        const Grid gi = gridOf(ds.get());
        OGREnvelope e;
        e.MinX = gi.gt[0];
        e.MaxX = gi.gt[0] + gi.gt[1] * gi.w;
        e.MaxY = gi.gt[3];
        e.MinY = gi.gt[3] + gi.gt[5] * gi.h;
        if (!haveGrid) {
            inter = e;
        } else {
            inter.Intersect(e);
        }
        if (!haveGrid || std::abs(gi.gt[1]) > bestCell) {
            g = gi;
            bestCell = std::abs(gi.gt[1]);
        }
        haveGrid = true;
        intRasters.push_back(GDALDataTypeIsInteger(ds->GetRasterBand(1)->GetRasterDataType()));
        rasters.push_back(std::move(ds));
    }
    if (!haveGrid)
        return ctx.fail(tr("ERROR: the expression uses no raster (write raster names in double quotes, e.g. \"dem\" * 2)."));
    if (names.size() > 1) {
        if (inter.MaxX <= inter.MinX || inter.MaxY <= inter.MinY)
            return ctx.fail(tr("ERROR 010092: the input rasters do not overlap."));
        // Snap the intersection to the grid of the chosen raster.
        const double cx = g.gt[1], cy = g.gt[5];
        const double x0 = g.gt[0] + std::ceil((inter.MinX - g.gt[0]) / cx - 1e-9) * cx;
        const double y0 = g.gt[3] + std::ceil((inter.MaxY - g.gt[3]) / cy - 1e-9) * cy;
        const int w = int(std::floor((inter.MaxX - x0) / cx + 1e-9));
        const int h = int(std::floor((inter.MinY - y0) / cy + 1e-9));
        if (w <= 0 || h <= 0)
            return ctx.fail(tr("ERROR 010092: the input rasters do not overlap."));
        g.gt[0] = x0;
        g.gt[3] = y0;
        g.w = w;
        g.h = h;
    }
    for (auto &r : rasters) {
        r = alignTo(std::move(r), g, keep, ctx);
        if (!r)
            return false;
    }
    const bool integerOut = usesOnlyIntegers(*root, intRasters);

    const QString out = rasterOutput(str(a, "output_raster"), ctx);
    if (!prepareOutputFile(out, ctx))
        return false;
    GDALDatasetUniquePtr dst;
    if (integerOut) {
        GDALDriver *drv = GetGDALDriverManager()->GetDriverByName("GTiff");
        const char *co[] = {"COMPRESS=LZW", "TILED=YES", "BIGTIFF=IF_SAFER", nullptr};
        dst.reset(drv->Create(out.toUtf8().constData(), g.w, g.h, 1, GDT_Int32, const_cast<char **>(co)));
        if (dst) {
            dst->SetGeoTransform(g.gt);
            if (g.hasSrs)
                dst->SetSpatialRef(&g.srs);
            dst->GetRasterBand(1)->SetNoDataValue(-2147483647.0);
        }
    } else {
        dst = createFloatRaster(out, g, ctx);
    }
    if (!dst)
        return ctx.fail(tr("ERROR: cannot create %1: %2").arg(QDir::toNativeSeparators(out), gdal::lastErrorMessage()));
    GDALRasterBand *ob = dst->GetRasterBand(1);
    std::vector<Row> rows(rasters.size());
    double mn = std::numeric_limits<double>::max(), mx = -mn;
    GIntBig valid = 0;
    for (int y = 0; y < g.h; ++y) {
        if (!tick(ctx, y, g.h))
            return false;
        for (size_t k = 0; k < rasters.size(); ++k)
            readRow(rasters[k]->GetRasterBand(1), y, g.w, rows[k]);
        const Row r = evalNode(*root, rows, g.w);
        for (double v : r)
            if (!std::isnan(v)) {
                mn = std::min(mn, v);
                mx = std::max(mx, v);
                ++valid;
            }
        if (integerOut) {
            std::vector<qint32> iv(g.w);
            for (int i = 0; i < g.w; ++i)
                iv[i] = std::isnan(r[i]) ? -2147483647 : qint32(std::llround(r[i]));
            ob->RasterIO(GF_Write, 0, y, g.w, 1, iv.data(), g.w, 1, GDT_Int32, 0, 0);
        } else {
            writeRow(ob, y, r);
        }
    }
    dst.reset();
    if (valid)
        ctx.info(tr("%1 x %2 cells, values from %3 to %4.").arg(g.w).arg(g.h).arg(mn, 0, 'g', 8).arg(mx, 0, 'g', 8));
    else
        ctx.warn(tr("Every cell of the result is NoData."));
    return finishRaster(out, ctx);
}

// =============================================================================================
// Zonal statistics: zones from polygons (rasterized on the value raster's grid) or from an
// integer raster (resampled to that grid with nearest neighbour).
// =============================================================================================
struct ZoneAcc {
    GIntBig count = 0;
    double sum = 0, sum2 = 0, mn = std::numeric_limits<double>::max(), mx = -std::numeric_limits<double>::max();
    std::vector<double> values; // for median / majority / minority / variety
};

struct Zones {
    QStringList keys;          // zone value as text, in first-seen order
    QVector<QVariant> values;  // typed zone value
    OGRFieldType keyType = OFTInteger;
    std::vector<qint32> grid;  // zone index + 1 per cell of the window, 0 = no zone
    int x0 = 0, y0 = 0, w = 0, h = 0; // window on the value raster
    QString fieldName;
};

bool buildZones(const Args &a, GDALDataset *value, Zones &z, Ctx &ctx)
{
    const Grid vg = gridOf(value);
    const QString zonePath = str(a, "in_zone_data");
    const QString zoneField = str(a, "zone_field", QStringLiteral("Value"));
    z.fieldName = zoneField;

    // Polygons?
    InLayer zl;
    Ctx quiet;
    if (openIn(zonePath, false, zl, quiet) && zl.layer->GetGeomType() != wkbNone) {
        const int fi = zl.layer->GetLayerDefn()->GetFieldIndex(zoneField.toUtf8().constData());
        if (fi < 0)
            return ctx.fail(tr("ERROR 000728: Field %1 does not exist within %2").arg(zoneField, zonePath));
        const OGRFieldDefn *fd = zl.layer->GetLayerDefn()->GetFieldDefn(fi);
        z.keyType = fd->GetType() == OFTInteger64 ? OFTInteger64 : fd->GetType() == OFTReal ? OFTReal : fd->GetType() == OFTInteger ? OFTInteger : OFTString;
        z.fieldName = QString::fromUtf8(fd->GetNameRef());
        std::unique_ptr<OGRCoordinateTransformation> ct;
        if (vg.hasSrs && zl.layer->GetSpatialRef() && !zl.layer->GetSpatialRef()->IsSame(&vg.srs))
            ct.reset(OGRCreateCoordinateTransformation(zl.layer->GetSpatialRef(), &vg.srs));
        std::vector<std::unique_ptr<OGRGeometry>> geoms;
        std::vector<double> burn;
        OGREnvelope all;
        QHash<QString, int> index;
        zl.layer->ResetReading();
        for (OGRFeatureUniquePtr f(zl.layer->GetNextFeature()); f; f.reset(zl.layer->GetNextFeature())) {
            const OGRGeometry *g = f->GetGeometryRef();
            const QString k = keyOf(f.get(), fi);
            if (!g || k.isEmpty())
                continue;
            std::unique_ptr<OGRGeometry> c(g->clone());
            if (ct)
                c->transform(ct.get());
            OGREnvelope e;
            c->getEnvelope(&e);
            all.Merge(e);
            int idx = index.value(k, -1);
            if (idx < 0) {
                idx = int(z.keys.size());
                index.insert(k, idx);
                z.keys << k;
                z.values << (z.keyType == OFTString ? QVariant(k) : z.keyType == OFTReal ? QVariant(f->GetFieldAsDouble(fi)) : QVariant(f->GetFieldAsInteger64(fi)));
            }
            geoms.push_back(std::move(c));
            burn.push_back(idx + 1);
        }
        if (geoms.empty())
            return ctx.fail(tr("ERROR: the zone features have no geometry with a zone value."));
        // Window of the value raster covered by the zones.
        const double cx = vg.gt[1], cy = vg.gt[5];
        z.x0 = std::clamp(int(std::floor((all.MinX - vg.gt[0]) / cx)), 0, vg.w);
        const int x1 = std::clamp(int(std::ceil((all.MaxX - vg.gt[0]) / cx)), 0, vg.w);
        z.y0 = std::clamp(int(std::floor((all.MaxY - vg.gt[3]) / cy)), 0, vg.h);
        const int y1 = std::clamp(int(std::ceil((all.MinY - vg.gt[3]) / cy)), 0, vg.h);
        z.w = x1 - z.x0;
        z.h = y1 - z.y0;
        if (z.w <= 0 || z.h <= 0)
            return ctx.fail(tr("ERROR: the zones do not overlap the value raster."));
        if (qint64(z.w) * z.h > 400000000)
            return ctx.fail(tr("ERROR: the zones cover more than 400 million cells of the value raster."));
        GDALDriver *mem = GetGDALDriverManager()->GetDriverByName("MEM");
        GDALDatasetUniquePtr zr(mem->Create("", z.w, z.h, 1, GDT_Int32, nullptr));
        double gt[6] = {vg.gt[0] + z.x0 * cx, cx, 0, vg.gt[3] + z.y0 * cy, 0, cy};
        zr->SetGeoTransform(gt);
        std::vector<OGRGeometryH> hs;
        for (auto &gg : geoms)
            hs.push_back(OGRGeometry::ToHandle(gg.get()));
        int band = 1;
        // Smaller zones last so they are not hidden by a large one that contains them.
        std::vector<size_t> ord(geoms.size());
        for (size_t i = 0; i < ord.size(); ++i)
            ord[i] = i;
        std::sort(ord.begin(), ord.end(), [&](size_t p, size_t q) {
            return OGR_G_Area(hs[p]) > OGR_G_Area(hs[q]);
        });
        std::vector<OGRGeometryH> sh;
        std::vector<double> sb;
        for (size_t i : ord) {
            sh.push_back(hs[i]);
            sb.push_back(burn[i]);
        }
        if (GDALRasterizeGeometries(GDALDataset::ToHandle(zr.get()), 1, &band, int(sh.size()), sh.data(), nullptr, nullptr, sb.data(), nullptr,
                                    gdalProgress, &ctx) != CE_None)
            return ctx.fail(tr("ERROR: %1").arg(gdal::lastErrorMessage()));
        z.grid.resize(size_t(z.w) * z.h);
        zr->GetRasterBand(1)->RasterIO(GF_Read, 0, 0, z.w, z.h, z.grid.data(), z.w, z.h, GDT_Int32, 0, 0);
        return true;
    }

    // An integer raster of zones.
    std::vector<GDALDatasetUniquePtr> keep;
    GDALDatasetUniquePtr zds = openRaster(zonePath, ctx);
    if (!zds)
        return false;
    if (!GDALDataTypeIsInteger(zds->GetRasterBand(1)->GetRasterDataType()))
        return ctx.fail(tr("ERROR 000864: the zone raster must be of integer type."));
    zds = alignTo(std::move(zds), vg, keep, ctx);
    if (!zds)
        return false;
    z.x0 = z.y0 = 0;
    z.w = vg.w;
    z.h = vg.h;
    if (qint64(z.w) * z.h > 400000000)
        return ctx.fail(tr("ERROR: the value raster has more than 400 million cells."));
    z.keyType = OFTInteger;
    z.fieldName = QStringLiteral("Value");
    GDALRasterBand *b = zds->GetRasterBand(1);
    int hasNd = 0;
    const double nd = b->GetNoDataValue(&hasNd);
    std::vector<double> row(z.w);
    QHash<qint64, int> index;
    z.grid.assign(size_t(z.w) * z.h, 0);
    for (int y = 0; y < z.h; ++y) {
        if (!tick(ctx, y, z.h))
            return false;
        b->RasterIO(GF_Read, 0, y, z.w, 1, row.data(), z.w, 1, GDT_Float64, 0, 0);
        for (int x = 0; x < z.w; ++x) {
            if (hasNd && row[x] == nd)
                continue;
            const qint64 v = qint64(row[x]);
            int idx = index.value(v, -1);
            if (idx < 0) {
                idx = int(z.keys.size());
                index.insert(v, idx);
                z.keys << QString::number(v);
                z.values << QVariant(v);
            }
            z.grid[size_t(y) * z.w + x] = idx + 1;
        }
    }
    return true;
}

QStringList statsWanted(const QString &type)
{
    const QString t = type.toUpper();
    if (t == QLatin1String("MIN_MAX"))
        return {QStringLiteral("MIN"), QStringLiteral("MAX")};
    if (t == QLatin1String("MEAN_STD"))
        return {QStringLiteral("MEAN"), QStringLiteral("STD")};
    if (t == QLatin1String("MIN_MAX_MEAN"))
        return {QStringLiteral("MIN"), QStringLiteral("MAX"), QStringLiteral("MEAN")};
    if (t == QLatin1String("ALL") || t.isEmpty())
        return {QStringLiteral("MIN"),   QStringLiteral("MAX"),    QStringLiteral("RANGE"),    QStringLiteral("MEAN"),    QStringLiteral("STD"),
                QStringLiteral("SUM"),   QStringLiteral("VARIETY"), QStringLiteral("MAJORITY"), QStringLiteral("MINORITY"), QStringLiteral("MEDIAN")};
    QString s = t;
    if (s == QLatin1String("MINIMUM"))
        s = QStringLiteral("MIN");
    else if (s == QLatin1String("MAXIMUM"))
        s = QStringLiteral("MAX");
    return {s};
}

double statOf(const QString &s, ZoneAcc &z, bool integer)
{
    if (z.count == 0)
        return kNaN;
    if (s == QLatin1String("MIN")) return z.mn;
    if (s == QLatin1String("MAX")) return z.mx;
    if (s == QLatin1String("RANGE")) return z.mx - z.mn;
    if (s == QLatin1String("MEAN")) return z.sum / double(z.count);
    if (s == QLatin1String("SUM")) return z.sum;
    if (s == QLatin1String("STD")) {
        const double m = z.sum / double(z.count);
        return std::sqrt(std::max(0.0, z.sum2 / double(z.count) - m * m));
    }
    if (s == QLatin1String("MEDIAN")) {
        std::vector<double> &v = z.values;
        std::sort(v.begin(), v.end());
        return v[(v.size() - 1) / 2]; // Pro: the lower middle value when the count is even
    }
    if (!integer)
        return kNaN; // majority / minority / variety are for integer rasters, as in Pro
    std::map<double, GIntBig> freq;
    for (double v : z.values)
        ++freq[v];
    if (s == QLatin1String("VARIETY"))
        return double(freq.size());
    double best = kNaN;
    GIntBig bestN = 0;
    const bool majority = s == QLatin1String("MAJORITY");
    for (const auto &[v, n] : freq)
        if (std::isnan(best) || (majority ? n > bestN : n < bestN)) {
            best = v;
            bestN = n;
        }
    return best;
}

bool zonalCompute(const Args &a, Ctx &ctx, GDALDatasetUniquePtr &value, Zones &zones, std::vector<ZoneAcc> &acc, bool &integer, QStringList &stats)
{
    value = openRaster(str(a, "in_value_raster"), ctx);
    if (!value)
        return false;
    if (!buildZones(a, value.get(), zones, ctx))
        return false;
    integer = GDALDataTypeIsInteger(value->GetRasterBand(1)->GetRasterDataType());
    stats = statsWanted(str(a, "statistics_type", QStringLiteral("ALL")));
    const bool keepValues = stats.contains(QStringLiteral("MEDIAN")) || stats.contains(QStringLiteral("MAJORITY")) ||
                            stats.contains(QStringLiteral("MINORITY")) || stats.contains(QStringLiteral("VARIETY"));
    const bool ignoreNoData = str(a, "ignore_nodata", QStringLiteral("DATA")).compare(QLatin1String("NODATA"), Qt::CaseInsensitive) != 0;
    acc.assign(zones.keys.size(), {});
    std::vector<bool> hitNoData(zones.keys.size(), false);
    GDALRasterBand *b = value->GetRasterBand(1);
    std::vector<double> row;
    for (int y = 0; y < zones.h; ++y) {
        if (!tick(ctx, y, zones.h))
            return false;
        row.resize(zones.w);
        b->RasterIO(GF_Read, zones.x0, zones.y0 + y, zones.w, 1, row.data(), zones.w, 1, GDT_Float64, 0, 0);
        int has = 0;
        const double nd = b->GetNoDataValue(&has);
        for (int x = 0; x < zones.w; ++x) {
            const int zi = zones.grid[size_t(y) * zones.w + x];
            if (zi <= 0)
                continue;
            const double v = row[x];
            if ((has && v == nd) || std::isnan(v)) {
                hitNoData[zi - 1] = true;
                continue;
            }
            ZoneAcc &z = acc[zi - 1];
            ++z.count;
            z.sum += v;
            z.sum2 += v * v;
            z.mn = std::min(z.mn, v);
            z.mx = std::max(z.mx, v);
            if (keepValues)
                z.values.push_back(v);
        }
    }
    if (!ignoreNoData)
        for (size_t i = 0; i < acc.size(); ++i)
            if (hitNoData[i])
                acc[i] = ZoneAcc{}; // NODATA option: a zone touching NoData gets NoData statistics
    return true;
}

bool zonalStatisticsAsTable(const Args &a, Ctx &ctx)
{
    GDALDatasetUniquePtr value;
    Zones zones;
    std::vector<ZoneAcc> acc;
    bool integer = false;
    QStringList stats;
    if (!zonalCompute(a, ctx, value, zones, acc, integer, stats))
        return false;
    double gt[6];
    value->GetGeoTransform(gt);
    const double cellArea = std::abs(gt[1] * gt[5]);
    OutLayer out;
    if (!createOut(str(a, "out_table"), nullptr, wkbNone, out, ctx))
        return false;
    const int fZone = addField(out.layer, zones.fieldName, zones.keyType == OFTString ? OFTString : zones.keyType, zones.keyType == OFTString ? 255 : 0);
    const int fCount = addField(out.layer, QStringLiteral("COUNT"), OFTInteger64);
    const int fArea = addField(out.layer, QStringLiteral("AREA"), OFTReal);
    QVector<QPair<QString, int>> statFields;
    for (const QString &s : std::as_const(stats)) {
        if (!integer && (s == QLatin1String("MAJORITY") || s == QLatin1String("MINORITY") || s == QLatin1String("VARIETY")))
            continue;
        statFields.append({s, addField(out.layer, s, OFTReal)});
    }
    for (int i = 0; i < zones.keys.size(); ++i) {
        ZoneAcc &z = acc[i];
        if (z.count == 0)
            continue; // Pro writes only zones with values
        OGRFeatureUniquePtr f(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
        const QVariant &k = zones.values[i];
        if (zones.keyType == OFTString)
            f->SetField(fZone, k.toString().toUtf8().constData());
        else if (zones.keyType == OFTReal)
            f->SetField(fZone, k.toDouble());
        else
            f->SetField(fZone, GIntBig(k.toLongLong()));
        f->SetField(fCount, GIntBig(z.count));
        f->SetField(fArea, double(z.count) * cellArea);
        for (const auto &[s, idx] : std::as_const(statFields)) {
            const double v = statOf(s, z, integer);
            if (!std::isnan(v))
                f->SetField(idx, v);
        }
        write(out, f.get(), ctx);
    }
    ctx.info(tr("%L1 zone(s).").arg(zones.keys.size()));
    return finish(out, ctx);
}

bool zonalStatistics(const Args &a, Ctx &ctx)
{
    GDALDatasetUniquePtr value;
    Zones zones;
    std::vector<ZoneAcc> acc;
    bool integer = false;
    QStringList stats;
    Args args = a;
    if (str(a, "statistics_type", QStringLiteral("MEAN")).isEmpty())
        args.insert(QStringLiteral("statistics_type"), QStringLiteral("MEAN"));
    if (!zonalCompute(args, ctx, value, zones, acc, integer, stats))
        return false;
    const QString s = stats.value(0, QStringLiteral("MEAN"));
    if (stats.size() != 1)
        return ctx.fail(tr("ERROR: Zonal Statistics writes one statistic; choose MEAN, MAJORITY, MAXIMUM, MEDIAN, MINIMUM, MINORITY, RANGE, STD, SUM or VARIETY."));
    std::vector<double> perZone(acc.size());
    for (size_t i = 0; i < acc.size(); ++i)
        perZone[i] = statOf(s, acc[i], integer);
    const QString out = rasterOutput(str(a, "out_raster"), ctx);
    if (!prepareOutputFile(out, ctx))
        return false;
    Grid g = gridOf(value.get());
    // The output covers the zones' window of the value raster.
    g.gt[0] += zones.x0 * g.gt[1];
    g.gt[3] += zones.y0 * g.gt[5];
    g.w = zones.w;
    g.h = zones.h;
    GDALDatasetUniquePtr dst = createFloatRaster(out, g, ctx);
    if (!dst)
        return false;
    std::vector<double> row(g.w);
    for (int y = 0; y < g.h; ++y) {
        for (int x = 0; x < g.w; ++x) {
            const int zi = zones.grid[size_t(y) * g.w + x];
            row[x] = zi > 0 ? perZone[zi - 1] : kNaN;
        }
        writeRow(dst->GetRasterBand(1), y, row);
    }
    dst.reset();
    return finishRaster(out, ctx);
}

} // namespace

void registerMore(QVector<ToolDef> &R)
{
    const QString M = QStringLiteral("management"), S = QStringLiteral("sa");
    auto inRaster = [](const char *name, const QString &label) { return in(QString::fromLatin1(name), label, "GPRasterLayer"); };
    const QVector<QPair<QString, QString>> zonalStats{
        {QStringLiteral("ALL"), tr("All")},           {QStringLiteral("MEAN"), tr("Mean")},         {QStringLiteral("MAJORITY"), tr("Majority")},
        {QStringLiteral("MAXIMUM"), tr("Maximum")},   {QStringLiteral("MEDIAN"), tr("Median")},     {QStringLiteral("MINIMUM"), tr("Minimum")},
        {QStringLiteral("MINORITY"), tr("Minority")}, {QStringLiteral("RANGE"), tr("Range")},       {QStringLiteral("STD"), tr("Standard deviation")},
        {QStringLiteral("SUM"), tr("Sum")},           {QStringLiteral("VARIETY"), tr("Variety")},   {QStringLiteral("MIN_MAX"), tr("Minimum and Maximum")},
        {QStringLiteral("MEAN_STD"), tr("Mean and Standard deviation")}, {QStringLiteral("MIN_MAX_MEAN"), tr("Minimum, Maximum and Mean")}};

    R << tool(M, kDM, QStringLiteral("Joins and Relates"), QStringLiteral("JoinField"), tr("Join Field"),
                tr("Permanently adds fields of a join table to the input table or feature class, matching the values of a common field."),
                {in("in_data", tr("Input Table"), "GPTableView"), fields(req("in_field", tr("Input Join Field"), "Field"), "in_data"),
                 in("join_table", tr("Join Table"), "GPTableView"), fields(req("join_field", tr("Join Table Field"), "Field"), "join_table"),
                 fields(multi(opt("fields", tr("Transfer Fields"), "Field")), "join_table"), derived("out_layer_or_view", "in_data")},
                joinField);
    R << tool(M, kDM, QStringLiteral("Generalization"), QStringLiteral("Eliminate"), tr("Eliminate"),
                tr("Merges polygons (for example slivers) into the neighbouring polygon with the largest area or the longest shared border. "
                   "Pro eliminates the selected polygons; here the polygons to eliminate are given by an expression, e.g. Shape_Area < 10."),
                {in("in_features", tr("Input Layer"), "GPFeatureLayer", kPolygon), out("out_feature_class", tr("Output Feature Class"), "DEFeatureClass"),
                 req("expression", tr("Polygons to Eliminate (expression)"), "GPSQLExpression"),
                 codes(opt("selection", tr("Eliminate polygon by border"), "GPString", "AREA"),
                       {{QStringLiteral("AREA"), tr("Largest area")}, {QStringLiteral("LENGTH"), tr("Longest shared border")}}),
                 opt("ex_where_clause", tr("Exclusion Expression"), "GPSQLExpression"),
                 in("ex_features", tr("Exclusion Layer"), "GPFeatureLayer")},
                eliminate);
    R.last().params.last().required = false;
    R << tool(QStringLiteral("cartography"), kCarto, QStringLiteral("Generalization"), QStringLiteral("SmoothLine"), tr("Smooth Line"),
                tr("Smooths sharp angles in lines (PAEK). The ends of the lines stay fixed unless No fixed is chosen."),
                {in("in_features", tr("Input Features"), "GPFeatureLayer", kLine), out("out_feature_class", tr("Output Feature Class"), "DEFeatureClass"),
                 codes(opt("algorithm", tr("Smoothing Algorithm"), "GPString", "PAEK"), {{QStringLiteral("PAEK"), tr("Polynomial Approximation with Exponential Kernel (PAEK)")}}),
                 req("tolerance", tr("Smoothing Tolerance"), "GPLinearUnit"),
                 codes(opt("endpoint_option", tr("Preserve endpoint for closed lines"), "GPString", "FIXED_ENDPOINT"),
                       {{QStringLiteral("FIXED_ENDPOINT"), tr("Fixed endpoint")}, {QStringLiteral("NO_FIXED"), tr("No fixed")}})},
                [](const Args &a, Ctx &c) { return smoothTool(a, c, false); });
    R << tool(QStringLiteral("cartography"), kCarto, QStringLiteral("Generalization"), QStringLiteral("SmoothPolygon"), tr("Smooth Polygon"),
                tr("Smooths sharp angles in polygon outlines (PAEK)."),
                {in("in_features", tr("Input Features"), "GPFeatureLayer", kPolygon), out("out_feature_class", tr("Output Feature Class"), "DEFeatureClass"),
                 codes(opt("algorithm", tr("Smoothing Algorithm"), "GPString", "PAEK"), {{QStringLiteral("PAEK"), tr("Polynomial Approximation with Exponential Kernel (PAEK)")}}),
                 req("tolerance", tr("Smoothing Tolerance"), "GPLinearUnit")},
                [](const Args &a, Ctx &c) { return smoothTool(a, c, true); });
    R << tool(S, kSA, QStringLiteral("Map Algebra"), QStringLiteral("RasterCalculator"), tr("Raster Calculator"),
                tr("Builds and runs a Map Algebra expression, e.g. Con(\"slope\" > 30, 1, 0) or (\"b4\" - \"b3\") / (\"b4\" + \"b3\"). "
                   "Raster layer names go in double quotes."),
                {req("expression", tr("Map Algebra expression"), "GPRasterCalculatorExpression"),
                 out("output_raster", tr("Output raster"), "DERasterDataset")},
                rasterCalculator);
    R << tool(S, kSA, QStringLiteral("Zonal"), QStringLiteral("ZonalStatisticsAsTable"), tr("Zonal Statistics as Table"),
                tr("Summarizes the values of a raster within the zones of another dataset (polygons or an integer raster) and writes a table."),
                {in("in_zone_data", tr("Input raster or feature zone data"), "GPFeatureLayer"),
                 fields(opt("zone_field", tr("Zone field (Value for a zone raster)"), "Field"), "in_zone_data"), inRaster("in_value_raster", tr("Input value raster")),
                 out("out_table", tr("Output table"), "DETable"),
                 boolean("ignore_nodata", tr("Ignore NoData in calculations"), "DATA", "NODATA", true),
                 codes(opt("statistics_type", tr("Statistics type"), "GPString", "ALL"), zonalStats)},
                zonalStatisticsAsTable);
    R.last().params[0].types = {QStringLiteral("GPFeatureLayer"), QStringLiteral("GPRasterLayer")};
    R.last().params[0].geometryTypes = kPolygon; // polygons or an integer raster
    QVector<QPair<QString, QString>> single = zonalStats.mid(1, 10);
    R << tool(S, kSA, QStringLiteral("Zonal"), QStringLiteral("ZonalStatistics"), tr("Zonal Statistics"),
                tr("Writes a raster where each cell of a zone gets a statistic of the value raster within that zone."),
                {in("in_zone_data", tr("Input raster or feature zone data"), "GPFeatureLayer"),
                 fields(opt("zone_field", tr("Zone field (Value for a zone raster)"), "Field"), "in_zone_data"), inRaster("in_value_raster", tr("Input value raster")),
                 out("out_raster", tr("Output raster"), "DERasterDataset"),
                 codes(opt("statistics_type", tr("Statistics type"), "GPString", "MEAN"), single),
                 boolean("ignore_nodata", tr("Ignore NoData in calculations"), "DATA", "NODATA", true)},
                zonalStatistics);
    R.last().params[0].types = {QStringLiteral("GPFeatureLayer"), QStringLiteral("GPRasterLayer")};
    R.last().params[0].geometryTypes = kPolygon;
}

} // namespace cartova::gp::native
