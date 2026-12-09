// Data Management, Editing and Cartography tools (Pro: management, edit, cartography) on GDAL / GEOS.
#include "gp/NativeCommon.h"

#include "core/Crs.h"
#include "data/GdalEnv.h"
#include "edit/Expression.h"
#include "gdb/GdbManager.h"
#include "gp/GpTools.h"

#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QObject>
#include <QRegularExpression>
#include <QSet>
#include <QUuid>

#include <ogr_api.h>
#include <ogr_geometry.h>
#include <ogr_spatialref.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>

namespace cartova::gp::native {

bool summarizeFor(OGRLayer *in, util::OutLayer &out, const QStringList &caseFields, const QVector<QPair<QString, QString>> &stats,
                  Ctx &ctx, std::function<void(const QString &, OGRFeature *)> geometryFor);
QVector<QPair<QString, QString>> parseStatistics(const QStringList &rows);

using namespace def;
using namespace util;

namespace {

QString tr(const char *s) { return QObject::tr(s); }
const QString kDM = QStringLiteral("Data Management Tools");
const QString kEdit = QStringLiteral("Editing Tools");
const QString kCarto = QStringLiteral("Cartography Tools");
const QStringList kPolygon{QStringLiteral("Polygon")};
const QStringList kLine{QStringLiteral("Polyline")};
const QStringList kPoint{QStringLiteral("Point"), QStringLiteral("Multipoint")};

// Rewrites every feature of a layer in place (one transaction).
bool rewriteInPlace(const Args &a, const QString &param, Ctx &ctx,
                    const std::function<bool(OGRLayer *)> &prepare,
                    const std::function<int(OGRFeature *)> &edit) // 1 = update, 0 = keep, -1 = delete
{
    InLayer in;
    if (!openIn(str(a, param), true, in, ctx))
        return false;
    if (prepare && !prepare(in.layer))
        return false;
    std::vector<std::unique_ptr<OGRFeature>> updates;
    std::vector<GIntBig> deletes;
    const GIntBig total = in.layer->GetFeatureCount();
    GIntBig n = 0;
    in.layer->ResetReading();
    for (OGRFeature *raw = in.layer->GetNextFeature(); raw; raw = in.layer->GetNextFeature()) {
        std::unique_ptr<OGRFeature> f(raw);
        if (!tick(ctx, ++n, total))
            return false;
        const int r = edit(f.get());
        if (r < 0)
            deletes.push_back(f->GetFID());
        else if (r > 0)
            updates.push_back(std::move(f));
    }
    if (ctx.messages.size() && ctx.messages.last().first == 2)
        return false;
    in.ds->StartTransaction();
    for (auto &f : updates)
        if (in.layer->SetFeature(f.get()) != OGRERR_NONE) {
            in.ds->RollbackTransaction();
            return ctx.fail(tr("ERROR: cannot update ObjectID %1: %2").arg(f->GetFID()).arg(gdal::lastErrorMessage()));
        }
    for (GIntBig fid : deletes)
        if (in.layer->DeleteFeature(fid) != OGRERR_NONE) {
            in.ds->RollbackTransaction();
            return ctx.fail(tr("ERROR: cannot delete ObjectID %1: %2").arg(fid).arg(gdal::lastErrorMessage()));
        }
    in.ds->CommitTransaction();
    ctx.changed << in.arcPath;
    if (!updates.empty())
        ctx.info(tr("%L1 record(s) updated.").arg(updates.size()));
    if (!deletes.empty())
        ctx.info(tr("%L1 record(s) deleted.").arg(deletes.size()));
    return true;
}

OGRFieldType fieldTypeOf(const QString &t, OGRFieldSubType *sub, int *width)
{
    *sub = OFSTNone;
    const QString u = t.toUpper();
    if (u == QLatin1String("SHORT")) {
        *sub = OFSTInt16;
        return OFTInteger;
    }
    if (u == QLatin1String("LONG"))
        return OFTInteger;
    if (u == QLatin1String("BIGINTEGER"))
        return OFTInteger64;
    if (u == QLatin1String("FLOAT")) {
        *sub = OFSTFloat32;
        return OFTReal;
    }
    if (u == QLatin1String("DOUBLE"))
        return OFTReal;
    if (u == QLatin1String("DATE"))
        return OFTDateTime;
    if (u == QLatin1String("DATEONLY"))
        return OFTDate;
    if (u == QLatin1String("GUID")) {
        *sub = OFSTUUID;
        *width = 38;
        return OFTString;
    }
    return OFTString; // TEXT
}

bool addFieldTool(const Args &a, Ctx &ctx)
{
    InLayer in;
    if (!openIn(str(a, "in_table"), true, in, ctx))
        return false;
    const QString name = str(a, "field_name");
    if (!QRegularExpression(QStringLiteral("^[A-Za-z][A-Za-z0-9_]{0,63}$")).match(name).hasMatch())
        return ctx.fail(tr("ERROR 000310: The field name %1 is not valid.").arg(name));
    if (in.layer->GetLayerDefn()->GetFieldIndex(name.toUtf8().constData()) >= 0)
        return ctx.fail(tr("ERROR 000012: %1 already exists").arg(name));
    OGRFieldSubType sub;
    int width = int(number(a, "field_length", 0));
    const OGRFieldType t = fieldTypeOf(str(a, "field_type", QStringLiteral("TEXT")), &sub, &width);
    OGRFieldDefn fd(name.toUtf8().constData(), t);
    fd.SetSubType(sub);
    if (t == OFTString)
        fd.SetWidth(width > 0 ? width : 255);
    if (const int p = int(number(a, "field_precision", 0)); p > 0)
        fd.SetWidth(p);
    if (const int s = int(number(a, "field_scale", 0)); s > 0)
        fd.SetPrecision(s);
    if (!str(a, "field_alias").isEmpty())
        fd.SetAlternativeName(str(a, "field_alias").toUtf8().constData());
    fd.SetNullable(!flag(a, "field_is_nullable", QStringLiteral("NON_NULLABLE")) ? TRUE : FALSE);
    if (!str(a, "field_domain").isEmpty())
        fd.SetDomainName(str(a, "field_domain").toUtf8().constData());
    if (in.layer->CreateField(&fd) != OGRERR_NONE)
        return ctx.fail(tr("ERROR: cannot add %1: %2").arg(name, gdal::lastErrorMessage()));
    ctx.changed << in.arcPath;
    ctx.info(tr("Field %1 added.").arg(name));
    return true;
}

bool deleteFieldTool(const Args &a, Ctx &ctx)
{
    InLayer in;
    if (!openIn(str(a, "in_table"), true, in, ctx))
        return false;
    const QStringList names = list(a, "drop_field");
    const bool keep = str(a, "method", QStringLiteral("DELETE_FIELDS")).compare(QLatin1String("KEEP_FIELDS"), Qt::CaseInsensitive) == 0;
    QStringList drop;
    OGRFeatureDefn *d = in.layer->GetLayerDefn();
    for (int i = 0; i < d->GetFieldCount(); ++i) {
        const QString n = QString::fromUtf8(d->GetFieldDefn(i)->GetNameRef());
        if (isSystemField(n) || n.compare(QLatin1String("GlobalID"), Qt::CaseInsensitive) == 0)
            continue;
        const bool listed = names.contains(n, Qt::CaseInsensitive);
        if (listed != keep)
            drop << n;
    }
    for (const QString &n : std::as_const(drop)) {
        const int i = in.layer->GetLayerDefn()->GetFieldIndex(n.toUtf8().constData());
        if (i >= 0 && in.layer->DeleteField(i) != OGRERR_NONE)
            return ctx.fail(tr("ERROR: cannot delete %1: %2").arg(n, gdal::lastErrorMessage()));
    }
    ctx.changed << in.arcPath;
    ctx.info(tr("%1 field(s) deleted: %2").arg(drop.size()).arg(drop.join(QStringLiteral(", "))));
    return true;
}

bool alterFieldTool(const Args &a, Ctx &ctx)
{
    InLayer in;
    if (!openIn(str(a, "in_table"), true, in, ctx))
        return false;
    const QString field = str(a, "field");
    const int i = in.layer->GetLayerDefn()->GetFieldIndex(field.toUtf8().constData());
    if (i < 0)
        return ctx.fail(tr("ERROR 000728: Field %1 does not exist within table").arg(field));
    OGRFieldDefn fd(in.layer->GetLayerDefn()->GetFieldDefn(i));
    int flags = 0;
    if (const QString nn = str(a, "new_field_name"); !nn.isEmpty() && nn != field) {
        fd.SetName(nn.toUtf8().constData());
        flags |= ALTER_NAME_FLAG;
    }
    if (const QString al = str(a, "new_field_alias"); !al.isEmpty()) {
        fd.SetAlternativeName(al.toUtf8().constData());
        flags |= ALTER_ALTERNATIVE_NAME_FLAG;
    }
    if (flags && in.layer->AlterFieldDefn(i, &fd, flags) != OGRERR_NONE)
        return ctx.fail(tr("ERROR: cannot alter %1: %2").arg(field, gdal::lastErrorMessage()));
    ctx.changed << in.arcPath;
    return true;
}

bool pointOnSurface(const OGRGeometry *g, OGRPoint *out)
{
    OGRGeometryH h = OGR_G_PointOnSurface(OGRGeometry::ToHandle(const_cast<OGRGeometry *>(g)));
    if (!h)
        return false;
    if (auto *p = dynamic_cast<OGRPoint *>(OGRGeometry::FromHandle(h)))
        *out = *p;
    OGR_G_DestroyGeometry(h);
    return true;
}

// Geometry values available to expressions and Calculate Geometry.
double areaOf(const OGRGeometry *g)
{
    if (!g)
        return 0;
    if (auto *s = dynamic_cast<const OGRSurface *>(g))
        return s->get_Area();
    if (auto *m = dynamic_cast<const OGRMultiSurface *>(g))
        return m->get_Area();
    if (auto *c = dynamic_cast<const OGRGeometryCollection *>(g))
        return c->get_Area();
    return 0;
}
double lengthOf(const OGRGeometry *g)
{
    if (!g)
        return 0;
    if (auto *c = dynamic_cast<const OGRCurve *>(g))
        return c->get_Length();
    if (auto *m = dynamic_cast<const OGRGeometryCollection *>(g))
        return m->get_Length();
    if (auto *p = dynamic_cast<const OGRCurvePolygon *>(g)) {
        double l = 0;
        for (const OGRCurve *r : *p)
            l += r->get_Length();
        return l;
    }
    return 0;
}
double perimeterOf(const OGRGeometry *g)
{
    if (auto *m = dynamic_cast<const OGRMultiSurface *>(g)) {
        double l = 0;
        for (const OGRGeometry *p : *m)
            l += lengthOf(p);
        return l;
    }
    return lengthOf(g);
}

QVariantMap rowOf(const OGRFeature *f)
{
    QVariantMap row;
    const OGRFeatureDefn *d = f->GetDefnRef();
    for (int i = 0; i < d->GetFieldCount(); ++i) {
        const QString n = QString::fromUtf8(d->GetFieldDefn(i)->GetNameRef());
        if (!f->IsFieldSetAndNotNull(i)) {
            row.insert(n, QVariant());
            continue;
        }
        const OGRFieldType t = d->GetFieldDefn(i)->GetType();
        if (t == OFTInteger || t == OFTInteger64)
            row.insert(n, qlonglong(f->GetFieldAsInteger64(i)));
        else if (t == OFTReal)
            row.insert(n, f->GetFieldAsDouble(i));
        else
            row.insert(n, QString::fromUtf8(f->GetFieldAsString(i)));
    }
    row.insert(QStringLiteral("OBJECTID"), qlonglong(f->GetFID()));
    row.insert(QStringLiteral("FID"), qlonglong(f->GetFID()));
    if (const OGRGeometry *g = f->GetGeometryRef()) {
        row.insert(QStringLiteral("shape.area"), areaOf(g));
        row.insert(QStringLiteral("shape.length"), dimensionOf(g->getGeometryType()) == 2 ? perimeterOf(g) : lengthOf(g));
        OGRPoint c;
        if (g->Centroid(&c) == OGRERR_NONE) {
            row.insert(QStringLiteral("shape.centroid.x"), c.getX());
            row.insert(QStringLiteral("shape.centroid.y"), c.getY());
        }
        if (auto *p = dynamic_cast<const OGRPoint *>(g)) {
            row.insert(QStringLiteral("shape.x"), p->getX());
            row.insert(QStringLiteral("shape.y"), p->getY());
        }
    }
    return row;
}

// Python / Arcade spellings that map onto Cartova's expression language.
QString normalizeExpression(QString e, const QString &type)
{
    e = e.trimmed();
    if (type.compare(QLatin1String("ARCADE"), Qt::CaseInsensitive) == 0) {
        e.replace(QRegularExpression(QStringLiteral("\\$feature\\.(\\w+)")), QStringLiteral("!\\1!"));
        e.replace(QRegularExpression(QStringLiteral("\\$feature\\[\\s*['\"](\\w+)['\"]\\s*\\]")), QStringLiteral("!\\1!"));
        e.replace(QRegularExpression(QStringLiteral("\\bUpper\\(")), QStringLiteral("upper("));
        e.replace(QRegularExpression(QStringLiteral("\\bLower\\(")), QStringLiteral("lower("));
        e.replace(QRegularExpression(QStringLiteral("\\bRound\\(")), QStringLiteral("round("));
        e.replace(QRegularExpression(QStringLiteral("\\bConcatenate\\(")), QStringLiteral("concat("));
        e.replace(QRegularExpression(QStringLiteral("\\bArea\\(\\s*\\$feature[^)]*\\)")), QStringLiteral("!shape.area!"));
        e.replace(QRegularExpression(QStringLiteral("\\bLength\\(\\s*\\$feature[^)]*\\)")), QStringLiteral("!shape.length!"));
    }
    // Python: !F!.upper() -> upper(!F!)
    for (const QString &m : {QStringLiteral("upper"), QStringLiteral("lower"), QStringLiteral("title"), QStringLiteral("strip")}) {
        const QString fn = m == QLatin1String("strip") ? QStringLiteral("trim") : m;
        e.replace(QRegularExpression(QStringLiteral("(![\\w.]+!)\\.%1\\(\\)").arg(m)), fn + QStringLiteral("(\\1)"));
    }
    e.replace(QRegularExpression(QStringLiteral("\\bstr\\(")), QStringLiteral("str("));
    e.replace(QRegularExpression(QStringLiteral("!shape\\.area@\\w+!"), QRegularExpression::CaseInsensitiveOption), QStringLiteral("!shape.area!"));
    e.replace(QRegularExpression(QStringLiteral("!shape\\.length@\\w+!"), QRegularExpression::CaseInsensitiveOption), QStringLiteral("!shape.length!"));
    return e;
}

bool calculateFieldTool(const Args &a, Ctx &ctx)
{
    const QString field = str(a, "field");
    const QString type = str(a, "expression_type", QStringLiteral("PYTHON3"));
    if (!str(a, "code_block").isEmpty())
        ctx.warn(tr("WARNING: code blocks (Python functions) are not supported; only the expression is evaluated."));
    const QString expr = normalizeExpression(str(a, "expression"), type);
    int idx = -1;
    bool numeric = false;
    int done = 0;
    QString firstError;
    return rewriteInPlace(
        a, "in_table", ctx,
        [&](OGRLayer *l) {
            idx = l->GetLayerDefn()->GetFieldIndex(field.toUtf8().constData());
            if (idx < 0) { // Pro adds the field when it does not exist
                OGRFieldSubType sub;
                int width = 0;
                const OGRFieldType t = fieldTypeOf(str(a, "field_type", QStringLiteral("TEXT")), &sub, &width);
                OGRFieldDefn fd(field.toUtf8().constData(), t);
                fd.SetSubType(sub);
                if (t == OFTString)
                    fd.SetWidth(255);
                if (l->CreateField(&fd) != OGRERR_NONE)
                    return ctx.fail(tr("ERROR: cannot add %1: %2").arg(field, gdal::lastErrorMessage()));
                idx = l->GetLayerDefn()->GetFieldIndex(field.toUtf8().constData());
                ctx.info(tr("Field %1 added.").arg(field));
            }
            const OGRFieldType t = l->GetLayerDefn()->GetFieldDefn(idx)->GetType();
            numeric = t == OFTInteger || t == OFTInteger64 || t == OFTReal;
            return true;
        },
        [&](OGRFeature *f) {
            QString err;
            const QVariant v = evaluateExpression(expr, rowOf(f), numeric, &err);
            if (!err.isEmpty()) {
                if (firstError.isEmpty()) {
                    firstError = err;
                    ctx.fail(tr("ERROR 000539: %1 (ObjectID %2)").arg(err).arg(f->GetFID()));
                }
                return 0;
            }
            if (v.isNull())
                f->SetFieldNull(idx);
            else if (numeric)
                f->SetField(idx, v.toDouble());
            else
                f->SetField(idx, v.toString().toUtf8().constData());
            ++done;
            return 1;
        });
}

bool calculateGeometryTool(const Args &a, Ctx &ctx)
{
    QVector<QPair<QString, QString>> props;
    for (const QString &r : list(a, "geometry_property")) {
        const QStringList p = r.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
        if (p.size() >= 2)
            props.append({p[0], p[1].toUpper()});
    }
    if (props.isEmpty())
        return ctx.fail(tr("ERROR 000735: Geometry Attributes: Value is required"));
    static const QHash<QString, double> lenUnits{{QStringLiteral("METERS"), 1.0}, {QStringLiteral("KILOMETERS"), 1000.0},
                                                 {QStringLiteral("FEET_INT"), 0.3048}, {QStringLiteral("FEET_US"), 1200.0 / 3937.0},
                                                 {QStringLiteral("MILES_INT"), 1609.344}, {QStringLiteral("NAUTICAL_MILES"), 1852.0},
                                                 {QStringLiteral("YARDS"), 0.9144}, {QStringLiteral("CENTIMETERS"), 0.01}};
    static const QHash<QString, double> areaUnits{{QStringLiteral("SQUARE_METERS"), 1.0}, {QStringLiteral("SQUARE_KILOMETERS"), 1e6},
                                                  {QStringLiteral("HECTARES"), 1e4}, {QStringLiteral("ACRES"), 4046.8564224},
                                                  {QStringLiteral("SQUARE_FEET_INT"), 0.09290304}, {QStringLiteral("SQUARE_MILES_INT"), 2589988.110336}};
    double lenDiv = 1, areaDiv = 1, unitM = 1;
    QVector<int> idx;
    return rewriteInPlace(
        a, "in_features", ctx,
        [&](OGRLayer *l) {
            if (const OGRSpatialReference *s = l->GetSpatialRef()) {
                if (s->IsGeographic())
                    ctx.warn(tr("WARNING: lengths and areas of geographic data are in degrees. Project the data first."));
                else
                    unitM = s->GetLinearUnits();
            }
            const QString lu = str(a, "length_unit").toUpper(), au = str(a, "area_unit").toUpper();
            if (lenUnits.contains(lu))
                lenDiv = lenUnits.value(lu) / unitM;
            if (areaUnits.contains(au))
                areaDiv = areaUnits.value(au) / (unitM * unitM);
            for (const auto &[f, p] : props) {
                int i = l->GetLayerDefn()->GetFieldIndex(f.toUtf8().constData());
                if (i < 0) {
                    i = addField(l, f, p.contains(QLatin1String("COUNT")) ? OFTInteger : OFTReal);
                    if (i < 0)
                        return ctx.fail(tr("ERROR: cannot add %1").arg(f));
                }
                idx << i;
            }
            return true;
        },
        [&](OGRFeature *f) {
            const OGRGeometry *g = f->GetGeometryRef();
            if (!g)
                return 0;
            OGREnvelope e;
            g->getEnvelope(&e);
            OGRPoint c, inside;
            g->Centroid(&c);
            if (dimensionOf(g->getGeometryType()) == 2)
                pointOnSurface(g, &inside);
            else
                inside = c;
            const OGRSimpleCurve *line = nullptr;
            if (auto *ml = dynamic_cast<const OGRMultiLineString *>(g); ml && ml->getNumGeometries() > 0)
                line = ml->getGeometryRef(0);
            else
                line = dynamic_cast<const OGRSimpleCurve *>(g);
            for (int k = 0; k < props.size(); ++k) {
                const QString &p = props[k].second;
                double v = 0;
                if (p.startsWith(QLatin1String("AREA")))
                    v = areaOf(g) / areaDiv;
                else if (p.startsWith(QLatin1String("PERIMETER")))
                    v = perimeterOf(g) / lenDiv;
                else if (p.startsWith(QLatin1String("LENGTH")))
                    v = (dimensionOf(g->getGeometryType()) == 2 ? perimeterOf(g) : lengthOf(g)) / lenDiv;
                else if (p == QLatin1String("CENTROID_X") || p == QLatin1String("POINT_X"))
                    v = c.getX();
                else if (p == QLatin1String("CENTROID_Y") || p == QLatin1String("POINT_Y"))
                    v = c.getY();
                else if (p == QLatin1String("INSIDE_X"))
                    v = inside.getX();
                else if (p == QLatin1String("INSIDE_Y"))
                    v = inside.getY();
                else if (p == QLatin1String("EXTENT_MIN_X"))
                    v = e.MinX;
                else if (p == QLatin1String("EXTENT_MIN_Y"))
                    v = e.MinY;
                else if (p == QLatin1String("EXTENT_MAX_X"))
                    v = e.MaxX;
                else if (p == QLatin1String("EXTENT_MAX_Y"))
                    v = e.MaxY;
                else if (p.startsWith(QLatin1String("LINE_START")) && line && line->getNumPoints())
                    v = p.endsWith(QLatin1Char('X')) ? line->getX(0) : line->getY(0);
                else if (p.startsWith(QLatin1String("LINE_END")) && line && line->getNumPoints())
                    v = p.endsWith(QLatin1Char('X')) ? line->getX(line->getNumPoints() - 1) : line->getY(line->getNumPoints() - 1);
                else if (p == QLatin1String("LINE_BEARING") && line && line->getNumPoints() > 1) {
                    const double dx = line->getX(line->getNumPoints() - 1) - line->getX(0), dy = line->getY(line->getNumPoints() - 1) - line->getY(0);
                    v = std::fmod(std::atan2(dx, dy) * 180.0 / std::numbers::pi + 360.0, 360.0);
                } else if (p == QLatin1String("PART_COUNT")) {
                    auto *gc = dynamic_cast<const OGRGeometryCollection *>(g);
                    v = gc ? gc->getNumGeometries() : 1;
                } else if (p == QLatin1String("POINT_COUNT")) {
                    v = OGR_G_GetPointCount(OGRGeometry::ToHandle(const_cast<OGRGeometry *>(g)));
                    std::vector<double> dummy;
                    std::function<int(const OGRGeometry *)> count = [&](const OGRGeometry *x) -> int {
                        if (auto *pt = dynamic_cast<const OGRPoint *>(x))
                            return pt ? 1 : 0;
                        if (auto *sc = dynamic_cast<const OGRSimpleCurve *>(x))
                            return sc->getNumPoints();
                        if (auto *cp = dynamic_cast<const OGRCurvePolygon *>(x)) {
                            int s = 0;
                            for (const OGRCurve *r : *cp)
                                s += count(r);
                            return s;
                        }
                        if (auto *gc = dynamic_cast<const OGRGeometryCollection *>(x)) {
                            int s = 0;
                            for (const OGRGeometry *pp : *gc)
                                s += count(pp);
                            return s;
                        }
                        return 0;
                    };
                    v = count(g);
                } else {
                    ctx.warn(tr("WARNING: %1 is not supported.").arg(p));
                    continue;
                }
                f->SetField(idx[k], v);
            }
            return 1;
        });
}

bool addXY(const Args &a, Ctx &ctx)
{
    int ix = -1, iy = -1;
    return rewriteInPlace(
        a, "in_features", ctx,
        [&](OGRLayer *l) {
            ix = l->GetLayerDefn()->GetFieldIndex("POINT_X");
            iy = l->GetLayerDefn()->GetFieldIndex("POINT_Y");
            if (ix < 0)
                ix = addField(l, QStringLiteral("POINT_X"), OFTReal);
            if (iy < 0)
                iy = addField(l, QStringLiteral("POINT_Y"), OFTReal);
            return ix >= 0 && iy >= 0;
        },
        [&](OGRFeature *f) {
            OGRPoint c;
            const OGRGeometry *g = f->GetGeometryRef();
            if (!g || g->Centroid(&c) != OGRERR_NONE)
                return 0;
            f->SetField(ix, c.getX());
            f->SetField(iy, c.getY());
            return 1;
        });
}

// Merge: union of the input schemas by field name, all features to one output.
bool mergeTool(const Args &a, Ctx &ctx)
{
    const QStringList inputs = list(a, "inputs");
    if (inputs.isEmpty())
        return ctx.fail(tr("ERROR 000735: Input Datasets: Value is required"));
    std::vector<std::unique_ptr<InLayer>> ins;
    for (const QString &p : inputs) {
        ins.push_back(std::make_unique<InLayer>());
        if (!openIn(p, false, *ins.back(), ctx))
            return false;
    }
    OGRwkbGeometryType t = ins[0]->layer->GetGeomType();
    for (auto &i : ins)
        if (dimensionOf(i->layer->GetGeomType()) != dimensionOf(t))
            return ctx.fail(tr("ERROR 000366: Invalid geometry type. All inputs must have the same geometry type."));
    OutLayer out;
    if (!createOut(str(a, "output"), ins[0]->layer->GetSpatialRef(), t, out, ctx))
        return false;
    for (auto &i : ins) {
        OGRFeatureDefn *d = i->layer->GetLayerDefn();
        for (int k = 0; k < d->GetFieldCount(); ++k) {
            const QString n = QString::fromUtf8(d->GetFieldDefn(k)->GetNameRef());
            if (isSystemField(n) || out.layer->GetLayerDefn()->GetFieldIndex(n.toUtf8().constData()) >= 0)
                continue;
            OGRFieldDefn fd(d->GetFieldDefn(k));
            fd.SetDomainName("");
            fd.SetNullable(TRUE);
            out.layer->CreateField(&fd);
        }
    }
    const bool source = str(a, "add_source").compare(QLatin1String("ADD_SOURCE_INFO"), Qt::CaseInsensitive) == 0;
    const int iSrc = source ? addField(out.layer, QStringLiteral("MERGE_SRC"), OFTString, 255) : -1;
    for (size_t k = 0; k < ins.size(); ++k) {
        InLayer &i = *ins[k];
        std::unique_ptr<OGRCoordinateTransformation> ct;
        if (i.layer->GetSpatialRef() && ins[0]->layer->GetSpatialRef() && !i.layer->GetSpatialRef()->IsSame(ins[0]->layer->GetSpatialRef()))
            ct.reset(OGRCreateCoordinateTransformation(i.layer->GetSpatialRef(), ins[0]->layer->GetSpatialRef()));
        QVector<int> map(i.layer->GetLayerDefn()->GetFieldCount(), -1);
        for (int f = 0; f < map.size(); ++f)
            map[f] = out.layer->GetLayerDefn()->GetFieldIndex(i.layer->GetLayerDefn()->GetFieldDefn(f)->GetNameRef());
        for (int f = 0; f < map.size(); ++f)
            if (isSystemField(QString::fromUtf8(i.layer->GetLayerDefn()->GetFieldDefn(f)->GetNameRef())))
                map[f] = -1;
        i.layer->ResetReading();
        for (OGRFeatureUniquePtr f(i.layer->GetNextFeature()); f; f.reset(i.layer->GetNextFeature())) {
            if (ctx.cancelled())
                return false;
            OGRFeatureUniquePtr o(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
            copyValues(f.get(), o.get(), map);
            if (iSrc >= 0)
                o->SetField(iSrc, inputs[int(k)].toUtf8().constData());
            if (OGRGeometry *g = f->StealGeometry()) {
                if (ct)
                    g->transform(ct.get());
                o->SetGeometryDirectly(g);
            }
            write(out, o.get(), ctx);
        }
    }
    return finish(out, ctx);
}

bool appendTool(const Args &a, Ctx &ctx)
{
    InLayer target;
    if (!openIn(str(a, "target"), true, target, ctx))
        return false;
    const bool test = str(a, "schema_type", QStringLiteral("TEST")).compare(QLatin1String("TEST"), Qt::CaseInsensitive) == 0;
    target.ds->StartTransaction();
    GIntBig added = 0;
    for (const QString &p : list(a, "inputs")) {
        InLayer i;
        if (!openIn(p, false, i, ctx)) {
            target.ds->RollbackTransaction();
            return false;
        }
        if (dimensionOf(i.layer->GetGeomType()) != dimensionOf(target.layer->GetGeomType()) &&
            target.layer->GetGeomType() != wkbNone) {
            target.ds->RollbackTransaction();
            return ctx.fail(tr("ERROR 000366: Invalid geometry type: %1").arg(p));
        }
        QVector<int> map(i.layer->GetLayerDefn()->GetFieldCount(), -1);
        QStringList missing;
        for (int f = 0; f < map.size(); ++f) {
            const QString n = QString::fromUtf8(i.layer->GetLayerDefn()->GetFieldDefn(f)->GetNameRef());
            if (isSystemField(n) || n.compare(QLatin1String("GlobalID"), Qt::CaseInsensitive) == 0)
                continue;
            map[f] = target.layer->GetLayerDefn()->GetFieldIndex(n.toUtf8().constData());
            if (map[f] < 0)
                missing << n;
        }
        if (test && !missing.isEmpty()) {
            target.ds->RollbackTransaction();
            return ctx.fail(tr("ERROR 000466: %1 does not match the schema of the target (%2). Use NO_TEST to append the "
                               "matching fields only.").arg(p, missing.join(QStringLiteral(", "))));
        }
        std::unique_ptr<OGRCoordinateTransformation> ct;
        if (i.layer->GetSpatialRef() && target.layer->GetSpatialRef() && !i.layer->GetSpatialRef()->IsSame(target.layer->GetSpatialRef()))
            ct.reset(OGRCreateCoordinateTransformation(i.layer->GetSpatialRef(), target.layer->GetSpatialRef()));
        i.layer->ResetReading();
        for (OGRFeatureUniquePtr f(i.layer->GetNextFeature()); f; f.reset(i.layer->GetNextFeature())) {
            if (ctx.cancelled()) {
                target.ds->RollbackTransaction();
                return false;
            }
            OGRFeatureUniquePtr o(OGRFeature::CreateFeature(target.layer->GetLayerDefn()));
            copyValues(f.get(), o.get(), map);
            const int gi = o->GetFieldIndex("GlobalID");
            if (gi >= 0)
                o->SetField(gi, QUuid::createUuid().toString(QUuid::WithBraces).toUpper().toUtf8().constData());
            if (OGRGeometry *g = f->StealGeometry()) {
                if (ct)
                    g->transform(ct.get());
                o->SetGeometryDirectly(conform(g, target.layer->GetGeomType()));
            }
            if (target.layer->CreateFeature(o.get()) != OGRERR_NONE) {
                target.ds->RollbackTransaction();
                return ctx.fail(tr("ERROR: cannot append: %1").arg(gdal::lastErrorMessage()));
            }
            ++added;
        }
    }
    target.ds->CommitTransaction();
    ctx.changed << target.arcPath;
    ctx.info(tr("%L1 feature(s) appended to %2").arg(added).arg(target.arcPath));
    return true;
}

bool copyTool(const Args &a, Ctx &ctx, const QString &inName, const QString &outName, bool table)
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
    const QStringList sortRows = list(a, "sort_field");
    std::vector<OGRFeatureUniquePtr> feats;
    in.layer->ResetReading();
    for (OGRFeatureUniquePtr f(in.layer->GetNextFeature()); f; f.reset(in.layer->GetNextFeature()))
        feats.push_back(std::move(f));
    if (!sortRows.isEmpty()) {
        QVector<QPair<int, bool>> keys;
        for (const QString &r : sortRows) {
            const QStringList p = r.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
            const int i = in.layer->GetLayerDefn()->GetFieldIndex(p.value(0).toUtf8().constData());
            if (i >= 0)
                keys.append({i, p.value(1).compare(QLatin1String("DESCENDING"), Qt::CaseInsensitive) != 0});
        }
        std::stable_sort(feats.begin(), feats.end(), [&](const OGRFeatureUniquePtr &x, const OGRFeatureUniquePtr &y) {
            for (const auto &[i, asc] : keys) {
                const OGRFieldType t = x->GetDefnRef()->GetFieldDefn(i)->GetType();
                int c = 0;
                if (t == OFTInteger || t == OFTInteger64 || t == OFTReal) {
                    const double dx = x->GetFieldAsDouble(i), dy = y->GetFieldAsDouble(i);
                    c = dx < dy ? -1 : dx > dy ? 1 : 0;
                } else {
                    c = QString::fromUtf8(x->GetFieldAsString(i)).compare(QString::fromUtf8(y->GetFieldAsString(i)), Qt::CaseInsensitive);
                }
                if (c != 0)
                    return asc ? c < 0 : c > 0;
            }
            return false;
        });
    }
    GIntBig n = 0;
    for (auto &f : feats) {
        if (!tick(ctx, ++n, GIntBig(feats.size())))
            return false;
        OGRFeatureUniquePtr o(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
        copyValues(f.get(), o.get(), map);
        if (!table && f->GetGeometryRef())
            o->SetGeometryDirectly(f->StealGeometry());
        write(out, o.get(), ctx);
    }
    return finish(out, ctx);
}

bool getCount(const Args &a, Ctx &ctx)
{
    InLayer in;
    if (!openIn(str(a, "in_rows"), false, in, ctx))
        return false;
    const GIntBig n = in.layer->GetFeatureCount(TRUE);
    ctx.info(tr("Row Count = %1").arg(n));
    ctx.outputs << QString::number(n);
    return true;
}

bool deleteFeatures(const Args &a, Ctx &ctx)
{
    const QString where = str(a, "where_clause");
    return rewriteInPlace(
        a, "in_features", ctx,
        [&](OGRLayer *l) {
            if (!where.isEmpty() && l->SetAttributeFilter(where.toUtf8().constData()) != OGRERR_NONE)
                return ctx.fail(tr("ERROR 000358: Invalid expression %1").arg(where));
            return true;
        },
        [](OGRFeature *) { return -1; });
}

QString shapeKey(const OGRGeometry *g, double tol)
{
    if (!g)
        return QStringLiteral("null");
    std::unique_ptr<OGRGeometry> c(g->clone());
    if (tol > 0) {
        // snap coordinates to the tolerance grid
        std::function<void(OGRGeometry *)> snap = [&](OGRGeometry *x) {
            if (auto *pt = dynamic_cast<OGRPoint *>(x)) {
                pt->setX(std::round(pt->getX() / tol) * tol);
                pt->setY(std::round(pt->getY() / tol) * tol);
            } else if (auto *sc = dynamic_cast<OGRSimpleCurve *>(x)) {
                for (int i = 0; i < sc->getNumPoints(); ++i)
                    sc->setPoint(i, std::round(sc->getX(i) / tol) * tol, std::round(sc->getY(i) / tol) * tol);
            } else if (auto *cp = dynamic_cast<OGRCurvePolygon *>(x)) {
                for (OGRCurve *r : *cp)
                    snap(r);
            } else if (auto *gc = dynamic_cast<OGRGeometryCollection *>(x)) {
                for (OGRGeometry *p : *gc)
                    snap(p);
            }
        };
        snap(c.get());
    }
    char *wkt = nullptr;
    c->exportToWkt(&wkt);
    const QString s = QString::fromLatin1(wkt);
    CPLFree(wkt);
    return s;
}

QString identityKey(const OGRFeature *f, const QVector<int> &fieldIdx, bool shape, double tol)
{
    QString k;
    for (int i : fieldIdx)
        k += QString::fromUtf8(f->IsFieldSetAndNotNull(i) ? f->GetFieldAsString(i) : "\x01null") + QChar(0x1F);
    if (shape)
        k += shapeKey(f->GetGeometryRef(), tol);
    return k;
}

bool identicalSetup(const Args &a, OGRLayer *l, QVector<int> &idx, bool &shape, Ctx &ctx)
{
    shape = false;
    for (const QString &f : list(a, "fields")) {
        if (f.compare(QLatin1String("Shape"), Qt::CaseInsensitive) == 0 || f.compare(QLatin1String("SHAPE"), Qt::CaseInsensitive) == 0) {
            shape = true;
            continue;
        }
        const int i = l->GetLayerDefn()->GetFieldIndex(f.toUtf8().constData());
        if (i < 0)
            return ctx.fail(tr("ERROR 000728: Field %1 does not exist within table").arg(f));
        idx << i;
    }
    if (idx.isEmpty() && !shape)
        return ctx.fail(tr("ERROR 000735: Field(s): Value is required"));
    return true;
}

bool deleteIdentical(const Args &a, Ctx &ctx)
{
    QVector<int> idx;
    bool shape = false;
    QSet<QString> seen;
    double tol = 0;
    return rewriteInPlace(
        a, "in_dataset", ctx,
        [&](OGRLayer *l) {
            tol = linearDistance(str(a, "xy_tolerance"), l->GetSpatialRef(), ctx);
            return identicalSetup(a, l, idx, shape, ctx);
        },
        [&](OGRFeature *f) {
            const QString k = identityKey(f, idx, shape, tol);
            if (seen.contains(k))
                return -1;
            seen.insert(k);
            return 0;
        });
}

bool findIdentical(const Args &a, Ctx &ctx)
{
    InLayer in;
    if (!openIn(str(a, "in_dataset"), false, in, ctx))
        return false;
    QVector<int> idx;
    bool shape = false;
    if (!identicalSetup(a, in.layer, idx, shape, ctx))
        return false;
    const double tol = linearDistance(str(a, "xy_tolerance"), in.layer->GetSpatialRef(), ctx);
    const bool onlyDup = str(a, "output_record_option").compare(QLatin1String("ONLY_DUPLICATES"), Qt::CaseInsensitive) == 0;
    QHash<QString, int> seq;
    QHash<QString, int> counts;
    std::vector<std::pair<GIntBig, QString>> rows;
    in.layer->ResetReading();
    for (OGRFeatureUniquePtr f(in.layer->GetNextFeature()); f; f.reset(in.layer->GetNextFeature())) {
        const QString k = identityKey(f.get(), idx, shape, tol);
        if (!seq.contains(k))
            seq.insert(k, seq.size() + 1);
        counts[k]++;
        rows.push_back({f->GetFID(), k});
    }
    OutLayer out;
    if (!createOut(str(a, "out_dataset"), nullptr, wkbNone, out, ctx))
        return false;
    const int iIn = addField(out.layer, QStringLiteral("IN_FID"), OFTInteger64);
    const int iSeq = addField(out.layer, QStringLiteral("FEAT_SEQ"), OFTInteger);
    for (const auto &[fid, k] : rows) {
        if (onlyDup && counts.value(k) < 2)
            continue;
        OGRFeatureUniquePtr o(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
        o->SetField(iIn, fid);
        o->SetField(iSeq, seq.value(k));
        write(out, o.get(), ctx);
    }
    return finish(out, ctx);
}

bool dissolveTool(const Args &a, Ctx &ctx)
{
    InLayer in;
    if (!openIn(str(a, "in_features"), false, in, ctx))
        return false;
    const QStringList keys = list(a, "dissolve_field");
    const bool single = str(a, "multi_part", QStringLiteral("MULTI_PART")).compare(QLatin1String("SINGLE_PART"), Qt::CaseInsensitive) == 0;
    OutLayer out;
    if (!createOut(str(a, "out_feature_class"), in.layer->GetSpatialRef(), in.layer->GetGeomType(), out, ctx))
        return false;
    QVector<int> keyIdx;
    for (const QString &k : keys)
        keyIdx << in.layer->GetLayerDefn()->GetFieldIndex(k.toUtf8().constData());
    // Geometry per group, gathered first.
    std::map<QString, std::vector<std::unique_ptr<OGRGeometry>>> geoms;
    in.layer->ResetReading();
    for (OGRFeatureUniquePtr f(in.layer->GetNextFeature()); f; f.reset(in.layer->GetNextFeature())) {
        if (ctx.cancelled())
            return false;
        QString key;
        for (int i : keyIdx)
            key += QString::fromUtf8(i >= 0 ? f->GetFieldAsString(i) : "") + QChar(0x1F);
        if (OGRGeometry *g = f->GetGeometryRef(); g && !g->IsEmpty())
            geoms[key].emplace_back(g->hasCurveGeometry() ? g->getLinearGeometry() : g->clone());
    }
    std::vector<OGRFeatureUniquePtr> pending;
    const bool ok = summarizeFor(in.layer, out, keys, parseStatistics(list(a, "statistics_fields")), ctx,
                                 [&](const QString &key, OGRFeature *o) {
                                     std::vector<const OGRGeometry *> parts;
                                     for (auto &g : geoms[key])
                                         parts.push_back(g.get());
                                     if (auto u = unionAll(parts))
                                         o->SetGeometryDirectly(u.release());
                                 });
    if (!ok)
        return false;
    // COUNT column comes from the summary engine; Pro's Dissolve has no count by default: drop it.
    if (const int ci = out.layer->GetLayerDefn()->GetFieldIndex("COUNT"); ci >= 0)
        out.layer->DeleteField(ci);
    if (single) {
        // Explode the written multipart features into single parts.
        std::vector<OGRFeatureUniquePtr> all;
        out.layer->ResetReading();
        for (OGRFeatureUniquePtr f(out.layer->GetNextFeature()); f; f.reset(out.layer->GetNextFeature()))
            all.push_back(std::move(f));
        for (auto &f : all) {
            auto *gc = dynamic_cast<OGRGeometryCollection *>(f->GetGeometryRef());
            if (!gc || gc->getNumGeometries() < 2)
                continue;
            out.layer->DeleteFeature(f->GetFID());
            --out.written;
            for (const OGRGeometry *p : *gc) {
                OGRFeatureUniquePtr o(f->Clone());
                o->SetFID(OGRNullFID);
                o->SetGeometry(p);
                write(out, o.get(), ctx);
            }
        }
    }
    return finish(out, ctx);
}

bool featureToPoint(const Args &a, Ctx &ctx)
{
    InLayer in;
    if (!openIn(str(a, "in_features"), false, in, ctx))
        return false;
    const bool inside = str(a, "point_location").compare(QLatin1String("INSIDE"), Qt::CaseInsensitive) == 0;
    OutLayer out;
    if (!createOut(str(a, "out_feature_class"), in.layer->GetSpatialRef(), wkbPoint, out, ctx))
        return false;
    const QVector<int> map = addFields(in.layer->GetLayerDefn(), out.layer);
    const int iOrig = addField(out.layer, QStringLiteral("ORIG_FID"), OFTInteger64);
    in.layer->ResetReading();
    for (OGRFeatureUniquePtr f(in.layer->GetNextFeature()); f; f.reset(in.layer->GetNextFeature())) {
        if (ctx.cancelled())
            return false;
        const OGRGeometry *g = f->GetGeometryRef();
        if (!g || g->IsEmpty())
            continue;
        auto *p = new OGRPoint;
        if (!(inside && dimensionOf(g->getGeometryType()) == 2 ? pointOnSurface(g, p) : g->Centroid(p) == OGRERR_NONE)) {
            delete p;
            continue;
        }
        OGRFeatureUniquePtr o(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
        copyValues(f.get(), o.get(), map);
        o->SetField(iOrig, GIntBig(f->GetFID()));
        o->SetGeometryDirectly(p);
        write(out, o.get(), ctx);
    }
    return finish(out, ctx);
}

bool verticesToPoints(const Args &a, Ctx &ctx)
{
    InLayer in;
    if (!openIn(str(a, "in_features"), false, in, ctx))
        return false;
    const QString where = str(a, "point_location", QStringLiteral("ALL")).toUpper();
    OutLayer out;
    if (!createOut(str(a, "out_feature_class"), in.layer->GetSpatialRef(), wkbPoint, out, ctx))
        return false;
    const QVector<int> map = addFields(in.layer->GetLayerDefn(), out.layer);
    const int iOrig = addField(out.layer, QStringLiteral("ORIG_FID"), OFTInteger64);
    auto emit = [&](const OGRFeature *f, double x, double y) {
        OGRFeatureUniquePtr o(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
        copyValues(f, o.get(), map);
        o->SetField(iOrig, GIntBig(f->GetFID()));
        o->SetGeometryDirectly(new OGRPoint(x, y));
        write(out, o.get(), ctx);
    };
    in.layer->ResetReading();
    for (OGRFeatureUniquePtr f(in.layer->GetNextFeature()); f; f.reset(in.layer->GetNextFeature())) {
        if (ctx.cancelled())
            return false;
        const OGRGeometry *g = f->GetGeometryRef();
        if (!g)
            continue;
        std::unique_ptr<OGRGeometry> lin(g->hasCurveGeometry() ? g->getLinearGeometry() : nullptr);
        std::function<void(const OGRGeometry *)> visit = [&](const OGRGeometry *x) {
            if (auto *sc = dynamic_cast<const OGRSimpleCurve *>(x)) {
                const int n = sc->getNumPoints();
                if (n == 0)
                    return;
                if (where == QLatin1String("ALL"))
                    for (int i = 0; i < n; ++i)
                        emit(f.get(), sc->getX(i), sc->getY(i));
                else if (where == QLatin1String("START"))
                    emit(f.get(), sc->getX(0), sc->getY(0));
                else if (where == QLatin1String("END"))
                    emit(f.get(), sc->getX(n - 1), sc->getY(n - 1));
                else if (where == QLatin1String("BOTH_ENDS")) {
                    emit(f.get(), sc->getX(0), sc->getY(0));
                    emit(f.get(), sc->getX(n - 1), sc->getY(n - 1));
                } else if (where == QLatin1String("MID")) {
                    OGRPoint p;
                    sc->Value(sc->get_Length() / 2, &p);
                    emit(f.get(), p.getX(), p.getY());
                }
            } else if (auto *cp = dynamic_cast<const OGRCurvePolygon *>(x)) {
                for (const OGRCurve *r : *cp)
                    visit(r);
            } else if (auto *gc = dynamic_cast<const OGRGeometryCollection *>(x)) {
                for (const OGRGeometry *p : *gc)
                    visit(p);
            } else if (auto *pt = dynamic_cast<const OGRPoint *>(x)) {
                emit(f.get(), pt->getX(), pt->getY());
            }
        };
        visit(lin ? lin.get() : g);
    }
    return finish(out, ctx);
}

bool pointsToLine(const Args &a, Ctx &ctx)
{
    InLayer in;
    if (!openIn(str(a, "Input_Features"), false, in, ctx))
        return false;
    const QString lineField = str(a, "Line_Field"), sortField = str(a, "Sort_Field");
    const bool close = flag(a, "Close_Line", QStringLiteral("CLOSE"));
    const int li = lineField.isEmpty() ? -1 : in.layer->GetLayerDefn()->GetFieldIndex(lineField.toUtf8().constData());
    const int si = sortField.isEmpty() ? -1 : in.layer->GetLayerDefn()->GetFieldIndex(sortField.toUtf8().constData());
    std::map<QString, std::vector<std::tuple<double, GIntBig, double, double>>> groups;
    std::map<QString, OGRFeatureUniquePtr> firstOf;
    in.layer->ResetReading();
    for (OGRFeatureUniquePtr f(in.layer->GetNextFeature()); f; f.reset(in.layer->GetNextFeature())) {
        auto *p = dynamic_cast<const OGRPoint *>(f->GetGeometryRef());
        if (!p)
            continue;
        const QString key = li >= 0 ? QString::fromUtf8(f->GetFieldAsString(li)) : QString();
        groups[key].push_back({si >= 0 ? f->GetFieldAsDouble(si) : 0.0, f->GetFID(), p->getX(), p->getY()});
        if (!firstOf.count(key))
            firstOf[key] = OGRFeatureUniquePtr(f->Clone());
    }
    OutLayer out;
    if (!createOut(str(a, "Output_Feature_Class"), in.layer->GetSpatialRef(), wkbMultiLineString, out, ctx))
        return false;
    int ki = -1;
    if (li >= 0) {
        OGRFieldDefn fd(in.layer->GetLayerDefn()->GetFieldDefn(li));
        fd.SetDomainName("");
        out.layer->CreateField(&fd);
        ki = 0;
    }
    for (auto &[key, pts] : groups) {
        std::stable_sort(pts.begin(), pts.end());
        if (pts.size() < 2)
            continue;
        auto *ls = new OGRLineString;
        for (const auto &[s, fid, x, y] : pts)
            ls->addPoint(x, y);
        if (close)
            ls->addPoint(std::get<2>(pts.front()), std::get<3>(pts.front()));
        OGRFeatureUniquePtr o(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
        if (ki >= 0 && firstOf[key]->IsFieldSetAndNotNull(li))
            o->SetField(ki, firstOf[key]->GetRawFieldRef(li));
        o->SetGeometryDirectly(ls);
        write(out, o.get(), ctx);
    }
    return finish(out, ctx);
}

bool polygonToLine(const Args &a, Ctx &ctx)
{
    InLayer in;
    if (!openIn(str(a, "in_features"), false, in, ctx))
        return false;
    OutLayer out;
    if (!createOut(str(a, "out_feature_class"), in.layer->GetSpatialRef(), wkbMultiLineString, out, ctx))
        return false;
    const QVector<int> map = addFields(in.layer->GetLayerDefn(), out.layer);
    in.layer->ResetReading();
    for (OGRFeatureUniquePtr f(in.layer->GetNextFeature()); f; f.reset(in.layer->GetNextFeature())) {
        if (ctx.cancelled())
            return false;
        const OGRGeometry *g = f->GetGeometryRef();
        if (!g)
            continue;
        std::unique_ptr<OGRGeometry> b(g->Boundary());
        if (!b)
            continue;
        OGRFeatureUniquePtr o(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
        copyValues(f.get(), o.get(), map);
        o->SetGeometryDirectly(b.release());
        write(out, o.get(), ctx);
    }
    return finish(out, ctx);
}

bool featureToPolygon(const Args &a, Ctx &ctx)
{
    QStringList inputs = list(a, "in_features");
    std::unique_ptr<OGRSpatialReference> srs;
    OGRMultiLineString lines;
    for (const QString &p : inputs) {
        InLayer in;
        if (!openIn(p, false, in, ctx))
            return false;
        if (!srs && in.layer->GetSpatialRef())
            srs.reset(in.layer->GetSpatialRef()->Clone());
        in.layer->ResetReading();
        for (OGRFeatureUniquePtr f(in.layer->GetNextFeature()); f; f.reset(in.layer->GetNextFeature())) {
            const OGRGeometry *g = f->GetGeometryRef();
            if (!g)
                continue;
            std::unique_ptr<OGRGeometry> b(dimensionOf(g->getGeometryType()) == 2 ? g->Boundary() : g->clone());
            std::function<void(const OGRGeometry *)> add = [&](const OGRGeometry *x) {
                if (auto *ls = dynamic_cast<const OGRLineString *>(x))
                    lines.addGeometry(ls);
                else if (auto *gc = dynamic_cast<const OGRGeometryCollection *>(x))
                    for (const OGRGeometry *c : *gc)
                        add(c);
            };
            if (b)
                add(b.get());
        }
    }
    // Node the lines (union), then polygonize.
    std::unique_ptr<OGRGeometry> noded(lines.UnaryUnion());
    if (!noded)
        return ctx.fail(tr("ERROR: cannot node the input lines."));
    OGRGeometryCollection gc;
    if (auto *ml = dynamic_cast<OGRGeometryCollection *>(noded.get()))
        for (const OGRGeometry *c : *ml)
            gc.addGeometry(c);
    else
        gc.addGeometry(noded.get());
    std::unique_ptr<OGRGeometry> polys(gc.Polygonize());
    OutLayer out;
    if (!createOut(str(a, "out_feature_class"), srs.get(), wkbMultiPolygon, out, ctx))
        return false;
    if (auto *pc = dynamic_cast<OGRGeometryCollection *>(polys.get()))
        for (const OGRGeometry *p : *pc) {
            OGRFeatureUniquePtr o(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
            o->SetGeometry(p);
            write(out, o.get(), ctx);
        }
    return finish(out, ctx);
}

bool multipartToSinglepart(const Args &a, Ctx &ctx)
{
    InLayer in;
    if (!openIn(str(a, "in_features"), false, in, ctx))
        return false;
    OutLayer out;
    if (!createOut(str(a, "out_feature_class"), in.layer->GetSpatialRef(), in.layer->GetGeomType(), out, ctx))
        return false;
    const QVector<int> map = addFields(in.layer->GetLayerDefn(), out.layer);
    const int iOrig = addField(out.layer, QStringLiteral("ORIG_FID"), OFTInteger64);
    in.layer->ResetReading();
    for (OGRFeatureUniquePtr f(in.layer->GetNextFeature()); f; f.reset(in.layer->GetNextFeature())) {
        if (ctx.cancelled())
            return false;
        const OGRGeometry *g = f->GetGeometryRef();
        if (!g)
            continue;
        std::vector<const OGRGeometry *> parts;
        if (auto *gc = dynamic_cast<const OGRGeometryCollection *>(g))
            for (const OGRGeometry *p : *gc)
                parts.push_back(p);
        else
            parts.push_back(g);
        for (const OGRGeometry *p : parts) {
            OGRFeatureUniquePtr o(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
            copyValues(f.get(), o.get(), map);
            o->SetField(iOrig, GIntBig(f->GetFID()));
            o->SetGeometry(p);
            write(out, o.get(), ctx);
        }
    }
    return finish(out, ctx);
}

bool repairGeometry(const Args &a, Ctx &ctx)
{
    const bool deleteNull = flag(a, "delete_null", QStringLiteral("DELETE_NULL"), true);
    int fixed = 0;
    const bool ok = rewriteInPlace(a, "in_features", ctx, {}, [&](OGRFeature *f) {
        OGRGeometry *g = f->GetGeometryRef();
        if (!g || g->IsEmpty())
            return deleteNull ? -1 : 0;
        if (g->IsValid())
            return 0;
        std::unique_ptr<OGRGeometry> v(g->MakeValid());
        if (!v)
            return 0;
        f->SetGeometryDirectly(v.release());
        ++fixed;
        return 1;
    });
    if (ok)
        ctx.info(tr("%1 geometry problem(s) repaired.").arg(fixed));
    return ok;
}

bool checkGeometryTool(const Args &a, Ctx &ctx)
{
    OutLayer out;
    if (!createOut(str(a, "out_table"), nullptr, wkbNone, out, ctx))
        return false;
    const int iClass = addField(out.layer, QStringLiteral("CLASS"), OFTString, 255);
    const int iFid = addField(out.layer, QStringLiteral("FEATURE_ID"), OFTInteger64);
    const int iProb = addField(out.layer, QStringLiteral("PROBLEM"), OFTString, 255);
    int problems = 0;
    for (const QString &p : list(a, "in_features")) {
        InLayer in;
        if (!openIn(p, false, in, ctx))
            return false;
        in.layer->ResetReading();
        for (OGRFeatureUniquePtr f(in.layer->GetNextFeature()); f; f.reset(in.layer->GetNextFeature())) {
            const OGRGeometry *g = f->GetGeometryRef();
            QString prob;
            if (!g)
                prob = QStringLiteral("null geometry");
            else if (g->IsEmpty())
                prob = QStringLiteral("empty geometry");
            else if (!g->IsValid())
                prob = QStringLiteral("self intersections or invalid geometry");
            if (prob.isEmpty())
                continue;
            ++problems;
            OGRFeatureUniquePtr o(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
            o->SetField(iClass, p.toUtf8().constData());
            o->SetField(iFid, GIntBig(f->GetFID()));
            o->SetField(iProb, prob.toUtf8().constData());
            write(out, o.get(), ctx);
        }
    }
    ctx.info(tr("%1 problem(s) found.").arg(problems));
    return finish(out, ctx);
}

// Minimum-area rectangle of a convex hull (rotating calipers).
OGRPolygon *minAreaRect(const OGRGeometry *hull)
{
    const auto *poly = dynamic_cast<const OGRPolygon *>(hull);
    if (!poly || !poly->getExteriorRing()) { // degenerate (a line or a point): its envelope
        OGREnvelope e;
        hull->getEnvelope(&e);
        auto *ring = new OGRLinearRing;
        ring->addPoint(e.MinX, e.MinY);
        ring->addPoint(e.MaxX, e.MinY);
        ring->addPoint(e.MaxX, e.MaxY);
        ring->addPoint(e.MinX, e.MaxY);
        ring->addPoint(e.MinX, e.MinY);
        auto *p = new OGRPolygon;
        p->addRingDirectly(ring);
        return p;
    }
    const OGRLinearRing *r = poly->getExteriorRing();
    double best = std::numeric_limits<double>::max();
    double bx[4] = {}, by[4] = {};
    for (int i = 0; i + 1 < r->getNumPoints(); ++i) {
        const double ex = r->getX(i + 1) - r->getX(i), ey = r->getY(i + 1) - r->getY(i);
        const double len = std::hypot(ex, ey);
        if (len == 0)
            continue;
        const double ux = ex / len, uy = ey / len, vx = -uy, vy = ux;
        double minU = 1e300, maxU = -1e300, minV = 1e300, maxV = -1e300;
        for (int k = 0; k < r->getNumPoints(); ++k) {
            const double u = r->getX(k) * ux + r->getY(k) * uy, v = r->getX(k) * vx + r->getY(k) * vy;
            minU = std::min(minU, u);
            maxU = std::max(maxU, u);
            minV = std::min(minV, v);
            maxV = std::max(maxV, v);
        }
        const double area = (maxU - minU) * (maxV - minV);
        if (area < best) {
            best = area;
            const double cu[4] = {minU, maxU, maxU, minU}, cv[4] = {minV, minV, maxV, maxV};
            for (int k = 0; k < 4; ++k) {
                bx[k] = cu[k] * ux + cv[k] * vx;
                by[k] = cu[k] * uy + cv[k] * vy;
            }
        }
    }
    auto *ring = new OGRLinearRing;
    for (int k = 0; k < 4; ++k)
        ring->addPoint(bx[k], by[k]);
    ring->addPoint(bx[0], by[0]);
    auto *p = new OGRPolygon;
    p->addRingDirectly(ring);
    return p;
}

bool minimumBoundingGeometry(const Args &a, Ctx &ctx)
{
    InLayer in;
    if (!openIn(str(a, "in_features"), false, in, ctx))
        return false;
    const QString type = str(a, "geometry_type", QStringLiteral("RECTANGLE_BY_AREA")).toUpper();
    const QString group = str(a, "group_option", QStringLiteral("NONE")).toUpper();
    const QStringList groupFields = list(a, "group_field");
    if (type == QLatin1String("CIRCLE") || type == QLatin1String("RECTANGLE_BY_WIDTH"))
        ctx.warn(tr("WARNING: %1 is computed as RECTANGLE_BY_AREA.").arg(type));
    OutLayer out;
    if (!createOut(str(a, "out_feature_class"), in.layer->GetSpatialRef(), wkbMultiPolygon, out, ctx))
        return false;
    QVector<int> gi;
    for (const QString &g : groupFields) {
        const int i = in.layer->GetLayerDefn()->GetFieldIndex(g.toUtf8().constData());
        if (i >= 0) {
            gi << i;
            OGRFieldDefn fd(in.layer->GetLayerDefn()->GetFieldDefn(i));
            fd.SetDomainName("");
            out.layer->CreateField(&fd);
        }
    }
    const QVector<int> map = group == QLatin1String("NONE") ? addFields(in.layer->GetLayerDefn(), out.layer) : QVector<int>();
    const int iOrig = group == QLatin1String("NONE") ? addField(out.layer, QStringLiteral("ORIG_FID"), OFTInteger64) : -1;
    auto bound = [&](const OGRGeometry *g) -> OGRGeometry * {
        if (type == QLatin1String("ENVELOPE")) {
            OGREnvelope e;
            g->getEnvelope(&e);
            auto *ring = new OGRLinearRing;
            ring->addPoint(e.MinX, e.MinY);
            ring->addPoint(e.MaxX, e.MinY);
            ring->addPoint(e.MaxX, e.MaxY);
            ring->addPoint(e.MinX, e.MaxY);
            ring->addPoint(e.MinX, e.MinY);
            auto *p = new OGRPolygon;
            p->addRingDirectly(ring);
            return p;
        }
        std::unique_ptr<OGRGeometry> hull(g->ConvexHull());
        if (!hull)
            return nullptr;
        if (type == QLatin1String("CONVEX_HULL"))
            return hull.release();
        return minAreaRect(hull.get());
    };
    std::map<QString, std::pair<OGRFeatureUniquePtr, OGRGeometryCollection>> groups;
    in.layer->ResetReading();
    for (OGRFeatureUniquePtr f(in.layer->GetNextFeature()); f; f.reset(in.layer->GetNextFeature())) {
        const OGRGeometry *g = f->GetGeometryRef();
        if (!g || g->IsEmpty())
            continue;
        if (group == QLatin1String("NONE")) {
            OGRGeometry *b = bound(g);
            if (!b)
                continue;
            OGRFeatureUniquePtr o(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
            copyValues(f.get(), o.get(), map);
            o->SetField(iOrig, GIntBig(f->GetFID()));
            o->SetGeometryDirectly(b);
            write(out, o.get(), ctx);
            continue;
        }
        QString key;
        for (int i : gi)
            key += QString::fromUtf8(f->GetFieldAsString(i)) + QChar(0x1F);
        auto &grp = groups[key];
        if (!grp.first)
            grp.first.reset(f->Clone());
        grp.second.addGeometry(g);
    }
    for (auto &[key, grp] : groups) {
        OGRGeometry *b = bound(&grp.second);
        if (!b)
            continue;
        OGRFeatureUniquePtr o(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
        for (int k = 0; k < gi.size(); ++k)
            if (grp.first->IsFieldSetAndNotNull(gi[k]))
                o->SetField(k, grp.first->GetRawFieldRef(gi[k]));
        o->SetGeometryDirectly(b);
        write(out, o.get(), ctx);
    }
    return finish(out, ctx);
}

bool xyTableToPoint(const Args &a, Ctx &ctx)
{
    InLayer in;
    if (!openIn(str(a, "in_table"), false, in, ctx))
        return false;
    const int ix = in.layer->GetLayerDefn()->GetFieldIndex(str(a, "x_field").toUtf8().constData());
    const int iy = in.layer->GetLayerDefn()->GetFieldIndex(str(a, "y_field").toUtf8().constData());
    const int iz = str(a, "z_field").isEmpty() ? -1 : in.layer->GetLayerDefn()->GetFieldIndex(str(a, "z_field").toUtf8().constData());
    if (ix < 0 || iy < 0)
        return ctx.fail(tr("ERROR 000728: the X or Y field does not exist."));
    OGRSpatialReference srs;
    const QString cs = str(a, "coordinate_system", QStringLiteral("EPSG:4326"));
    if (srs.SetFromUserInput(cs.toUtf8().constData()) != OGRERR_NONE)
        return ctx.fail(tr("ERROR: unknown coordinate system %1").arg(cs));
    srs.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    OutLayer out;
    if (!createOut(str(a, "out_feature_class"), &srs, iz >= 0 ? wkbPoint25D : wkbPoint, out, ctx))
        return false;
    const QVector<int> map = addFields(in.layer->GetLayerDefn(), out.layer);
    int skipped = 0;
    in.layer->ResetReading();
    for (OGRFeatureUniquePtr f(in.layer->GetNextFeature()); f; f.reset(in.layer->GetNextFeature())) {
        bool okx = false, oky = false;
        const double x = QString::fromUtf8(f->GetFieldAsString(ix)).toDouble(&okx);
        const double y = QString::fromUtf8(f->GetFieldAsString(iy)).toDouble(&oky);
        if (!okx || !oky) {
            ++skipped;
            continue;
        }
        OGRFeatureUniquePtr o(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
        copyValues(f.get(), o.get(), map);
        o->SetGeometryDirectly(iz >= 0 ? new OGRPoint(x, y, f->GetFieldAsDouble(iz)) : new OGRPoint(x, y));
        write(out, o.get(), ctx);
    }
    if (skipped)
        ctx.warn(tr("WARNING: %1 record(s) without valid coordinates were skipped.").arg(skipped));
    return finish(out, ctx);
}

bool projectTool(const Args &a, Ctx &ctx)
{
    InLayer in;
    if (!openIn(str(a, "in_dataset"), false, in, ctx))
        return false;
    OGRSpatialReference target;
    const QString cs = str(a, "out_coor_system");
    if (target.SetFromUserInput(cs.toUtf8().constData()) != OGRERR_NONE)
        return ctx.fail(tr("ERROR 000622: unknown coordinate system %1").arg(cs));
    target.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    if (!in.layer->GetSpatialRef())
        return ctx.fail(tr("ERROR 000944: the input has an unknown coordinate system. Use Define Projection first."));
    std::unique_ptr<OGRCoordinateTransformation> ct(OGRCreateCoordinateTransformation(in.layer->GetSpatialRef(), &target));
    if (!ct)
        return ctx.fail(tr("ERROR: no transformation from the input coordinate system to %1").arg(cs));
    OutLayer out;
    if (!createOut(str(a, "out_dataset"), &target, in.layer->GetGeomType(), out, ctx))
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
        if (OGRGeometry *g = f->StealGeometry()) {
            if (g->transform(ct.get()) != OGRERR_NONE) {
                delete g;
                ctx.warn(tr("WARNING: ObjectID %1 could not be projected.").arg(f->GetFID()));
            } else {
                o->SetGeometryDirectly(g);
            }
        }
        write(out, o.get(), ctx);
    }
    return finish(out, ctx);
}

bool editGeometryInPlace(const Args &a, Ctx &ctx, const std::function<OGRGeometry *(const OGRGeometry *, double)> &fn,
                         const QString &distParam)
{
    double d = 0;
    return rewriteInPlace(
        a, "in_features", ctx,
        [&](OGRLayer *l) {
            bool ok = false;
            d = linearDistance(str(a, distParam), l->GetSpatialRef(), ctx, &ok);
            return ok && d > 0 ? true : ctx.fail(tr("ERROR 000735: a distance or tolerance greater than 0 is required."));
        },
        [&](OGRFeature *f) {
            const OGRGeometry *g = f->GetGeometryRef();
            if (!g)
                return 0;
            OGRGeometry *r = fn(g, d);
            if (!r)
                return 0;
            f->SetGeometryDirectly(r);
            return 1;
        });
}

bool simplifyToOutput(const Args &a, Ctx &ctx)
{
    InLayer in;
    if (!openIn(str(a, "in_features"), false, in, ctx))
        return false;
    bool ok = false;
    const double tol = linearDistance(str(a, "tolerance"), in.layer->GetSpatialRef(), ctx, &ok);
    if (!ok || tol <= 0)
        return ctx.fail(tr("ERROR 000735: Simplification Tolerance: Value is required"));
    OutLayer out;
    if (!createOut(str(a, "out_feature_class"), in.layer->GetSpatialRef(), in.layer->GetGeomType(), out, ctx))
        return false;
    const QVector<int> map = addFields(in.layer->GetLayerDefn(), out.layer);
    in.layer->ResetReading();
    for (OGRFeatureUniquePtr f(in.layer->GetNextFeature()); f; f.reset(in.layer->GetNextFeature())) {
        if (ctx.cancelled())
            return false;
        OGRFeatureUniquePtr o(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
        copyValues(f.get(), o.get(), map);
        if (const OGRGeometry *g = f->GetGeometryRef())
            o->SetGeometryDirectly(g->SimplifyPreserveTopology(tol));
        write(out, o.get(), ctx);
    }
    return finish(out, ctx);
}

bool createFishnet(const Args &a, Ctx &ctx)
{
    auto xy = [](const QString &s) {
        const QStringList p = s.split(QRegularExpression(QStringLiteral("[\\s,]+")), Qt::SkipEmptyParts);
        return QPointF(p.value(0).toDouble(), p.value(1).toDouble());
    };
    const QPointF origin = xy(str(a, "origin_coord", QStringLiteral("0 0")));
    double w = number(a, "cell_width", 0), h = number(a, "cell_height", 0);
    int rows = int(number(a, "number_rows", 0)), cols = int(number(a, "number_columns", 0));
    if (!str(a, "corner_coord").isEmpty()) {
        const QPointF corner = xy(str(a, "corner_coord"));
        if (w <= 0 && cols > 0)
            w = (corner.x() - origin.x()) / cols;
        if (h <= 0 && rows > 0)
            h = (corner.y() - origin.y()) / rows;
        if (cols <= 0 && w > 0)
            cols = int(std::ceil((corner.x() - origin.x()) / w));
        if (rows <= 0 && h > 0)
            rows = int(std::ceil((corner.y() - origin.y()) / h));
    }
    if (w <= 0 || h <= 0 || rows <= 0 || cols <= 0)
        return ctx.fail(tr("ERROR: cell size and the number of rows and columns (or the opposite corner) are required."));
    if (qint64(rows) * cols > 5000000)
        return ctx.fail(tr("ERROR: more than 5 million cells."));
    const bool lines = str(a, "geometry_type", QStringLiteral("POLYGON")).compare(QLatin1String("POLYLINE"), Qt::CaseInsensitive) == 0;
    OGRSpatialReference srs;
    const bool hasSrs = !str(a, "template").isEmpty() && srs.SetFromUserInput(str(a, "template").toUtf8().constData()) == OGRERR_NONE;
    OutLayer out;
    if (!createOut(str(a, "out_feature_class"), hasSrs ? &srs : nullptr, lines ? wkbMultiLineString : wkbMultiPolygon, out, ctx))
        return false;
    if (lines) {
        for (int r = 0; r <= rows; ++r) {
            auto *ls = new OGRLineString;
            ls->addPoint(origin.x(), origin.y() + r * h);
            ls->addPoint(origin.x() + cols * w, origin.y() + r * h);
            OGRFeatureUniquePtr o(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
            o->SetGeometryDirectly(ls);
            write(out, o.get(), ctx);
        }
        for (int c = 0; c <= cols; ++c) {
            auto *ls = new OGRLineString;
            ls->addPoint(origin.x() + c * w, origin.y());
            ls->addPoint(origin.x() + c * w, origin.y() + rows * h);
            OGRFeatureUniquePtr o(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
            o->SetGeometryDirectly(ls);
            write(out, o.get(), ctx);
        }
    } else {
        for (int r = 0; r < rows; ++r)
            for (int c = 0; c < cols; ++c) {
                if (ctx.cancelled())
                    return false;
                const double x0 = origin.x() + c * w, y0 = origin.y() + r * h;
                auto *ring = new OGRLinearRing;
                ring->addPoint(x0, y0);
                ring->addPoint(x0, y0 + h);
                ring->addPoint(x0 + w, y0 + h);
                ring->addPoint(x0 + w, y0);
                ring->addPoint(x0, y0);
                auto *p = new OGRPolygon;
                p->addRingDirectly(ring);
                OGRFeatureUniquePtr o(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
                o->SetGeometryDirectly(p);
                write(out, o.get(), ctx);
            }
    }
    return finish(out, ctx);
}

bool pointsAlongLines(const Args &a, Ctx &ctx)
{
    InLayer in;
    if (!openIn(str(a, "Input_Features"), false, in, ctx))
        return false;
    const bool percentage = str(a, "Point_Placement", QStringLiteral("DISTANCE")).compare(QLatin1String("PERCENTAGE"), Qt::CaseInsensitive) == 0;
    const double dist = percentage ? 0 : linearDistance(str(a, "Distance"), in.layer->GetSpatialRef(), ctx);
    const double pct = number(a, "Percentage", 0);
    const bool ends = flag(a, "Include_End_Points", QStringLiteral("END_POINTS"));
    if ((percentage && pct <= 0) || (!percentage && dist <= 0))
        return ctx.fail(tr("ERROR 000735: a distance or percentage greater than 0 is required."));
    OutLayer out;
    if (!createOut(str(a, "Output_Feature_Class"), in.layer->GetSpatialRef(), wkbPoint, out, ctx))
        return false;
    const QVector<int> map = addFields(in.layer->GetLayerDefn(), out.layer);
    const int iOrig = addField(out.layer, QStringLiteral("ORIG_FID"), OFTInteger64);
    in.layer->ResetReading();
    for (OGRFeatureUniquePtr f(in.layer->GetNextFeature()); f; f.reset(in.layer->GetNextFeature())) {
        if (ctx.cancelled())
            return false;
        const OGRGeometry *g = f->GetGeometryRef();
        if (!g)
            continue;
        std::vector<const OGRSimpleCurve *> curves;
        std::unique_ptr<OGRGeometry> b(dimensionOf(g->getGeometryType()) == 2 ? g->Boundary() : nullptr);
        std::function<void(const OGRGeometry *)> collect = [&](const OGRGeometry *x) {
            if (auto *sc = dynamic_cast<const OGRSimpleCurve *>(x))
                curves.push_back(sc);
            else if (auto *gc = dynamic_cast<const OGRGeometryCollection *>(x))
                for (const OGRGeometry *c : *gc)
                    collect(c);
        };
        collect(b ? b.get() : g);
        for (const OGRSimpleCurve *c : curves) {
            const double len = c->get_Length();
            const double step = percentage ? len * pct / 100.0 : dist;
            if (step <= 0)
                continue;
            std::vector<double> at;
            for (double d = ends ? 0 : step; d < len - 1e-9 || (ends && d <= len); d += step)
                at.push_back(std::min(d, len));
            if (ends && (at.empty() || at.back() < len - 1e-9))
                at.push_back(len);
            for (double d : at) {
                auto *p = new OGRPoint;
                c->Value(d, p);
                OGRFeatureUniquePtr o(OGRFeature::CreateFeature(out.layer->GetLayerDefn()));
                copyValues(f.get(), o.get(), map);
                o->SetField(iOrig, GIntBig(f->GetFID()));
                o->SetGeometryDirectly(p);
                write(out, o.get(), ctx);
            }
        }
    }
    return finish(out, ctx);
}

OGRwkbGeometryType geometryKeyword(const QString &k)
{
    const QString u = k.toUpper();
    if (u == QLatin1String("POINT"))
        return wkbPoint;
    if (u == QLatin1String("MULTIPOINT"))
        return wkbMultiPoint;
    if (u == QLatin1String("POLYLINE"))
        return wkbMultiLineString;
    return wkbMultiPolygon;
}

bool createFeatureclass(const Args &a, Ctx &ctx)
{
    const QString path = QDir::fromNativeSeparators(str(a, "out_path")) + QLatin1Char('/') + str(a, "out_name");
    OGRSpatialReference srs;
    const QString cs = str(a, "spatial_reference");
    const bool hasSrs = !cs.isEmpty() && srs.SetFromUserInput(cs.toUtf8().constData()) == OGRERR_NONE;
    if (hasSrs)
        srs.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    OGRwkbGeometryType t = geometryKeyword(str(a, "geometry_type", QStringLiteral("POLYGON")));
    if (flag(a, "has_z", QStringLiteral("ENABLED")))
        t = wkbSetZ(t);
    OutLayer out;
    const bool folder = !path.contains(QLatin1String(".gdb/"), Qt::CaseInsensitive) && !path.contains(QLatin1String(".gpkg/"), Qt::CaseInsensitive) &&
                        QFileInfo(path).suffix().isEmpty();
    if (!createOut(folder ? path + QStringLiteral(".shp") : path, hasSrs ? &srs : nullptr, t, out, ctx))
        return false;
    if (!str(a, "template").isEmpty()) {
        InLayer tpl;
        if (openIn(str(a, "template"), false, tpl, ctx))
            addFields(tpl.layer->GetLayerDefn(), out.layer);
    }
    return finish(out, ctx);
}

bool createTable(const Args &a, Ctx &ctx)
{
    const QString path = QDir::fromNativeSeparators(str(a, "out_path")) + QLatin1Char('/') + str(a, "out_name");
    OutLayer out;
    if (!createOut(path, nullptr, wkbNone, out, ctx))
        return false;
    if (!str(a, "template").isEmpty()) {
        InLayer tpl;
        if (openIn(str(a, "template"), false, tpl, ctx))
            addFields(tpl.layer->GetLayerDefn(), out.layer);
    }
    return finish(out, ctx);
}

bool createFileGdb(const Args &a, Ctx &ctx)
{
    QString name = str(a, "out_name");
    if (!name.endsWith(QLatin1String(".gdb"), Qt::CaseInsensitive))
        name += QStringLiteral(".gdb");
    const QString path = QDir(QDir::fromNativeSeparators(str(a, "out_folder_path"))).filePath(name);
    if (const QString e = gdb::createFileGdb(path); !e.isEmpty())
        return ctx.fail(QStringLiteral("ERROR: ") + e);
    ctx.outputs << QDir::toNativeSeparators(path);
    ctx.info(tr("Created %1").arg(QDir::toNativeSeparators(path)));
    return true;
}

bool defineProjection(const Args &a, Ctx &ctx)
{
    const QString ds = splitPath(str(a, "in_dataset")).first;
    if (ds.endsWith(QLatin1String(".gdb"), Qt::CaseInsensitive))
        return ctx.fail(tr("ERROR: the coordinate system of a File Geodatabase class cannot be redefined here; use Project."));
    const gp::Result r = gp::defineProjection(ds, str(a, "coor_system"));
    for (const QString &m : r.messages)
        (m.startsWith(QLatin1String("ERROR")) ? ctx.messages.append({2, m}) : ctx.messages.append({0, m}));
    if (r.ok)
        ctx.changed << QDir::toNativeSeparators(ds);
    return r.ok;
}

} // namespace

void registerManagement(QVector<ToolDef> &R)
{
    const QString M = QStringLiteral("management");
    const QVector<QPair<QString, QString>> fieldTypes{
        {QStringLiteral("TEXT"), tr("Text")},       {QStringLiteral("FLOAT"), tr("Float (single precision)")},
        {QStringLiteral("DOUBLE"), tr("Double (double precision)")}, {QStringLiteral("SHORT"), tr("Short (small integer)")},
        {QStringLiteral("LONG"), tr("Long (large integer)")},        {QStringLiteral("BIGINTEGER"), tr("Big Integer")},
        {QStringLiteral("DATE"), tr("Date")},       {QStringLiteral("DATEONLY"), tr("Date Only")}, {QStringLiteral("GUID"), tr("GUID")}};
    auto inTable = [] { return in("in_table", tr("Input Table"), "GPTableView"); };
    auto inFeatures = [](const QStringList &g = {}) { return in("in_features", tr("Input Features"), "GPFeatureLayer", g); };
    auto outFc = [] { return out("out_feature_class", tr("Output Feature Class"), "DEFeatureClass"); };

    // Fields
    R << tool(M, kDM, QStringLiteral("Fields"), QStringLiteral("AddField"), tr("Add Field"), tr("Adds a new field to a table or feature class."),
                {inTable(), req("field_name", tr("Field Name"), "GPString"), codes(req("field_type", tr("Field Type"), "GPString", "TEXT"), fieldTypes),
                 opt("field_precision", tr("Field Precision"), "GPLong"), opt("field_scale", tr("Field Scale"), "GPLong"),
                 opt("field_length", tr("Field Length"), "GPLong"), opt("field_alias", tr("Field Alias"), "GPString"),
                 boolean("field_is_nullable", tr("Field IsNullable"), "NULLABLE", "NON_NULLABLE", true),
                 boolean("field_is_required", tr("Field IsRequired"), "REQUIRED", "NON_REQUIRED", false),
                 opt("field_domain", tr("Field Domain"), "GPString"), derived("out_table", "in_table")},
                addFieldTool);
    R << tool(M, kDM, QStringLiteral("Fields"), QStringLiteral("DeleteField"), tr("Delete Field"), tr("Deletes fields from a table or feature class (or keeps only the listed ones)."),
                {inTable(), fields(multi(req("drop_field", tr("Fields"), "Field")), "in_table"),
                 codes(opt("method", tr("Method"), "GPString", "DELETE_FIELDS"), {{QStringLiteral("DELETE_FIELDS"), tr("Delete Fields")}, {QStringLiteral("KEEP_FIELDS"), tr("Keep Fields")}}),
                 derived("out_table", "in_table")},
                deleteFieldTool);
    R << tool(M, kDM, QStringLiteral("Fields"), QStringLiteral("AlterField"), tr("Alter Field"), tr("Renames a field or changes its alias."),
                {inTable(), fields(req("field", tr("Field Name"), "Field"), "in_table"), opt("new_field_name", tr("New Field Name"), "GPString"),
                 opt("new_field_alias", tr("New Field Alias"), "GPString"), derived("out_table", "in_table")},
                alterFieldTool);
    R << tool(M, kDM, QStringLiteral("Fields"), QStringLiteral("CalculateField"), tr("Calculate Field"),
                tr("Calculates field values with an expression: !FIELD!, numbers, text, + - * / and functions (upper, round, concat, ...). "
                   "Arcade $feature.FIELD and Python !FIELD!.upper() are understood; !shape.area! and !shape.length! give the geometry's size."),
                {inTable(), fields(req("field", tr("Field Name (Existing or New)"), "Field"), "in_table"), req("expression", tr("Expression"), "GPSQLExpression"),
                 codes(opt("expression_type", tr("Expression Type"), "GPString", "PYTHON3"), {{QStringLiteral("PYTHON3"), tr("Python 3")}, {QStringLiteral("ARCADE"), tr("Arcade")}, {QStringLiteral("SQL"), tr("SQL")}}),
                 opt("code_block", tr("Code Block"), "GPString"), codes(opt("field_type", tr("Field Type"), "GPString", "TEXT"), fieldTypes),
                 derived("out_table", "in_table")},
                calculateFieldTool);
    R << tool(M, kDM, QStringLiteral("Features"), QStringLiteral("CalculateGeometryAttributes"), tr("Calculate Geometry Attributes"),
                tr("Writes geometry properties (area, length, centroid, extent, point count, ...) into fields."),
                {inFeatures(), req("geometry_property", tr("Geometry Attributes (Field Property;...)"), "GPValueTable"),
                 codes(opt("length_unit", tr("Length Unit"), "GPString"), {{QStringLiteral("METERS"), tr("Meters")}, {QStringLiteral("KILOMETERS"), tr("Kilometers")}, {QStringLiteral("FEET_INT"), tr("Feet")}, {QStringLiteral("MILES_INT"), tr("Miles")}}),
                 codes(opt("area_unit", tr("Area Unit"), "GPString"), {{QStringLiteral("SQUARE_METERS"), tr("Square meters")}, {QStringLiteral("SQUARE_KILOMETERS"), tr("Square kilometers")}, {QStringLiteral("HECTARES"), tr("Hectares")}, {QStringLiteral("ACRES"), tr("Acres")}, {QStringLiteral("SQUARE_FEET_INT"), tr("Square feet")}}),
                 opt("coordinate_system", tr("Coordinate System"), "GPCoordinateSystem"), derived("updated_features", "in_features")},
                calculateGeometryTool);
    R << tool(M, kDM, QStringLiteral("Features"), QStringLiteral("AddXY"), tr("Add XY Coordinates"), tr("Adds POINT_X and POINT_Y fields with the coordinates of each feature."),
                {inFeatures(), derived("out_features", "in_features")}, addXY);

    // General
    R << tool(M, kDM, QStringLiteral("General"), QStringLiteral("Merge"), tr("Merge"), tr("Combines several datasets of the same type into one new dataset."),
                {multi(in("inputs", tr("Input Datasets"), "GPFeatureLayer")), out("output", tr("Output Dataset"), "DEFeatureClass"),
                 opt("field_mappings", tr("Field Map"), "GPFieldMapping"), boolean("add_source", tr("Add source information to output"), "ADD_SOURCE_INFO", "NO_SOURCE_INFO", false)},
                mergeTool);
    R << tool(M, kDM, QStringLiteral("General"), QStringLiteral("Append"), tr("Append"), tr("Adds the features of the input datasets to an existing target dataset."),
                {multi(in("inputs", tr("Input Datasets"), "GPFeatureLayer")), in("target", tr("Target Dataset"), "GPFeatureLayer"),
                 codes(opt("schema_type", tr("Field Matching Type"), "GPString", "TEST"), {{QStringLiteral("TEST"), tr("Input fields must match target fields")}, {QStringLiteral("NO_TEST"), tr("Use the field map to reconcile field differences")}}),
                 derived("output", "target")},
                appendTool);
    R << tool(M, kDM, QStringLiteral("Features"), QStringLiteral("CopyFeatures"), tr("Copy Features"), tr("Copies features to a new feature class."),
                {inFeatures(), outFc()}, [](const Args &a, Ctx &c) { return copyTool(a, c, "in_features", "out_feature_class", false); });
    R << tool(M, kDM, QStringLiteral("Table"), QStringLiteral("CopyRows"), tr("Copy Rows"), tr("Copies the rows of a table to a new table."),
                {in("in_rows", tr("Input Rows"), "GPTableView"), out("out_table", tr("Output Table"), "DETable")},
                [](const Args &a, Ctx &c) { return copyTool(a, c, "in_rows", "out_table", true); });
    R << tool(M, kDM, QStringLiteral("General"), QStringLiteral("Sort"), tr("Sort"), tr("Writes the features sorted by one or more fields."),
                {in("in_dataset", tr("Input Dataset"), "GPFeatureLayer"), out("out_dataset", tr("Output Dataset"), "DEFeatureClass"),
                 req("sort_field", tr("Field(s) (FIELD ASCENDING;...)"), "GPValueTable")},
                [](const Args &a, Ctx &c) { return copyTool(a, c, "in_dataset", "out_dataset", false); });
    R << tool(M, kDM, QStringLiteral("Table"), QStringLiteral("GetCount"), tr("Get Count"), tr("Returns the number of rows."),
                {in("in_rows", tr("Input Rows"), "GPTableView")}, getCount);
    R << tool(M, kDM, QStringLiteral("Features"), QStringLiteral("DeleteFeatures"), tr("Delete Features"),
                tr("Deletes the features of the input (all of them, or those matching the expression)."),
                {inFeatures(), opt("where_clause", tr("Expression"), "GPSQLExpression"), derived("out_feature_class", "in_features")}, deleteFeatures);
    R << tool(M, kDM, QStringLiteral("General"), QStringLiteral("DeleteIdentical"), tr("Delete Identical"),
                tr("Deletes records that have identical values in the listed fields (Shape compares geometry)."),
                {in("in_dataset", tr("Input Dataset"), "GPFeatureLayer"), fields(multi(req("fields", tr("Field(s)"), "Field")), "in_dataset"),
                 opt("xy_tolerance", tr("XY Tolerance"), "GPLinearUnit"), derived("out_dataset", "in_dataset")},
                deleteIdentical);
    R << tool(M, kDM, QStringLiteral("General"), QStringLiteral("FindIdentical"), tr("Find Identical"),
                tr("Lists records with identical values in the listed fields (IN_FID, FEAT_SEQ)."),
                {in("in_dataset", tr("Input Dataset"), "GPFeatureLayer"), out("out_dataset", tr("Output Dataset"), "DETable"),
                 fields(multi(req("fields", tr("Field(s)"), "Field")), "in_dataset"), opt("xy_tolerance", tr("XY Tolerance"), "GPLinearUnit"),
                 opt("z_tolerance", tr("Z Tolerance"), "GPDouble"), boolean("output_record_option", tr("Output only duplicated records"), "ONLY_DUPLICATES", "ALL", false)},
                findIdentical);

    // Generalization
    R << tool(M, kDM, QStringLiteral("Generalization"), QStringLiteral("Dissolve"), tr("Dissolve"),
                tr("Merges features that share the values of the dissolve fields, with optional statistics."),
                {inFeatures(), outFc(), fields(multi(opt("dissolve_field", tr("Dissolve Field(s)"), "Field")), "in_features"),
                 opt("statistics_fields", tr("Statistics Field(s) (FIELD STAT;...)"), "GPValueTable"),
                 boolean("multi_part", tr("Create multipart features"), "MULTI_PART", "SINGLE_PART", true),
                 boolean("unsplit_lines", tr("Unsplit lines"), "UNSPLIT_LINES", "DISSOLVE_LINES", false)},
                dissolveTool);
    R << tool(QStringLiteral("analysis"), QStringLiteral("Analysis Tools"), QStringLiteral("Pairwise Overlay"), QStringLiteral("PairwiseDissolve"), tr("Pairwise Dissolve"),
                tr("Merges features that share the values of the dissolve fields."),
                {inFeatures(), outFc(), fields(multi(opt("dissolve_field", tr("Dissolve Field(s)"), "Field")), "in_features"),
                 opt("statistics_fields", tr("Statistics Field(s) (FIELD STAT;...)"), "GPValueTable"),
                 boolean("multi_part", tr("Create multipart features"), "MULTI_PART", "SINGLE_PART", true)},
                dissolveTool);
    R << tool(M, kDM, QStringLiteral("Features"), QStringLiteral("MinimumBoundingGeometry"), tr("Minimum Bounding Geometry"),
                tr("Creates the envelope, convex hull or smallest rectangle around each feature or group of features."),
                {inFeatures(), outFc(),
                 codes(opt("geometry_type", tr("Geometry Type"), "GPString", "RECTANGLE_BY_AREA"),
                       {{QStringLiteral("RECTANGLE_BY_AREA"), tr("Rectangle by area")}, {QStringLiteral("ENVELOPE"), tr("Envelope")}, {QStringLiteral("CONVEX_HULL"), tr("Convex hull")}}),
                 codes(opt("group_option", tr("Group Option"), "GPString", "NONE"), {{QStringLiteral("NONE"), tr("None")}, {QStringLiteral("ALL"), tr("All")}, {QStringLiteral("LIST"), tr("List")}}),
                 fields(multi(opt("group_field", tr("Group Field(s)"), "Field")), "in_features")},
                minimumBoundingGeometry);

    // Features
    R << tool(M, kDM, QStringLiteral("Features"), QStringLiteral("FeatureToPoint"), tr("Feature To Point"), tr("Creates a point at the center (or inside) of each feature."),
                {inFeatures(), outFc(), boolean("point_location", tr("Inside"), "INSIDE", "CENTROID", false)}, featureToPoint);
    R << tool(M, kDM, QStringLiteral("Features"), QStringLiteral("FeatureVerticesToPoints"), tr("Feature Vertices To Points"), tr("Creates points at the vertices of lines or polygons."),
                {inFeatures({QStringLiteral("Polyline"), QStringLiteral("Polygon")}), outFc(),
                 codes(opt("point_location", tr("Point Type"), "GPString", "ALL"),
                       {{QStringLiteral("ALL"), tr("All vertices")}, {QStringLiteral("MID"), tr("Midpoint")}, {QStringLiteral("START"), tr("Start vertex")},
                        {QStringLiteral("END"), tr("End vertex")}, {QStringLiteral("BOTH_ENDS"), tr("Both start and end vertex")}})},
                verticesToPoints);
    R << tool(M, kDM, QStringLiteral("Features"), QStringLiteral("PointsToLine"), tr("Points To Line"), tr("Connects points into lines, per line field, in sort-field order."),
                {in("Input_Features", tr("Input Features"), "GPFeatureLayer", kPoint), out("Output_Feature_Class", tr("Output Feature Class"), "DEFeatureClass"),
                 fields(opt("Line_Field", tr("Line Field"), "Field"), "Input_Features"), fields(opt("Sort_Field", tr("Sort Field"), "Field"), "Input_Features"),
                 boolean("Close_Line", tr("Close Line"), "CLOSE", "NO_CLOSE", false)},
                pointsToLine);
    R << tool(M, kDM, QStringLiteral("Features"), QStringLiteral("PolygonToLine"), tr("Polygon To Line"), tr("Converts polygon boundaries to lines."),
                {inFeatures(kPolygon), outFc(), boolean("neighbor_option", tr("Identify and store polygon neighboring information"), "IDENTIFY_NEIGHBORS", "IGNORE_NEIGHBORS", false)},
                polygonToLine);
    R << tool(M, kDM, QStringLiteral("Features"), QStringLiteral("FeatureToPolygon"), tr("Feature To Polygon"), tr("Creates polygons from the areas enclosed by lines or polygon boundaries."),
                {multi(in("in_features", tr("Input Features"), "GPFeatureLayer")), outFc(), opt("cluster_tolerance", tr("XY Tolerance"), "GPLinearUnit")},
                featureToPolygon);
    R << tool(M, kDM, QStringLiteral("Features"), QStringLiteral("MultipartToSinglepart"), tr("Multipart To Singlepart"), tr("Splits multipart features into one feature per part."),
                {inFeatures(), outFc()}, multipartToSinglepart);
    R << tool(M, kDM, QStringLiteral("Features"), QStringLiteral("RepairGeometry"), tr("Repair Geometry"), tr("Repairs invalid geometry and deletes null geometry."),
                {inFeatures(), boolean("delete_null", tr("Delete Features with Null Geometry"), "DELETE_NULL", "KEEP_NULL", true),
                 codes(opt("validation_method", tr("Validation Method"), "GPString", "ESRI"), {{QStringLiteral("ESRI"), tr("Esri")}, {QStringLiteral("OGC"), tr("OGC")}}),
                 derived("out_feature_class", "in_features")},
                repairGeometry);
    R << tool(M, kDM, QStringLiteral("Features"), QStringLiteral("CheckGeometry"), tr("Check Geometry"), tr("Lists null, empty and invalid geometries in a table."),
                {multi(in("in_features", tr("Input Features"), "GPFeatureLayer")), out("out_table", tr("Output Table"), "DETable")}, checkGeometryTool);
    R << tool(M, kDM, QStringLiteral("Features"), QStringLiteral("GeneratePointsAlongLines"), tr("Generate Points Along Lines"),
                tr("Creates points at a fixed distance or percentage along lines (or polygon boundaries)."),
                {in("Input_Features", tr("Input Features"), "GPFeatureLayer", {QStringLiteral("Polyline"), QStringLiteral("Polygon")}),
                 out("Output_Feature_Class", tr("Output Feature Class"), "DEFeatureClass"),
                 codes(req("Point_Placement", tr("Point Placement"), "GPString", "DISTANCE"), {{QStringLiteral("DISTANCE"), tr("By distance")}, {QStringLiteral("PERCENTAGE"), tr("By percentage")}}),
                 opt("Distance", tr("Distance"), "GPLinearUnit"), opt("Percentage", tr("Percentage"), "GPLong"),
                 boolean("Include_End_Points", tr("Include End Points"), "END_POINTS", "NO_END_POINTS", false)},
                pointsAlongLines);
    R << tool(M, kDM, QStringLiteral("Feature Class"), QStringLiteral("CreateFishnet"), tr("Create Fishnet"), tr("Creates a grid of rectangular cells (polygons or lines)."),
                {out("out_feature_class", tr("Output Feature Class"), "DEFeatureClass"), opt("template", tr("Coordinate system (EPSG)"), "GPSpatialReference"),
                 req("origin_coord", tr("Fishnet Origin Coordinate (X Y)"), "GPString"), opt("y_axis_coord", tr("Y-Axis Coordinate"), "GPString"),
                 opt("cell_width", tr("Cell Size Width"), "GPDouble"), opt("cell_height", tr("Cell Size Height"), "GPDouble"),
                 opt("number_rows", tr("Number of Rows"), "GPLong"), opt("number_columns", tr("Number of Columns"), "GPLong"),
                 opt("corner_coord", tr("Opposite corner of Fishnet (X Y)"), "GPString"),
                 codes(opt("geometry_type", tr("Geometry Type"), "GPString", "POLYGON"), {{QStringLiteral("POLYGON"), tr("Polygon")}, {QStringLiteral("POLYLINE"), tr("Polyline")}})},
                createFishnet);
    R << tool(M, kDM, QStringLiteral("Layers and Table Views"), QStringLiteral("XYTableToPoint"), tr("XY Table To Point"), tr("Creates points from X and Y (and Z) fields of a table."),
                {inTable(), outFc(), fields(req("x_field", tr("X Field"), "Field"), "in_table"), fields(req("y_field", tr("Y Field"), "Field"), "in_table"),
                 fields(opt("z_field", tr("Z Field"), "Field"), "in_table"), opt("coordinate_system", tr("Coordinate System"), "GPSpatialReference", "EPSG:4326")},
                xyTableToPoint);
    R << tool(M, kDM, QStringLiteral("Feature Class"), QStringLiteral("CreateFeatureclass"), tr("Create Feature Class"), tr("Creates an empty feature class."),
                {in("out_path", tr("Feature Class Location"), "DEWorkspace"), req("out_name", tr("Feature Class Name"), "GPString"),
                 codes(opt("geometry_type", tr("Geometry Type"), "GPString", "POLYGON"),
                       {{QStringLiteral("POINT"), tr("Point")}, {QStringLiteral("MULTIPOINT"), tr("Multipoint")}, {QStringLiteral("POLYLINE"), tr("Polyline")}, {QStringLiteral("POLYGON"), tr("Polygon")}}),
                 opt("template", tr("Template Feature Class"), "GPFeatureLayer"), boolean("has_z", tr("Has Z"), "ENABLED", "DISABLED", false),
                 opt("spatial_reference", tr("Coordinate System"), "GPSpatialReference")},
                createFeatureclass);
    R << tool(M, kDM, QStringLiteral("Table"), QStringLiteral("CreateTable"), tr("Create Table"), tr("Creates an empty table."),
                {in("out_path", tr("Table Location"), "DEWorkspace"), req("out_name", tr("Table Name"), "GPString"), opt("template", tr("Template Table"), "GPTableView")},
                createTable);
    R << tool(M, kDM, QStringLiteral("Workspace"), QStringLiteral("CreateFileGDB"), tr("Create File Geodatabase"), tr("Creates a new File Geodatabase in a folder."),
                {in("out_folder_path", tr("File Geodatabase Location"), "DEFolder"), req("out_name", tr("File Geodatabase Name"), "GPString")}, createFileGdb);

    // Projections
    R << tool(M, kDM, QStringLiteral("Projections and Transformations"), QStringLiteral("Project"), tr("Project"), tr("Projects features to another coordinate system."),
                {in("in_dataset", tr("Input Dataset or Feature Class"), "GPFeatureLayer"), out("out_dataset", tr("Output Dataset or Feature Class"), "DEFeatureClass"),
                 req("out_coor_system", tr("Output Coordinate System"), "GPCoordinateSystem"), opt("transform_method", tr("Geographic Transformation"), "GPString")},
                projectTool);
    R << tool(M, kDM, QStringLiteral("Projections and Transformations"), QStringLiteral("DefineProjection"), tr("Define Projection"),
                tr("Sets the coordinate system of a shapefile or raster whose coordinate system is unknown or wrong."),
                {in("in_dataset", tr("Input Dataset or Feature Class"), "GPFeatureLayer"), req("coor_system", tr("Coordinate System"), "GPCoordinateSystem"),
                 derived("out_dataset", "in_dataset")},
                defineProjection);

    // Editing / Cartography generalization
    R << tool(QStringLiteral("edit"), kEdit, QStringLiteral("Generalization"), QStringLiteral("Generalize"), tr("Generalize"),
                tr("Simplifies the input features in place within a tolerance."),
                {inFeatures({QStringLiteral("Polyline"), QStringLiteral("Polygon")}), req("tolerance", tr("Tolerance"), "GPLinearUnit"), derived("out_feature_class", "in_features")},
                [](const Args &a, Ctx &c) {
                    return editGeometryInPlace(a, c, [](const OGRGeometry *g, double d) { return g->SimplifyPreserveTopology(d); }, "tolerance");
                });
    R << tool(QStringLiteral("edit"), kEdit, QStringLiteral("Densify"), QStringLiteral("Densify"), tr("Densify"),
                tr("Adds vertices along line and polygon segments so that no segment is longer than the distance."),
                {inFeatures({QStringLiteral("Polyline"), QStringLiteral("Polygon")}),
                 codes(opt("densification_method", tr("Densification Method"), "GPString", "DISTANCE"), {{QStringLiteral("DISTANCE"), tr("Distance")}}),
                 opt("distance", tr("Distance"), "GPLinearUnit", "10 Meters"), derived("out_feature_class", "in_features")},
                [](const Args &a, Ctx &c) {
                    return editGeometryInPlace(a, c,
                                               [](const OGRGeometry *g, double d) {
                                                   OGRGeometry *x = g->clone();
                                                   x->segmentize(d);
                                                   return x;
                                               },
                                               "distance");
                });
    R << tool(QStringLiteral("cartography"), kCarto, QStringLiteral("Generalization"), QStringLiteral("SimplifyLine"), tr("Simplify Line"),
                tr("Simplifies lines by removing extraneous vertices (topology preserved)."),
                {inFeatures(kLine), outFc(), codes(opt("algorithm", tr("Simplification Algorithm"), "GPString", "POINT_REMOVE"), {{QStringLiteral("POINT_REMOVE"), tr("Retain critical points (Douglas-Peucker)")}}),
                 req("tolerance", tr("Simplification Tolerance"), "GPLinearUnit")},
                simplifyToOutput);
    R << tool(QStringLiteral("cartography"), kCarto, QStringLiteral("Generalization"), QStringLiteral("SimplifyPolygon"), tr("Simplify Polygon"),
                tr("Simplifies polygon outlines by removing extraneous vertices (topology preserved)."),
                {inFeatures(kPolygon), outFc(), codes(opt("algorithm", tr("Simplification Algorithm"), "GPString", "POINT_REMOVE"), {{QStringLiteral("POINT_REMOVE"), tr("Retain critical points (Douglas-Peucker)")}}),
                 req("tolerance", tr("Simplification Tolerance"), "GPLinearUnit")},
                simplifyToOutput);
}

} // namespace cartova::gp::native
