// --topology-test <folder> <log>: GEOX 0.19.0 topology rules, QC fixes and safety helpers, on
// synthetic data with known answers (no outside data needed). Exit code = number of failures.

#include "core/SafeOverwrite.h"
#include "db/BackupScheduler.h"
#include "data/VectorLayer.h"
#include "db/Enterprise.h"
#include "edit/EditSession.h"
#include "map/MapDocument.h"
#include "review/Reviewer.h"

#include <QDir>
#include <QSettings>
#include <QVariant>
#include <QFile>
#include <QStringList>
#include <QUndoStack>
#include <QThread>

#include <gdal_priv.h>
#include <ogrsf_frmts.h>

#include <algorithm>
#include <cmath>

namespace cartova {

namespace {
// The tests use a database name of their own as the read-only one, and put the user's list back after.
struct ProtectedDbForTests {
    QVariant old = QSettings().value(QStringLiteral("db/readOnly"));
    ProtectedDbForTests() { QSettings().setValue(QStringLiteral("db/readOnly"), QStringList{QStringLiteral("protected_db")}); }
    ~ProtectedDbForTests() { old.isValid() ? QSettings().setValue(QStringLiteral("db/readOnly"), old) : QSettings().remove(QStringLiteral("db/readOnly")); }
};
} // namespace

int runTopologyTest(const QString &dir, const QString &logPath)
{
    const ProtectedDbForTests protectedDb;
    QDir().mkpath(dir);
    QStringList lines;
    int fails = 0;
    auto check = [&](bool ok, const QString &what) {
        lines << (ok ? QStringLiteral("PASS  ") : QStringLiteral("FAIL  ")) + what;
        fails += ok ? 0 : 1;
    };

    // ---- 1. Synthetic data with known errors -----------------------------------------------------
    const QString gp = QDir(dir).filePath(QStringLiteral("topology_test.gpkg"));
    QFile::remove(gp);
    {
        GDALDriver *drv = GetGDALDriverManager()->GetDriverByName("GPKG");
        GDALDatasetUniquePtr ds(drv->Create(gp.toUtf8().constData(), 0, 0, 0, GDT_Unknown, nullptr));
        OGRSpatialReference srs;
        srs.importFromEPSG(32633);
        auto layer = [&](const char *name, OGRwkbGeometryType t, std::initializer_list<const char *> wkts, const char *field = nullptr,
                         std::initializer_list<const char *> values = {}) {
            OGRLayer *l = ds->CreateLayer(name, &srs, t, nullptr);
            if (field) {
                OGRFieldDefn fd(field, OFTString);
                l->CreateField(&fd);
            }
            int i = 0;
            for (const char *w : wkts) {
                OGRFeatureUniquePtr f(OGRFeature::CreateFeature(l->GetLayerDefn()));
                OGRGeometry *g = nullptr;
                OGRGeometryFactory::createFromWkt(w, &srs, &g);
                f->SetGeometryDirectly(g);
                if (field && i < int(values.size()) && values.begin()[i])
                    f->SetField(field, values.begin()[i]);
                l->CreateFeature(f.get());
                ++i;
            }
        };
        // Lines: L1-L2 meet end to end at (10,0) only (pseudo node); L3 crosses L1 at (5,0); L4's end
        // touches L2's interior at (15,0); L5 lies on L2 from 12 to 14 (overlap); L6 crosses itself
        // at (35,5) and is not connected to the others.
        layer("net", wkbLineString,
              {"LINESTRING(0 0,10 0)", "LINESTRING(10 0,20 0)", "LINESTRING(5 -5,5 5)", "LINESTRING(15 0,15 5)",
               "LINESTRING(12 0,14 0)", "LINESTRING(30 0,40 10,40 0,30 10)"});
        // Polygons A: a1 covered by b1, a2 covered by nothing. B: b1 = a1, b2 not covered by A.
        layer("a", wkbPolygon, {"POLYGON((0 0,10 0,10 10,0 10,0 0))", "POLYGON((20 0,30 0,30 10,20 10,20 0))"});
        layer("b", wkbPolygon, {"POLYGON((0 0,10 0,10 10,0 10,0 0))", "POLYGON((40 0,50 0,50 10,40 10,40 0))"});
        // Points: two in a1, two at the same place far away; CODE X, X, Y, (null).
        layer("p", wkbPoint, {"POINT(5 5)", "POINT(6 6)", "POINT(100 100)", "POINT(100 100)"}, "CODE", {"X", "X", "Y", nullptr});
        // A spike (very sharp angle at (5.01,30)) and a duplicate vertex.
        layer("spiky", wkbPolygon, {"POLYGON((0 0,10 0,10 10,5 10,5.01 30,4.99 10,0 10,0 0))"});
        layer("dupv", wkbPolygon, {"POLYGON((0 0,10 0,10 0,10 10,0 10,0 0))"});
    }
    auto mk = [&](const QString &id, review::RuleType t, const QString &layer, double value = 0, const QString &other = {}) {
        review::Rule r;
        r.id = id;
        r.name = id;
        r.type = t;
        r.layerName = layer;
        r.source = gp;
        r.sourceLayer = layer;
        r.value = value;
        if (!other.isEmpty()) {
            r.otherName = other;
            r.otherSource = gp;
            r.otherLayer = other;
        }
        return r;
    };
    using RT = review::RuleType;
    QVector<review::Rule> rules{
        mk("intersect", RT::LineMustNotIntersect, "net", 0.001),
        mk("touch", RT::LineMustNotIntersectOrTouchInterior, "net", 0.001),
        mk("overlap", RT::LineMustNotOverlap, "net", 0.001),
        mk("self", RT::LineMustNotSelfIntersect, "net", 0.001),
        mk("pseudo", RT::LineMustNotHavePseudoNodes, "net", 0.001),
        mk("disconnected", RT::DisconnectedLines, "net", 0.001),
        mk("covered", RT::PolyMustBeCoveredByFeatureClassOf, "a", 0.01, "b"),
        mk("each", RT::PolyMustCoverEachOther, "a", 0.01, "b"),
        mk("overlapwith", RT::PolyMustNotOverlapWith, "a", 0.01, "b"),
        mk("haspoint", RT::PolyContainsPoint, "a", 0, "p"),
        mk("onepoint", RT::PolyContainsOnePoint, "a", 0, "p"),
        mk("disjoint", RT::PointMustBeDisjoint, "p", 0.001),
        mk("inside", RT::PointMustBeProperlyInside, "p", 0.001, "a"),
        mk("unique", RT::UniqueValue, "p"),
        mk("spike", RT::Spike, "spiky", 10),
        mk("dupv", RT::DuplicateVertices, "dupv", 0),
        mk("wrongkind", RT::LineMustNotIntersect, "a", 0.001), // a polygon layer: refused with a message
    };
    rules[13].field = QStringLiteral("CODE");
    QStringList rlog;
    review::RunOptions ro;
    ro.mapCrs = QStringLiteral("EPSG:32633");
    const QVector<review::Finding> fs = review::run(rules, ro, &rlog);
    auto count = [&](const QString &rule) {
        return int(std::count_if(fs.begin(), fs.end(), [&](const review::Finding &f) { return f.ruleId == rule; }));
    };
    auto expect = [&](const QString &rule, int n, const QString &what) {
        check(count(rule) == n, QStringLiteral("%1: %2 expected %3, found %4").arg(rule, what).arg(n).arg(count(rule)));
    };
    expect("intersect", 2, "Line Must Not Intersect (L1 x L3 crossing, L2/L5 overlap)");
    expect("touch", 3, "Must Not Intersect Or Touch Interior (crossing, T at (15,0), overlap)");
    expect("overlap", 1, "Line Must Not Overlap (L2/L5)");
    expect("self", 1, "Must Not Self-Intersect (L6 at 35,5)");
    expect("pseudo", 1, "Must Not Have Pseudo Nodes (10,0)");
    expect("disconnected", 1, "Disconnected Lines (L6)");
    expect("covered", 1, "Polygon Must Be Covered By Feature Class Of (a2)");
    expect("each", 2, "Must Cover Each Other (a2, b2)");
    expect("overlapwith", 1, "Polygon Must Not Overlap With (a1/b1)");
    expect("haspoint", 1, "Contains Point (a2 has none)");
    expect("onepoint", 2, "Contains One Point (a1 has 2, a2 has 0)");
    expect("disjoint", 1, "Point Must Be Disjoint (100,100 twice)");
    expect("inside", 2, "Point Must Be Properly Inside (the two far points)");
    expect("unique", 2, "Unique Value (CODE X twice)");
    expect("spike", 1, "Spike below 10 degrees");
    expect("dupv", 1, "Duplicate vertex");
    expect("wrongkind", 0, "a line rule on polygons finds nothing");
    check(std::any_of(rlog.begin(), rlog.end(), [](const QString &l) { return l.startsWith(QLatin1String("wrongkind:")) && l.contains(QLatin1String("lines")); }),
          QStringLiteral("a line rule on polygons says why"));
    {
        // Pseudo node location and the crossing point are reported where they are.
        bool at10 = false, at5 = false;
        for (const review::Finding &f : fs) {
            if (f.ruleId == QLatin1String("pseudo") && f.wkt.startsWith(QLatin1String("POINT (10 0")))
                at10 = true;
            if (f.ruleId == QLatin1String("intersect") && f.wkt.startsWith(QLatin1String("POINT (5 0")))
                at5 = true;
        }
        check(at10 && at5, QStringLiteral("error locations: pseudo node at (10,0), crossing at (5,0)"));
    }
    // Topology group and Validate Current Extent.
    check(review::isTopologyRule(RT::LineMustNotIntersect) && review::isTopologyRule(RT::Gaps) && !review::isTopologyRule(RT::DomainCheck) &&
              !review::isTopologyRule(RT::UniqueValue),
          QStringLiteral("topology rules are grouped as topology (Validate Topology runs only those)"));
    {
        review::RunOptions inExtent = ro;
        inExtent.extent = QRectF(QPointF(-1, -1), QPointF(60, 60));
        QStringList l2;
        const QVector<review::Finding> e = review::run({mk("disjoint", RT::PointMustBeDisjoint, "p", 0.001)}, inExtent, &l2);
        check(e.isEmpty(), QStringLiteral("Validate Current Extent: the duplicate points outside the extent are not reported (%1)").arg(e.size()));
    }
    // Rule JSON round trip keeps the new types.
    {
        const review::Rule r = review::Rule::fromJson(rules[4].toJson());
        check(r.type == RT::LineMustNotHavePseudoNodes, QStringLiteral("rule JSON round trip keeps a topology rule type"));
    }

    // ---- 2. Fixes: Subtract and Create Feature are undoable edits ---------------------------------
    {
        MapDocument doc;
        doc.setCrs(QStringLiteral("EPSG:32633"));
        QUndoStack undo;
        EditSession edit(&doc, &undo);
        edit.setWriteToSource(false);
        edit.setWorkspace(dir, QStringLiteral("TopoFix"));
        QFile::remove(QDir(dir).filePath(QStringLiteral("TopoFix_edits.gpkg")));
        QString err = edit.createFeatureClass(QStringLiteral("Parcels"), VectorLayer::EditGeometry::Polygon);
        auto layer = std::dynamic_pointer_cast<VectorLayer>(doc.at(0));
        check(err.isEmpty() && layer, QStringLiteral("fix: feature class created %1").arg(err));
        if (layer) {
            edit.addFeature(layer, {{0, 0}, {10, 0}, {10, 10}, {0, 10}, {0, 0}}, VectorLayer::EditGeometry::Polygon);
            edit.addFeature(layer, {{8, 0}, {18, 0}, {18, 10}, {8, 10}, {8, 0}}, VectorLayer::EditGeometry::Polygon);
            double len = 0, area0 = 0, area1 = 0;
            layer->shapeMetrics(0, &len, &area0);
            err = edit.subtractFromFeature(layer, 0, QStringLiteral("POLYGON((8 0,10 0,10 10,8 10,8 0))"), QStringLiteral("Fix: Subtract"));
            layer->shapeMetrics(0, &len, &area1);
            check(err.isEmpty() && std::abs(area0 - 100) < 1e-6 && std::abs(area1 - 80) < 1e-6,
                  QStringLiteral("fix Subtract: 100 m2 -> 80 m2 (%1 -> %2) %3").arg(area0).arg(area1).arg(err));
            undo.undo();
            layer->shapeMetrics(0, &len, &area1);
            check(std::abs(area1 - 100) < 1e-6, QStringLiteral("fix Subtract is undone by one Undo (%1 m2)").arg(area1));
            err = edit.subtractFromFeature(layer, 0, QStringLiteral("POLYGON((-1 -1,11 -1,11 11,-1 11,-1 -1))"), QStringLiteral("x"));
            check(!err.isEmpty() && layer->liveFeatureCount() == 2, QStringLiteral("fix Subtract refuses to remove a whole feature"));
            const int before = layer->liveFeatureCount();
            err = edit.createFeatureFromWkt(layer, QStringLiteral("POLYGON((30 0,31 0,31 1,30 1,30 0))"), QStringLiteral("Fix: Create Feature"));
            check(err.isEmpty() && layer->liveFeatureCount() == before + 1, QStringLiteral("fix Create Feature adds the gap polygon %1").arg(err));
            undo.undo();
            check(layer->liveFeatureCount() == before, QStringLiteral("fix Create Feature is undone by one Undo"));

            // Repair Geometry works only on the selection when something is selected (0.19.0 fix).
            edit.addFeature(layer, {{40, 0}, {50, 10}, {50, 0}, {40, 10}, {40, 0}}, VectorLayer::EditGeometry::Polygon); // bow-tie
            const int bowtie = layer->featureCount() - 1;
            layer->select({0}, VectorLayer::SelectionMode::New);
            int repaired = -1;
            edit.repairGeometry(&repaired);
            check(repaired == 0, QStringLiteral("Repair Geometry with a selection leaves unselected features alone (%1 repaired)").arg(repaired));
            layer->select({bowtie}, VectorLayer::SelectionMode::New);
            edit.repairGeometry(&repaired);
            check(repaired == 1, QStringLiteral("Repair Geometry repairs the selected bow-tie (%1)").arg(repaired));

            // Merge To Largest: a 1 m gap strip between a 100 m2 and a 40 m2 parcel goes to the 100 m2 one.
            layer->clearSelection();
            const int big = layer->featureCount();
            edit.addFeature(layer, {{100, 0}, {110, 0}, {110, 10}, {100, 10}, {100, 0}}, VectorLayer::EditGeometry::Polygon);
            edit.addFeature(layer, {{111, 0}, {115, 0}, {115, 10}, {111, 10}, {111, 0}}, VectorLayer::EditGeometry::Polygon);
            err = edit.mergeIntoLargestNeighbour(layer, QStringLiteral("POLYGON((110 0,111 0,111 10,110 10,110 0))"), QStringLiteral("Fix: Merge To Largest"));
            layer->shapeMetrics(big, &len, &area1);
            check(err.isEmpty() && std::abs(area1 - 110) < 1e-6, QStringLiteral("fix Merge To Largest adds the gap to the largest neighbour (%1 m2) %2").arg(area1).arg(err));

            // Merge (overlap): features 0 (0..10) and 1 (8..18) overlap on 8..10; keep it in feature 1.
            double a0 = 0, a1 = 0;
            err = edit.keepOverlapIn(layer, 1, QStringLiteral("POLYGON((8 0,10 0,10 10,8 10,8 0))"), QStringLiteral("Fix: Merge"));
            layer->shapeMetrics(0, &len, &a0);
            layer->shapeMetrics(1, &len, &a1);
            check(err.isEmpty() && std::abs(a0 - 80) < 1e-6 && std::abs(a1 - 100) < 1e-6,
                  QStringLiteral("fix Merge keeps the overlap in the chosen feature (%1 / %2 m2) %3").arg(a0).arg(a1).arg(err));
            undo.undo();
            layer->shapeMetrics(0, &len, &a0);
            check(std::abs(a0 - 100) < 1e-6, QStringLiteral("fix Merge is undone by one Undo (%1 m2)").arg(a0));
            err = edit.keepOverlapIn(layer, 0, QStringLiteral("POLYGON((-1 -1,19 -1,19 11,-1 11,-1 -1))"), QStringLiteral("x"));
            check(!err.isEmpty(), QStringLiteral("fix Merge refuses to remove a whole polygon"));
        }
        // Extend / Trim / Snap a dangling line end, and Merge at a pseudo node.
        err = edit.createFeatureClass(QStringLiteral("Roads"), VectorLayer::EditGeometry::Line);
        std::shared_ptr<VectorLayer> roads;
        for (int i = 0; i < doc.count(); ++i)
            if (auto vl = std::dynamic_pointer_cast<VectorLayer>(doc.at(i)); vl && vl->name.startsWith(QLatin1String("Roads")))
                roads = vl;
        check(err.isEmpty() && roads, QStringLiteral("fix: line feature class created %1").arg(err));
        if (roads) {
            auto line = [&](QVector<QPointF> v) {
                edit.addFeature(roads, v, VectorLayer::EditGeometry::Line);
                return roads->featureCount() - 1;
            };
            line({{0, 0}, {10, 0}});
            const int undershoot = line({{5, 1}, {5, 10}});
            line({{15, 0}, {25, 0}});
            const int overshoot = line({{20, -2}, {20, 5}});
            const int near = line({{30, 0.5}, {30, 10}});
            line({{26, 0}, {35, 0}});
            const int a = line({{40, 20}, {45, 20}});
            line({{45, 20}, {50, 20}});
            double l = 0, ar = 0;
            err = edit.fixLineEnd(roads, undershoot, QStringLiteral("POINT (5 1)"), EditSession::EndFix::Extend, 5, QStringLiteral("Extend"));
            roads->shapeMetrics(undershoot, &l, &ar);
            check(err.isEmpty() && std::abs(l - 10) < 1e-9, QStringLiteral("fix Extend reaches the line below (length 9 -> %1) %2").arg(l).arg(err));
            err = edit.fixLineEnd(roads, overshoot, QStringLiteral("POINT (20 -2)"), EditSession::EndFix::Trim, 5, QStringLiteral("Trim"));
            roads->shapeMetrics(overshoot, &l, &ar);
            check(err.isEmpty() && std::abs(l - 5) < 1e-9, QStringLiteral("fix Trim cuts the overshoot (length 7 -> %1) %2").arg(l).arg(err));
            err = edit.fixLineEnd(roads, near, QStringLiteral("POINT (30 0.5)"), EditSession::EndFix::Snap, 1, QStringLiteral("Snap"));
            roads->shapeMetrics(near, &l, &ar);
            check(err.isEmpty() && std::abs(l - 10) < 1e-9, QStringLiteral("fix Snap moves the end onto the line (length 9.5 -> %1) %2").arg(l).arg(err));
            err = edit.fixLineEnd(roads, near, QStringLiteral("POINT (30 10)"), EditSession::EndFix::Extend, 2, QStringLiteral("Extend"));
            check(!err.isEmpty(), QStringLiteral("fix Extend says when nothing is in reach"));
            // Extend to a line of ANOTHER visible layer.
            err = edit.createFeatureClass(QStringLiteral("Edges"), VectorLayer::EditGeometry::Line);
            std::shared_ptr<VectorLayer> edges;
            for (int i = 0; i < doc.count(); ++i)
                if (auto vl = std::dynamic_pointer_cast<VectorLayer>(doc.at(i)); vl && vl->name.startsWith(QLatin1String("Edges")))
                    edges = vl;
            if (edges) {
                edit.addFeature(edges, {{60, 0}, {70, 0}}, VectorLayer::EditGeometry::Line);
                const int toEdge = line({{65, 3}, {65, 10}});
                err = edit.fixLineEnd(roads, toEdge, QStringLiteral("POINT (65 3)"), EditSession::EndFix::Extend, 5, QStringLiteral("Extend"));
                roads->shapeMetrics(toEdge, &l, &ar);
                check(err.isEmpty() && std::abs(l - 10) < 1e-9, QStringLiteral("fix Extend reaches a line of another layer (length 7 -> %1) %2").arg(l).arg(err));
                edges->visible = false;
                const int hiddenTarget = line({{67, 3}, {67, 10}});
                err = edit.fixLineEnd(roads, hiddenTarget, QStringLiteral("POINT (67 3)"), EditSession::EndFix::Extend, 5, QStringLiteral("Extend"));
                check(!err.isEmpty(), QStringLiteral("fix Extend ignores a hidden layer"));
                edges->visible = true;
            } else
                check(false, QStringLiteral("fix: second line feature class created %1").arg(err));
            const QVector<int> atNode = edit.lineEndsAt(roads, QStringLiteral("POINT (45 20)"), 1e-6);
            check(atNode.size() == 2, QStringLiteral("pseudo node: two lines meet at (45,20) (%1)").arg(atNode.size()));
            const int liveBefore = roads->liveFeatureCount();
            roads->select(atNode, VectorLayer::SelectionMode::New);
            err = edit.mergeSelected();
            roads->shapeMetrics(a, &l, &ar);
            check(err.isEmpty() && roads->liveFeatureCount() == liveBefore - 1 && std::abs(l - 10) < 1e-9,
                  QStringLiteral("fix Merge joins the two lines (length %1) %2").arg(l).arg(err));
        }
    }

    // ---- 3. Safety helpers --------------------------------------------------------------------------
    check(enterprise::isReadOnlySource(QStringLiteral("PG:host='h' port=5432 dbname='protected_db' user='u'")) &&
              enterprise::isReadOnlySource(QStringLiteral("PG:dbname = protected_db")) &&
              enterprise::isReadOnlySource(QStringLiteral("PG:DBNAME=\"PROTECTED_DB\" tables=a.b")) &&
              enterprise::isReadOnlySource(QStringLiteral("PG:postgresql://u@h:5432/protected_db?sslmode=require")) &&
              enterprise::isReadOnlySource(QStringLiteral("C:/conn/protected_db.sde/roads")),
          QStringLiteral("read-only database found in every spelling (quotes, spaces, case, URI, connection file)"));
    check(!enterprise::isReadOnlySource(QStringLiteral("PG:host=h dbname=protected_db_copy")) &&
              !enterprise::isReadOnlySource(QStringLiteral("PG:host=h dbname=other")),
          QStringLiteral("other databases are not read-only (a restored copy can be edited)"));
    check(enterprise::databaseOfSource(QStringLiteral("PG:host=h dbname = 'my db' user=u")) == QLatin1String("my db"),
          QStringLiteral("database name with a space in quotes"));
    {
        const QString f = QDir(dir).filePath(QStringLiteral("report.csv"));
        QFile::remove(f);
        {
            QFile o(f);
            o.open(QIODevice::WriteOnly);
            o.write("old");
        }
        QString bak, err;
        const bool ok = safety::keepCopyBeforeOverwrite(f, &bak, &err);
        QFile b(bak);
        check(ok && b.open(QIODevice::ReadOnly) && b.readAll() == "old",
              QStringLiteral("a file about to be overwritten is copied to GEOX_overwrite_backups first (%1)").arg(bak));
    }

    // ---- 4. Auto Backup: keep only the newest verified copy of a File Geodatabase ----------------------
    {
        const QString gdb = QDir(dir).filePath(QStringLiteral("Auto.gdb"));
        QDir(gdb).removeRecursively();
        const QString bakDir = QDir(dir).filePath(QStringLiteral("GEOX_AutoBackups"));
        QDir(bakDir).removeRecursively();
        {
            GDALDriver *drv = GetGDALDriverManager()->GetDriverByName("OpenFileGDB");
            GDALDatasetUniquePtr ds(drv ? drv->Create(gdb.toUtf8().constData(), 0, 0, 0, GDT_Unknown, nullptr) : nullptr);
            if (ds) {
                OGRSpatialReference srs;
                srs.importFromEPSG(32633);
                OGRLayer *l = ds->CreateLayer("Parcels", &srs, wkbPolygon, nullptr);
                OGRFeatureUniquePtr f(OGRFeature::CreateFeature(l->GetLayerDefn()));
                OGRGeometry *g = nullptr;
                OGRGeometryFactory::createFromWkt("POLYGON((0 0,1 0,1 1,0 1,0 0))", &srs, &g);
                f->SetGeometryDirectly(g);
                l->CreateFeature(f.get());
            }
        }
        BackupScheduler::Job j;
        j.kind = BackupScheduler::Kind::FileGdb;
        j.source = gdb;
        j.name = QStringLiteral("Auto_auto");
        j.folder = bakDir;
        j.keep = 1;
        const BackupScheduler::Outcome first = BackupScheduler::execute(j, {});
        QThread::sleep(1); // a new time stamp
        const BackupScheduler::Outcome second = BackupScheduler::execute(j, {});
        const QStringList copies = QDir(bakDir).entryList({QStringLiteral("Auto_auto_*.gdb")}, QDir::Dirs);
        check(first.ok && second.ok && copies.size() == 1 && QFileInfo(second.item).fileName() == copies.value(0),
              QStringLiteral("Auto Backup keeps only the newest verified copy (%1 copies: %2) %3")
                  .arg(copies.size()).arg(copies.join(QStringLiteral(", ")), second.log.value(second.log.size() - 1)));
    }

    lines << QStringLiteral("log: ") + rlog.join(QStringLiteral(" · "));
    QFile out(logPath);
    if (out.open(QIODevice::WriteOnly | QIODevice::Text))
        out.write((lines.join(QLatin1Char('\n')) + QStringLiteral("\n%1 FAILURE(S)\n").arg(fails)).toUtf8());
    return fails;
}

} // namespace cartova
