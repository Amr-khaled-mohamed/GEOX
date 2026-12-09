// Two-user Enterprise test: `cartova --dbtest <output-dir>`.
// Uses the saved "Cartova Enterprise" connection (password from Windows Credential Manager).
// Simulates users A and B on the same table: live notification, save by A, stale save by B
// rejected as a conflict, B refreshes and saves, audit + editor tracking written. Cleans up.
#include "data/VectorLayer.h"
#include "db/Credentials.h"
#include "db/EditListener.h"
#include "db/Enterprise.h"
#include "edit/EditSession.h"
#include "map/MapDocument.h"
#include "ui/dialogs/DatabaseDialogs.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QTextStream>
#include <QUndoStack>

#include <atomic>

namespace cartova {

int runDbTest(const QString &dir)
{
    QDir().mkpath(dir);
    QFile logFile(QDir(dir).filePath("dbtest.log"));
    logFile.open(QIODevice::WriteOnly | QIODevice::Text);
    QTextStream log(&logFile);
    int failures = 0;
    auto check = [&](bool ok, const QString &what) {
        log << (ok ? "PASS  " : "FAIL  ") << what << "\n";
        log.flush();
        if (!ok)
            ++failures;
    };

    PgConnectionInfo info;
    for (const PgConnectionInfo &c : dbconnections::load())
        if (c.name.startsWith(QLatin1String("GEOX Enterprise")) || c.name.startsWith(QLatin1String("Cartova Enterprise")))
            info = c;
    if (info.name.isEmpty()) {
        check(false, "no saved 'GEOX Enterprise' connection (run Insert > Create Enterprise first)");
        return 1;
    }
    QString err;
    auto db = dbconnections::connect(info, &err);
    check(db != nullptr, "connect as " + info.user + ": " + err);
    if (!db)
        return 1;
    log << "      PostgreSQL " << db->serverVersion() << ", PostGIS " << db->postgisVersion() << "\n";

    const QString t = QStringLiteral("data.cartova_selftest");
    db->exec("DROP TABLE IF EXISTS " + t);
    check(db->exec("CREATE TABLE " + t + "(gid serial PRIMARY KEY, name text, geom geometry(Polygon, 32636))", &err),
          "create test table: " + err);
    err = enterprise::enableEditing(*db, "data", "cartova_selftest");
    check(err.isEmpty(), "enable multi-user editing: " + err);
    check(db->exec("INSERT INTO " + t + "(name, geom) VALUES ('parcel', "
                   "ST_GeomFromText('POLYGON((500000 3300000,500100 3300000,500100 3300100,500000 3300100,500000 3300000))', 32636))", &err),
          "insert a feature: " + err);
    check(db->scalar("SELECT cartova_rev FROM " + t) == "1", "trigger set cartova_rev = 1");
    check(db->scalar("SELECT created_by FROM " + t) == info.user, "editor tracking: created_by = " + info.user);

    // Live notifications
    EditListener listener;
    int notes = 0;
    QString lastOp, lastUser;
    QObject::connect(&listener, &EditListener::edited, [&](const QString &, const QString &table, const QString &,
                                                           const QString &op, const QString &user) {
        if (table == QLatin1String("cartova_selftest")) {
            ++notes;
            lastOp = op;
            lastUser = user;
        }
    });
    QString pw, u;
    credentials::load(info.name, &u, &pw);
    check(listener.start(info, pw, &err), "listener LISTEN cartova_edits: " + err);
    auto pump = [&](int expected) {
        QElapsedTimer timer;
        timer.start();
        while (notes < expected && timer.elapsed() < 4000)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        return timer.elapsed();
    };

    // Users A and B open the same layer.
    const QString src = dbconnections::gdalSource(info, "data", "cartova_selftest");
    auto openUser = [&](MapDocument &doc, EditSession &edit) -> std::shared_ptr<VectorLayer> {
        doc.setCrs("EPSG:32636");
        std::atomic_bool cancel{false};
        VectorLayer::LoadResult r = VectorLayer::load(src, {}, doc.crs(), cancel);
        if (!r.layer) {
            log << "      load error: " << r.error << "\n";
            return nullptr;
        }
        doc.insertLayer(0, r.layer);
        const QString e = edit.enableEditing(0);
        if (!e.isEmpty())
            log << "      enable error: " << e << "\n";
        return r.layer;
    };
    MapDocument docA, docB;
    QUndoStack undoA, undoB;
    EditSession editA(&docA, &undoA), editB(&docB, &undoB);
    auto la = openUser(docA, editA), lb = openUser(docB, editB);
    check(la && lb && la->isEditable() && lb->isEditable() && la->featureCount() == 1,
          "users A and B both open the shared layer for editing");
    if (!la || !lb || la->featureCount() == 0)
        return 1;

    // A moves the parcel and saves.
    la->select({0}, VectorLayer::SelectionMode::New);
    editA.moveSelected(QPointF(10, 0));
    const int before = notes;
    err = editA.save();
    check(err.isEmpty(), "user A saves: " + err);
    const qint64 ms = pump(before + 1);
    check(notes > before && lastOp == "UPDATE", QStringLiteral("live notification of A's edit received in %1 ms").arg(ms));
    check(db->scalar("SELECT cartova_rev FROM " + t) == "2", "revision is now 2");
    check(db->scalar("SELECT round(ST_XMin(geom)) FROM " + t) == "500010", "A's geometry is in the database");

    // B still holds revision 1: its save must be rejected, not overwrite A.
    lb->select({0}, VectorLayer::SelectionMode::New);
    editB.moveSelected(QPointF(0, 10));
    err = editB.save();
    check(err.contains("Conflict"), "user B's stale save is rejected as a conflict: " + err.left(120));
    check(db->scalar("SELECT round(ST_XMin(geom)) FROM " + t) == "500010", "A's edit was not overwritten");

    // B discards, refreshes (what the live listener does), redoes the change and saves.
    editB.discard();
    std::atomic_bool cancel{false};
    VectorLayer::LoadResult fresh = VectorLayer::load(src, {}, docB.crs(), cancel);
    lb->replaceFeaturesFrom(*fresh.layer);
    editB.refreshRevisions(lb.get());
    lb->select({0}, VectorLayer::SelectionMode::New);
    editB.moveSelected(QPointF(0, 10));
    err = editB.save();
    check(err.isEmpty(), "user B saves after refresh: " + err);
    check(db->scalar("SELECT round(ST_XMin(geom)) || ',' || round(ST_YMin(geom)) FROM " + t) == "500010,3300010",
          "both edits are in the database (no lost update)");
    check(db->scalar("SELECT cartova_rev FROM " + t) == "3", "revision is now 3");

    // New feature by A, then delete by A: notifications + audit
    la->replaceFeaturesFrom(*VectorLayer::load(src, {}, docA.crs(), cancel).layer);
    editA.refreshRevisions(la.get());
    const int n0 = notes;
    editA.addFeature(la, {{500200, 3300000}, {500300, 3300000}, {500300, 3300100}, {500200, 3300100}, {500200, 3300000}},
                     VectorLayer::EditGeometry::Polygon);
    err = editA.save();
    pump(n0 + 1);
    check(err.isEmpty() && lastOp == "INSERT" && db->scalar("SELECT count(*) FROM " + t) == "2",
          "user A adds a feature; others are notified (INSERT): " + err);
    check(db->scalar("SELECT count(*) FROM cartova.audit WHERE table_name = 'cartova_selftest'").toInt() >= 4,
          "audit history recorded every change (" +
              db->scalar("SELECT count(*) FROM cartova.audit WHERE table_name = 'cartova_selftest'") + " rows)");
    check(lastUser == info.user, "notification names the editing user: " + lastUser);

    listener.stop();
    db->exec("DROP TABLE IF EXISTS " + t);
    log << (failures ? QStringLiteral("\n%1 FAILED\n").arg(failures) : QStringLiteral("\nALL PASSED\n"));
    return failures ? 1 : 0;
}

} // namespace cartova
