// Headless end-to-end test of the edit engine: `cartova --selftest <output-dir>`.
// Creates a feature class in a working GeoPackage, draws features, saves, splits, merges,
// undoes, saves again and re-reads the data from disk to verify what was written.
#include "data/AttributeSource.h"
#include "data/Subtypes.h"
#include "data/VectorLayer.h"
#include "edit/EditSession.h"
#include "edit/Sketch.h"
#include "edit/Snapping.h"
#include "edit/Tracer.h"
#include "edit/VertexEditor.h"
#include "edit/Validator.h"
#include "edit/Expression.h"
#include "db/PgBackup.h"
#include "review/ReviewStore.h"
#include "symbology/CimImport.h"
#include "ui/panes/AttributeTablePane.h"
#include <QPushButton>
#include <QTableWidget>
#include <QTreeWidget>
#include "ui/panes/AttributesPane.h"
#include "gdb/GdbManager.h"
#include "gdb/WriteBack.h"
#include "gp/Environments.h"
#include <QJsonObject>
#include <QJsonArray>
#include <QJsonDocument>
#include "core/Crs.h"
#include "core/Bookmarks.h"
#include "gp/NativeTools.h"
#include <gdal_priv.h>
#include <ogrsf_frmts.h>
#include "ui/panes/ToolForm.h"
#include "core/ProjectFiles.h"
#include "core/Project.h"
#include "gp/GpTools.h"
#include "map/MapCanvas.h"
#include "map/MapDocument.h"

#include <QDateTime>
#include <QDir>
#include <QSettings>
#include <QVariant>
#include <QFont>
#include <QLineF>
#include <QFile>
#include <QTextStream>
#include <QUndoStack>

#include <gdal_priv.h>
#include <ogrsf_frmts.h>
#include <atomic>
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

int runSelfTest(const QString &dir)
{
    const ProtectedDbForTests protectedDb;
    QDir().mkpath(dir);
    QFile::remove(QDir(dir).filePath("SelfTest_edits.gpkg"));
    QFile logFile(QDir(dir).filePath("selftest.log"));
    logFile.open(QIODevice::WriteOnly | QIODevice::Text);
    QTextStream log(&logFile);
    int failures = 0;
    auto check = [&](bool ok, const QString &what) {
        log << (ok ? "PASS  " : "FAIL  ") << what << "\n";
        log.flush(); // a crash still leaves the log up to the last check
        if (!ok)
            ++failures;
    };

    MapDocument doc;
    doc.setCrs("EPSG:32636");
    QUndoStack undo;
    EditSession edit(&doc, &undo);
    edit.setWriteToSource(false); // tests never write into source data
    QObject::connect(&edit, &EditSession::message, [&log](const QString &m) { log << "      msg: " << m << "\n"; });
    edit.setWorkspace(dir, "SelfTest");

    // 1. New polygon feature class + two squares
    QString err = edit.createFeatureClass("Parcels", VectorLayer::EditGeometry::Polygon);
    check(err.isEmpty(), "create feature class: " + err);
    auto layer = std::dynamic_pointer_cast<VectorLayer>(doc.at(0));
    check(layer && layer->isEditable(), "layer added and editable");
    if (!layer) {
        log.flush();
        return 1;
    }
    const QVector<QPointF> a{{500000, 3300000}, {500100, 3300000}, {500100, 3300100}, {500000, 3300100}, {500000, 3300000}};
    const QVector<QPointF> b{{500100, 3300000}, {500200, 3300000}, {500200, 3300100}, {500100, 3300100}, {500100, 3300000}};
    edit.addFeature(layer, a, VectorLayer::EditGeometry::Polygon);
    edit.addFeature(layer, b, VectorLayer::EditGeometry::Polygon);
    check(layer->liveFeatureCount() == 2, "two features drawn");
    {
        double l0 = 0, a0 = 0;
        layer->shapeMetrics(0, &l0, &a0);
        check(layer->objectId(0) == 1 && layer->objectId(1) == 2 && layer->fid(0) < 0 &&
                  layer->computedValue(0, "OBJECTID").toLongLong() == 1 &&
                  qAbs(layer->computedValue(0, "Shape_Area").toDouble() - 10000) < 1e-6 &&
                  qAbs(layer->computedValue(0, "Shape_Length").toDouble() - 400) < 1e-6,
              QStringLiteral("new features get ObjectID 1, 2 and Shape_Area / Shape_Length at once (%1, %2, %3 m2, %4 m)")
                  .arg(layer->objectId(0)).arg(layer->objectId(1)).arg(a0).arg(l0));
    }
    check(edit.hasEdits(), "session has unsaved edits");

    // 2. Undo / redo
    undo.undo();
    check(layer->liveFeatureCount() == 1, "undo removes the last feature");
    undo.redo();
    check(layer->liveFeatureCount() == 2, "redo restores it");

    // 3. Save and re-read from disk
    err = edit.save();
    check(err.isEmpty(), "save edits: " + err);
    check(!edit.hasEdits(), "no pending edits after save");
    std::atomic_bool cancel{false};
    auto reread = [&](const QString &step, int expected) {
        VectorLayer::LoadResult r = VectorLayer::load(edit.workspacePath(), "Parcels", doc.crs(), cancel);
        check(r.layer && r.layer->featureCount() == expected,
              QStringLiteral("%1: %2 feature(s) on disk (expected %3)")
                  .arg(step)
                  .arg(r.layer ? r.layer->featureCount() : -1)
                  .arg(expected));
    };
    reread("after first save", 2);
    check(layer->fid(0) == 1 && layer->fid(1) == 2 && layer->nextObjectId() == 3,
          QStringLiteral("saved with the ObjectIDs shown while drawing (%1, %2); next is %3").arg(layer->fid(0)).arg(layer->fid(1)).arg(layer->nextObjectId()));

    // 4. Merge both squares into one
    layer->selectAll();
    err = edit.mergeSelected();
    check(err.isEmpty(), "merge: " + err);
    check(layer->liveFeatureCount() == 1, "one feature after merge");

    // 5. Split it with a vertical line through x = 500150 (Split cuts the selected features only, since 0.18.6)
    layer->selectAll(); // the merged feature only: Select All skips features deleted by the merge (0.19.0)
    check(layer->selectedCount() == 1, QStringLiteral("Select All skips deleted features (%1 selected)").arg(layer->selectedCount()));
    err = edit.splitWith({{500150, 3299900}, {500150, 3300200}});
    check(err.isEmpty(), "split: " + err);
    check(layer->liveFeatureCount() == 2, QStringLiteral("two features after split (%1)").arg(layer->liveFeatureCount()));

    // 5b. Reshape: grow one piece with a sketch that leaves and re-enters it (adds a bump on the south side)
    layer->select({0}, VectorLayer::SelectionMode::New);
    {
        const QRectF e0 = layer->featureExtent(0);
        const double midX = e0.center().x();
        err = edit.reshapeSelected({{midX - 20, e0.top() + 1}, {midX - 20, e0.top() - 30},
                                    {midX + 20, e0.top() - 30}, {midX + 20, e0.top() + 1}});
        check(err.isEmpty(), "reshape: " + err);
        check(layer->featureExtent(0).top() < e0.top() - 25, "reshape grew the polygon southwards");
        undo.undo();
        check(qFuzzyCompare(layer->featureExtent(0).top(), e0.top()), "undo reshape");
    }

    // 6. Move a feature, undo the move
    layer->select({0}, VectorLayer::SelectionMode::New);
    const QRectF before = layer->featureExtent(0);
    edit.moveSelected(QPointF(10, 0));
    check(qFuzzyCompare(layer->featureExtent(0).left(), before.left() + 10), "move by 10 m");
    undo.undo();
    check(qFuzzyCompare(layer->featureExtent(0).left(), before.left()), "undo move");

    // 7. Save merge + split, re-read
    err = edit.save();
    check(err.isEmpty(), "save merge/split: " + err);
    reread("after merge + split save", 2);

    // 8. Delete one, save, re-read
    layer->select({layer->featureCount() - 1}, VectorLayer::SelectionMode::New);
    edit.deleteSelected();
    err = edit.save();
    check(err.isEmpty(), "save delete: " + err);
    reread("after delete save", 1);

    // 9. Repair Geometry: a self-intersecting "bow-tie" polygon becomes valid
    {
        const QVector<QPointF> bowtie{{501000, 3301000}, {501100, 3301100}, {501100, 3301000}, {501000, 3301100}, {501000, 3301000}};
        edit.addFeature(layer, bowtie, VectorLayer::EditGeometry::Polygon);
        layer->select({layer->featureCount() - 1}, VectorLayer::SelectionMode::New);
        int repaired = 0;
        err = edit.repairGeometry(&repaired);
        check(err.isEmpty() && repaired == 1, QStringLiteral("repair bow-tie (%1 repaired) %2").arg(repaired).arg(err));
        err = edit.save();
        check(err.isEmpty(), "save repaired geometry: " + err);
        std::atomic_bool c{false};
        gp::Result chk = gp::checkGeometry(edit.workspacePath(), "Parcels", c, {});
        check(chk.ok && chk.fids.isEmpty(), QStringLiteral("check geometry after repair: %1 problem(s)").arg(chk.fids.size()));
    }

    // 9b. Trace along an existing polygon edge (closed ring: shorter way round)
    {
        // A 100 x 100 square at (502000, 3302000)
        const QVector<QPointF> sq{{502000, 3302000}, {502100, 3302000}, {502100, 3302100}, {502000, 3302100}, {502000, 3302000}};
        edit.addFeature(layer, sq, VectorLayer::EditGeometry::Polygon);
        Tracer tracer(&doc);
        tracer.setEnabled(true);
        const bool started = tracer.begin(QPointF(502050, 3302001), 5); // bottom edge, middle
        tracer.update(QPointF(502099, 3302050));                        // right edge, middle
        const QVector<QPointF> path = tracer.path();
        // Expected: start (502050,3302000) -> corner (502100,3302000) -> end (502100,3302050)
        check(started && path.size() == 3 && path[1] == QPointF(502100, 3302000),
              QStringLiteral("trace around a corner: %1 vertices").arg(path.size()));
        // A trace follows the pointer's route (0.18.x), so the shorter-way check starts a new trace.
        tracer.cancel();
        tracer.begin(QPointF(502050, 3302001), 5);
        tracer.update(QPointF(501999, 3302050)); // left edge: shorter via the bottom-left corner
        const QVector<QPointF> path2 = tracer.path();
        check(path2.size() == 3 && path2[1] == QPointF(502000, 3302000),
              QStringLiteral("trace takes the shorter way round (%1 vertices)").arg(path2.size()));
        // Across features: a second square overlapping the first; the trace turns at the crossing.
        const QVector<QPointF> sq2{{502050, 3302040}, {502150, 3302040}, {502150, 3302140}, {502050, 3302140}, {502050, 3302040}};
        edit.addFeature(layer, sq2, VectorLayer::EditGeometry::Polygon);
        Tracer t2(&doc);
        t2.setEnabled(true);
        const bool s2 = t2.begin(QPointF(502100, 3302010), 5);   // right edge of the first square
        t2.update(QPointF(502149, 3302090));                     // right edge of the second square
        const QVector<QPointF> p3 = t2.path();
        bool viaCrossing = false;
        for (const QPointF &q : p3)
            viaCrossing = viaCrossing || (std::abs(q.x() - 502100) < 1e-6 && std::abs(q.y() - 3302040) < 1e-6);
        check(s2 && viaCrossing && std::abs(p3.last().x() - 502150) < 1e-6,
              QStringLiteral("trace continues onto another feature at a crossing (%1 vertices)").arg(p3.size()));
    }

    // 10b. Road network checks on a synthetic network with known problems
    {
        err = edit.createFeatureClass("Roads", VectorLayer::EditGeometry::Line);
        check(err.isEmpty(), "create Roads: " + err);
        auto roads = std::dynamic_pointer_cast<VectorLayer>(doc.at(0));
        auto addLine = [&](QVector<QPointF> v) { edit.addFeature(roads, v, VectorLayer::EditGeometry::Line); };
        addLine({{600000, 3400000}, {600100, 3400000}});                 // A: main road
        addLine({{600100, 3400000}, {600200, 3400000}});                 // B: connected to A
        addLine({{600150, 3400003}, {600150, 3400100}});                 // C: undershoot (3 m gap to B)
        addLine({{600050, 3399990}, {600050, 3400004}});                 // D: overshoot across A (4 m past)
        addLine({{600100, 3400000}, {600200, 3400000}});                 // E: duplicate of B
        addLine({{601000, 3401000}, {601050, 3401000}});                 // F: disconnected island
        err = edit.save();
        check(err.isEmpty(), "save Roads: " + err);
        std::atomic_bool c{false};
        const QString issuesOut = QDir(dir).filePath("network.gpkg");
        QFile::remove(issuesOut);
        gp::Result rn = gp::checkRoadNetwork(edit.workspacePath(), "Roads", 0.01, 5.0, issuesOut, c, {});
        const QString all = rn.messages.join(" | ");
        log << "INFO  " << all << "\n";
        check(rn.ok && all.contains("Undershoot: 1"), "undershoot found");
        check(all.contains("Overshoot"), "overshoot found");
        check(all.contains("Duplicate: 1"), "duplicate found");
        check(all.contains("Disconnected: 2"), "disconnected parts found (the island and the undershooting road)");
    }

    // 10c. Geodesic measurement
    {
        const double eq = gp::geodesicLength({{0, 0}, {1, 0}}, "EPSG:4326"); // 1° along the equator
        check(std::abs(eq - 111319.49) < 1.0, QStringLiteral("1 degree at the equator = %1 m").arg(eq, 0, 'f', 2));
        // 100 m × 100 m square in UTM 36N: ~10,000 m² (UTM scale factor makes it slightly larger on the ellipsoid)
        const double sqArea = gp::geodesicArea({{500000, 3300000}, {500100, 3300000}, {500100, 3300100}, {500000, 3300100}},
                                          "EPSG:32636");
        check(std::abs(sqArea - 10000) / 10000 < 0.005, QStringLiteral("UTM square area = %1 m²").arg(sqArea, 0, 'f', 1));
    }

    // 10d. Pro gallery tools on a line layer
    {
        err = edit.createFeatureClass("Lines", VectorLayer::EditGeometry::Line);
        auto ln = std::dynamic_pointer_cast<VectorLayer>(doc.at(0));
        auto sel1 = [&](int i) {
            for (const MapLayerPtr &l : doc.layers())
                if (auto v = std::dynamic_pointer_cast<VectorLayer>(l))
                    v->clearSelection();
            ln->select({i}, VectorLayer::SelectionMode::New);
        };
        edit.addFeature(ln, {{700000, 3500000}, {700100, 3500000}}, VectorLayer::EditGeometry::Line); // 0
        edit.addFeature(ln, {{700050, 3499950}, {700050, 3500050}}, VectorLayer::EditGeometry::Line); // 1 crosses 0
        sel1(0);
        check(edit.divideSelected(4).isEmpty() && ln->liveFeatureCount() == 5, "Divide into 4 parts");
        undo.undo();
        ln->select({0, 1}, VectorLayer::SelectionMode::New);
        {
            const QString pe = edit.planarizeSelected();
            check(pe.isEmpty() && ln->liveFeatureCount() == 4, QStringLiteral("Planarize -> %1 lines %2").arg(ln->liveFeatureCount()).arg(pe));
        }
        undo.undo();
        sel1(0);
        check(edit.copyParallelSelected(10, true).isEmpty() && ln->liveFeatureCount() == 4, "Copy Parallel both sides");
        undo.undo();
        check(edit.offsetSelected(5).isEmpty() && qFuzzyCompare(ln->featureExtent(0).top(), 3500005.0), "Offset 5 m left");
        undo.undo();
        check(edit.arraySelected(2, 3, 0, 20).isEmpty() && ln->liveFeatureCount() == 7, "Array 2x3");
        undo.undo();
        check(edit.mirrorSelected({700000, 3500100}, {700100, 3500100}).isEmpty() &&
                  ln->liveFeatureCount() == 3 && qFuzzyCompare(ln->featureExtent(ln->featureCount() - 1).top(), 3500200.0), "Mirror across y=3500100");
        undo.undo();
        check(edit.moveSelectedTo({0, 0}).isEmpty() && qFuzzyCompare(ln->featureExtent(0).center().x() + 1, 1.0), "Move To origin");
        undo.undo();
        check(edit.continueSelected({{700100, 3500000}, {700150, 3500030}}).isEmpty() &&
                  qFuzzyCompare(ln->featureExtent(0).right(), 700150.0), "Continue Feature");
        undo.undo();
        // Extend line 0's end to a vertical target at x=700200 (line 2 added below).
        edit.addFeature(ln, {{700200, 3499900}, {700200, 3500100}}, VectorLayer::EditGeometry::Line);
        sel1(0);
        check(edit.extendTrimSelectedTo({700201, 3500000}).isEmpty() && qFuzzyCompare(ln->featureExtent(0).right(), 700200.0),
              QStringLiteral("Extend to target (right = %1)").arg(ln->featureExtent(0).right(), 0, 'f', 2));
        undo.undo();
        sel1(0);
        check(edit.clipSelected({{700040, 3499990}, {700060, 3499990}, {700060, 3500010}, {700040, 3500010}}, true).isEmpty(),
              "Clip (discard inside)");
        check(edit.explodeSelected().isEmpty() && ln->liveFeatureCount() == 4, QStringLiteral("Explode clipped multipart -> %1").arg(ln->liveFeatureCount()));
        check(edit.addGeodetic(ln, {700000, 3500000}, {800000, 3600000}).isEmpty(), "Construct Geodetic");
        err = edit.save();
        check(err.isEmpty(), "save gallery edits: " + err);
    }

    // 11. Analysis tools on the test layer
    {
        std::atomic_bool c{false};
        const QString out = QDir(dir).filePath("analysis.gpkg");
        QFile::remove(out);
        gp::Result buf = gp::buffer(edit.workspacePath(), "Parcels", out, 5.0, c, {});
        check(buf.ok, "buffer: " + buf.messages.join(" | "));
        gp::Result d = gp::dissolve(edit.workspacePath(), "Parcels", QString(), out, c, {});
        check(d.ok, "dissolve: " + d.messages.join(" | "));
        gp::Result cl = gp::overlay(gp::Overlay::Clip, edit.workspacePath(), "Parcels", out, buf.outputLayer, out, c, {});
        check(cl.ok, "clip: " + cl.messages.join(" | "));
    }

    // File Geodatabase management (CR2 P2): create, feature dataset, domains, fields, rename, delete.
    {
        const QString g = QDir(dir).filePath("Managed.gdb");
        QDir(g).removeRecursively();
        check(gdb::createFileGdb(g).isEmpty(), "create File Geodatabase");
        check(gdb::createCodedDomain(g, "ROAD_TYPE_DOMAIN", "Road types", "Integer",
                                     {{"1", "Primary Road"}, {"2", "Secondary Road"}, {"3", "Local Road"}, {"4", "Service Road"}})
                  .isEmpty(),
              "create coded value domain");
        check(gdb::createRangeDomain(g, "ROAD_WIDTH_DOMAIN", "Road width", "Real", 2.0, 50.0).isEmpty(), "create range domain");
        gdb::FieldSpec type{"ROAD_TYPE", "Road Type", "Integer"};
        type.domain = "ROAD_TYPE_DOMAIN";
        gdb::FieldSpec width{"ROAD_WIDTH", "Road Width", "Real"};
        width.domain = "ROAD_WIDTH_DOMAIN";
        QString e = gdb::createFeatureClass(g, "Roads", "Polyline", "EPSG:32633", "Transportation", {type, width}, "Roads");
        check(e.isEmpty(), "create feature class Roads in feature dataset Transportation: " + e);
        e = gdb::createFeatureClass(g, "Road_Intersections", "Point", "EPSG:32633", "Transportation", {});
        check(e.isEmpty(), "second class in the same feature dataset: " + e);
        e = gdb::createFeatureClass(g, "Wrong_CRS", "Point", "EPSG:4326", "Transportation", {});
        check(!e.isEmpty(), "a class with another CRS is refused in the feature dataset: " + e.left(70));
        check(gdb::createTable(g, "Inspection_Records", {gdb::FieldSpec{"INSPECTOR", "Inspector", "String", 50}}).isEmpty(),
              "create table");
        const auto items = gdb::contents(g);
        int inFd = 0, fds = 0, tables = 0;
        for (const auto &it : items) {
            fds += it.kind == "FeatureDataset";
            tables += it.kind == "Table";
            inFd += it.dataset == "Transportation";
        }
        check(fds == 1 && inFd == 2 && tables == 1,
              QStringLiteral("catalog: %1 feature dataset, %2 classes inside, %3 table").arg(fds).arg(inFd).arg(tables));
        // Domains really stored: reopen and read them back.
        QString de;
        if (auto src = AttributeSource::open(g, "Roads", &de)) {
            const DomainInfo d = src->domain("ROAD_TYPE_DOMAIN");
            bool fieldHasDomain = false;
            for (const auto &f : src->fields())
                if (f.name == "ROAD_TYPE")
                    fieldHasDomain = f.domain == "ROAD_TYPE_DOMAIN";
            check(d.codes.size() == 4 && d.codes.value(2).second == "Local Road" && fieldHasDomain,
                  "coded domain round trip (4 codes, field assigned)");
            const DomainInfo r = src->domain("ROAD_WIDTH_DOMAIN");
            check(r.type.contains("Range") && r.minValue.toDouble() == 2.0 && r.maxValue.toDouble() == 50.0,
                  QStringLiteral("range domain round trip (%1..%2)").arg(r.minValue, r.maxValue));
        } else {
            check(false, "reopen Roads: " + de);
        }
        // Validator against the real stored domains and field definitions.
        if (auto vs = AttributeSource::open(g, "Roads", &de)) {
            FieldInfo rt, rw;
            for (const auto &f : vs->fields()) {
                if (f.name == "ROAD_TYPE")
                    rt = f;
                if (f.name == "ROAD_WIDTH")
                    rw = f;
            }
            check(validateValue(*vs, rt, 3).isEmpty() && !validateValue(*vs, rt, 7).isEmpty() &&
                      !validateValue(*vs, rt, "abc").isEmpty(),
                  "validator: coded domain accepts 3, rejects 7 and text");
            check(validateValue(*vs, rw, 10.5).isEmpty() && !validateValue(*vs, rw, 60).isEmpty() &&
                      !validateValue(*vs, rw, 1.0).isEmpty(),
                  "validator: range 2..50 accepts 10.5, rejects 60 and 1");
            FieldInfo s50{"INSPECTOR", {}, "String", 5, 0, false};
            check(!validateValue(s50, nullptr, "ABCDEFG").isEmpty() && !validateValue(s50, nullptr, QVariant()).isEmpty() &&
                      validateValue(s50, nullptr, "ABC").isEmpty(),
                  "validator: length 5 and NOT NULL enforced");
        }
        check(gdb::addField(g, "Roads", gdb::FieldSpec{"NAME_AR", "Arabic Name", "String", 100}).isEmpty(), "add field");
        gdb::FieldSpec alt{"STREET_NAME", "Street name (Arabic)", "String", 100};
        check(gdb::alterField(g, "Roads", "NAME_AR", alt).isEmpty(), "rename field + change alias");
        check(gdb::deleteField(g, "Roads", "STREET_NAME").isEmpty(), "delete field");
        {
            // Move a feature class into a feature dataset and back to the root.
            QString me = gdb::createFeatureClass(g, "Survey_Points", "Point", "EPSG:32633", {}, {});
            if (me.isEmpty()) {
                GDALDatasetUniquePtr ws(GDALDataset::Open(g.toUtf8().constData(), GDAL_OF_VECTOR | GDAL_OF_UPDATE));
                if (OGRLayer *sl = ws ? ws->GetLayerByName("Survey_Points") : nullptr)
                    for (int k = 0; k < 3; ++k) {
                        OGRFeatureUniquePtr f(OGRFeature::CreateFeature(sl->GetLayerDefn()));
                        OGRPoint pt(205000 + k, 385000 + k);
                        f->SetGeometry(&pt);
                        sl->CreateFeature(f.get());
                    }
            }
            QStringList mlog;
            QString mb;
            const bool moved = gdb::moveToFeatureDataset(g, "Survey_Points", "Transportation", &mlog, &mb);
            auto where = [&](const QString &n) {
                for (const auto &it : gdb::contents(g))
                    if (it.name == n)
                        return QStringLiteral("%1:%2").arg(it.dataset).arg(it.count);
                return QStringLiteral("missing");
            };
            const QString after1 = where("Survey_Points");
            const bool back = gdb::moveToFeatureDataset(g, "Survey_Points", {}, &mlog);
            const QString after2 = where("Survey_Points");
            check(me.isEmpty() && moved && after1 == "Transportation:3" && back && after2 == ":3" && QFileInfo::exists(mb),
                  QStringLiteral("move feature class into a feature dataset and back (%1, %2), backup first").arg(after1, after2) +
                      (moved && back ? QString() : QStringLiteral(" - ") + mlog.join(" | ")));
            QDir(mb).removeRecursively();
            gdb::deleteLayer(g, "Survey_Points");
        }
        e = gdb::renameLayer(g, "Road_Intersections", "Intersections");
        check(e.isEmpty(), "rename feature class: " + e);
        check(gdb::deleteLayer(g, "Intersections").isEmpty(), "delete feature class");
        bool gone = true;
        for (const auto &it : gdb::contents(g))
            gone = gone && it.name != "Intersections" && it.name != "Road_Intersections";
        check(gone, "deleted class no longer listed");

    }

    // Backup & Restore (CR2 P4): File Geodatabase with manifest, restore to a new location.
    {
        const QString g = QDir(dir).filePath("Managed.gdb");
        const QString bk = QDir(dir).filePath("Backups/Managed_bk.gdb");
        const QString rs = QDir(dir).filePath("Restored/Managed_restored.gdb");
        QDir(QDir(dir).filePath("Backups")).removeRecursively();
        QDir(QDir(dir).filePath("Restored")).removeRecursively();
        QStringList log;
        const bool okB = QFileInfo::exists(g) && gdb::backupTo(g, bk, &log);
        check(okB && QFile::exists(bk + ".manifest.json") && QFile::exists(bk + ".log"),
              "FGDB backup verified, manifest + log written: " + log.value(log.size() - 1));
        QStringList log2;
        check(!gdb::backupTo(g, bk, &log2), "backup refuses to overwrite an existing target");
        QString pe;
        const QStringList prev = gdb::previewBackup(bk, &pe);
        check(prev.size() > 2 && prev.join(' ').contains("Roads"), QStringLiteral("backup preview lists %1 lines").arg(prev.size()));
        QStringList log3;
        const bool okR = gdb::restoreTo(bk, rs, &log3);
        QString de;
        auto rsrc = okR ? AttributeSource::open(rs, "Roads", &de) : nullptr;
        const QStringList doms = rsrc ? rsrc->domainNames() : QStringList();
        check(okR && doms.contains("ROAD_TYPE_DOMAIN"), "restore to a new location verified; domains preserved: " +
                                                             log3.value(log3.size() - 1));
        QStringList log4;
        check(!gdb::restoreTo(bk, rs, &log4), "restore refuses an existing target (never overwrites)");
    }

    // Catalog copy (CR2 P5): a class into another geodatabase and into a feature dataset (projected).
    {
        const QString g = QDir(dir).filePath("Managed.gdb");
        const QString t = QDir(dir).filePath("CopyTarget.gdb");
        QDir(t).removeRecursively();
        gdb::createFileGdb(t);
        // Put two features into Roads so the count check means something.
        if (GDALDatasetUniquePtr ds{GDALDataset::Open(g.toUtf8().constData(), GDAL_OF_VECTOR | GDAL_OF_UPDATE)})
            if (OGRLayer *l = ds->GetLayerByName("Roads"); l && l->GetFeatureCount() == 0)
                for (int i = 0; i < 2; ++i) {
                    OGRFeatureUniquePtr f(OGRFeature::CreateFeature(l->GetLayerDefn()));
                    OGRLineString ls;
                    ls.addPoint(200000 + i * 10, 400000);
                    ls.addPoint(200000 + i * 10, 400100);
                    f->SetGeometry(&ls);
                    f->SetField("ROAD_TYPE", 1 + i);
                    l->CreateFeature(f.get());
                }
        QStringList log;
        const bool c1 = gdb::copyLayer(g, "Roads", t, QString(), "Roads_Copy", &log);
        QString de;
        auto csrc = c1 ? AttributeSource::open(t, "Roads_Copy", &de) : nullptr;
        bool domainKept = false;
        if (csrc)
            for (const FieldInfo &f : csrc->fields())
                if (f.name == "ROAD_TYPE" && f.domain == "ROAD_TYPE_DOMAIN")
                    domainKept = true;
        check(c1 && domainKept, "catalog copy: class copied, verified, domain kept on its field: " + log.value(log.size() - 1));
        gdb::createFeatureClass(t, "Anchor", "Point", "EPSG:4326", "WGS", {});
        QStringList log2;
        const bool c2 = gdb::copyLayer(g, "Roads", t, "WGS", "Roads_WGS", &log2);
        check(c2 && log2.join(' ').contains("Projected"), "catalog copy into a feature dataset projects to its coordinate system");
        QStringList log3;
        check(!gdb::copyLayer(g, "Roads", t, QString(), "Roads_Copy", &log3), "catalog copy never overwrites an existing class");
        check(gdb::uniqueName(t, "Roads_Copy") == "Roads_Copy_1", "free output name suggested: " + gdb::uniqueName(t, "Roads_Copy"));
    }

    // Group layers (CR2 P5)
    {
        struct Dummy : MapLayer {
            Kind kind() const override { return Kind::Vector; }
            void render(QPainter &, const RenderContext &) override {}
            QString details() const override { return {}; }
        };
        MapDocument gd;
        for (const char *n : {"A", "B", "C", "D", "E"}) {
            auto l = std::make_shared<Dummy>();
            l->name = n;
            gd.insertLayer(gd.count(), l);
        }
        auto order = [&] {
            QString o;
            for (const MapLayerPtr &l : gd.layers())
                o += l->name + (l->group.isEmpty() ? QString() : "[" + l->group + "]") + " ";
            return o.trimmed();
        };
        const QString g = gd.groupLayers({1, 3}, "Roads");
        check(g == "Roads" && order() == "A B[Roads] D[Roads] C E", "group: members become contiguous: " + order());
        gd.moveLayer(4, 2); // E between B and D -> joins
        check(order() == "A B[Roads] E[Roads] D[Roads] C", "group: a layer dropped inside a group joins it: " + order());
        gd.moveLayer(2, 4); // E out to the bottom -> leaves
        check(order() == "A B[Roads] D[Roads] C E", "group: a member moved out leaves it: " + order());
        gd.moveGroup("Roads", 5);
        check(order() == "A C E B[Roads] D[Roads]", "group: the whole group moves together: " + order());
        gd.setGroupVisible("Roads", false);
        check(!gd.at(3)->drawn() && gd.at(3)->visible && gd.at(0)->drawn(), "group: turning the group off hides its members only");
        gd.moveIntoGroup(0, "Roads");
        check(order() == "C E A[Roads] B[Roads] D[Roads]" && !gd.at(2)->drawn(), "group: drop onto a group puts the layer at its top: " + order());
        gd.ungroup("Roads");
        check(gd.groups().isEmpty() && gd.at(2)->drawn(), "group: ungroup keeps the layers, visible again");
    }

    // Data Reviewer (CR2 P6): synthetic data with known errors.
    {
        const QString gp = QDir(dir).filePath("review_test.gpkg");
        QFile::remove(gp);
        {
            GDALDriver *drv = GetGDALDriverManager()->GetDriverByName("GPKG");
            GDALDatasetUniquePtr ds(drv->Create(gp.toUtf8().constData(), 0, 0, 0, GDT_Unknown, nullptr));
            OGRSpatialReference srs;
            srs.importFromEPSG(32633);
            OGRLayer *poly = ds->CreateLayer("parcels", &srs, wkbPolygon, nullptr);
            OGRFieldDefn nm("NAME", OFTString);
            poly->CreateField(&nm);
            // 2x2 squares of 10 m with a 1x1 m gap in the middle of their shared corner, plus one overlap.
            const char *polys[] = {"POLYGON((0 0,10 0,10 9.5,9.5 9.5,9.5 10,0 10,0 0))",
                                   "POLYGON((10 0,20 0,20 10,10.5 10,10.5 9.5,10 9.5,10 0))",
                                   "POLYGON((0 10,9.5 10,9.5 10.5,10 10.5,10 20,0 20,0 10))",
                                   "POLYGON((10.5 10,20 10,20 20,10 20,10 10.5,10.5 10.5,10.5 10))",
                                   "POLYGON((18 18,25 18,25 25,18 25,18 18))",   // overlaps the 4th by 4 m2
                                   "POLYGON((30 30,31 30,31 31,30 31,30 30))",   // small (1 m2)
                                   "POLYGON((30 30,31 30,31 31,30 31,30 30))"};  // duplicate of the previous
            for (int i = 0; i < 7; ++i) {
                OGRFeatureUniquePtr f(OGRFeature::CreateFeature(poly->GetLayerDefn()));
                OGRGeometry *g = nullptr;
                OGRGeometryFactory::createFromWkt(polys[i], &srs, &g);
                f->SetGeometryDirectly(g);
                if (i != 2)
                    f->SetField("NAME", "p");
                poly->CreateFeature(f.get());
            }
            OGRLayer *lines = ds->CreateLayer("roads", &srs, wkbLineString, nullptr);
            const char *ls[] = {"LINESTRING(0 0,100 0)", "LINESTRING(100 0,100 100)", "LINESTRING(50 0,50 40)",
                                "LINESTRING(200 0,250 0)"}; // free ends: (0,0), (100,100), (50,40), both ends of the 4th = 5
            for (const char *w : ls) {
                OGRFeatureUniquePtr f(OGRFeature::CreateFeature(lines->GetLayerDefn()));
                OGRGeometry *g = nullptr;
                OGRGeometryFactory::createFromWkt(w, &srs, &g);
                f->SetGeometryDirectly(g);
                lines->CreateFeature(f.get());
            }
        }
        auto mk = [&](const QString &id, review::RuleType t, const QString &layer, double value = 0) {
            review::Rule r;
            r.id = id;
            r.name = id;
            r.type = t;
            r.layerName = layer;
            r.source = gp;
            r.sourceLayer = layer;
            r.value = value;
            return r;
        };
        QVector<review::Rule> rules{mk("overlap", review::RuleType::Overlap, "parcels", 0.01),
                                    mk("gaps", review::RuleType::Gaps, "parcels", 0.01),
                                    mk("small", review::RuleType::SmallFeature, "parcels", 2),
                                    mk("dup", review::RuleType::DuplicateGeometry, "parcels"),
                                    mk("dangles", review::RuleType::Dangles, "roads", 0.001),
                                    mk("required", review::RuleType::RequiredField, "parcels"),
                                    mk("near", review::RuleType::WithinDistance, "roads", 60)};
        rules[5].field = "NAME";
        rules[6].otherSource = gp;
        rules[6].otherLayer = "parcels";
        rules[6].otherName = "parcels";
        QStringList rlog;
        review::RunOptions ro;
        ro.mapCrs = "EPSG:32633";
        const QVector<review::Finding> fs = review::run(rules, ro, &rlog);
        auto count = [&](const QString &rule) {
            return int(std::count_if(fs.begin(), fs.end(), [&](const review::Finding &f) { return f.ruleId == rule; }));
        };
        check(count("overlap") == 2, QStringLiteral("reviewer: 2 overlaps (corner + the duplicate pair) (%1)").arg(count("overlap")));
        check(count("gaps") == 1, QStringLiteral("reviewer: the 1 m2 gap found (%1)").arg(count("gaps")));
        check(count("small") == 2, QStringLiteral("reviewer: small polygons (%1)").arg(count("small")));
        check(count("dup") == 1, QStringLiteral("reviewer: duplicate geometry (%1)").arg(count("dup")));
        check(count("dangles") == 5, QStringLiteral("reviewer: dangles = 5 (%1): %2").arg(count("dangles")).arg(rlog.join("; ")));
        check(count("required") == 1, QStringLiteral("reviewer: required NAME empty (%1)").arg(count("required")));
        check(count("near") == 2, QStringLiteral("reviewer: roads within 60 m of parcels (%1)").arg(count("near")));

        // Store: run, workflow, exception carry-over, comparison, reports.
        const QString storePath = QDir(dir).filePath("review_store.gpkg");
        QFile::remove(storePath);
        QString se;
        auto store = review::ReviewStore::open(storePath, &se);
        check(store && store->saveRules(rules).isEmpty() && store->rules().size() == rules.size(), "reviewer store: rules saved " + se);
        if (store) {
            const qint64 run1 = store->addRun(fs, QDateTime::currentDateTime(), rules.size(), "alice", &se);
            const QVector<review::Result> r1 = store->results(run1);
            check(run1 > 0 && r1.size() == fs.size(), QStringLiteral("reviewer store: run %1 with %2 results").arg(run1).arg(r1.size()));
            const qint64 a = r1.value(0).id, b = r1.value(1).id;
            check(store->setStatus({a}, "Resolved", "fixed geometry", "alice").isEmpty(), "workflow: Open -> Resolved");
            check(!store->setStatus({a}, "Verified", {}, "alice").isEmpty(), "workflow: the resolver cannot verify their own fix");
            check(store->setStatus({a}, "Verified", {}, "bob").isEmpty(), "workflow: another user verifies");
            check(!store->setStatus({b}, "Verified", {}, "bob").isEmpty(), "workflow: Open -> Verified is refused");
            check(store->setStatus({b}, "Exception", "accepted", "alice").isEmpty(), "workflow: mark as exception");
            {
                // Workflow v2: assign → correction → recheck → resolved → verified, rejected, critical, reopen, versions.
                const QVector<review::Result> rs = store->results(run1);
                QList<qint64> free;
                for (const review::Result &x : rs)
                    if (x.status == "Open")
                        free << x.id;
                if (free.size() >= 3) {
                    const qint64 c = free[0], d = free[1], e = free[2];
                    check(!store->setStatus({c}, "Assigned", {}, "alice").isEmpty() &&
                              store->setStatus({c}, "Assigned", {}, "alice", "omar").isEmpty() &&
                              store->setStatus({c}, "In Correction", {}, "omar").isEmpty() &&
                              !store->setStatus({c}, "Verified", {}, "bob").isEmpty() &&
                              store->setStatus({c}, "Ready for Recheck", {}, "omar").isEmpty() &&
                              store->setStatus({c}, "Resolved", {}, "alice").isEmpty() &&
                              store->setStatus({c}, "Verified", {}, "bob").isEmpty(),
                          "reviewer v2: Assigned (needs a user) -> In Correction -> Ready for Recheck -> Resolved -> Verified");
                    check(review::checkTransition("Open", "Rejected", "a", "b", 1, {}).contains("Critical") &&
                              review::checkTransition("Open", "Rejected", "a", "b", 1, "duplicate survey point").isEmpty() &&
                              review::checkTransition("Open", "Exception", "a", "b", 1, {}).contains("Critical"),
                          "reviewer v2: a critical error is closed only with a documented reason");
                    check(store->setStatus({d}, "Rejected", "false positive", "alice").isEmpty() &&
                              !store->setStatus({d}, "Open", {}, "alice").isEmpty() &&
                              store->setStatus({d}, "Open", "rule was wrong", "alice").isEmpty(),
                          "reviewer v2: Rejected; reopening needs a reason");
                    review::Result rc, rd;
                    for (const review::Result &x : store->results(run1)) {
                        if (x.id == c) rc = x;
                        if (x.id == d) rd = x;
                    }
                    check(rc.assignee == "omar" && rc.history.contains("Assigned") && rc.history.contains("Ready for Recheck") &&
                              rd.history.contains("(Reopened)") && rd.assignee.isEmpty() && rc.finding.ruleVersion == 1,
                          "reviewer v2: assignee, history (every change) and rule version are stored");
                    Q_UNUSED(e);
                }
                QVector<review::Rule> rr = store->rules();
                if (!rr.isEmpty()) {
                    store->saveRules(rr);
                    const int same = store->rules()[0].version;
                    rr[0].value += 1;
                    store->saveRules(rr);
                    check(same == 1 && store->rules()[0].version == 2, "reviewer v2: an edited rule gets a new version, an unchanged one keeps it");
                }
            }
            const QVector<review::Result> after = store->results(run1);
            QString hist;
            for (const review::Result &r : after)
                if (r.id == a)
                    hist = r.history;
            check(hist.contains("Open → Resolved") && hist.contains("Resolved → Verified") && hist.contains("bob"),
                  "workflow: history records every change with the user");
            // Second run without the duplicate rule: the exception carries over, comparison counts fixed ones.
            QVector<review::Rule> rules2 = rules;
            rules2.removeAt(3);
            const QVector<review::Finding> fs2 = review::run(rules2, ro, &rlog);
            const qint64 run2 = store->addRun(fs2, QDateTime::currentDateTime(), rules2.size(), "alice", &se);
            int carried = 0;
            for (const review::Result &r : store->results(run2))
                carried += r.status == "Exception" ? 1 : 0;
            check(carried == 1, QStringLiteral("exception carried to the next run (%1)").arg(carried));
            const review::Comparison cmp = store->compare(run1, run2);
            check(cmp.fixedCount == 1 && cmp.newCount == 0 && cmp.remainingCount == fs2.size(),
                  QStringLiteral("run comparison: %1 fixed, %2 new, %3 remaining").arg(cmp.fixedCount).arg(cmp.newCount).arg(cmp.remainingCount));
            const QString xlsx = QDir(dir).filePath("review_report.xlsx"), pdf = QDir(dir).filePath("review_report.pdf");
            const QString e1 = store->exportReport(run2, xlsx), e2 = store->exportReport(run2, pdf);
            check(e1.isEmpty() && e2.isEmpty() && QFileInfo(xlsx).size() > 0 && QFileInfo(pdf).size() > 0,
                  "reports: Excel and PDF written " + e1 + e2);
        }

    }

    // Import ArcGIS Pro symbology (.lyrx / .aprx): the user's own Pro files, read only.
    {
        const QString lyrx = QStringLiteral("E:/MyjopGIS/Freelance/MyFristproject/233.lyrx");
        const QString aprx = QStringLiteral("E:/MyjopGIS/Freelance/MyFristproject/MyFristproject.aprx");
        if (QFile::exists(lyrx)) {
            QString ce;
            const QVector<cim::Renderer> rs = cim::readLyrx(lyrx, &ce);
            check(rs.size() == 1 && rs[0].type == "unique" && rs[0].field == "SymbolID" && rs[0].classes.size() >= 2,
                  QStringLiteral("lyrx: %1 layer(s), %2 on %3, %4 classes %5").arg(rs.size()).arg(rs.value(0).type, rs.value(0).field)
                      .arg(rs.value(0).classes.size()).arg(ce));
            // A polygon layer with SymbolID 0, 1, 2.
            const QString gp = QDir(dir).filePath("cim_test.gpkg");
            QFile::remove(gp);
            {
                GDALDatasetUniquePtr ds(GetGDALDriverManager()->GetDriverByName("GPKG")->Create(gp.toUtf8().constData(), 0, 0, 0, GDT_Unknown, nullptr));
                OGRSpatialReference srs;
                srs.importFromEPSG(32633);
                OGRLayer *l = ds->CreateLayer("polys", &srs, wkbPolygon, nullptr);
                OGRFieldDefn fd("SymbolID", OFTInteger);
                l->CreateField(&fd);
                for (int i = 0; i < 3; ++i) {
                    OGRFeatureUniquePtr f(OGRFeature::CreateFeature(l->GetLayerDefn()));
                    OGRGeometry *g = nullptr;
                    const QByteArray w = QStringLiteral("POLYGON((%1 0,%2 0,%2 1,%1 1,%1 0))").arg(i * 2).arg(i * 2 + 1).toUtf8();
                    OGRGeometryFactory::createFromWkt(w.constData(), &srs, &g);
                    f->SetGeometryDirectly(g);
                    f->SetField("SymbolID", i);
                    l->CreateFeature(f.get());
                }
            }
            std::atomic_bool no{false};
            if (auto pl = VectorLayer::load(gp, "polys", "EPSG:32633", no).layer; pl && !rs.isEmpty()) {
                bool ok = false;
                const QString msg = cim::apply(rs[0], *pl, &ok);
                const auto cls = pl->classes();
                auto byVal = [&](int v) {
                    for (const auto &c : cls)
                        if (c.value.toInt() == v)
                            return c;
                    return VectorLayer::SymbolClass{};
                };
                check(ok && byVal(0).color == QColor(211, 210, 250) && byVal(0).fillAlpha == 255,
                      "lyrx applied: class 0 fill RGB(211,210,250) as in Pro: " + msg);
                check(byVal(1).fillAlpha == 0 && byVal(1).outline == QColor(255, 0, 0) && std::abs(byVal(1).outlineWidth - 0.75) < 1e-9,
                      "lyrx applied: class 1 hollow, red 0.75 pt outline");
                check(!byVal(2).visible, "lyrx applied: an unlisted value is hidden (no 'all other values')");
            }
        }
        if (QFile::exists(aprx)) {
            QString ae;
            const QVector<cim::Renderer> ar = cim::readAprx(aprx, &ae);
            QStringList names;
            for (const auto &r : ar)
                names << r.layerName + "/" + r.type;
            check(!ar.isEmpty(), QStringLiteral("aprx: %1 feature layers read: %2 %3").arg(ar.size()).arg(names.join(", "), ae));
        }
    }

    // PostgreSQL backup/restore against a disposable test server (CARTOVA_TEST_PG=host:port:user:database).
    if (const QStringList pg = qEnvironmentVariable("CARTOVA_TEST_PG").split(':'); pg.size() == 4) {
        PgConnectionInfo info;
        info.name = "selftest";
        info.host = pg[0];
        info.port = pg[1].toInt();
        info.user = pg[2];
        info.database = pg[3];
        info.sslMode = "disable";
        const QString dump = QDir(dir).filePath("pg/" + info.database + ".backup");
        QDir(QDir(dir).filePath("pg")).removeRecursively();
        const pgbackup::Result b = pgbackup::backup(info, QString(), dump, true);
        for (const QString &l : b.log)
            log << "      " << l << "\n";
        check(b.ok && QFile::exists(dump + ".manifest.json"), "pg_dump backup + test restore verified");
        const auto man = pgbackup::readManifest(dump + ".manifest.json");
        qint64 roads = -1;
        for (const auto &t : man)
            if (t.table == "roads")
                roads = t.rows;
        check(roads == 250, QStringLiteral("manifest row count of data.roads = %1").arg(roads));
        QString pe;
        check(pgbackup::preview(dump, &pe).join(' ').contains("TABLE DATA"), "dump preview reads the table of contents");
        const QString newDb = info.database + "_restored_selftest";
        const pgbackup::Result r = pgbackup::restore(info, QString(), dump, newDb, false);
        for (const QString &l : r.log)
            log << "      " << l << "\n";
        check(r.ok, "restore into a new database verified (row counts match)");
        const pgbackup::Result again = pgbackup::restore(info, QString(), dump, newDb, false);
        check(!again.ok && again.log.join(' ').contains("already exists"), "restore refuses an existing database");
        check(!pgbackup::restore(info, QString(), dump, "protected_db", false).ok, "restore refuses the protected database name");
        QString ce;
        if (auto c = PgConnection::open(info, QString(), &ce))
            c->exec("DROP DATABASE IF EXISTS " + newDb); // test database created by this self-test
    }

    // Arc segment (3-point arc): on the circle, ends at the end point, both directions; collinear = line.
    {
        auto onCircle = [](const QVector<QPointF> &pts) {
            for (const QPointF &p : pts)
                if (std::abs(std::hypot(p.x(), p.y()) - 1.0) > 1e-9)
                    return false;
            return true;
        };
        const QVector<QPointF> ccw = MapCanvas::arcPoints({1, 0}, {std::sqrt(0.5), std::sqrt(0.5)}, {0, 1});
        const QVector<QPointF> cw = MapCanvas::arcPoints({0, 1}, {std::sqrt(0.5), std::sqrt(0.5)}, {1, 0});
        const QVector<QPointF> big = MapCanvas::arcPoints({1, 0}, {-1, 0}, {0, -1}); // 270 degrees via the far side
        check(onCircle(ccw) && ccw.size() > 4 && ccw.last() == QPointF(0, 1) && ccw[ccw.size() / 2].x() > 0.5,
              QStringLiteral("arc: quarter circle counter-clockwise (%1 points)").arg(ccw.size()));
        check(onCircle(cw) && cw.last() == QPointF(1, 0) && cw[cw.size() / 2].y() > 0.5, "arc: quarter circle clockwise");
        check(onCircle(big) && big.size() > ccw.size() * 2, QStringLiteral("arc: 270-degree arc through the far side (%1 points)").arg(big.size()));
        check(MapCanvas::arcPoints({0, 0}, {1, 1}, {2, 2}).size() == 1, "arc: collinear points give a straight segment");
    }

    // Projects like ArcGIS Pro: each project has its own folder, .cartova file and default geodatabase.
    {
        const QString loc = QDir(dir).filePath("Projects");
        QDir(loc).removeRecursively();
        check(projects::nextFreeName(loc) == "MyProject", "project: first free name is MyProject");
        check(!projects::validName("1bad name"), "project: invalid name refused");
        const projects::Created c = projects::create("Roads2026", loc, true);
        check(c.error.isEmpty() && QFileInfo(c.gdb).isDir() && c.folder.endsWith("Roads2026"),
              "project: folder + Roads2026.gdb created: " + c.error);
        check(gdb::contents(c.gdb).isEmpty(), "project: default geodatabase opens (empty)");
        Project pr;
        pr.setHome(c.folder, c.gdb);
        pr.setMapCrs("EPSG:32633");
        check(pr.save(c.projectFile).isEmpty(), "project: Roads2026.geox saved");
        QFile f(c.projectFile);
        f.open(QIODevice::ReadOnly);
        const QByteArray json = f.readAll();
        check(json.contains("\"defaultGeodatabase\": \"Roads2026.gdb\""), "project: geodatabase stored relative to the project");
        // A copied project folder still finds its own geodatabase.
        const QString moved = QDir(loc).filePath("Copied");
        QDir().mkpath(moved);
        QFile::copy(c.projectFile, QDir(moved).filePath("Roads2026.geox"));
        Project p2;
        check(p2.load(QDir(moved).filePath("Roads2026.geox")).isEmpty() &&
                  QDir::cleanPath(p2.defaultGdb()) == QDir::cleanPath(QDir(moved).filePath("Roads2026.gdb")) &&
                  QDir::cleanPath(p2.homeFolder()) == QDir::cleanPath(moved),
              "project: reopened with home folder and geodatabase: " + p2.defaultGdb());
        const projects::Created again = projects::create("Roads2026", loc, true);
        check(!again.error.isEmpty(), "project: existing project folder is not overwritten");
        check(projects::nextFreeName(loc) == "MyProject", "project: next free name still MyProject");
        QString ge;
        const QString g2 = projects::ensureDefaultGdb(QDir(moved).filePath("Roads2026.geox"), &ge);
        check(!g2.isEmpty() && QFileInfo(g2).isDir(), "project: Save As creates the geodatabase next to the project: " + ge);
        // New feature class in the project geodatabase (Create Feature Class goes there, like Pro).
        gdb::FieldSpec nf;
        nf.name = "Name";
        nf.width = 255;
        check(gdb::createFeatureClass(c.gdb, "Manholes", "Point", "EPSG:32633", {}, {nf}).isEmpty() &&
                  gdb::contents(c.gdb).size() == 1,
              "project: feature class created in the project geodatabase");
    }

    // GEOX geoprocessing tools (GDAL / GEOS).
    {
        namespace nt = gp::native;
        check(nt::registry().size() >= 80, QStringLiteral("native tools: %1 tools registered").arg(nt::registry().size()));
        auto countOf = [](const QString &arcPath) -> qint64 {
            const auto [ds, layer] = nt::splitPath(arcPath);
            GDALDatasetUniquePtr d(GDALDataset::Open(ds.toUtf8().constData(), GDAL_OF_VECTOR | GDAL_OF_READONLY));
            if (!d)
                return -1;
            OGRLayer *l = layer.isEmpty() ? d->GetLayer(0) : d->GetLayerByName(layer.toUtf8().constData());
            return l ? l->GetFeatureCount(TRUE) : -1;
        };
        auto firstValues = [](const QString &arcPath, const QString &field, int n) {
            QStringList out;
            const auto [ds, layer] = nt::splitPath(arcPath);
            GDALDatasetUniquePtr d(GDALDataset::Open(ds.toUtf8().constData(), GDAL_OF_VECTOR | GDAL_OF_READONLY));
            OGRLayer *l = d ? (layer.isEmpty() ? d->GetLayer(0) : d->GetLayerByName(layer.toUtf8().constData())) : nullptr;
            if (!l)
                return out;
            const int i = l->GetLayerDefn()->GetFieldIndex(field.toUtf8().constData());
            l->ResetReading();
            for (OGRFeatureUniquePtr f(l->GetNextFeature()); f && out.size() < n; f.reset(l->GetNextFeature()))
                out << (i >= 0 ? QString::fromUtf8(f->GetFieldAsString(i)) : QString());
            return out;
        };
        auto run = [&](const QString &tool, const QVariantMap &args, const QString &what) {
            const gp::ToolResult r = nt::execute(tool, args, true);
            QString msg;
            for (const auto &m : r.messages)
                if (m.first > 0)
                    msg += m.second.left(160) + " | ";
            if (!r.ok)
                check(false, QStringLiteral("native %1 (%2): %3").arg(tool, what, msg));
            return r;
        };
    }

    // Sketch undo / redo of vertices (Ctrl+Z / Ctrl+Y while drawing, like Pro)
    {
        Sketch sk;
        sk.start(Sketch::Tool::Polygon);
        sk.addVertex({0, 0});
        sk.addVertex({10, 0});
        sk.addVertex({10, 10});
        sk.removeLastVertex();
        sk.removeLastVertex();
        const bool undone = sk.vertices().size() == 1 && sk.canRedoVertex();
        sk.redoVertex();
        const bool redone = sk.vertices().size() == 2 && sk.vertices().last() == QPointF(10, 0);
        sk.addVertex({5, 5});
        check(undone && redone && !sk.canRedoVertex(), "sketch: Ctrl+Z removes vertices, Ctrl+Y puts them back, a new vertex clears redo");
    }

    // Bookmarks — the 15 acceptance tests of the Bookmarks specification.
    {
        const QString bdir = QDir(dir).filePath("Bookmarks");
        QDir(bdir).removeRecursively();
        QDir().mkpath(bdir);
        const QString crsQ = QStringLiteral("EPSG:32633"); // UTM zone 33N (metres)
        MapCanvas canvas;
        canvas.resize(900, 600);
        canvas.setCrs(crsQ, QRectF(QPointF(200000, 380000), QPointF(220000, 395000)));
        auto near = [](const QPointF &a, const QPointF &b, double tol) { return QLineF(a, b).length() <= tol; };
        auto go = [&](const Bookmark &b, const QString &mapCrs) {
            QString e;
            const QRectF t = bookmarkTargetExtent(b, mapCrs, &e);
            if (!t.isNull())
                canvas.setExtent(t);
            return e;
        };
        BookmarkStore store;
        // 1. Create at A, go to B, activate -> back at A
        const QRectF A = canvas.extent();
        QString idA;
        check(store.create("Location A", "Map", "UserA", crsQ, A, canvas.scaleDenominator(), 0, &idA).isEmpty(), "bookmarks 1: create at A");
        canvas.setExtent(QRectF(QPointF(230000, 400000), QPointF(240000, 410000)));
        const QString e1 = go(*store.find(idA), crsQ);
        check(e1.isEmpty() && near(canvas.extent().center(), A.center(), 1.0),
              QStringLiteral("bookmarks 1: activate returns to A (centre off by %1 m)").arg(QLineF(canvas.extent().center(), A.center()).length(), 0, 'f', 3));
        // 2. Multiple bookmarks
        store.create("Location B", "Map", "UserA", crsQ, QRectF(QPointF(230000, 400000), QPointF(240000, 410000)), 50000, 0);
        store.create("Location C", "Map", "UserA", crsQ, QRectF(QPointF(205000, 385000), QPointF(206000, 386000)), 5000, 0);
        check(store.forMap("Map").size() == 3, "bookmarks 2: three bookmarks listed");
        check(!store.create("Location A", "Map", "UserA", crsQ, A, 0, 0).isEmpty() && !store.create("  ", "Map", "UserA", crsQ, A, 0, 0).isEmpty(),
              "bookmarks: duplicate and empty names are refused");
        // 3. Persistence through the project file
        const QString projFile = QDir(bdir).filePath("UserA.geox");
        auto saveReload = [&](BookmarkStore &into) {
            Project pr;
            pr.setBookmarks(store.toJson());
            pr.save(projFile);
            Project back;
            back.load(projFile);
            into.load(back.bookmarks(), "Map", "UserA");
        };
        BookmarkStore r3;
        saveReload(r3);
        check(r3.all().size() == 3 && r3.find(idA) && r3.find(idA)->extent == A, "bookmarks 3: all bookmarks back after reopening the project");
        // 4. Rename persists
        check(store.rename(idA, "City Centre").isEmpty(), "bookmarks 4: rename");
        BookmarkStore r4;
        saveReload(r4);
        check(r4.find(idA) && r4.find(idA)->name == "City Centre", "bookmarks 4: new name persists after reopening");
        // 5. Update to another extent
        const QRectF C2(QPointF(210000, 388000), QPointF(212000, 389500));
        store.update(idA, crsQ, C2, 8000, 0);
        go(*store.find(idA), crsQ);
        check(near(canvas.extent().center(), C2.center(), 1.0) && store.find(idA)->name == "City Centre",
              "bookmarks 5: update keeps the name and navigates to the new extent");
        // 6. Delete persists
        const QString idB = store.forMap("Map")[1].id;
        store.remove(idB);
        BookmarkStore r6;
        saveReload(r6);
        check(!r6.find(idB) && r6.all().size() == 2, "bookmarks 6: deleted bookmark stays deleted after reopening");
        // 7. Bookmarks of different maps
        store.create("City Centre", "Map 2", "UserA", crsQ, A, 0, 0); // same name allowed in another map
        check(store.forMap("Map").size() == 2 && store.forMap("Map 2").size() == 1 && store.forMap("Map 2")[0].mapName == "Map 2",
              "bookmarks 7: each bookmark belongs to its map");
        // 8. Export one bookmark
        const QString one = QDir(bdir).filePath("one.geobookmarks");
        check(bookmarkio::exportFile(one, {*store.find(idA)}, "0.13.1").isEmpty(), "bookmarks 8: export one");
        QFile f1(one);
        f1.open(QIODevice::ReadOnly);
        const QJsonObject root1 = QJsonDocument::fromJson(f1.readAll()).object();
        const QJsonObject b1 = root1.value("bookmarks").toArray().at(0).toObject();
        check(root1.value("format").toString() == "geox-bookmarks" && root1.value("formatVersion").toInt() == 1 &&
                  root1.value("bookmarks").toArray().size() == 1 && b1.value("name").toString() == "City Centre" &&
                  b1.value("spatialReference").toString() == crsQ && b1.value("extent").toObject().value("xmin").toDouble() == C2.left() &&
                  b1.contains("scale") && b1.contains("created") && !b1.contains("file"),
              "bookmarks 8: file has format, version, name, extent, coordinate system, scale, dates");
        // 9. Export several
        const QString all = QDir(bdir).filePath("all.geobookmarks");
        check(bookmarkio::exportFile(all, store.all(), "0.13.1").isEmpty() && bookmarkio::readFile(all).items.size() == store.all().size(),
              QStringLiteral("bookmarks 9: export all (%1) and read them back").arg(store.all().size()));
        // 10. Import
        BookmarkStore userB;
        bookmarkio::ReadResult rr = bookmarkio::readFile(all);
        QVector<bookmarkio::ImportItem> items;
        for (const Bookmark &b : rr.items)
            items.append({b, bookmarkio::Conflict::ImportRenamed});
        auto rep = bookmarkio::importInto(userB, items, "Different Map", "UserB project", all);
        check(rep.imported == int(rr.items.size()) && userB.forMap("Different Map").size() == rr.items.size() &&
                  userB.all()[0].source == "imported" && !userB.all()[0].sourceInfo.value("originalId").toString().isEmpty() &&
                  userB.all()[0].id != userB.all()[0].sourceInfo.value("originalId").toString(),
              "bookmarks 10: imported into another map with new ids (original ids kept as source metadata)");
        // 11. Cross-user: another project / map navigates to the same place
        const Bookmark *imp = nullptr;
        for (const Bookmark &b : userB.all())
            if (b.name == "City Centre")
                imp = &b;
        canvas.setExtent(QRectF(QPointF(230000, 400000), QPointF(240000, 410000)));
        if (imp)
            go(*imp, crsQ);
        check(imp && near(canvas.extent().center(), C2.center(), 1.0), "bookmarks 11: user B's map goes to user A's place");
        // 12. Different coordinate system: the same place in WGS 84
        MapCanvas wgs;
        wgs.resize(900, 600);
        wgs.setCrs("EPSG:4326", QRectF(QPointF(-10, -10), QPointF(10, 10)));
        QString e12;
        const QRectF t12 = imp ? bookmarkTargetExtent(*imp, "EPSG:4326", &e12) : QRectF();
        if (!t12.isNull())
            wgs.setExtent(t12);
        crs::Transformer toWgs(crsQ, "EPSG:4326");
        const QPointF expected = toWgs.forward(C2.center());
        check(e12.isEmpty() && std::abs(wgs.extent().center().x()) <= 180 && near(wgs.extent().center(), expected, 0.0005),
              QStringLiteral("bookmarks 12: transformed to WGS 84: %1, %2").arg(wgs.extent().center().x(), 0, 'f', 5).arg(wgs.extent().center().y(), 0, 'f', 5));
        // 13. Duplicates: never overwritten silently
        const int before = int(userB.all().size());
        const QString keepName = userB.all()[0].name;
        const QRectF keepExtent = userB.all()[0].extent;
        auto repKeep = bookmarkio::importInto(userB, {{rr.items[0], bookmarkio::Conflict::KeepExisting}}, "Different Map", "UserB", all);
        auto repRen = bookmarkio::importInto(userB, {{rr.items[0], bookmarkio::Conflict::ImportRenamed}}, "Different Map", "UserB", all);
        Bookmark moved = rr.items[0];
        moved.extent.translate(1000, 0);
        auto repRep = bookmarkio::importInto(userB, {{moved, bookmarkio::Conflict::ReplaceExisting}}, "Different Map", "UserB", all);
        bool renamedExists = false;
        for (const Bookmark &b : userB.all())
            renamedExists = renamedExists || b.name == keepName + " (2)";
        check(repKeep.skipped == 1 && repRen.renamed == 1 && renamedExists && repRep.replaced == 1 && int(userB.all().size()) == before + 1 &&
                  keepExtent != userB.forMap("Different Map")[0].extent,
              "bookmarks 13: duplicate names -> keep / import renamed / replace only when chosen");
        // 14. Invalid files
        auto writeFile = [&](const QString &name, const QByteArray &data) {
            QFile f(QDir(bdir).filePath(name));
            f.open(QIODevice::WriteOnly);
            f.write(data);
            return f.fileName();
        };
        const auto bad1 = bookmarkio::readFile(writeFile("garbage.geobookmarks", "not json {{{"));
        const auto bad2 = bookmarkio::readFile(writeFile("other.geobookmarks", R"({"format":"something-else","formatVersion":1,"bookmarks":[]})"));
        const auto bad3 = bookmarkio::readFile(writeFile("future.geobookmarks", R"({"format":"geox-bookmarks","formatVersion":99,"bookmarks":[]})"));
        const auto mixed = bookmarkio::readFile(writeFile("mixed.geobookmarks",
            R"({"format":"geox-bookmarks","formatVersion":1,"bookmarks":[
                {"id":"a","name":"Good","spatialReference":"EPSG:4326","extent":{"xmin":51,"ymin":25,"xmax":51.5,"ymax":25.5}},
                {"id":"b","name":"Reversed","spatialReference":"EPSG:4326","extent":{"xmin":52,"ymin":25,"xmax":51,"ymax":26}},
                {"id":"c","name":"No CRS","spatialReference":"NOT-A-CRS","extent":{"xmin":1,"ymin":1,"xmax":2,"ymax":2}},
                {"id":"d","name":"","spatialReference":"EPSG:4326","extent":{"xmin":1,"ymin":1,"xmax":2,"ymax":2}},
                {"id":"e","name":"Text extent","spatialReference":"EPSG:4326","extent":{"xmin":"x","ymin":1,"xmax":2,"ymax":2}}]})"));
        check(!bad1.error.isEmpty() && !bad2.error.isEmpty() && bad3.error.contains("newer") && mixed.error.isEmpty() &&
                  mixed.items.size() == 1 && mixed.problems.size() == 4,
              QStringLiteral("bookmarks 14: invalid files rejected with a reason; bad records reported (%1 of 5 kept)").arg(mixed.items.size()));
        // 15. Missing layers: navigation still works, and the "layers not here" notice is decided correctly
        const QRectF t15 = imp ? bookmarkTargetExtent(*imp, crsQ, nullptr) : QRectF();
        check(!t15.isNull() && !extentCovered({}, t15) && !extentCovered({QRectF(0, 0, 10, 10)}, t15) && extentCovered({C2.adjusted(-5, -5, 5, 5)}, t15),
              "bookmarks 15: works without the original layers; coverage check tells when they are missing");
        // Older Cartova bookmarks in projects are still read.
        BookmarkStore legacy;
        legacy.load(QJsonArray{QJsonObject{{"name", "Old"}, {"crs", crsQ}, {"xmin", 1.0}, {"ymin", 2.0}, {"xmax", 3.0}, {"ymax", 4.0}}}, "Map", "P");
        check(legacy.all().size() == 1 && !legacy.all()[0].id.isEmpty() && legacy.all()[0].extent == QRectF(QPointF(1, 2), QPointF(3, 4)),
              "bookmarks: bookmarks saved by older versions are read");
    }

    // Calculate Field expressions
    {
        const QVariantMap row{{"NAME", "Corniche"}, {"LEN", 12.5}, {"N", qlonglong(4)}, {"EMPTY", QVariant()}};
        QString ee;
        check(evaluateExpression("!NAME! + ' Road'", row, false, &ee).toString() == "Corniche Road", "expr: text concatenation");
        check(evaluateExpression("!len! * 2 + 1", row, true, &ee).toDouble() == 26.0, "expr: arithmetic with a field");
        check(evaluateExpression("(!N! + 2) / 3", row, true, &ee).toDouble() == 2.0, "expr: parentheses");
        check(evaluateExpression("Main Street", row, false, &ee).toString() == "Main Street", "expr: bare text is a literal");
        check(evaluateExpression("!EMPTY! + 1", row, true, &ee).isNull() && ee.isEmpty(), "expr: NULL propagates");
        check(evaluateExpression("iif(!len! >= 10, 'Long', 'Short')", row, false, &ee).toString() == "Long" &&
                  evaluateExpression("iif(!len! < 10 or !NAME! = 'Corniche', 1, 0)", row, true, &ee).toDouble() == 1.0 &&
                  evaluateExpression("iif(not (!N! != 4) and !NAME! <> 'X', 'yes', 'no')", row, false, &ee).toString() == "yes" &&
                  evaluateExpression("iif(isnull(!EMPTY!), 'none', !EMPTY!)", row, false, &ee).toString() == "none" &&
                  evaluateExpression("iif(!EMPTY! = 3, 'a', 'b')", row, false, &ee).toString() == "b" &&
                  evaluateExpression("!len! == 12.5", row, true, &ee).toDouble() == 1.0 && ee.isEmpty(),
              "expr: iif(), comparisons, and / or / not, isnull, NULL comparisons " + ee);
        evaluateExpression("!NOPE! + 1", row, true, &ee);
        check(!ee.isEmpty(), "expr: unknown field is an error");
        evaluateExpression("'abc'", row, true, &ee);
        check(!ee.isEmpty(), "expr: text into a numeric field is an error");
        check(evaluateExpression("upper(!NAME!) + ' ' + round(!LEN!, 1)", row, false, &ee).toString() == "CORNICHE 12.5",
              "expr: functions upper + round: " + evaluateExpression("upper(!NAME!) + ' ' + round(!LEN!, 1)", row, false, &ee).toString() + ee);
        check(evaluateExpression("coalesce(!EMPTY!, 'n/a')", row, false, &ee).toString() == "n/a", "expr: coalesce");
        check(evaluateExpression("left(!NAME!, 4)", row, false, &ee).toString() == "Corn" &&
                  evaluateExpression("mid(!NAME!, 2, 3)", row, false, &ee).toString() == "orn" &&
                  evaluateExpression("len(!NAME!)", row, true, &ee).toDouble() == 8,
              "expr: left / mid / len");
        check(evaluateExpression("title('main street')", row, false, &ee).toString() == "Main Street", "expr: title");
        evaluateExpression("nosuch(1)", row, false, &ee);
        check(ee.contains("Unknown function"), "expr: unknown function is an error");
        check(evaluateExpression("Main Street", row, false, &ee).toString() == "Main Street", "expr: bare words stay a literal");
    }

    log << (failures ? QStringLiteral("\n%1 FAILURE(S)\n").arg(failures) : QStringLiteral("\nALL PASSED\n"));
    log.flush();
    return failures ? 1 : 0;
}

} // namespace cartova
