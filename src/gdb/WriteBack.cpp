#include "gdb/WriteBack.h"

#include "data/GdalEnv.h"
#include "gdb/GdbManager.h"

#include <QHash>
#include <QObject>
#include <QSet>

#include <gdal_priv.h>
#include <ogr_api.h>
#include <ogr_spatialref.h>
#include <ogrsf_frmts.h>

#include <cmath>
#include <memory>
#include <vector>

namespace cartova::gdb {

namespace {

QString tr(const char *s) { return QObject::tr(s); }

using FeaturePtr = std::unique_ptr<OGRFeature, void (*)(OGRFeature *)>;
FeaturePtr wrap(OGRFeature *f) { return FeaturePtr(f, [](OGRFeature *p) { OGRFeature::DestroyFeature(p); }); }

bool isSystemField(const QString &n)
{
    const QString l = n.toLower();
    return l == QLatin1String("shape_length") || l == QLatin1String("shape_area") || l == QLatin1String("shape_len") ||
           l == QLatin1String("st_area(shape)") || l == QLatin1String("st_length(shape)") ||
           l == QLatin1String("objectid") || l == QLatin1String("fid");
}

struct Mapping {
    struct F {
        int target = -1, working = -1;
        OGRFieldType type = OFTString;
    };
    std::vector<F> fields;
    int globalId = -1;        // target index of the GlobalID field
    int workingGlobalId = -1; // working-copy index of it
    QStringList skipped;
    double tol = 1e-3;
};

Mapping mapFields(OGRLayer *working, OGRLayer *target)
{
    Mapping m;
    OGRFeatureDefn *wd = working->GetLayerDefn(), *td = target->GetLayerDefn();
    QHash<QString, int> wIdx;
    for (int j = 0; j < wd->GetFieldCount(); ++j)
        wIdx.insert(QString::fromUtf8(wd->GetFieldDefn(j)->GetNameRef()).toLower(), j);
    QSet<QString> used;
    for (int i = 0; i < td->GetFieldCount(); ++i) {
        const QString name = QString::fromUtf8(td->GetFieldDefn(i)->GetNameRef());
        if (isSystemField(name))
            continue;
        if (name.compare(QLatin1String("GlobalID"), Qt::CaseInsensitive) == 0) {
            m.globalId = i;
            m.workingGlobalId = wIdx.value(name.toLower(), -1);
            used.insert(name.toLower());
            continue;
        }
        const int j = wIdx.value(name.toLower(), -1);
        if (j < 0)
            continue;
        used.insert(name.toLower());
        m.fields.push_back({i, j, td->GetFieldDefn(i)->GetType()});
    }
    for (int j = 0; j < wd->GetFieldCount(); ++j) {
        const QString n = QString::fromUtf8(wd->GetFieldDefn(j)->GetNameRef());
        if (!used.contains(n.toLower()) && !isSystemField(n))
            m.skipped << n;
    }
    // Shapes are compared within the geodatabase's coordinate resolution (0.0001 m / 1e-9 degree by
    // default): writing quantises coordinates to that grid.
    if (const OGRSpatialReference *srs = target->GetSpatialRef(); srs && srs->IsGeographic())
        m.tol = 1e-7;
    return m;
}

void collectPoints(OGRGeometryH g, std::vector<double> &xy)
{
    if (!g)
        return;
    const int n = OGR_G_GetGeometryCount(g);
    if (n > 0) {
        for (int i = 0; i < n; ++i)
            collectPoints(OGR_G_GetGeometryRef(g, i), xy);
        return;
    }
    const int p = OGR_G_GetPointCount(g);
    for (int i = 0; i < p; ++i) {
        xy.push_back(OGR_G_GetX(g, i));
        xy.push_back(OGR_G_GetY(g, i));
    }
}

// Vertex lists of each ring / line / point set (leaf geometries), in order.
void collectParts(OGRGeometryH g, std::vector<std::vector<double>> &parts)
{
    if (!g)
        return;
    if (const int n = OGR_G_GetGeometryCount(g); n > 0) {
        for (int i = 0; i < n; ++i)
            collectParts(OGR_G_GetGeometryRef(g, i), parts);
        return;
    }
    parts.emplace_back();
    collectPoints(g, parts.back());
}

bool sameRing(const std::vector<double> &a, const std::vector<double> &b, double tol)
{
    if (a.size() != b.size())
        return false;
    bool fwd = true;
    for (size_t i = 0; i < a.size() && fwd; ++i)
        fwd = std::abs(a[i] - b[i]) <= tol;
    if (fwd)
        return true;
    // The geodatabase stores rings in its own orientation (outer clockwise): same ring reversed.
    const size_t n = a.size() / 2;
    for (size_t i = 0; i < n; ++i)
        if (std::abs(a[2 * i] - b[2 * (n - 1 - i)]) > tol || std::abs(a[2 * i + 1] - b[2 * (n - 1 - i) + 1]) > tol)
            return false;
    return true;
}

bool sameGeometry(const OGRGeometry *a, const OGRGeometry *b, double tol)
{
    if (!a || !b)
        return !a == !b;
    if (a->IsEmpty() || b->IsEmpty())
        return a->IsEmpty() == b->IsEmpty();
    std::unique_ptr<OGRGeometry> la(a->hasCurveGeometry() ? a->getLinearGeometry() : nullptr);
    std::unique_ptr<OGRGeometry> lb(b->hasCurveGeometry() ? b->getLinearGeometry() : nullptr);
    std::vector<std::vector<double>> pa, pb;
    collectParts(OGRGeometry::ToHandle(const_cast<OGRGeometry *>(la ? la.get() : a)), pa);
    collectParts(OGRGeometry::ToHandle(const_cast<OGRGeometry *>(lb ? lb.get() : b)), pb);
    if (pa.size() != pb.size())
        return false;
    for (size_t i = 0; i < pa.size(); ++i)
        if (!sameRing(pa[i], pb[i], tol))
            return false;
    return true;
}

bool sameField(OGRFeature *w, int j, OGRFeature *t, int i, OGRFieldType type)
{
    const bool wn = !w->IsFieldSetAndNotNull(j), tn = !t->IsFieldSetAndNotNull(i);
    if (wn || tn)
        return wn == tn;
    switch (type) {
    case OFTInteger:
    case OFTInteger64:
        return w->GetFieldAsInteger64(j) == t->GetFieldAsInteger64(i);
    case OFTReal: {
        const double a = w->GetFieldAsDouble(j), b = t->GetFieldAsDouble(i);
        return a == b || std::abs(a - b) <= 1e-9 * std::max(std::abs(a), std::abs(b));
    }
    case OFTDate:
    case OFTDateTime:
    case OFTTime: {
        int y1, m1, d1, h1, mi1, tz1, y2, m2, d2, h2, mi2, tz2;
        float s1, s2;
        w->GetFieldAsDateTime(j, &y1, &m1, &d1, &h1, &mi1, &s1, &tz1);
        t->GetFieldAsDateTime(i, &y2, &m2, &d2, &h2, &mi2, &s2, &tz2);
        return y1 == y2 && m1 == m2 && d1 == d2 && h1 == h2 && mi1 == mi2 && std::abs(s1 - s2) < 0.5f;
    }
    default:
        return QString::fromUtf8(w->GetFieldAsString(j)) == QString::fromUtf8(t->GetFieldAsString(i));
    }
}

bool sameFeature(OGRFeature *w, OGRFeature *t, const Mapping &m, QString *why = nullptr)
{
    for (const auto &f : m.fields)
        if (!sameField(w, f.working, t, f.target, f.type)) {
            if (why)
                *why = QStringLiteral("%1: '%2' vs '%3'")
                           .arg(QString::fromUtf8(t->GetFieldDefnRef(f.target)->GetNameRef()),
                                QString::fromUtf8(w->GetFieldAsString(f.working)),
                                QString::fromUtf8(t->GetFieldAsString(f.target)));
            return false;
        }
    if (sameGeometry(w->GetGeometryRef(), t->GetGeometryRef(), m.tol))
        return true;
    if (why) {
        std::vector<double> a, b;
        collectPoints(OGRGeometry::ToHandle(w->GetGeometryRef()), a);
        collectPoints(OGRGeometry::ToHandle(t->GetGeometryRef()), b);
        *why = QStringLiteral("shape (%1 vs %2 vertices, %3 vs %4)")
                   .arg(a.size() / 2)
                   .arg(b.size() / 2)
                   .arg(QString::fromUtf8(w->GetGeometryRef() ? w->GetGeometryRef()->getGeometryName() : "null"),
                        QString::fromUtf8(t->GetGeometryRef() ? t->GetGeometryRef()->getGeometryName() : "null"));
    }
    return false;
}

// Copies values and shape of the working feature into the target feature (GlobalID untouched).
void copyInto(OGRFeature *w, OGRFeature *t, const Mapping &m, OGRLayer *target, bool insert = false)
{
    // A new feature keeps the GlobalID it got in the working copy (both stay matched).
    if (insert && m.globalId >= 0 && m.workingGlobalId >= 0 && w->IsFieldSetAndNotNull(m.workingGlobalId))
        t->SetField(m.globalId, w->GetFieldAsString(m.workingGlobalId));
    const OGRFeatureDefn *wd = w->GetDefnRef();
    for (const auto &f : m.fields) {
        if (!w->IsFieldSetAndNotNull(f.working)) {
            t->SetFieldNull(f.target);
            continue;
        }
        if (wd->GetFieldDefn(f.working)->GetType() == f.type)
            t->SetField(f.target, w->GetRawFieldRef(f.working));
        else if (f.type == OFTInteger || f.type == OFTInteger64)
            t->SetField(f.target, GIntBig(w->GetFieldAsInteger64(f.working)));
        else if (f.type == OFTReal)
            t->SetField(f.target, w->GetFieldAsDouble(f.working));
        else
            t->SetField(f.target, w->GetFieldAsString(f.working));
    }
    const OGRGeometry *g = w->GetGeometryRef();
    if (!g) {
        t->SetGeometryDirectly(nullptr);
        return;
    }
    OGRGeometryH h = OGRGeometry::ToHandle(g->clone());
    const OGRwkbGeometryType tt = target->GetGeomType();
    if (wkbFlatten(tt) != wkbUnknown) {
        h = OGR_G_ForceTo(h, wkbFlatten(tt), nullptr);
        if (wkbHasZ(tt))
            OGR_G_Set3D(h, TRUE);
        if (wkbHasM(tt))
            OGR_G_SetMeasured(h, TRUE);
    }
    OGRGeometry *out = OGRGeometry::FromHandle(h);
    if (target->GetSpatialRef())
        out->assignSpatialReference(target->GetSpatialRef());
    t->SetGeometryDirectly(out);
}

struct Opened {
    GDALDatasetUniquePtr wds, tds;
    OGRLayer *w = nullptr, *t = nullptr;
};

QString open(Opened &o, const QString &ws, const QString &wl, const QString &gdbPath, const QString &gl, bool update)
{
    o.wds.reset(GDALDataset::Open(gdal::openName(ws).constData(), GDAL_OF_VECTOR | GDAL_OF_READONLY));
    if (!o.wds)
        return tr("Cannot open the working copy %1: %2").arg(ws, gdal::lastErrorMessage());
    o.w = wl.isEmpty() ? o.wds->GetLayer(0) : o.wds->GetLayerByName(wl.toUtf8().constData());
    if (!o.w)
        return tr("The working copy has no layer %1.").arg(wl);
    if (update) {
        QStringList locks;
        if (isLocked(gdbPath, &locks))
            return tr("%1 is being edited in another program (%2). Close it there first.")
                .arg(gdbPath, locks.join(QStringLiteral(", ")));
    }
    o.tds.reset(GDALDataset::Open(gdbPath.toUtf8().constData(),
                                  GDAL_OF_VECTOR | (update ? GDAL_OF_UPDATE : GDAL_OF_READONLY), nullptr, nullptr, nullptr));
    if (!o.tds)
        return tr("Cannot open %1%2: %3").arg(gdbPath, update ? tr(" for writing") : QString(), gdal::lastErrorMessage());
    o.t = o.tds->GetLayerByName(gl.toUtf8().constData());
    if (!o.t)
        return tr("%1 has no feature class %2.").arg(gdbPath, gl);
    return {};
}

struct Diff {
    std::vector<GIntBig> inserts, updates, deletes;
    QString firstWhy; // why the first changed feature differs
};

Diff diff(OGRLayer *w, OGRLayer *t, const Mapping &m)
{
    Diff d;
    QSet<GIntBig> wFids;
    w->ResetReading();
    t->ResetReading();
    for (auto f = wrap(w->GetNextFeature()); f; f = wrap(w->GetNextFeature())) {
        const GIntBig fid = f->GetFID();
        wFids.insert(fid);
        auto tf = wrap(t->GetFeature(fid));
        if (!tf)
            d.inserts.push_back(fid);
        else if (QString why; !sameFeature(f.get(), tf.get(), m, &why)) {
            if (d.updates.empty())
                d.firstWhy = QStringLiteral("ObjectID %1 %2").arg(fid).arg(why);
            d.updates.push_back(fid);
        }
    }
    t->ResetReading();
    for (auto f = wrap(t->GetNextFeature()); f; f = wrap(t->GetNextFeature()))
        if (!wFids.contains(f->GetFID()))
            d.deletes.push_back(f->GetFID());
    return d;
}

} // namespace

WriteBackPlan planWriteBack(const QString &workingSource, const QString &workingLayer, const QString &gdbPath,
                            const QString &gdbLayer)
{
    WriteBackPlan p;
    Opened o;
    if (const QString e = open(o, workingSource, workingLayer, gdbPath, gdbLayer, false); !e.isEmpty()) {
        p.error = e;
        return p;
    }
    const Mapping m = mapFields(o.w, o.t);
    const Diff d = diff(o.w, o.t, m);
    p.inserts = int(d.inserts.size());
    p.updates = int(d.updates.size());
    p.deletes = int(d.deletes.size());
    p.skippedFields = m.skipped;
    return p;
}

bool writeBack(const QString &workingSource, const QString &workingLayer, const QString &gdbPath,
               const QString &gdbLayer, QStringList *log)
{
    Opened o;
    if (const QString e = open(o, workingSource, workingLayer, gdbPath, gdbLayer, true); !e.isEmpty()) {
        log->append(e);
        return false;
    }
    const Mapping m = mapFields(o.w, o.t);
    const Diff d = diff(o.w, o.t, m);
    log->append(tr("%1: %2 new, %3 changed, %4 deleted feature(s).")
                    .arg(gdbLayer)
                    .arg(d.inserts.size())
                    .arg(d.updates.size())
                    .arg(d.deletes.size()));
    if (!m.skipped.isEmpty())
        log->append(tr("Fields not in the original class (not written): %1").arg(m.skipped.join(QStringLiteral(", "))));
    if (d.inserts.empty() && d.updates.empty() && d.deletes.empty()) {
        log->append(tr("Nothing to write: the original already matches the working copy."));
        return true;
    }

    // One transaction: OpenFileGDB emulates it by keeping a copy of the class files, so a failure
    // leaves the class as it was.
    const bool tx = o.tds->StartTransaction(TRUE) == OGRERR_NONE;
    if (!tx)
        log->append(tr("Note: no transaction available (%1); the backup is the way back.").arg(gdal::lastErrorMessage()));
    auto fail = [&](const QString &msg) {
        log->append(msg);
        if (tx) {
            o.tds->RollbackTransaction();
            log->append(tr("Rolled back: the original feature class is unchanged."));
        }
        return false;
    };
    for (GIntBig fid : d.deletes) {
        CPLErrorReset();
        if (o.t->DeleteFeature(fid) != OGRERR_NONE)
            return fail(tr("Cannot delete ObjectID %1: %2").arg(fid).arg(gdal::lastErrorMessage()));
    }
    for (GIntBig fid : d.updates) {
        auto w = wrap(o.w->GetFeature(fid));
        auto t = wrap(o.t->GetFeature(fid));
        if (!w || !t)
            return fail(tr("ObjectID %1 disappeared while writing.").arg(fid));
        copyInto(w.get(), t.get(), m, o.t);
        CPLErrorReset();
        if (o.t->SetFeature(t.get()) != OGRERR_NONE)
            return fail(tr("Cannot update ObjectID %1: %2").arg(fid).arg(gdal::lastErrorMessage()));
    }
    for (GIntBig fid : d.inserts) {
        auto w = wrap(o.w->GetFeature(fid));
        if (!w)
            return fail(tr("ObjectID %1 disappeared while writing.").arg(fid));
        auto t = wrap(OGRFeature::CreateFeature(o.t->GetLayerDefn()));
        copyInto(w.get(), t.get(), m, o.t, true);
        t->SetFID(fid); // keep the working copy's ObjectID so both stay matched
        CPLErrorReset();
        if (o.t->CreateFeature(t.get()) != OGRERR_NONE)
            return fail(tr("Cannot insert ObjectID %1: %2").arg(fid).arg(gdal::lastErrorMessage()));
        if (t->GetFID() != fid)
            return fail(tr("The geodatabase gave the new feature ObjectID %1 instead of %2.").arg(t->GetFID()).arg(fid));
    }
    if (tx && o.tds->CommitTransaction() != OGRERR_NONE)
        return fail(tr("Commit failed: %1").arg(gdal::lastErrorMessage()));
    o.tds.reset(); // flush and close
    o.t = nullptr;

    // Verify: re-read the original and compare with the working copy.
    Opened v;
    if (const QString e = open(v, workingSource, workingLayer, gdbPath, gdbLayer, false); !e.isEmpty()) {
        log->append(tr("Verification FAILED: %1").arg(e));
        return false;
    }
    const Mapping vm = mapFields(v.w, v.t);
    const Diff left = diff(v.w, v.t, vm);
    if (!left.inserts.empty() || !left.updates.empty() || !left.deletes.empty()) {
        log->append(tr("Verification FAILED: %1 missing, %2 different, %3 extra feature(s) in the original after writing.")
                        .arg(left.inserts.size())
                        .arg(left.updates.size())
                        .arg(left.deletes.size()));
        if (!left.firstWhy.isEmpty())
            log->append(tr("First difference: %1").arg(left.firstWhy));
        return false;
    }
    const GIntBig wc = v.w->GetFeatureCount(TRUE), tc = v.t->GetFeatureCount(TRUE);
    if (wc != tc) {
        log->append(tr("Verification FAILED: %1 features in the original, %2 in the working copy.").arg(tc).arg(wc));
        return false;
    }
    if (vm.globalId >= 0 && !d.inserts.empty()) {
        int missing = 0;
        for (GIntBig fid : d.inserts)
            if (auto f = wrap(v.t->GetFeature(fid)); f && !f->IsFieldSetAndNotNull(vm.globalId))
                ++missing;
        if (missing)
            log->append(tr("Note: %1 new feature(s) have no GlobalID.").arg(missing));
    }
    log->append(tr("Verified: %L1 features in %2 match the working copy.").arg(tc).arg(gdbLayer));
    return true;
}

} // namespace cartova::gdb
