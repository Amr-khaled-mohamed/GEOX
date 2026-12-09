// Analysis Tools (Pro: analysis) — Extract, Overlay, Proximity, Statistics — on GDAL / GEOS.
#include "gp/NativeCommon.h"

#include "data/GdalEnv.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QPointF>
#include <QRegularExpression>
#include <QMap>
#include <QObject>
#include <QSet>

#include <ogr_geometry.h>
#include <ogr_spatialref.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>

namespace cartova::gp::native {

using namespace def;
using namespace util;

namespace {

QString tr(const char *s) { return QObject::tr(s); }

const QString kAnalysis = QStringLiteral("Analysis Tools");
const QStringList kAllGeom{QStringLiteral("Point"), QStringLiteral("Multipoint"), QStringLiteral("Polyline"), QStringLiteral("Polygon")};
const QStringList kPolygon{QStringLiteral("Polygon")};

// Features of a layer kept in memory with their geometry (for the overlay / proximity loops).
struct Feat {
    GIntBig fid = 0;
    std::unique_ptr<OGRFeature> f;
    const OGRGeometry *g = nullptr;
    OGREnvelope env;
};
struct Mem {
    std::vector<Feat> items;
    OGRFeatureDefn *defn = nullptr;
    std::vector<size_t> query(const OGREnvelope &e) const
    {
        std::vector<size_t> out;
        for (size_t i = 0; i < items.size(); ++i)
            if (items[i].env.Intersects(e))
                out.push_back(i);
        return out;
    }
};

// Reads all features (reprojected to `target` when given and different).
bool readAll(OGRLayer *layer, Mem &m, Ctx &ctx, const OGRSpatialReference *target = nullptr)
{
    m.defn = layer->GetLayerDefn();
    std::unique_ptr<OGRCoordinateTransformation> ct;
    if (target && layer->GetSpatialRef() && !layer->GetSpatialRef()->IsSame(target)) {
        ct.reset(OGRCreateCoordinateTransformation(layer->GetSpatialRef(), target));
        if (ct)
            ctx.info(tr("%1 is projected on the fly to the coordinate system of the first input.").arg(QString::fromUtf8(layer->GetName())));
    }
    layer->ResetReading();
    for (OGRFeature *raw = layer->GetNextFeature(); raw; raw = layer->GetNextFeature()) {
        if (ctx.cancelled()) {
            OGRFeature::DestroyFeature(raw);
            return false;
        }
        Feat f;
        f.fid = raw->GetFID();
        f.f.reset(raw);
        if (OGRGeometry *g = f.f->GetGeometryRef(); g && !g->IsEmpty()) {
            if (g->hasCurveGeometry())
                f.f->SetGeometryDirectly(g->getLinearGeometry());
            if (ct)
                f.f->GetGeometryRef()->transform(ct.get());
            f.g = f.f->GetGeometryRef();
            f.g->getEnvelope(&f.env);
        }
        m.items.push_back(std::move(f));
    }
    return true;
}

// ArcGIS output geometry type of an overlay: the lowest dimension of the inputs.
OGRwkbGeometryType lowestType(const std::vector<OGRLayer *> &layers)
{
    OGRwkbGeometryType best = wkbMultiPolygon;
    for (OGRLayer *l : layers)
        if (dimensionOf(l->GetGeomType()) >= 0 && dimensionOf(l->GetGeomType()) < dimensionOf(best))
            best = multiOf(l->GetGeomType());
    return best;
}

std::unique_ptr<OGRGeometry> keepDimension(OGRGeometry *g, int dim)
{
    std::unique_ptr<OGRGeometry> owned(g);
    if (!g || g->IsEmpty())
        return {};
    if (dimensionOf(g->getGeometryType()) == dim)
        return owned;
    if (auto *gc = dynamic_cast<OGRGeometryCollection *>(g)) {
        auto out = std::make_unique<OGRGeometryCollection>();
        for (const OGRGeometry *p : *gc)
            if (dimensionOf(p->getGeometryType()) == dim)
                out->addGeometry(p);
        if (out->IsEmpty())
            return {};
        return out;
    }
    return {};
}

// Union of the method features that touch `env` (for Erase / Clip / Identity / Update ...).
std::unique_ptr<OGRGeometry> unionNear(const Mem &m, const OGRGeometry *g)
{
    OGREnvelope e;
    g->getEnvelope(&e);
    std::vector<const OGRGeometry *> parts;
    for (size_t i : m.query(e))
        if (m.items[i].g && m.items[i].g->Intersects(g))
            parts.push_back(m.items[i].g);
    return unionAll(parts);
}

// --- Overlays --------------------------------------------------------------------------

// Clip (keep inside) / Erase (keep outside): input attributes only.
bool clipErase(const Args &a, Ctx &ctx, bool clip)
{
    InLayer in, by;
    if (!openIn(str(a, "in_features"), false, in, ctx) ||
        !openIn(str(a, clip ? "clip_features" : "erase_features"), false, by, ctx))
        return false;
    Mem method;
    if (!readAll(by.layer, method, ctx, in.layer->GetSpatialRef()))
        return false;
    OutLayer out;
    if (!createOut(str(a, "out_feature_class"), in.layer->GetSpatialRef(), in.layer->GetGeomType(), out, ctx))
        return false;
    const QVector<int> map = addFields(in.layer->GetLayerDefn(), out.layer);
    const int dim = dimensionOf(in.layer->GetGeomType());
    const GIntBig total = in.layer->GetFeatureCount();
    GIntBig i = 0;
    in.layer->ResetReading();
    for (OGRFeatureUniquePtr f(in.layer->GetNextFeature()); f; f.reset(in.layer->GetNextFeature())) {
        if (!tick(ctx, ++i, total))
            return false;
        const OGRGeometry *g = f->GetGeometryRef();
        if (!g || g->IsEmpty())
            continue;
        std::unique_ptr<OGRGeometry> u = unionNear(method, g);
        std::unique_ptr<OGRGeometry> res;
        if (clip)
            res = u ? keepDimension(g->Intersection(u.get()), dim) : nullptr;
        else
            res = u ? keepDimension(g->Difference(u.get()), dim) : std::unique_ptr<OGRGeometry>(g->clone());
        if (!res)
            continue;
        OGRFeatureUniquePtr o(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
        copyValues(f.get(), o.get(), map);
        o->SetGeometryDirectly(res.release());
        write(out, o.get(), ctx);
    }
    return finish(out, ctx);
}

// Output schema of a two-input overlay: FID_<a>, a fields, FID_<b>, b fields (ArcGIS "ALL").
struct OverlaySchema {
    int fidA = -1, fidB = -1;
    QVector<int> mapA, mapB;
};
OverlaySchema overlaySchema(OutLayer &out, OGRLayer *a, OGRLayer *b, const QString &join)
{
    OverlaySchema s;
    const QString j = join.isEmpty() ? QStringLiteral("ALL") : join.toUpper();
    s.fidA = addField(out.layer, QStringLiteral("FID_") + QString::fromUtf8(a->GetName()).left(60), OFTInteger64);
    if (j != QLatin1String("ONLY_FID"))
        s.mapA = addFields(a->GetLayerDefn(), out.layer);
    s.fidB = addField(out.layer, QStringLiteral("FID_") + QString::fromUtf8(b->GetName()).left(60), OFTInteger64);
    if (j != QLatin1String("ONLY_FID"))
        s.mapB = addFields(b->GetLayerDefn(), out.layer);
    if (j == QLatin1String("NO_FID")) {
        // FID columns are still needed internally; mark them as removed after writing
    }
    return s;
}

void emitPiece(OutLayer &out, const OverlaySchema &s, const Feat *fa, const Feat *fb, OGRGeometry *g, Ctx &ctx)
{
    OGRFeatureUniquePtr o(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
    if (s.fidA >= 0)
        o->SetField(s.fidA, GIntBig(fa ? fa->fid : -1));
    if (s.fidB >= 0)
        o->SetField(s.fidB, GIntBig(fb ? fb->fid : -1));
    if (fa && !s.mapA.isEmpty())
        copyValues(fa->f.get(), o.get(), s.mapA);
    if (fb && !s.mapB.isEmpty())
        copyValues(fb->f.get(), o.get(), s.mapB);
    o->SetGeometryDirectly(g);
    write(out, o.get(), ctx);
}

enum class Op { Intersect, Union, Identity, SymDiff, Update };

bool overlay2(OGRLayer *la, OGRLayer *lb, const QString &outPath, const QString &join, Op op, Ctx &ctx,
              OGRwkbGeometryType outType = wkbUnknown)
{
    Mem A, B;
    if (!readAll(la, A, ctx) || !readAll(lb, B, ctx, la->GetSpatialRef()))
        return false;
    if (outType == wkbUnknown)
        outType = op == Op::Intersect ? lowestType({la, lb}) : multiOf(la->GetGeomType());
    const int dim = dimensionOf(outType);
    if ((op == Op::Union || op == Op::SymDiff) && (dimensionOf(la->GetGeomType()) != 2 || dimensionOf(lb->GetGeomType()) != 2))
        return ctx.fail(tr("ERROR 000366: Invalid geometry type. All inputs must be polygons."));
    OutLayer out;
    if (!createOut(outPath, la->GetSpatialRef(), outType, out, ctx))
        return false;
    OverlaySchema s;
    if (op == Op::Update) {
        s.mapA = addFields(la->GetLayerDefn(), out.layer);
        // B's values go into A's fields of the same name
        s.mapB = QVector<int>(lb->GetLayerDefn()->GetFieldCount(), -1);
        for (int i = 0; i < lb->GetLayerDefn()->GetFieldCount(); ++i)
            s.mapB[i] = out.layer->GetLayerDefn()->GetFieldIndex(lb->GetLayerDefn()->GetFieldDefn(i)->GetNameRef());
    } else {
        s = overlaySchema(out, la, lb, join);
    }
    const size_t total = A.items.size() + B.items.size();
    size_t n = 0;
    // Pieces of A: intersections with B (Intersect, Union, Identity) and the rest of A.
    for (const Feat &fa : A.items) {
        if (!tick(ctx, GIntBig(++n), GIntBig(total)))
            return false;
        if (!fa.g)
            continue;
        std::vector<const OGRGeometry *> touching;
        for (size_t j : B.query(fa.env)) {
            const Feat &fb = B.items[j];
            if (!fb.g || !fa.g->Intersects(fb.g))
                continue;
            touching.push_back(fb.g);
            if (op == Op::Intersect || op == Op::Union || op == Op::Identity)
                if (auto piece = keepDimension(fa.g->Intersection(fb.g), dim))
                    emitPiece(out, s, &fa, &fb, piece.release(), ctx);
        }
        if (op == Op::Intersect)
            continue;
        std::unique_ptr<OGRGeometry> rest;
        if (touching.empty())
            rest.reset(fa.g->clone());
        else if (auto u = unionAll(touching))
            rest = keepDimension(fa.g->Difference(u.get()), dimensionOf(la->GetGeomType()));
        if (rest)
            emitPiece(out, s, &fa, nullptr, rest.release(), ctx);
    }
    // Pieces of B outside A (Union, SymDiff) or all of B (Update).
    if (op == Op::Union || op == Op::SymDiff || op == Op::Update) {
        for (const Feat &fb : B.items) {
            if (!tick(ctx, GIntBig(++n), GIntBig(total)))
                return false;
            if (!fb.g)
                continue;
            if (op == Op::Update) {
                OGRFeatureUniquePtr o(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
                copyValues(fb.f.get(), o.get(), s.mapB);
                o->SetGeometryDirectly(fb.g->clone());
                write(out, o.get(), ctx);
                continue;
            }
            std::vector<const OGRGeometry *> touching;
            for (size_t j : A.query(fb.env))
                if (A.items[j].g && fb.g->Intersects(A.items[j].g))
                    touching.push_back(A.items[j].g);
            std::unique_ptr<OGRGeometry> rest;
            if (touching.empty())
                rest.reset(fb.g->clone());
            else if (auto u = unionAll(touching))
                rest = keepDimension(fb.g->Difference(u.get()), 2);
            if (rest)
                emitPiece(out, s, nullptr, &fb, rest.release(), ctx);
        }
    }
    if (op == Op::SymDiff) {
        // A pieces were written above with "rest of A" only (no intersections): correct.
    }
    if (join.compare(QLatin1String("NO_FID"), Qt::CaseInsensitive) == 0) {
        if (s.fidB >= 0)
            out.layer->DeleteField(s.fidB);
        if (s.fidA >= 0)
            out.layer->DeleteField(s.fidA);
    }
    return finish(out, ctx);
}

// Intersect / Union with several inputs: applied pairwise, like a chain of overlays.
bool overlayMany(const Args &a, Ctx &ctx, Op op)
{
    QStringList inputs = list(a, "in_features");
    for (QString &s : inputs)
        s = s.section(QLatin1Char(' '), 0, 0).trimmed().isEmpty() ? s : s; // "path rank" value tables: keep path
    // A value table row may be "C:\a.gdb\Roads 1" (rank): strip a trailing rank number.
    for (QString &s : inputs)
        if (const int sp = s.lastIndexOf(QLatin1Char(' ')); sp > 0 && s.mid(sp + 1).toInt() > 0 && !QFileInfo::exists(s))
            s = s.left(sp);
    if (inputs.size() < 2)
        return ctx.fail(tr("ERROR 000271: At least two inputs are required."));
    const QString outPath = str(a, "out_feature_class");
    const QString join = str(a, "join_attributes", QStringLiteral("ALL"));
    OGRwkbGeometryType outType = wkbUnknown;
    const QString ot = str(a, "output_type", QStringLiteral("INPUT")).toUpper();
    if (ot == QLatin1String("LINE"))
        outType = wkbMultiLineString;
    else if (ot == QLatin1String("POINT"))
        outType = wkbMultiPoint;
    QString current = inputs[0];
    QStringList temps;
    for (int i = 1; i < inputs.size(); ++i) {
        InLayer la, lb;
        if (!openIn(current, false, la, ctx) || !openIn(inputs[i], false, lb, ctx))
            return false;
        const bool last = i == inputs.size() - 1;
        QString target = outPath;
        if (!last) {
            target = QDir::temp().filePath(QStringLiteral("cartova_overlay_%1_%2.gpkg/step").arg(QCoreApplication::applicationPid()).arg(i));
            QFile::remove(splitPath(target).first);
            temps << splitPath(target).first;
        }
        Ctx sub;
        sub.cancel = ctx.cancel;
        sub.overwrite = last ? ctx.overwrite : true;
        if (!overlay2(la.layer, lb.layer, target, join, op, sub, last ? outType : wkbUnknown)) {
            ctx.messages += sub.messages;
            return false;
        }
        if (last) {
            ctx.messages += sub.messages;
            ctx.outputs += sub.outputs;
        }
        current = sub.outputs.value(0);
    }
    for (const QString &t : temps)
        QFile::remove(t);
    return true;
}

// --- Proximity ------------------------------------------------------------------------

bool bufferTool(const Args &a, Ctx &ctx)
{
    InLayer in;
    if (!openIn(str(a, "in_features"), false, in, ctx))
        return false;
    const OGRSpatialReference *srs = in.layer->GetSpatialRef();
    const QString dist = str(a, "buffer_distance_or_field");
    bool numeric = false;
    const double fixed = linearDistance(dist, srs, ctx, &numeric);
    int distField = -1;
    QString distUnit;
    if (!numeric) {
        distField = in.layer->GetLayerDefn()->GetFieldIndex(dist.toUtf8().constData());
        if (distField < 0)
            return ctx.fail(tr("ERROR 000728: Field %1 does not exist within table").arg(dist));
    }
    const QString side = str(a, "line_side", QStringLiteral("FULL")).toUpper();
    const QString endType = str(a, "line_end_type", QStringLiteral("ROUND")).toUpper();
    const QString dissolve = str(a, "dissolve_option", QStringLiteral("NONE")).toUpper();
    const QStringList dissolveFields = list(a, "dissolve_field");
    if (str(a, "method").compare(QLatin1String("GEODESIC"), Qt::CaseInsensitive) == 0)
        ctx.warn(tr("WARNING: geodesic buffers are computed planar in the data's coordinate system."));
    OutLayer out;
    if (!createOut(str(a, "out_feature_class"), srs, wkbMultiPolygon, out, ctx))
        return false;
    QVector<int> map;
    QVector<int> keyIdx;
    if (dissolve == QLatin1String("NONE")) {
        map = addFields(in.layer->GetLayerDefn(), out.layer);
        addField(out.layer, QStringLiteral("BUFF_DIST"), OFTReal);
        addField(out.layer, QStringLiteral("ORIG_FID"), OFTInteger64);
    } else if (dissolve == QLatin1String("LIST")) {
        for (const QString &f : dissolveFields) {
            const int i = in.layer->GetLayerDefn()->GetFieldIndex(f.toUtf8().constData());
            if (i < 0)
                return ctx.fail(tr("ERROR 000728: Field %1 does not exist within table").arg(f));
            keyIdx << i;
            OGRFieldDefn fd(in.layer->GetLayerDefn()->GetFieldDefn(i));
            fd.SetDomainName("");
            out.layer->CreateField(&fd);
        }
    }
    char **opts = nullptr;
    if (endType == QLatin1String("FLAT"))
        opts = CSLSetNameValue(opts, "ENDCAP_STYLE", "FLAT");
    if (side == QLatin1String("LEFT") || side == QLatin1String("RIGHT"))
        opts = CSLSetNameValue(opts, "SINGLE_SIDED", "TRUE");
    std::map<QString, std::vector<std::unique_ptr<OGRGeometry>>> groups;
    std::map<QString, OGRFeatureUniquePtr> groupFirst;
    const GIntBig total = in.layer->GetFeatureCount();
    GIntBig n = 0;
    in.layer->ResetReading();
    for (OGRFeatureUniquePtr f(in.layer->GetNextFeature()); f; f.reset(in.layer->GetNextFeature())) {
        if (!tick(ctx, ++n, total)) {
            CSLDestroy(opts);
            return false;
        }
        const OGRGeometry *g = f->GetGeometryRef();
        if (!g || g->IsEmpty())
            continue;
        double d = fixed;
        if (distField >= 0) {
            if (!f->IsFieldSetAndNotNull(distField))
                continue;
            d = f->GetFieldAsDouble(distField);
        }
        if (side == QLatin1String("RIGHT"))
            d = -d;
        std::unique_ptr<OGRGeometry> lin(g->hasCurveGeometry() ? g->getLinearGeometry() : nullptr);
        const OGRGeometry *src = lin ? lin.get() : g;
        std::unique_ptr<OGRGeometry> b(opts ? src->BufferEx(d, opts) : src->Buffer(d, 30));
        if (!b)
            continue;
        if (side == QLatin1String("OUTSIDE_ONLY") && dimensionOf(g->getGeometryType()) == 2)
            if (std::unique_ptr<OGRGeometry> o(b->Difference(src)); o)
                b = std::move(o);
        if (dissolve == QLatin1String("NONE")) {
            OGRFeatureUniquePtr o(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
            copyValues(f.get(), o.get(), map);
            o->SetField(out.layer->GetLayerDefn()->GetFieldIndex("BUFF_DIST"), std::abs(d));
            o->SetField(out.layer->GetLayerDefn()->GetFieldIndex("ORIG_FID"), GIntBig(f->GetFID()));
            o->SetGeometryDirectly(b.release());
            write(out, o.get(), ctx);
        } else {
            QString key;
            for (int k : keyIdx)
                key += QString::fromUtf8(f->GetFieldAsString(k)) + QChar(0x1F);
            groups[key].push_back(std::move(b));
            if (!groupFirst.count(key))
                groupFirst[key] = OGRFeatureUniquePtr(f->Clone());
        }
    }
    CSLDestroy(opts);
    for (auto &[key, geoms] : groups) {
        std::vector<const OGRGeometry *> parts;
        for (auto &g : geoms)
            parts.push_back(g.get());
        std::unique_ptr<OGRGeometry> u = unionAll(parts);
        if (!u)
            continue;
        OGRFeatureUniquePtr o(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
        for (int k = 0; k < keyIdx.size(); ++k)
            if (groupFirst[key]->IsFieldSetAndNotNull(keyIdx[k]))
                o->SetField(k, groupFirst[key]->GetRawFieldRef(keyIdx[k]));
        o->SetGeometryDirectly(u.release());
        write(out, o.get(), ctx);
    }
    return finish(out, ctx);
}

bool multipleRingBuffer(const Args &a, Ctx &ctx)
{
    InLayer in;
    if (!openIn(str(a, "Input_Features"), false, in, ctx))
        return false;
    QList<double> dists;
    for (const QString &s : list(a, "Distances"))
        dists << s.toDouble();
    std::sort(dists.begin(), dists.end());
    if (dists.isEmpty())
        return ctx.fail(tr("ERROR 000735: Distances: Value is required"));
    const QString unit = str(a, "Buffer_Unit", QStringLiteral("Default"));
    const OGRSpatialReference *srs = in.layer->GetSpatialRef();
    auto toUnits = [&](double v) {
        return unit.compare(QLatin1String("Default"), Qt::CaseInsensitive) == 0 ? v : linearDistance(QStringLiteral("%1 %2").arg(v).arg(unit), srs, ctx);
    };
    const QString fieldName = str(a, "Field_Name", QStringLiteral("distance"));
    const bool dissolveAll = str(a, "Dissolve_Option", QStringLiteral("ALL")).compare(QLatin1String("ALL"), Qt::CaseInsensitive) == 0;
    const bool outsideOnly = flag(a, "Outside_Polygons_Only", QStringLiteral("OUTSIDE_ONLY"));
    OutLayer out;
    if (!createOut(str(a, "Output_Feature_class"), srs, wkbMultiPolygon, out, ctx))
        return false;
    const int fd = addField(out.layer, fieldName, OFTReal);
    Mem m;
    if (!readAll(in.layer, m, ctx))
        return false;
    std::unique_ptr<OGRGeometry> previous;
    for (double dv : dists) {
        const double d = toUnits(dv);
        std::vector<std::unique_ptr<OGRGeometry>> bufs;
        for (const Feat &f : m.items)
            if (f.g)
                bufs.emplace_back(f.g->Buffer(d, 30));
        std::vector<const OGRGeometry *> parts;
        for (auto &b : bufs)
            if (b)
                parts.push_back(b.get());
        if (dissolveAll) {
            std::unique_ptr<OGRGeometry> ring = unionAll(parts);
            if (!ring)
                continue;
            std::unique_ptr<OGRGeometry> full(ring->clone());
            if (previous)
                ring.reset(ring->Difference(previous.get()));
            else if (outsideOnly && dimensionOf(in.layer->GetGeomType()) == 2) {
                std::vector<const OGRGeometry *> src;
                for (const Feat &f : m.items)
                    if (f.g)
                        src.push_back(f.g);
                if (auto s = unionAll(src))
                    ring.reset(ring->Difference(s.get()));
            }
            previous = std::move(full);
            OGRFeatureUniquePtr o(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
            o->SetField(fd, dv);
            o->SetGeometryDirectly(ring.release());
            write(out, o.get(), ctx);
        } else {
            for (auto &b : bufs) {
                if (!b)
                    continue;
                OGRFeatureUniquePtr o(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
                o->SetField(fd, dv);
                o->SetGeometryDirectly(b.release());
                write(out, o.get(), ctx);
            }
        }
    }
    return finish(out, ctx);
}

// Nearest point of `g` to `p` (on segments / vertices / points).
QPointF nearestOn(const OGRGeometry *g, const QPointF &p, double *dist)
{
    QPointF best;
    double bestD = std::numeric_limits<double>::max();
    std::function<void(const OGRGeometry *)> visit = [&](const OGRGeometry *x) {
        if (const auto *pt = dynamic_cast<const OGRPoint *>(x)) {
            const double d = std::hypot(pt->getX() - p.x(), pt->getY() - p.y());
            if (d < bestD) {
                bestD = d;
                best = {pt->getX(), pt->getY()};
            }
        } else if (const auto *ls = dynamic_cast<const OGRSimpleCurve *>(x)) {
            for (int i = 0; i + 1 < ls->getNumPoints(); ++i) {
                const QPointF a(ls->getX(i), ls->getY(i)), b(ls->getX(i + 1), ls->getY(i + 1));
                const QPointF ab = b - a;
                const double len2 = ab.x() * ab.x() + ab.y() * ab.y();
                double t = len2 > 0 ? ((p.x() - a.x()) * ab.x() + (p.y() - a.y()) * ab.y()) / len2 : 0;
                t = std::clamp(t, 0.0, 1.0);
                const QPointF q = a + ab * t;
                const double d = std::hypot(q.x() - p.x(), q.y() - p.y());
                if (d < bestD) {
                    bestD = d;
                    best = q;
                }
            }
            if (ls->getNumPoints() == 1)
                visit(nullptr);
        } else if (const auto *poly = dynamic_cast<const OGRCurvePolygon *>(x)) {
            for (const OGRCurve *r : *poly)
                visit(r);
        } else if (const auto *gc = dynamic_cast<const OGRGeometryCollection *>(x)) {
            for (const OGRGeometry *c : *gc)
                visit(c);
        }
    };
    visit(g);
    if (dist)
        *dist = bestD;
    return best;
}

// Near (in place): NEAR_FID, NEAR_DIST [, NEAR_X, NEAR_Y, NEAR_ANGLE, NEAR_FC].
bool nearTool(const Args &a, Ctx &ctx)
{
    InLayer in;
    if (!openIn(str(a, "in_features"), true, in, ctx))
        return false;
    const QStringList nearPaths = list(a, "near_features");
    std::vector<std::unique_ptr<InLayer>> nears;
    std::vector<Mem> mems(nearPaths.size());
    for (int i = 0; i < nearPaths.size(); ++i) {
        nears.push_back(std::make_unique<InLayer>());
        if (!openIn(nearPaths[i], false, *nears.back(), ctx) || !readAll(nears.back()->layer, mems[i], ctx, in.layer->GetSpatialRef()))
            return false;
    }
    bool radiusOk = false;
    const double radius = linearDistance(str(a, "search_radius"), in.layer->GetSpatialRef(), ctx, &radiusOk);
    const bool location = flag(a, "location", QStringLiteral("LOCATION"));
    const bool angle = flag(a, "angle", QStringLiteral("ANGLE"));
    auto ensure = [&](const QString &n, OGRFieldType t) {
        int i = in.layer->GetLayerDefn()->GetFieldIndex(n.toUtf8().constData());
        if (i < 0)
            i = addField(in.layer, n, t, t == OFTString ? 255 : 0);
        return i;
    };
    const int iFid = ensure(QStringLiteral("NEAR_FID"), OFTInteger64);
    const int iDist = ensure(QStringLiteral("NEAR_DIST"), OFTReal);
    const int iX = location ? ensure(QStringLiteral("NEAR_X"), OFTReal) : -1;
    const int iY = location ? ensure(QStringLiteral("NEAR_Y"), OFTReal) : -1;
    const int iAng = angle ? ensure(QStringLiteral("NEAR_ANGLE"), OFTReal) : -1;
    const int iFc = nearPaths.size() > 1 ? ensure(QStringLiteral("NEAR_FC"), OFTString) : -1;
    if (iFid < 0 || iDist < 0)
        return ctx.fail(tr("ERROR: cannot add the NEAR fields: %1").arg(gdal::lastErrorMessage()));
    in.ds->StartTransaction();
    const GIntBig total = in.layer->GetFeatureCount();
    GIntBig n = 0;
    in.layer->ResetReading();
    std::vector<std::unique_ptr<OGRFeature>> updates;
    for (OGRFeature *raw = in.layer->GetNextFeature(); raw; raw = in.layer->GetNextFeature()) {
        std::unique_ptr<OGRFeature> f(raw);
        if (!tick(ctx, ++n, total)) {
            in.ds->RollbackTransaction();
            return false;
        }
        const OGRGeometry *g = f->GetGeometryRef();
        double bestD = -1;
        GIntBig bestFid = -1;
        int bestLayer = -1;
        const OGRGeometry *bestG = nullptr;
        if (g && !g->IsEmpty()) {
            for (size_t li = 0; li < mems.size(); ++li)
                for (const Feat &nf : mems[li].items) {
                    if (!nf.g)
                        continue;
                    if (nears[li]->dataset == in.dataset && nears[li]->name == in.name && nf.fid == f->GetFID())
                        continue; // a feature is not its own nearest
                    const double d = g->Distance(nf.g);
                    if (radiusOk && radius > 0 && d > radius)
                        continue;
                    if (bestD < 0 || d < bestD) {
                        bestD = d;
                        bestFid = nf.fid;
                        bestLayer = int(li);
                        bestG = nf.g;
                    }
                }
        }
        f->SetField(iFid, bestFid);
        f->SetField(iDist, bestD);
        if (iFc >= 0)
            f->SetField(iFc, bestLayer >= 0 ? nearPaths[bestLayer].toUtf8().constData() : "");
        if ((iX >= 0 || iAng >= 0) && bestG) {
            OGRPoint c;
            if (const auto *pt = dynamic_cast<const OGRPoint *>(g))
                c = *pt;
            else
                g->Centroid(&c);
            const QPointF q = nearestOn(bestG, {c.getX(), c.getY()}, nullptr);
            if (iX >= 0) {
                f->SetField(iX, q.x());
                f->SetField(iY, q.y());
            }
            if (iAng >= 0)
                f->SetField(iAng, std::atan2(q.y() - c.getY(), q.x() - c.getX()) * 180.0 / std::numbers::pi);
        } else if (!bestG) {
            if (iX >= 0) {
                f->SetField(iX, -1.0);
                f->SetField(iY, -1.0);
            }
            if (iAng >= 0)
                f->SetField(iAng, 0.0);
        }
        updates.push_back(std::move(f));
    }
    for (auto &f : updates)
        if (in.layer->SetFeature(f.get()) != OGRERR_NONE) {
            in.ds->RollbackTransaction();
            return ctx.fail(tr("ERROR: cannot update features: %1").arg(gdal::lastErrorMessage()));
        }
    in.ds->CommitTransaction();
    ctx.changed << in.arcPath;
    ctx.info(tr("NEAR fields updated on %L1 feature(s).").arg(updates.size()));
    return true;
}

bool generateNearTable(const Args &a, Ctx &ctx)
{
    InLayer in, nr;
    if (!openIn(str(a, "in_features"), false, in, ctx) || !openIn(list(a, "near_features").value(0), false, nr, ctx))
        return false;
    Mem m;
    if (!readAll(nr.layer, m, ctx, in.layer->GetSpatialRef()))
        return false;
    bool radiusOk = false;
    const double radius = linearDistance(str(a, "search_radius"), in.layer->GetSpatialRef(), ctx, &radiusOk);
    const bool closestOnly = str(a, "closest", QStringLiteral("CLOSEST")).compare(QLatin1String("CLOSEST"), Qt::CaseInsensitive) == 0;
    const int maxCount = int(number(a, "closest_count", 0));
    OutLayer out;
    if (!createOut(str(a, "out_table"), nullptr, wkbNone, out, ctx))
        return false;
    const int iIn = addField(out.layer, QStringLiteral("IN_FID"), OFTInteger64);
    const int iNear = addField(out.layer, QStringLiteral("NEAR_FID"), OFTInteger64);
    const int iDist = addField(out.layer, QStringLiteral("NEAR_DIST"), OFTReal);
    const int iRank = addField(out.layer, QStringLiteral("NEAR_RANK"), OFTInteger);
    const GIntBig total = in.layer->GetFeatureCount();
    GIntBig n = 0;
    in.layer->ResetReading();
    for (OGRFeatureUniquePtr f(in.layer->GetNextFeature()); f; f.reset(in.layer->GetNextFeature())) {
        if (!tick(ctx, ++n, total))
            return false;
        const OGRGeometry *g = f->GetGeometryRef();
        if (!g)
            continue;
        std::vector<std::pair<double, GIntBig>> found;
        for (const Feat &nf : m.items) {
            if (!nf.g)
                continue;
            const double d = g->Distance(nf.g);
            if (radiusOk && radius > 0 && d > radius)
                continue;
            found.push_back({d, nf.fid});
        }
        std::sort(found.begin(), found.end());
        const size_t keep = closestOnly ? std::min<size_t>(1, found.size())
                                        : (maxCount > 0 ? std::min<size_t>(size_t(maxCount), found.size()) : found.size());
        for (size_t k = 0; k < keep; ++k) {
            OGRFeatureUniquePtr o(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
            o->SetField(iIn, GIntBig(f->GetFID()));
            o->SetField(iNear, found[k].second);
            o->SetField(iDist, found[k].first);
            o->SetField(iRank, int(k + 1));
            write(out, o.get(), ctx);
        }
    }
    return finish(out, ctx);
}

// Spatial Join: target fields + Join_Count + TARGET_FID + join fields (first match, one-to-one).
bool spatialJoin(const Args &a, Ctx &ctx)
{
    InLayer tgt, jn;
    if (!openIn(str(a, "target_features"), false, tgt, ctx) || !openIn(str(a, "join_features"), false, jn, ctx))
        return false;
    Mem J;
    if (!readAll(jn.layer, J, ctx, tgt.layer->GetSpatialRef()))
        return false;
    const bool oneToMany = str(a, "join_operation").compare(QLatin1String("JOIN_ONE_TO_MANY"), Qt::CaseInsensitive) == 0;
    const bool keepAll = str(a, "join_type", QStringLiteral("KEEP_ALL")).compare(QLatin1String("KEEP_ALL"), Qt::CaseInsensitive) == 0;
    const QString match = str(a, "match_option", QStringLiteral("INTERSECT")).toUpper();
    bool radiusOk = false;
    const double radius = linearDistance(str(a, "search_radius"), tgt.layer->GetSpatialRef(), ctx, &radiusOk);
    const QString distField = str(a, "distance_field_name");
    OutLayer out;
    if (!createOut(str(a, "out_feature_class"), tgt.layer->GetSpatialRef(), tgt.layer->GetGeomType(), out, ctx))
        return false;
    const int iCount = addField(out.layer, QStringLiteral("Join_Count"), OFTInteger);
    const int iTarget = addField(out.layer, QStringLiteral("TARGET_FID"), OFTInteger64);
    const int iJoinFid = oneToMany ? addField(out.layer, QStringLiteral("JOIN_FID"), OFTInteger64) : -1;
    const QVector<int> mapT = addFields(tgt.layer->GetLayerDefn(), out.layer);
    const QVector<int> mapJ = addFields(jn.layer->GetLayerDefn(), out.layer);
    const int iDist = distField.isEmpty() ? -1 : addField(out.layer, distField, OFTReal);
    auto matches = [&](const OGRGeometry *t, const OGRGeometry *j, double *d) -> bool {
        if (match == QLatin1String("INTERSECT"))
            return t->Intersects(j);
        if (match == QLatin1String("CONTAINS") || match == QLatin1String("COMPLETELY_CONTAINS") || match == QLatin1String("CONTAINS_CLEMENTINI"))
            return t->Contains(j);
        if (match == QLatin1String("WITHIN") || match == QLatin1String("COMPLETELY_WITHIN") || match == QLatin1String("WITHIN_CLEMENTINI"))
            return t->Within(j);
        if (match == QLatin1String("ARE_IDENTICAL_TO"))
            return t->Equals(j);
        if (match == QLatin1String("BOUNDARY_TOUCHES"))
            return t->Touches(j);
        if (match == QLatin1String("CROSSED_BY_THE_OUTLINE_OF") || match == QLatin1String("SHARE_A_LINE_SEGMENT_WITH"))
            return t->Intersects(j) && !t->Within(j) && !j->Within(t);
        if (match == QLatin1String("HAVE_THEIR_CENTER_IN")) {
            OGRPoint c;
            j->Centroid(&c);
            return t->Contains(&c);
        }
        if (match == QLatin1String("WITHIN_A_DISTANCE") || match == QLatin1String("WITHIN_A_DISTANCE_GEODESIC")) {
            *d = t->Distance(j);
            return *d <= (radiusOk ? radius : 0);
        }
        return t->Intersects(j);
    };
    const bool closest = match.startsWith(QLatin1String("CLOSEST"));
    const GIntBig total = tgt.layer->GetFeatureCount();
    GIntBig n = 0;
    tgt.layer->ResetReading();
    for (OGRFeatureUniquePtr f(tgt.layer->GetNextFeature()); f; f.reset(tgt.layer->GetNextFeature())) {
        if (!tick(ctx, ++n, total))
            return false;
        const OGRGeometry *g = f->GetGeometryRef();
        std::vector<std::pair<const Feat *, double>> hits;
        if (g && !g->IsEmpty()) {
            if (closest) {
                const Feat *best = nullptr;
                double bestD = 0;
                for (const Feat &j : J.items) {
                    if (!j.g)
                        continue;
                    const double d = g->Distance(j.g);
                    if (radiusOk && radius > 0 && d > radius)
                        continue;
                    if (!best || d < bestD) {
                        best = &j;
                        bestD = d;
                    }
                }
                if (best)
                    hits.push_back({best, bestD});
            } else {
                OGREnvelope e;
                g->getEnvelope(&e);
                if (match.startsWith(QLatin1String("WITHIN_A_DISTANCE")) && radiusOk) {
                    e.MinX -= radius;
                    e.MinY -= radius;
                    e.MaxX += radius;
                    e.MaxY += radius;
                }
                for (size_t ji : J.query(e)) {
                    double d = 0;
                    if (J.items[ji].g && matches(g, J.items[ji].g, &d))
                        hits.push_back({&J.items[ji], d});
                }
            }
        }
        if (hits.empty() && !keepAll)
            continue;
        auto emit = [&](const Feat *j, double d, int count) {
            OGRFeatureUniquePtr o(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
            o->SetField(iCount, count);
            o->SetField(iTarget, GIntBig(f->GetFID()));
            if (iJoinFid >= 0)
                o->SetField(iJoinFid, GIntBig(j ? j->fid : -1));
            copyValues(f.get(), o.get(), mapT);
            if (j)
                copyValues(j->f.get(), o.get(), mapJ);
            if (iDist >= 0)
                o->SetField(iDist, j ? d : -1.0);
            if (g)
                o->SetGeometry(g);
            write(out, o.get(), ctx);
        };
        if (oneToMany && !hits.empty())
            for (const auto &[j, d] : hits)
                emit(j, d, 1);
        else
            emit(hits.empty() ? nullptr : hits.front().first, hits.empty() ? 0 : hits.front().second, int(hits.size()));
    }
    return finish(out, ctx);
}

// --- Extract ----------------------------------------------------------------------------

bool selectTool(const Args &a, Ctx &ctx, const QString &inName, const QString &outName, bool table)
{
    InLayer in;
    if (!openIn(str(a, inName), false, in, ctx))
        return false;
    const QString where = str(a, "where_clause");
    if (!where.isEmpty() && in.layer->SetAttributeFilter(where.toUtf8().constData()) != OGRERR_NONE)
        return ctx.fail(tr("ERROR 000358: Invalid expression %1").arg(where));
    OutLayer out;
    if (!createOut(str(a, outName), in.layer->GetSpatialRef(), table ? wkbNone : in.layer->GetGeomType(), out, ctx))
        return false;
    const QVector<int> map = addFields(in.layer->GetLayerDefn(), out.layer);
    const GIntBig total = in.layer->GetFeatureCount();
    GIntBig n = 0;
    in.layer->ResetReading();
    for (OGRFeatureUniquePtr f(in.layer->GetNextFeature()); f; f.reset(in.layer->GetNextFeature())) {
        if (!tick(ctx, ++n, total))
            return false;
        OGRFeatureUniquePtr o(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
        copyValues(f.get(), o.get(), map);
        if (!table && f->GetGeometryRef())
            o->SetGeometryDirectly(f->StealGeometry());
        write(out, o.get(), ctx);
    }
    return finish(out, ctx);
}

// Split: one output per split feature, named by the split field, in the target workspace.
bool splitTool(const Args &a, Ctx &ctx)
{
    InLayer in, sp;
    if (!openIn(str(a, "in_features"), false, in, ctx) || !openIn(str(a, "split_features"), false, sp, ctx))
        return false;
    const QString field = str(a, "split_field");
    const QString ws = QDir::fromNativeSeparators(str(a, "out_workspace"));
    const int fi = sp.layer->GetLayerDefn()->GetFieldIndex(field.toUtf8().constData());
    if (fi < 0)
        return ctx.fail(tr("ERROR 000728: Field %1 does not exist within table").arg(field));
    Mem S;
    if (!readAll(sp.layer, S, ctx, in.layer->GetSpatialRef()))
        return false;
    Mem I;
    if (!readAll(in.layer, I, ctx))
        return false;
    QMap<QString, std::vector<const OGRGeometry *>> zones;
    for (const Feat &s : S.items)
        if (s.g)
            zones[QString::fromUtf8(s.f->GetFieldAsString(fi))].push_back(s.g);
    const bool gdbWs = ws.endsWith(QLatin1String(".gdb"), Qt::CaseInsensitive) || ws.endsWith(QLatin1String(".gpkg"), Qt::CaseInsensitive);
    for (auto it = zones.begin(); it != zones.end(); ++it) {
        QString name = it.key();
        name.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9_]")), QStringLiteral("_"));
        if (name.isEmpty() || !name.at(0).isLetter())
            name.prepend(QLatin1Char('T'));
        std::unique_ptr<OGRGeometry> zone = unionAll(it.value());
        if (!zone)
            continue;
        OutLayer out;
        if (!createOut(gdbWs ? ws + QLatin1Char('/') + name : ws + QLatin1Char('/') + name + QStringLiteral(".shp"),
                       in.layer->GetSpatialRef(), in.layer->GetGeomType(), out, ctx))
            return false;
        const QVector<int> map = addFields(in.layer->GetLayerDefn(), out.layer);
        const int dim = dimensionOf(in.layer->GetGeomType());
        OGREnvelope ze;
        zone->getEnvelope(&ze);
        for (size_t k : I.query(ze)) {
            const Feat &f = I.items[k];
            if (!f.g || !f.g->Intersects(zone.get()))
                continue;
            auto piece = keepDimension(f.g->Intersection(zone.get()), dim);
            if (!piece)
                continue;
            OGRFeatureUniquePtr o(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
            copyValues(f.f.get(), o.get(), map);
            o->SetGeometryDirectly(piece.release());
            write(out, o.get(), ctx);
        }
        if (!finish(out, ctx))
            return false;
    }
    return true;
}

// --- Statistics --------------------------------------------------------------------------

struct Acc {
    double sum = 0, sum2 = 0, mn = 0, mx = 0;
    qint64 n = 0;
    QVariant first, last;
    QList<double> values;
    QSet<QString> unique;
    QHash<QString, int> counts;
    void add(const OGRFeature *f, int idx, bool numeric)
    {
        if (!f->IsFieldSetAndNotNull(idx))
            return;
        const QString s = QString::fromUtf8(f->GetFieldAsString(idx));
        if (!first.isValid())
            first = s;
        last = s;
        unique.insert(s);
        counts[s]++;
        if (!numeric) {
            ++n;
            return;
        }
        const double v = f->GetFieldAsDouble(idx);
        if (n == 0 || v < mn)
            mn = v;
        if (n == 0 || v > mx)
            mx = v;
        sum += v;
        sum2 += v * v;
        values << v;
        ++n;
    }
    QVariant result(const QString &stat) const
    {
        const QString s = stat.toUpper();
        if (s == QLatin1String("COUNT"))
            return n;
        if (s == QLatin1String("FIRST"))
            return first;
        if (s == QLatin1String("LAST"))
            return last;
        if (s == QLatin1String("UNIQUE"))
            return unique.size();
        if (s == QLatin1String("CONCATENATE")) {
            QStringList l(unique.begin(), unique.end());
            l.sort();
            return l.join(QStringLiteral(", "));
        }
        if (s == QLatin1String("MODE")) {
            QString best;
            int c = -1;
            for (auto it = counts.begin(); it != counts.end(); ++it)
                if (it.value() > c) {
                    c = it.value();
                    best = it.key();
                }
            return best;
        }
        if (n == 0)
            return {};
        if (s == QLatin1String("SUM"))
            return sum;
        if (s == QLatin1String("MEAN"))
            return sum / n;
        if (s == QLatin1String("MIN"))
            return mn;
        if (s == QLatin1String("MAX"))
            return mx;
        if (s == QLatin1String("RANGE"))
            return mx - mn;
        if (s == QLatin1String("STD") || s == QLatin1String("VARIANCE")) {
            const double var = n > 1 ? (sum2 - sum * sum / n) / (n - 1) : 0;
            return s == QLatin1String("STD") ? std::sqrt(std::max(0.0, var)) : var;
        }
        if (s == QLatin1String("MEDIAN")) {
            QList<double> v = values;
            std::sort(v.begin(), v.end());
            return v.size() % 2 ? v[v.size() / 2] : (v[v.size() / 2 - 1] + v[v.size() / 2]) / 2;
        }
        return {};
    }
};

// statistics_fields value table: "FIELD SUM;FIELD2 MEAN".
QVector<QPair<QString, QString>> parseStats(const QStringList &rows)
{
    QVector<QPair<QString, QString>> out;
    for (const QString &r : rows) {
        const QStringList p = r.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
        if (p.size() >= 2)
            out.append({p[0], p[1].toUpper()});
    }
    return out;
}

bool summarize(OGRLayer *in, OutLayer &out, const QStringList &caseFields, const QVector<QPair<QString, QString>> &stats,
               Ctx &ctx, const QString &countField, std::function<void(const QString &, OGRFeature *)> geometryFor = {})
{
    OGRFeatureDefn *d = in->GetLayerDefn();
    QVector<int> caseIdx;
    for (const QString &c : caseFields) {
        const int i = d->GetFieldIndex(c.toUtf8().constData());
        if (i < 0)
            return ctx.fail(tr("ERROR 000728: Field %1 does not exist within table").arg(c));
        caseIdx << i;
        OGRFieldDefn fd(d->GetFieldDefn(i));
        fd.SetDomainName("");
        out.layer->CreateField(&fd);
    }
    const int iFreq = addField(out.layer, countField, OFTInteger64);
    QVector<int> statIdx, statOut;
    QVector<bool> numeric;
    for (const auto &[field, stat] : stats) {
        const int i = d->GetFieldIndex(field.toUtf8().constData());
        if (i < 0)
            return ctx.fail(tr("ERROR 000728: Field %1 does not exist within table").arg(field));
        statIdx << i;
        const OGRFieldType t = d->GetFieldDefn(i)->GetType();
        numeric << (t == OFTInteger || t == OFTInteger64 || t == OFTReal);
        const bool textOut = !numeric.last() || stat == QLatin1String("FIRST") || stat == QLatin1String("LAST") ||
                             stat == QLatin1String("CONCATENATE") || stat == QLatin1String("MODE");
        statOut << addField(out.layer, QStringLiteral("%1_%2").arg(stat, field).left(64),
                            stat == QLatin1String("COUNT") || stat == QLatin1String("UNIQUE") ? OFTInteger64
                            : textOut                                                         ? OFTString
                                                                                              : OFTReal,
                            textOut ? 255 : 0);
    }
    std::map<QString, std::pair<OGRFeatureUniquePtr, std::pair<qint64, std::vector<Acc>>>> groups;
    const GIntBig total = in->GetFeatureCount();
    GIntBig n = 0;
    in->ResetReading();
    for (OGRFeatureUniquePtr f(in->GetNextFeature()); f; f.reset(in->GetNextFeature())) {
        if (!tick(ctx, ++n, total))
            return false;
        QString key;
        for (int i : caseIdx)
            key += QString::fromUtf8(f->GetFieldAsString(i)) + QChar(0x1F);
        auto &g = groups[key];
        if (!g.first) {
            g.first.reset(f->Clone());
            g.second.second.resize(stats.size());
        }
        ++g.second.first;
        for (int k = 0; k < stats.size(); ++k)
            g.second.second[k].add(f.get(), statIdx[k], numeric[k]);
    }
    for (auto &[key, g] : groups) {
        OGRFeatureUniquePtr o(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
        for (int c = 0; c < caseIdx.size(); ++c)
            if (g.first->IsFieldSetAndNotNull(caseIdx[c]))
                o->SetField(c, g.first->GetRawFieldRef(caseIdx[c]));
        o->SetField(iFreq, GIntBig(g.second.first));
        for (int k = 0; k < stats.size(); ++k) {
            const QVariant v = g.second.second[k].result(stats[k].second);
            if (!v.isValid())
                o->SetFieldNull(statOut[k]);
            else if (v.typeId() == QMetaType::Double)
                o->SetField(statOut[k], v.toDouble());
            else if (v.typeId() == QMetaType::LongLong || v.typeId() == QMetaType::Int)
                o->SetField(statOut[k], GIntBig(v.toLongLong()));
            else
                o->SetField(statOut[k], v.toString().toUtf8().constData());
        }
        if (geometryFor)
            geometryFor(key, o.get());
        write(out, o.get(), ctx);
    }
    return true;
}

bool statisticsTool(const Args &a, Ctx &ctx)
{
    InLayer in;
    if (!openIn(str(a, "in_table"), false, in, ctx))
        return false;
    OutLayer out;
    if (!createOut(str(a, "out_table"), nullptr, wkbNone, out, ctx))
        return false;
    if (!summarize(in.layer, out, list(a, "case_field"), parseStats(list(a, "statistics_fields")), ctx, QStringLiteral("FREQUENCY")))
        return false;
    return finish(out, ctx);
}

bool frequencyTool(const Args &a, Ctx &ctx)
{
    InLayer in;
    if (!openIn(str(a, "in_table"), false, in, ctx))
        return false;
    OutLayer out;
    if (!createOut(str(a, "out_table"), nullptr, wkbNone, out, ctx))
        return false;
    QVector<QPair<QString, QString>> stats;
    for (const QString &f : list(a, "summary_fields"))
        stats.append({f, QStringLiteral("SUM")});
    if (!summarize(in.layer, out, list(a, "frequency_fields"), stats, ctx, QStringLiteral("FREQUENCY")))
        return false;
    return finish(out, ctx);
}

// Summarize Within: polygons with the count (and sum of fields) of the features inside them.
bool summarizeWithin(const Args &a, Ctx &ctx)
{
    InLayer poly, sum;
    if (!openIn(str(a, "in_polygons"), false, poly, ctx) || !openIn(str(a, "in_sum_features"), false, sum, ctx))
        return false;
    Mem S;
    if (!readAll(sum.layer, S, ctx, poly.layer->GetSpatialRef()))
        return false;
    OutLayer out;
    if (!createOut(str(a, "out_feature_class"), poly.layer->GetSpatialRef(), wkbMultiPolygon, out, ctx))
        return false;
    const QVector<int> map = addFields(poly.layer->GetLayerDefn(), out.layer);
    const bool keepAll = flag(a, "keep_all_polygons", QStringLiteral("KEEP_ALL"), true);
    const auto stats = parseStats(list(a, "sum_fields"));
    const int dim = dimensionOf(sum.layer->GetGeomType());
    const int iCount = addField(out.layer, QStringLiteral("Point_Count").replace(QStringLiteral("Point"), dim == 0 ? QStringLiteral("Point") : dim == 1 ? QStringLiteral("Line") : QStringLiteral("Polygon")), OFTInteger64);
    const int iSum = dim == 1 ? addField(out.layer, QStringLiteral("sum_Length"), OFTReal)
                     : dim == 2 ? addField(out.layer, QStringLiteral("sum_Area"), OFTReal) : -1;
    QVector<int> statOut, statIdx;
    for (const auto &[f, s] : stats) {
        statIdx << sum.layer->GetLayerDefn()->GetFieldIndex(f.toUtf8().constData());
        statOut << addField(out.layer, QStringLiteral("%1_%2").arg(s.toLower(), f), OFTReal);
    }
    poly.layer->ResetReading();
    for (OGRFeatureUniquePtr f(poly.layer->GetNextFeature()); f; f.reset(poly.layer->GetNextFeature())) {
        if (ctx.cancelled())
            return false;
        const OGRGeometry *g = f->GetGeometryRef();
        if (!g)
            continue;
        OGREnvelope e;
        g->getEnvelope(&e);
        qint64 count = 0;
        double measure = 0;
        std::vector<Acc> acc(stats.size());
        for (size_t k : S.query(e)) {
            const Feat &s = S.items[k];
            if (!s.g || !g->Intersects(s.g))
                continue;
            if (dim == 0 && !g->Contains(s.g) && !g->Intersects(s.g))
                continue;
            ++count;
            if (dim > 0)
                if (std::unique_ptr<OGRGeometry> piece(g->Intersection(s.g)); piece)
                    measure += dim == 1 ? dynamic_cast<OGRCurve *>(piece.get()) ? dynamic_cast<OGRCurve *>(piece.get())->get_Length()
                                                                                : (dynamic_cast<OGRMultiCurve *>(piece.get()) ? dynamic_cast<OGRMultiCurve *>(piece.get())->get_Length() : 0)
                                        : (dynamic_cast<OGRSurface *>(piece.get()) ? dynamic_cast<OGRSurface *>(piece.get())->get_Area()
                                                                                   : (dynamic_cast<OGRMultiSurface *>(piece.get()) ? dynamic_cast<OGRMultiSurface *>(piece.get())->get_Area() : 0));
            for (int i = 0; i < stats.size(); ++i)
                if (statIdx[i] >= 0)
                    acc[i].add(s.f.get(), statIdx[i], true);
        }
        if (count == 0 && !keepAll)
            continue;
        OGRFeatureUniquePtr o(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
        copyValues(f.get(), o.get(), map);
        o->SetField(iCount, GIntBig(count));
        if (iSum >= 0)
            o->SetField(iSum, measure);
        for (int i = 0; i < stats.size(); ++i) {
            const QVariant v = acc[i].result(stats[i].second);
            if (v.isValid())
                o->SetField(statOut[i], v.toDouble());
        }
        o->SetGeometry(g);
        write(out, o.get(), ctx);
    }
    return finish(out, ctx);
}

} // namespace

void registerAnalysis(QVector<ToolDef> &R)
{
    const QString A = QStringLiteral("analysis");
    const QVector<QPair<QString, QString>> joinAttrs{{QStringLiteral("ALL"), tr("All attributes")},
                                                     {QStringLiteral("NO_FID"), tr("All attributes except feature IDs")},
                                                     {QStringLiteral("ONLY_FID"), tr("Only feature IDs")}};
    auto clusterTol = [] { return category(opt(QStringLiteral("cluster_tolerance"), tr("XY Tolerance"), QStringLiteral("GPLinearUnit")), tr("Advanced")); };

    // Extract
    R << tool(A, kAnalysis, QStringLiteral("Extract"), QStringLiteral("Clip"), tr("Clip"),
                tr("Keeps the parts of the input features that fall inside the clip polygons."),
                {in("in_features", tr("Input Features"), "GPFeatureLayer", kAllGeom),
                 in("clip_features", tr("Clip Features"), "GPFeatureLayer", kPolygon),
                 out("out_feature_class", tr("Output Feature Class"), "DEFeatureClass"), clusterTol()},
                [](const Args &a, Ctx &c) { return clipErase(a, c, true); });
    R << tool(A, kAnalysis, QStringLiteral("Extract"), QStringLiteral("Select"), tr("Select"),
                tr("Copies the features that match an SQL expression to a new feature class."),
                {in("in_features", tr("Input Features"), "GPFeatureLayer"), out("out_feature_class", tr("Output Feature Class"), "DEFeatureClass"),
                 opt("where_clause", tr("Expression"), "GPSQLExpression")},
                [](const Args &a, Ctx &c) { return selectTool(a, c, "in_features", "out_feature_class", false); });
    R << tool(A, kAnalysis, QStringLiteral("Extract"), QStringLiteral("TableSelect"), tr("Table Select"),
                tr("Copies the records that match an SQL expression to a new table."),
                {in("in_table", tr("Input Table"), "GPTableView"), out("out_table", tr("Output Table"), "DETable"),
                 opt("where_clause", tr("Expression"), "GPSQLExpression")},
                [](const Args &a, Ctx &c) { return selectTool(a, c, "in_table", "out_table", true); });
    R << tool(A, kAnalysis, QStringLiteral("Extract"), QStringLiteral("Split"), tr("Split"),
                tr("Splits the input features by the split polygons into one output per value of the split field."),
                {in("in_features", tr("Input Features"), "GPFeatureLayer"), in("split_features", tr("Split Features"), "GPFeatureLayer", kPolygon),
                 fields(req("split_field", tr("Split Field"), "Field"), "split_features", {QStringLiteral("Text"), QStringLiteral("Short"), QStringLiteral("Long")}),
                 in("out_workspace", tr("Target Workspace"), "DEWorkspace"), clusterTol()},
                splitTool);

    // Overlay
    R << tool(A, kAnalysis, QStringLiteral("Overlay"), QStringLiteral("Erase"), tr("Erase"),
                tr("Keeps the parts of the input features that fall outside the erase polygons."),
                {in("in_features", tr("Input Features"), "GPFeatureLayer"), in("erase_features", tr("Erase Features"), "GPFeatureLayer", kPolygon),
                 out("out_feature_class", tr("Output Feature Class"), "DEFeatureClass"), clusterTol()},
                [](const Args &a, Ctx &c) { return clipErase(a, c, false); });
    R << tool(A, kAnalysis, QStringLiteral("Overlay"), QStringLiteral("Intersect"), tr("Intersect"),
                tr("Computes the geometric intersection of the inputs; the output has the attributes of all inputs."),
                {multi(in("in_features", tr("Input Features"), "GPFeatureLayer")), out("out_feature_class", tr("Output Feature Class"), "DEFeatureClass"),
                 codes(opt("join_attributes", tr("Attributes To Join"), "GPString", "ALL"), joinAttrs), clusterTol(),
                 codes(opt("output_type", tr("Output Type"), "GPString", "INPUT"),
                       {{QStringLiteral("INPUT"), tr("Same as input")}, {QStringLiteral("LINE"), tr("Line")}, {QStringLiteral("POINT"), tr("Point")}})},
                [](const Args &a, Ctx &c) { return overlayMany(a, c, Op::Intersect); });
    R << tool(A, kAnalysis, QStringLiteral("Overlay"), QStringLiteral("Union"), tr("Union"),
                tr("Computes the geometric union of polygon inputs; all features and their attributes are kept."),
                {multi(in("in_features", tr("Input Features"), "GPFeatureLayer", kPolygon)), out("out_feature_class", tr("Output Feature Class"), "DEFeatureClass"),
                 codes(opt("join_attributes", tr("Attributes To Join"), "GPString", "ALL"), joinAttrs), clusterTol(),
                 boolean("gaps", tr("Gaps Allowed"), "GAPS", "NO_GAPS", true)},
                [](const Args &a, Ctx &c) { return overlayMany(a, c, Op::Union); });
    R << tool(A, kAnalysis, QStringLiteral("Overlay"), QStringLiteral("Identity"), tr("Identity"),
                tr("Keeps all input features; the parts that overlap the identity features get their attributes."),
                {in("in_features", tr("Input Features"), "GPFeatureLayer"), in("identity_features", tr("Identity Features"), "GPFeatureLayer", kPolygon),
                 out("out_feature_class", tr("Output Feature Class"), "DEFeatureClass"),
                 codes(opt("join_attributes", tr("Attributes To Join"), "GPString", "ALL"), joinAttrs), clusterTol()},
                [](const Args &a, Ctx &c) {
                    InLayer x, y;
                    return openIn(str(a, "in_features"), false, x, c) && openIn(str(a, "identity_features"), false, y, c) &&
                           overlay2(x.layer, y.layer, str(a, "out_feature_class"), str(a, "join_attributes"), Op::Identity, c);
                });
    R << tool(A, kAnalysis, QStringLiteral("Overlay"), QStringLiteral("SymDiff"), tr("Symmetrical Difference"),
                tr("Keeps the parts of both inputs that do not overlap each other."),
                {in("in_features", tr("Input Features"), "GPFeatureLayer", kPolygon), in("update_features", tr("Update Features"), "GPFeatureLayer", kPolygon),
                 out("out_feature_class", tr("Output Feature Class"), "DEFeatureClass"),
                 codes(opt("join_attributes", tr("Attributes To Join"), "GPString", "ALL"), joinAttrs), clusterTol()},
                [](const Args &a, Ctx &c) {
                    InLayer x, y;
                    return openIn(str(a, "in_features"), false, x, c) && openIn(str(a, "update_features"), false, y, c) &&
                           overlay2(x.layer, y.layer, str(a, "out_feature_class"), str(a, "join_attributes"), Op::SymDiff, c);
                });
    R << tool(A, kAnalysis, QStringLiteral("Overlay"), QStringLiteral("Update"), tr("Update"),
                tr("Replaces the parts of the input features covered by the update features with the update features."),
                {in("in_features", tr("Input Features"), "GPFeatureLayer", kPolygon), in("update_features", tr("Update Features"), "GPFeatureLayer", kPolygon),
                 out("out_feature_class", tr("Output Feature Class"), "DEFeatureClass"),
                 boolean("keep_borders", tr("Keep Borders"), "BORDERS", "NO_BORDERS", true), clusterTol()},
                [](const Args &a, Ctx &c) {
                    InLayer x, y;
                    return openIn(str(a, "in_features"), false, x, c) && openIn(str(a, "update_features"), false, y, c) &&
                           overlay2(x.layer, y.layer, str(a, "out_feature_class"), {}, Op::Update, c);
                });
    R << tool(A, kAnalysis, QStringLiteral("Overlay"), QStringLiteral("SpatialJoin"), tr("Spatial Join"),
                tr("Joins attributes of the join features to the target features by their spatial relationship."),
                {in("target_features", tr("Target Features"), "GPFeatureLayer"), in("join_features", tr("Join Features"), "GPFeatureLayer"),
                 out("out_feature_class", tr("Output Feature Class"), "DEFeatureClass"),
                 codes(opt("join_operation", tr("Join Operation"), "GPString", "JOIN_ONE_TO_ONE"),
                       {{QStringLiteral("JOIN_ONE_TO_ONE"), tr("Join one to one")}, {QStringLiteral("JOIN_ONE_TO_MANY"), tr("Join one to many")}}),
                 boolean("join_type", tr("Keep All Target Features"), "KEEP_ALL", "KEEP_COMMON", true),
                 opt("field_mapping", tr("Field Map"), "GPFieldMapping"),
                 codes(opt("match_option", tr("Match Option"), "GPString", "INTERSECT"),
                       {{QStringLiteral("INTERSECT"), tr("Intersect")}, {QStringLiteral("WITHIN_A_DISTANCE"), tr("Within a distance")},
                        {QStringLiteral("CONTAINS"), tr("Contains")}, {QStringLiteral("COMPLETELY_CONTAINS"), tr("Completely contains")},
                        {QStringLiteral("WITHIN"), tr("Within")}, {QStringLiteral("COMPLETELY_WITHIN"), tr("Completely within")},
                        {QStringLiteral("ARE_IDENTICAL_TO"), tr("Are identical to")}, {QStringLiteral("BOUNDARY_TOUCHES"), tr("Boundary touches")},
                        {QStringLiteral("HAVE_THEIR_CENTER_IN"), tr("Have their center in")}, {QStringLiteral("CLOSEST"), tr("Closest")}}),
                 opt("search_radius", tr("Search Radius"), "GPLinearUnit"), opt("distance_field_name", tr("Distance Field Name"), "GPString")},
                spatialJoin);

    // Proximity
    R << tool(A, kAnalysis, QStringLiteral("Proximity"), QStringLiteral("Buffer"), tr("Buffer"),
                tr("Creates buffer polygons around the input features at a distance or by a distance field."),
                {in("in_features", tr("Input Features"), "GPFeatureLayer", kAllGeom),
                 out("out_feature_class", tr("Output Feature Class"), "DEFeatureClass"),
                 [] {
                     Param p = fields(req("buffer_distance_or_field", tr("Distance [value or field]"), "GPComposite"), "in_features",
                                           {QStringLiteral("Short"), QStringLiteral("Long"), QStringLiteral("Float"), QStringLiteral("Double")});
                     p.type = QStringLiteral("GPComposite");
                     p.types = {QStringLiteral("GPLinearUnit"), QStringLiteral("Field")};
                     return p;
                 }(),
                 codes(opt("line_side", tr("Side Type"), "GPString", "FULL"),
                       {{QStringLiteral("FULL"), tr("Full")}, {QStringLiteral("LEFT"), tr("Left")}, {QStringLiteral("RIGHT"), tr("Right")},
                        {QStringLiteral("OUTSIDE_ONLY"), tr("Exclude the input polygon from buffer")}}),
                 codes(opt("line_end_type", tr("End Type"), "GPString", "ROUND"), {{QStringLiteral("ROUND"), tr("Round")}, {QStringLiteral("FLAT"), tr("Flat")}}),
                 codes(opt("method", tr("Method"), "GPString", "PLANAR"), {{QStringLiteral("PLANAR"), tr("Planar")}, {QStringLiteral("GEODESIC"), tr("Geodesic (shape preserving)")}}),
                 codes(opt("dissolve_option", tr("Dissolve Type"), "GPString", "NONE"),
                       {{QStringLiteral("NONE"), tr("No Dissolve")}, {QStringLiteral("ALL"), tr("Dissolve all output features into a single feature")},
                        {QStringLiteral("LIST"), tr("Dissolve features using the listed fields' unique values")}}),
                 fields(multi(opt("dissolve_field", tr("Dissolve Field(s)"), "Field")), "in_features")},
                bufferTool);
    R << tool(A, kAnalysis, QStringLiteral("Proximity"), QStringLiteral("MultipleRingBuffer"), tr("Multiple Ring Buffer"),
                tr("Creates rings of buffers at several distances around the input features."),
                {in("Input_Features", tr("Input Features"), "GPFeatureLayer"), out("Output_Feature_class", tr("Output Feature Class"), "DEFeatureClass"),
                 multi(req("Distances", tr("Distances"), "GPDouble")),
                 codes(opt("Buffer_Unit", tr("Distance Unit"), "GPString", "Default"),
                       {{QStringLiteral("Default"), tr("Default")}, {QStringLiteral("Meters"), tr("Meters")}, {QStringLiteral("Kilometers"), tr("Kilometers")},
                        {QStringLiteral("Feet"), tr("Feet")}, {QStringLiteral("Miles"), tr("Miles")}}),
                 opt("Field_Name", tr("Buffer Distance Field"), "GPString", "distance"),
                 codes(opt("Dissolve_Option", tr("Dissolve Option"), "GPString", "ALL"), {{QStringLiteral("ALL"), tr("Non-overlapping (rings)")}, {QStringLiteral("NONE"), tr("Overlapping (disks)")}}),
                 boolean("Outside_Polygons_Only", tr("Outside Polygons Only"), "OUTSIDE_ONLY", "FULL", false)},
                multipleRingBuffer);
    R << tool(A, kAnalysis, QStringLiteral("Proximity"), QStringLiteral("Near"), tr("Near"),
                tr("Adds the ID of and the distance to the nearest feature (NEAR_FID, NEAR_DIST) to the input features."),
                {in("in_features", tr("Input Features"), "GPFeatureLayer"), multi(in("near_features", tr("Near Features"), "GPFeatureLayer")),
                 opt("search_radius", tr("Search Radius"), "GPLinearUnit"), boolean("location", tr("Location"), "LOCATION", "NO_LOCATION", false),
                 boolean("angle", tr("Angle"), "ANGLE", "NO_ANGLE", false),
                 codes(opt("method", tr("Method"), "GPString", "PLANAR"), {{QStringLiteral("PLANAR"), tr("Planar")}, {QStringLiteral("GEODESIC"), tr("Geodesic")}}),
                 derived("out_feature_class", "in_features")},
                nearTool);
    R << tool(A, kAnalysis, QStringLiteral("Proximity"), QStringLiteral("GenerateNearTable"), tr("Generate Near Table"),
                tr("Writes a table of distances from each input feature to the nearest (or all) near features."),
                {in("in_features", tr("Input Features"), "GPFeatureLayer"), multi(in("near_features", tr("Near Features"), "GPFeatureLayer")),
                 out("out_table", tr("Output Table"), "DETable"), opt("search_radius", tr("Search Radius"), "GPLinearUnit"),
                 boolean("location", tr("Location"), "LOCATION", "NO_LOCATION", false), boolean("angle", tr("Angle"), "ANGLE", "NO_ANGLE", false),
                 boolean("closest", tr("Find only closest feature"), "CLOSEST", "ALL", true), opt("closest_count", tr("Maximum number of closest matches"), "GPLong", "0")},
                generateNearTable);

    // Statistics
    R << tool(A, kAnalysis, QStringLiteral("Statistics"), QStringLiteral("Statistics"), tr("Summary Statistics"),
                tr("Calculates statistics (SUM, MEAN, MIN, MAX, ...) of fields, optionally per case field."),
                {in("in_table", tr("Input Table"), "GPTableView"), out("out_table", tr("Output Table"), "DETable"),
                 opt("statistics_fields", tr("Statistics Field(s)"), "GPValueTable"), fields(multi(opt("case_field", tr("Case field"), "Field")), "in_table")},
                statisticsTool);
    R << tool(A, kAnalysis, QStringLiteral("Statistics"), QStringLiteral("Frequency"), tr("Frequency"),
                tr("Counts how often each combination of values occurs (and sums the summary fields)."),
                {in("in_table", tr("Input Table"), "GPTableView"), out("out_table", tr("Output Table"), "DETable"),
                 fields(multi(req("frequency_fields", tr("Frequency Field(s)"), "Field")), "in_table"),
                 fields(multi(opt("summary_fields", tr("Summary Field(s)"), "Field")), "in_table", {QStringLiteral("Short"), QStringLiteral("Long"), QStringLiteral("Float"), QStringLiteral("Double")})},
                frequencyTool);
    R << tool(A, kAnalysis, QStringLiteral("Summarize"), QStringLiteral("SummarizeWithin"), tr("Summarize Within"),
                tr("Counts the features (and sums lengths, areas and fields) inside each polygon."),
                {in("in_polygons", tr("Input Polygons"), "GPFeatureLayer", kPolygon), in("in_sum_features", tr("Input Summary Features"), "GPFeatureLayer"),
                 out("out_feature_class", tr("Output Feature Class"), "DEFeatureClass"),
                 boolean("keep_all_polygons", tr("Keep all input polygons"), "KEEP_ALL", "ONLY_INTERSECTING", true),
                 opt("sum_fields", tr("Summary Fields"), "GPValueTable")},
                summarizeWithin);
}

// Shared with the Data Management tools (Dissolve uses the same summary engine).
bool summarizeFor(OGRLayer *in, util::OutLayer &out, const QStringList &caseFields, const QVector<QPair<QString, QString>> &stats,
                  Ctx &ctx, std::function<void(const QString &, OGRFeature *)> geometryFor)
{
    return summarize(in, out, caseFields, stats, ctx, QStringLiteral("COUNT"), std::move(geometryFor));
}
QVector<QPair<QString, QString>> parseStatistics(const QStringList &rows) { return parseStats(rows); }

} // namespace cartova::gp::native
