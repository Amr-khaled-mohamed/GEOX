#include "data/GdalEnv.h"
#include "db/BackupScheduler.h"
#include "db/PgBackup.h"
#include "ui/dialogs/ScheduledBackupsDialog.h"
#include <QStandardPaths>
#include "data/DatasetInspector.h"
#include "gp/NativeTools.h"
#include <QFile>
#include <QMouseEvent>
#include <QToolButton>
#include <QCursor>
#include <QMenu>
#include "ui/panes/GeoprocessingPane.h"
#include "ui/panes/CreateFeaturesPane.h"
#include "ui/dialogs/StartPage.h"
#include "ui/MainWindow.h"
#include "ui/panes/AttributeTablePane.h"
#include "ui/Theme.h"
#include "core/CrashHandler.h"
#include <QListWidget>
#include <QElapsedTimer>
#include <QPainter>
#include <QJsonDocument>
#include <QJsonArray>
#include "symbology/StyleLibrary.h"
#include "map/MapCanvas.h"
#include "data/VectorLayer.h"
#include "map/MapDocument.h"
#include "edit/Tracer.h"
#include "edit/Snapping.h"
#include <cmath>
#include "edit/EditSession.h"
#include "ui/panes/NotebookPane.h"
#include <QDir>
#include <QUndoStack>
#include <algorithm>
#include "data/Basemaps.h"
#include "core/Crs.h"
#include "map/TileLayer.h"
#include "ui/EmptyState.h"
#include "ui/Motion.h"
#include <QPointer>
#include <QThread>
#include "ui/dialogs/DatabaseDialogs.h"

#include <QAction>
#include <QFileInfo>
#include <QFile>
#include <QApplication>
#include <QIcon>
#include <QSettings>
#include <QFont>
#include <QSettings>
#include <QDateTime>
#include <QDockWidget>
#include "ui/dialogs/FormatSymbolDialog.h"
#include <QTimer>
#include <memory>

namespace cartova {
int runSelfTest(const QString &dir);
int runDbTest(const QString &dir);
int runTopologyTest(const QString &dir, const QString &logPath);
int runPluginTest(const QString &dir, const QString &logPath);
}

int main(int argc, char *argv[])
{
    QApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    QApplication app(argc, argv);
    QApplication::setOrganizationName(QStringLiteral("GEOX"));
    QApplication::setApplicationName(QStringLiteral("GEOX"));
    QApplication::setApplicationDisplayName(QStringLiteral("GEOX"));
    {
        // GEOX app icon (brand kit) for every window and the taskbar, rendered at each size.
        QIcon appIcon;
        for (int s : {16, 20, 24, 32, 40, 48, 64, 128, 256})
            appIcon.addPixmap(cartova::Theme::brand(QStringLiteral("GEOX-app-icon-rounded.svg"), QSize(s, s), 1.0));
        QApplication::setWindowIcon(appIcon);
    }
    QApplication::setApplicationVersion(QStringLiteral(CARTOVA_VERSION));
    QApplication::setStyle(QStringLiteral("Fusion")); // consistent, fully themeable base style

    cartova::gdal::initialize();
    // --inspect <source> <log>: what Add Data reads from a dataset (driver, layers or the error), then exit.
    if (const QStringList a = QApplication::arguments(); a.indexOf(QStringLiteral("--inspect")) >= 0 &&
                                                        a.indexOf(QStringLiteral("--inspect")) + 2 < a.size()) {
        const int i = a.indexOf(QStringLiteral("--inspect"));
        const cartova::DatasetContents c = cartova::inspectDataset(a.at(i + 1));
        QFile f(a.at(i + 2));
        if (f.open(QIODevice::WriteOnly | QIODevice::Text)) {
            const QString t = QStringLiteral("driver: %1\nitems: %2\nerror: %3\n").arg(c.driver).arg(c.items.size()).arg(c.error);
            f.write(t.toUtf8());
        }
        return c.error.isEmpty() ? 0 : 1;
    }


    // Light is the default theme (ADR-0001); the user's last choice is remembered.
    const bool dark = QSettings().value(QStringLiteral("ui/theme")).toString() == QLatin1String("dark");
    cartova::Theme::setMode(dark ? cartova::Theme::Mode::Dark : cartova::Theme::Mode::Light);

    // --style-sheet <out.png> [category filter]: renders Pro style symbols (visual check of the CIM renderer).
    if (const int ss = QApplication::arguments().indexOf(QStringLiteral("--style-sheet")); ss >= 0 && ss + 1 < QApplication::arguments().size()) {
        QString err;
        cartova::styles::loadProFonts();
        const QString path = QApplication::arguments().value(ss + 2).endsWith(QLatin1String(".stylx"))
                                 ? QApplication::arguments().value(ss + 2) : cartova::styles::proSystemStyle();
        const QVector<cartova::styles::StyleItem> items = cartova::styles::readStyle(path, &err);
        const QString filter = QApplication::arguments().value(ss + 2).endsWith(QLatin1String(".stylx")) ? QString() : QApplication::arguments().value(ss + 2);
        QVector<cartova::styles::StyleItem> pick;
        int nPt = 0, nLn = 0, nPg = 0;
        for (const auto &it : items) {
            if (!filter.isEmpty() && !it.category.contains(filter, Qt::CaseInsensitive) && !it.name.contains(filter, Qt::CaseInsensitive))
                continue;
            int &n = it.kind == cartova::cim::Kind::Point ? nPt : it.kind == cartova::cim::Kind::Line ? nLn : nPg;
            if (it.kind == cartova::cim::Kind::Text || n >= 60)
                continue;
            ++n;
            pick << it;
        }
        const int cols = 12, cw = 110, ch = 92;
        QImage sheet(cols * cw, ((pick.size() + cols - 1) / cols) * ch + 30, QImage::Format_ARGB32);
        sheet.fill(Qt::white);
        QPainter sp(&sheet);
        sp.drawText(6, 18, QStringLiteral("%1 symbols in %2 (%3 shown) %4").arg(items.size()).arg(path).arg(pick.size()).arg(err));
        QFont small = sp.font();
        small.setPixelSize(9);
        for (int i = 0; i < pick.size(); ++i) {
            const QRect cell((i % cols) * cw, 30 + (i / cols) * ch, cw, ch);
            sp.drawImage(QRect(cell.left() + 15, cell.top() + 4, 80, 60), cartova::cim::preview(QJsonDocument::fromJson(pick[i].json).object(), QSize(80, 60)));
            sp.setFont(small);
            sp.setPen(Qt::darkGray);
            sp.drawText(QRect(cell.left() + 2, cell.top() + 64, cw - 4, 26), Qt::AlignHCenter | Qt::TextWordWrap, pick[i].name.left(40));
        }
        sp.end();
        return sheet.save(QApplication::arguments().at(ss + 1)) ? 0 : 1;
    }
    // --run-backups: the due scheduled backups, then exit (Windows Task Scheduler, GEOX closed).
    if (QApplication::arguments().contains(QStringLiteral("--run-backups"))) {
        cartova::BackupScheduler sched;
        QStringList log;
        const int failed = sched.runDueBlocking(&log);
        if (!log.isEmpty()) {
            QDir().mkpath(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation));
            QFile f(QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath(QStringLiteral("backups.log")));
            if (f.open(QIODevice::Append | QIODevice::Text))
                f.write((QDateTime::currentDateTime().toString(Qt::ISODate) + QLatin1Char('\n') + log.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8());
        }
        return failed;
    }
    // --pgbackup-test <host> <port> <database> <user> <dumpFile> <log>: one pg_dump backup without a
    // password (a local trust-auth test server), the log written to <log>.
    if (const int pt = QApplication::arguments().indexOf(QStringLiteral("--pgbackup-test")); pt >= 0 && pt + 6 < QApplication::arguments().size()) {
        const QStringList a = QApplication::arguments();
        cartova::PgConnectionInfo info;
        info.name = QStringLiteral("pgbackup-test");
        info.host = a.at(pt + 1);
        info.port = a.at(pt + 2).toInt();
        info.database = a.at(pt + 3);
        info.user = a.at(pt + 4);
        info.sslMode = QStringLiteral("disable");
        const cartova::pgbackup::Result r = cartova::pgbackup::backup(info, QString(), a.at(pt + 5), false);
        QFile f(a.at(pt + 6));
        if (f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
            f.write((QStringLiteral("ok=%1").arg(r.ok) + QLatin1Char('\n') + r.log.join(QLatin1Char('\n'))).toUtf8());
        return r.ok ? 0 : 1;
    }
    // --backup-test <folder> <log>: backups of a .gdb and a .gpkg (in <folder>) into <folder>/out,
    // three runs with keep = 2, plus the schedule arithmetic. Nothing is stored in the settings.
    if (const int bt = QApplication::arguments().indexOf(QStringLiteral("--backup-test")); bt >= 0 && bt + 2 < QApplication::arguments().size()) {
        using BS = cartova::BackupScheduler;
        const QString dir = QApplication::arguments().at(bt + 1);
        QStringList lines;
        int fails = 0;
        auto check = [&](bool ok, const QString &what) {
            lines << QStringLiteral("%1 %2").arg(ok ? QStringLiteral("PASS") : QStringLiteral("FAIL"), what);
            fails += ok ? 0 : 1;
        };
        const QString out = QDir(dir).filePath(QStringLiteral("out"));
        QDir(out).removeRecursively();
        QStringList gdbs = QDir(dir).entryList({QStringLiteral("*.gdb")}, QDir::Dirs);
        QStringList gpkgs = QDir(dir).entryList({QStringLiteral("*.gpkg")}, QDir::Files);
        for (int kind = 0; kind < 2; ++kind) {
            const QStringList &src = kind == 0 ? gdbs : gpkgs;
            if (src.isEmpty()) {
                check(false, QStringLiteral("no %1 in %2").arg(kind == 0 ? "gdb" : "gpkg", dir));
                continue;
            }
            BS::Job j;
            j.name = kind == 0 ? QStringLiteral("gdb test") : QStringLiteral("gpkg test");
            j.kind = kind == 0 ? BS::Kind::FileGdb : BS::Kind::File;
            j.source = QDir(dir).filePath(src.first());
            j.folder = out;
            j.keep = 2;
            for (int run = 0; run < 3; ++run) {
                const BS::Outcome o = BS::execute(j, {});
                check(o.ok && QFileInfo::exists(o.item), QStringLiteral("%1 run %2 -> %3 (%4)").arg(j.name).arg(run + 1)
                                                           .arg(QFileInfo(o.item).fileName(), o.log.isEmpty() ? QString() : o.log.last()));
                QThread::msleep(1100); // a new time stamp
            }
            const QStringList kept = QDir(out).entryList({QStringLiteral("%1_*").arg(QString(j.name).replace(' ', '_'))},
                                                         QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot);
            int items = 0;
            for (const QString &k : kept)
                if (!k.endsWith(QLatin1String(".json")) && !k.endsWith(QLatin1String(".log")))
                    ++items;
            check(items == 2, QStringLiteral("%1 keeps the last 2 (%3 left: %2)").arg(j.name, kept.join(QStringLiteral(", "))).arg(items));
        }
        // Missing source: a clear failure, nothing made.
        {
            BS::Job j;
            j.name = QStringLiteral("missing");
            j.kind = BS::Kind::File;
            j.source = QDir(dir).filePath(QStringLiteral("nope.gpkg"));
            j.folder = out;
            const BS::Outcome o = BS::execute(j, {});
            check(!o.ok, QStringLiteral("missing source fails: %1").arg(o.log.join(QStringLiteral(" | "))));
        }
        // Schedule arithmetic.
        {
            BS::Job j;
            j.every = BS::Every::Daily;
            j.at = QTime(2, 0);
            j.created = QDateTime(QDate(2026, 11, 10), QTime(15, 0));
            const QDateTime now(QDate(2026, 11, 10), QTime(16, 0));
            check(BS::nextRun(j, now) == QDateTime(QDate(2026, 11, 11), QTime(2, 0)), QStringLiteral("daily: created 15:00 -> next 02:00 tomorrow"));
            const QDateTime later(QDate(2026, 11, 11), QTime(9, 0));
            check(BS::nextRun(j, later) <= later, QStringLiteral("daily: due the next morning when GEOX was closed at 02:00"));
            j.lastRun = QDateTime(QDate(2026, 11, 11), QTime(9, 1));
            check(BS::nextRun(j, later.addSecs(3600)) == QDateTime(QDate(2026, 11, 12), QTime(2, 0)), QStringLiteral("daily: after a run -> next day 02:00"));
            j.every = BS::Every::Hours;
            j.interval = 3;
            check(BS::nextRun(j) == j.lastRun.addSecs(3 * 3600), QStringLiteral("every 3 hours"));
            j.every = BS::Every::Weekly;
            j.weekday = 5; // Friday
            j.lastRun = QDateTime(QDate(2026, 11, 13), QTime(2, 5)); // a Friday
            check(BS::nextRun(j, QDateTime(QDate(2026, 11, 15), QTime(10, 0))) == QDateTime(QDate(2026, 11, 20), QTime(2, 0)),
                  QStringLiteral("weekly Friday 02:00 -> next Friday"));
            lines << QStringLiteral("describe: ") + BS::describe(j);
        }
        lines << QStringLiteral("RESULT %1 (%2 failures)").arg(fails ? "FAIL" : "OK").arg(fails);
        QFile f(QApplication::arguments().at(bt + 2));
        if (f.open(QIODevice::WriteOnly | QIODevice::Text))
            f.write(lines.join(QLatin1Char('\n')).toUtf8());
        return fails ? 1 : 0;
    }
    // --trace-test <log>: in-memory checks of Trace (no files written apart from the log).
    if (const int tt = QApplication::arguments().indexOf(QStringLiteral("--trace-test")); tt >= 0 && tt + 1 < QApplication::arguments().size()) {
        QStringList lines;
        int fails = 0;
        auto check = [&](bool ok, const QString &what) {
            lines << (ok ? QStringLiteral("PASS  ") : QStringLiteral("FAIL  ")) + what;
            fails += ok ? 0 : 1;
        };
        cartova::MapDocument doc;
        doc.setCrs(QStringLiteral("EPSG:32636"));
        auto a = std::make_shared<cartova::VectorLayer>(); // layer A: a square
        a->name = QStringLiteral("A");
        a->appendFeature({{0, 0}, {100, 0}, {100, 100}, {0, 100}, {0, 0}}, cartova::VectorLayer::EditGeometry::Polygon);
        auto b = std::make_shared<cartova::VectorLayer>(); // layer B: another square crossing it
        b->name = QStringLiteral("B");
        b->appendFeature({{50, 40}, {150, 40}, {150, 140}, {50, 140}, {50, 40}}, cartova::VectorLayer::EditGeometry::Polygon);
        auto c = std::make_shared<cartova::VectorLayer>(); // layer C: a line starting at A's corner
        c->name = QStringLiteral("C");
        c->appendFeature({{100, 100}, {200, 200}}, cartova::VectorLayer::EditGeometry::Line);
        doc.addLayer(a);
        doc.addLayer(b);
        doc.addLayer(c);
        cartova::Tracer t(&doc);
        t.setEnabled(true);
        bool started = t.begin(QPointF(50, 1), 5);
        t.update(QPointF(99, 50));
        QVector<QPointF> p = t.path();
        check(started && p.size() == 3 && p[1] == QPointF(100, 0), QStringLiteral("trace round a corner (%1 vertices)").arg(p.size()));
        t.update(QPointF(149, 90)); // onto layer B through the crossing at (100, 40)
        p = t.path();
        bool cross = false;
        for (const QPointF &q : p)
            cross = cross || (std::abs(q.x() - 100) < 1e-6 && std::abs(q.y() - 40) < 1e-6);
        check(cross && std::abs(p.last().x() - 150) < 1e-6, QStringLiteral("trace crosses onto layer B at the crossing (%1 vertices)").arg(p.size()));
        t.update(QPointF(150, 151)); // onto layer C through A's corner (100, 100)
        p = t.path();
        // Following the pointer from B's right side, the trace goes up B and turns onto line C where
        // C crosses B's top edge (140,140) — the junction nearest the way the pointer went.
        bool corner = false;
        for (const QPointF &q : p)
            corner = corner || q == QPointF(100, 100) || (std::abs(q.x() - 140) < 1e-6 && std::abs(q.y() - 140) < 1e-6);
        {
            QStringList pts;
            for (const QPointF &q : p)
                pts << QStringLiteral("(%1,%2)").arg(q.x()).arg(q.y());
            check(corner && std::abs(p.last().x() - p.last().y()) < 1e-6, QStringLiteral("trace continues onto line layer C at a shared vertex: %1").arg(pts.join(QLatin1Char(' '))));
        }
        // Pro trace follows the pointer's way: moving along A's bottom, up its right side, then left
        // along A's top keeps that route (the shortest way back along the left side is not taken).
        {
            cartova::Tracer f(&doc);
            f.setEnabled(true);
            f.begin(QPointF(10, 1), 5);
            for (double x = 12; x <= 99; x += 3)
                f.update(QPointF(x, 1));
            for (double y = 3; y <= 99; y += 3)
                f.update(QPointF(99, y));
            for (double x = 97; x >= 30; x -= 3)
                f.update(QPointF(x, 99));
            const QVector<QPointF> fp = f.path();
            const bool viaCorner = fp.contains(QPointF(100, 0)) && fp.contains(QPointF(100, 100));
            check(viaCorner && !fp.contains(QPointF(0, 0)) && std::abs(fp.last().y() - 100) < 1e-6,
                  QStringLiteral("trace follows the pointer's route round the corners, not the shortest way (%1 vertices)").arg(fp.size()));
            for (double x = 32; x <= 99; x += 3) // back along the top: the trace shortens again
                f.update(QPointF(x, 99));
            for (double y = 97; y >= 50; y -= 3)
                f.update(QPointF(99, y));
            const QVector<QPointF> back = f.path();
            check(!back.contains(QPointF(100, 100)) && std::abs(back.last().x() - 100) < 1e-6,
                  QStringLiteral("moving back along the trace takes it back (%1 vertices)").arg(back.size()));
        }
        // Zoomed in on a large layer: a parcel side kilometres long and a boundary of 400k vertices
        // must not freeze Trace or snapping (SDE report, 0.18.3).
        {
            cartova::MapDocument bd;
            bd.setCrs(QStringLiteral("EPSG:32639"));
            auto big = std::make_shared<cartova::VectorLayer>();
            big->name = QStringLiteral("Big");
            big->appendFeature({{-500000, 0}, {500000, 0}, {500000, 300000}, {-500000, 0}}, cartova::VectorLayer::EditGeometry::Polygon);
            QVector<QPointF> wiggle;
            for (int i = 0; i < 400000; ++i)
                wiggle << QPointF(i * 2.0, 50 + std::sin(i * 0.1));
            big->appendFeature(wiggle, cartova::VectorLayer::EditGeometry::Line);
            bd.addLayer(big);
            cartova::Tracer bt(&bd);
            bt.setEnabled(true);
            QElapsedTimer timer;
            timer.start();
            const bool ok = bt.begin(QPointF(10, 0.001), 0.01); // ~1 mm per pixel
            bt.update(QPointF(12, 0.001)); // 2 m on: 2000 px at this zoom
            const qint64 traceMs = timer.elapsed();
            check(ok && traceMs < 3000 && bt.path().size() >= 2,
                  QStringLiteral("trace on a km-long edge while zoomed in: %1 ms, %2 vertices").arg(traceMs).arg(bt.path().size()));
            cartova::SnapEngine se(&bd);
            se.setEnabled(true);
            timer.restart();
            int snapped = 0;
            for (int i = 0; i < 50; ++i)
                snapped += se.snap(QPointF(1000 + i * 3, 50.5), 0.05).snapped ? 1 : 0;
            const qint64 snapMs = timer.elapsed();
            check(snapMs < 3000, QStringLiteral("50 snaps on a 400k-vertex line: %1 ms (%2 snapped)").arg(snapMs).arg(snapped));
        }
        // Split cuts only the selected features: an overlapping feature in another editable layer
        // and an unselected one in the same layer stay whole; with nothing selected nothing is cut.
        {
            cartova::MapDocument sd;
            sd.setCrs(QStringLiteral("EPSG:32639"));
            QUndoStack undo;
            cartova::EditSession es(&sd, &undo);
            auto pa = std::make_shared<cartova::VectorLayer>();
            pa->name = QStringLiteral("Parcels");
            pa->setEditable(true);
            pa->appendFeature({{0, 0}, {10, 0}, {10, 10}, {0, 10}, {0, 0}}, cartova::VectorLayer::EditGeometry::Polygon);
            pa->appendFeature({{10, 0}, {20, 0}, {20, 10}, {10, 10}, {10, 0}}, cartova::VectorLayer::EditGeometry::Polygon);
            auto bl = std::make_shared<cartova::VectorLayer>();
            bl->name = QStringLiteral("Blocks");
            bl->setEditable(true);
            bl->appendFeature({{0, 0}, {20, 0}, {20, 10}, {0, 10}, {0, 0}}, cartova::VectorLayer::EditGeometry::Polygon);
            sd.addLayer(pa);
            sd.addLayer(bl);
            const QString none = es.splitWith({{5, -5}, {5, 15}}, 0.01);
            check(!none.isEmpty() && pa->liveFeatureCount() == 2 && bl->liveFeatureCount() == 1,
                  QStringLiteral("Split with nothing selected cuts nothing: %1").arg(none));
            pa->select({0}, cartova::VectorLayer::SelectionMode::New);
            const QString err = es.splitWith({{5, -5}, {5, 15}, {15, 15}, {15, -5}}, 0.01);
            check(err.isEmpty() && pa->liveFeatureCount() == 3 && bl->liveFeatureCount() == 1,
                  QStringLiteral("Split cuts only the selected parcel: parcels %1, blocks %2 %3")
                      .arg(pa->liveFeatureCount()).arg(bl->liveFeatureCount()).arg(err));
        }
        // Replace Geometry keeps the feature and gives it the sketched shape.
        {
            cartova::MapDocument rd;
            rd.setCrs(QStringLiteral("EPSG:32639"));
            QUndoStack undo;
            cartova::EditSession es(&rd, &undo);
            auto parcels = std::make_shared<cartova::VectorLayer>();
            parcels->name = QStringLiteral("Parcels");
            parcels->setEditable(true);
            parcels->appendFeature({{0, 0}, {10, 0}, {10, 10}, {0, 10}, {0, 0}}, cartova::VectorLayer::EditGeometry::Polygon);
            rd.addLayer(parcels);
            parcels->select({0}, cartova::VectorLayer::SelectionMode::New);
            const QString err = es.replaceGeometryOfSelected({{0, 0}, {20, 0}, {20, 20}, {0, 20}});
            const auto parts = parcels->parts(0);
            check(err.isEmpty() && parts.size() == 1 && parts[0].contains(QPointF(20, 20)) && parcels->isPolygon(0),
                  QStringLiteral("Replace Geometry gives the polygon the new shape %1").arg(err));
            undo.undo();
            check(parcels->parts(0).value(0).contains(QPointF(10, 10)), QStringLiteral("Undo Replace Geometry restores the shape"));
        }
        // Snapping and Trace prefer the nearest vertex (end points are not favoured over nearer vertices).
        {
            cartova::MapDocument vd;
            vd.setCrs(QStringLiteral("EPSG:32639"));
            auto ln = std::make_shared<cartova::VectorLayer>();
            ln->name = QStringLiteral("L");
            ln->appendFeature({{0, 0}, {5, 0}, {10, 0}}, cartova::VectorLayer::EditGeometry::Line);
            vd.addLayer(ln);
            cartova::SnapEngine se(&vd);
            se.setEnabled(true);
            const auto r = se.snap(QPointF(4.2, 0.3), 0.2); // 10 px = 2 units: end point (0,0) is out, vertex (5,0) in
            const auto r2 = se.snap(QPointF(2.7, 0.1), 0.3); // end point 2.7 away, middle vertex 2.3 away: the nearer wins
            check(r.snapped && r.point == QPointF(5, 0) && r2.snapped && r2.point == QPointF(5, 0),
                  QStringLiteral("snap takes the nearest vertex: (%1,%2) (%3,%4)").arg(r.point.x()).arg(r.point.y()).arg(r2.point.x()).arg(r2.point.y()));
            cartova::Tracer vt(&vd);
            vt.setEnabled(true);
            const bool st = vt.begin(QPointF(4.7, 0.2), 0.5);
            check(st && vt.path().value(0) == QPointF(5, 0), QStringLiteral("trace starts on the nearby vertex (%1,%2)")
                  .arg(vt.path().value(0).x()).arg(vt.path().value(0).y()));
        }
        // Dense data like an SDE parcel layer: 40,000 parcels with curved sides, zoomed out.
        {
            cartova::MapDocument dd;
            dd.setCrs(QStringLiteral("EPSG:32639"));
            auto dense = std::make_shared<cartova::VectorLayer>();
            dense->name = QStringLiteral("Dense");
            for (int gx = 0; gx < 200; ++gx)
                for (int gy = 0; gy < 200; ++gy) {
                    QVector<QPointF> ring;
                    const double x0 = gx * 20, y0 = gy * 20;
                    for (int k = 0; k < 10; ++k) ring << QPointF(x0 + k * 2, y0 + 0.3 * std::sin(k));
                    for (int k = 0; k < 10; ++k) ring << QPointF(x0 + 20, y0 + k * 2);
                    for (int k = 0; k < 10; ++k) ring << QPointF(x0 + 20 - k * 2, y0 + 20);
                    for (int k = 0; k < 10; ++k) ring << QPointF(x0, y0 + 20 - k * 2);
                    ring << ring.first();
                    dense->appendFeature(ring, cartova::VectorLayer::EditGeometry::Polygon);
                }
            dd.addLayer(dense);
            cartova::Tracer dt(&dd);
            dt.setEnabled(true);
            QElapsedTimer timer;
            timer.start();
            const bool ok = dt.begin(QPointF(2000, 2001), 1.0); // 8 px tolerance at 0.125 m/px
            const qint64 beginMs = timer.elapsed();
            timer.restart();
            for (int k = 0; k < 60; ++k)
                dt.update(QPointF(2000 + k * 3, 2000.5));
            const qint64 moveMs = timer.elapsed();
            check(ok && beginMs < 2500 && moveMs < 3000 && dt.path().size() >= 2,
                  QStringLiteral("trace on 40,000 dense parcels: start %1 ms, 60 moves %2 ms, %3 vertices").arg(beginMs).arg(moveMs).arg(dt.path().size()));
        }
        // Clip (Modify Features): input = selected polygon, targets = what it touches.
        {
            cartova::MapDocument cd;
            cd.setCrs(QStringLiteral("EPSG:32636"));
            QUndoStack undo;
            cartova::EditSession es(&cd, &undo);
            auto clipper = std::make_shared<cartova::VectorLayer>();
            clipper->name = QStringLiteral("Clipper");
            clipper->appendFeature({{50, -10}, {150, -10}, {150, 110}, {50, 110}, {50, -10}}, cartova::VectorLayer::EditGeometry::Polygon);
            auto tgt = std::make_shared<cartova::VectorLayer>();
            tgt->name = QStringLiteral("Parcels");
            tgt->setEditable(true);
            tgt->appendFeature({{0, 0}, {100, 0}, {100, 100}, {0, 100}, {0, 0}}, cartova::VectorLayer::EditGeometry::Polygon);   // crosses
            tgt->appendFeature({{-50, 0}, {-20, 0}, {-20, 30}, {-50, 30}, {-50, 0}}, cartova::VectorLayer::EditGeometry::Polygon); // outside
            cd.addLayer(clipper);
            cd.addLayer(tgt);
            clipper->select({0}, cartova::VectorLayer::SelectionMode::New);
            auto area = [&](int i) {
                double s = 0;
                for (const auto &ring : tgt->parts(i))
                    for (int k = 0; k + 1 < ring.size(); ++k)
                        s += ring[k].x() * ring[k + 1].y() - ring[k + 1].x() * ring[k].y();
                return std::abs(s) / 2;
            };
            using CM = cartova::EditSession::ClipMethod;
            const auto cands = es.clipCandidates(0, CM::Discard);
            check(cands.size() == 1 && cands[0].index == 0, QStringLiteral("clip targets: only the feature touching the clip area (%1)").arg(cands.size()));
            QString err = es.clipFeatures(0, CM::Discard, cands);
            check(err.isEmpty() && std::abs(area(0) - 5000) < 1e-6, QStringLiteral("Clip Discard keeps the remainder (area %1) %2").arg(area(0)).arg(err));
            undo.undo();
            err = es.clipFeatures(0, CM::Preserve, es.clipCandidates(0, CM::Preserve));
            check(err.isEmpty() && std::abs(area(0) - 5000) < 1e-6 && !tgt->isDeleted(1), QStringLiteral("Clip Preserve keeps the inside part, other features stay"));
            undo.undo();
            err = es.clipFeatures(0, CM::Contain, es.clipCandidates(0, CM::Contain));
            check(err.isEmpty() && std::abs(area(0) - 5000) < 1e-6, QStringLiteral("Clip Contain keeps the inside part %1").arg(err));
            undo.undo();
            const int before = tgt->featureCount();
            err = es.clipFeatures(0, CM::Split, es.clipCandidates(0, CM::Split));
            const int added = tgt->featureCount() - before;
            check(err.isEmpty() && added == 1 && std::abs(area(0) - 5000) < 1e-6 && std::abs(area(before) - 5000) < 1e-6,
                  QStringLiteral("Clip Split keeps both parts as two features (%1 added)").arg(added));
            undo.undo();
            err = es.clipFeatures(5, CM::Discard, es.clipCandidates(5, CM::Discard)); // buffered by 5
            check(err.isEmpty() && std::abs(area(0) - 4500) < 1e-3, QStringLiteral("Clip with a buffer distance (area %1)").arg(area(0)));
            undo.undo();
            // Split anywhere: a cutting line through the middle of an edge (no vertex there), whose
            // ends stop exactly on the boundary (snapped), still splits.
            clipper->select({}, cartova::VectorLayer::SelectionMode::New);
            tgt->select({0}, cartova::VectorLayer::SelectionMode::New); // Split cuts the selection only
            const int n0 = tgt->featureCount();
            err = es.splitWith({QPointF(37.3, 0), QPointF(61.7, 100)}, 0.5);
            check(err.isEmpty() && tgt->featureCount() == n0 + 1, QStringLiteral("Split cuts anywhere, also with the ends snapped on the edges %1").arg(err));
        }
        // Arcs: tangent curve from (0,0) heading east to (10,10) is a quarter circle centred at (0,10).
        const QVector<QPointF> ta = cartova::MapCanvas::tangentArcPoints(QPointF(0, 0), QPointF(1, 0), QPointF(10, 10));
        double maxErr = 0;
        for (const QPointF &q : ta)
            maxErr = std::max(maxErr, std::abs(std::hypot(q.x(), q.y() - 10) - 10));
        const QPointF first = ta.value(0);
        check(!ta.isEmpty() && ta.last() == QPointF(10, 10) && maxErr < 1e-6 && first.x() > 0 && first.y() >= 0 && first.y() < first.x(),
              QStringLiteral("tangent curve: on the circle (error %1), leaves eastwards, ends on the click (%2 points)").arg(maxErr).arg(ta.size()));
        const QVector<QPointF> tr = cartova::MapCanvas::tangentArcPoints(QPointF(0, 0), QPointF(1, 0), QPointF(10, -10));
        check(!tr.isEmpty() && tr.value(0).y() < 0 && tr.last() == QPointF(10, -10), QStringLiteral("tangent curve turns right when the end is on the right"));
        const QVector<QPointF> ea = cartova::MapCanvas::arcPoints(QPointF(0, 0), QPointF(5, 5), QPointF(10, 0)); // endpoint arc through (5,5)
        double e2 = 0;
        for (const QPointF &q : ea)
            e2 = std::max(e2, std::abs(std::hypot(q.x() - 5, q.y()) - 5));
        check(ea.last() == QPointF(10, 0) && e2 < 1e-6, QStringLiteral("endpoint arc: half circle through the bend point (error %1)").arg(e2));
        // Symbology saved with the project: round trip.
        {
            auto l = std::make_shared<cartova::VectorLayer>();
            l->appendFeature({{0, 0}, {10, 0}}, cartova::VectorLayer::EditGeometry::Line);
            QVector<QVariant> vals{QVariant(QStringLiteral("3"))};
            l->setUniqueValues(QStringLiteral("SUBTYPE_CD"), vals);
            l->setClassValueLabels({{QStringLiteral("3"), QStringLiteral("Edge line")}});
            auto cls = l->classes().value(0);
            cls.cim = QJsonObject{{"type", "CIMLineSymbol"}, {"symbolLayers", QJsonArray{QJsonObject{{"type", "CIMSolidStroke"}, {"width", 3}, {"color", QJsonObject{{"type", "CIMRGBColor"}, {"values", QJsonArray{255, 0, 0, 100}}}}}}}};
            l->setClassStyle(0, cls);
            const QJsonObject saved = l->styleJson();
            auto r = std::make_shared<cartova::VectorLayer>();
            r->appendFeature({{0, 0}, {10, 0}}, cartova::VectorLayer::EditGeometry::Line);
            r->applyStyleJson(saved);
            r->reclassify(vals);
            check(r->renderer() == cartova::VectorLayer::Renderer::UniqueValues && r->rendererField() == QLatin1String("SUBTYPE_CD") &&
                      r->classes().size() == 1 && r->classes()[0].cim == cls.cim && r->symbolClassLabel(0) == l->symbolClassLabel(0) &&
                      r->styleJson() == saved,
                  QStringLiteral("symbology round trip (renderer, classes, Pro symbol, labels): class \"%1\"").arg(r->symbolClassLabel(0)));
        }
        QFile f(QApplication::arguments().at(tt + 1));
        if (f.open(QIODevice::WriteOnly | QIODevice::Text))
            f.write((lines.join(QLatin1Char('\n')) + QStringLiteral("\n%1 FAILURE(S)\n").arg(fails)).toUtf8());
        return fails;
    }
    // --plugin-test <folder> <log>: plugins and add-ins (0.20.0).
    if (const int pt = QApplication::arguments().indexOf(QStringLiteral("--plugin-test")); pt >= 0 && pt + 2 < QApplication::arguments().size())
        return cartova::runPluginTest(QApplication::arguments().at(pt + 1), QApplication::arguments().at(pt + 2));
    // --topology-test <folder> <log>: topology rules, QC fixes and safety helpers (0.19.0), synthetic data.
    if (const int tt = QApplication::arguments().indexOf(QStringLiteral("--topology-test")); tt >= 0 && tt + 2 < QApplication::arguments().size())
        return cartova::runTopologyTest(QApplication::arguments().at(tt + 1), QApplication::arguments().at(tt + 2));
    // --tools-test <folder> <log>: Join Field, Eliminate, Smooth, Raster Calculator, Zonal Statistics.
    if (const int tt = QApplication::arguments().indexOf(QStringLiteral("--tools-test")); tt >= 0 && tt + 2 < QApplication::arguments().size())
        return cartova::gp::native::runNewToolsTest(QApplication::arguments().at(tt + 1), QApplication::arguments().at(tt + 2));
    // --notebook-test <log>: runs Python cells through the notebook kernel.
    if (const int nt = QApplication::arguments().indexOf(QStringLiteral("--notebook-test")); nt >= 0 && nt + 1 < QApplication::arguments().size()) {
        QStringList lines;
        int fails = 0;
        auto check = [&](bool ok, const QString &what) {
            lines << (ok ? QStringLiteral("PASS  ") : QStringLiteral("FAIL  ")) + what;
            fails += ok ? 0 : 1;
        };
        QString desc;
        const QString py = cartova::NotebookPane::findPython(&desc);
        lines << QStringLiteral("python: %1 (%2)").arg(py, desc);
        cartova::NotebookPane nb;
        nb.setContextProvider([] {
            cartova::NotebookPane::Context k;
            k.layers.append(QJsonObject{{"name", "Roads"}, {"source", "C:/data/a.gdb"}, {"layer", "Roads"}});
            k.defaultGdb = QStringLiteral("C:/data/a.gdb");
            return k;
        });
        QString added;
        QObject::connect(&nb, &cartova::NotebookPane::addToMapRequested, [&](const QString &p) { added = p; });
        nb.setCells({QStringLiteral("x = 2 + 3\nx"), QStringLiteral("for i in range(3):\n    print(i * x)"),
                     QStringLiteral("[l['name'] for l in geox.layers]"), QStringLiteral("geox.add_to_map(geox.default_gdb + '/Roads')"),
                     QStringLiteral("1/0")});
        const QStringList out = nb.runAllAndWait(120000);
        check(out.value(0) == QLatin1String("5"), QStringLiteral("last expression shown: '%1'").arg(out.value(0)));
        check(out.value(1) == QLatin1String("0\n5\n10"), QStringLiteral("variables kept between cells, print output: '%1'").arg(out.value(1)));
        check(out.value(2) == QLatin1String("['Roads']"), QStringLiteral("geox.layers: '%1'").arg(out.value(2)));
        check(added == QLatin1String("C:/data/a.gdb/Roads"), QStringLiteral("geox.add_to_map asks GEOX to add '%1'").arg(added));
        check(out.value(4).contains(QLatin1String("ZeroDivisionError")), QStringLiteral("errors show the traceback"));
        const QString tmp = QDir::temp().filePath(QStringLiteral("geox_nb_test.ipynb"));
        nb.saveNotebook(tmp);
        cartova::NotebookPane nb2;
        check(nb2.openNotebook(tmp), QStringLiteral("saved as .ipynb and opened again"));
        QFile::remove(tmp);
        QFile f(QApplication::arguments().at(nt + 1));
        if (f.open(QIODevice::WriteOnly | QIODevice::Text))
            f.write((lines.join(QLatin1Char('\n')) + QStringLiteral("\n%1 FAILURE(S)\n").arg(fails)).toUtf8());
        return fails;
    }
    // "GEOX --crash-report <file>": the window that explains an unexpected close (started by the
    // crash handler of the GEOX that closed).
    if (const int c = QApplication::arguments().indexOf(QStringLiteral("--crash-report")); c >= 0 && c + 1 < QApplication::arguments().size())
        return cartova::crash::showReport(QApplication::arguments().at(c + 1));
    cartova::crash::install(QApplication::applicationVersion());
    if (QApplication::arguments().contains(QStringLiteral("--crash-test"))) { // checks the crash report (developers)
        cartova::crash::note(QStringLiteral("Crash test requested"));
        volatile int *p = nullptr;
        *p = 1;
    }

    if (const int t = QApplication::arguments().indexOf(QStringLiteral("--selftest"));
        t >= 0 && t + 1 < QApplication::arguments().size())
        return cartova::runSelfTest(QApplication::arguments().at(t + 1));
    if (const int t = QApplication::arguments().indexOf(QStringLiteral("--dbtest"));
        t >= 0 && t + 1 < QApplication::arguments().size())
        return cartova::runDbTest(QApplication::arguments().at(t + 1));

    // --dialog-shot <file.png>: render the Database Connection dialog (documentation).
    if (const int d = QApplication::arguments().indexOf(QStringLiteral("--dialog-shot"));
        d >= 0 && d + 1 < QApplication::arguments().size()) {
        cartova::DatabaseConnectionDialog dlg;
        dlg.show();
        QApplication::processEvents();
        return dlg.grab().save(QApplication::arguments().at(d + 1)) ? 0 : 1;
    }

    // --backups-shot <file.png>: Project > Backups with two sample jobs (separate settings, the
    // user's own backup jobs are not touched).
    if (const int d = QApplication::arguments().indexOf(QStringLiteral("--backups-shot"));
        d >= 0 && d + 1 < QApplication::arguments().size()) {
        QCoreApplication::setApplicationName(QCoreApplication::applicationName() + QStringLiteral("-shot"));
        cartova::BackupScheduler sched;
        cartova::BackupScheduler::Job a, b;
        a.name = QStringLiteral("Parcels GDB");
        a.kind = cartova::BackupScheduler::Kind::FileGdb;
        a.source = QStringLiteral("D:/GIS/Parcels.gdb");
        a.folder = QStringLiteral("D:/GIS/Backups");
        a.every = cartova::BackupScheduler::Every::Hours;
        a.interval = 4;
        a.keep = 12;
        a.lastRun = QDateTime::currentDateTime().addSecs(-3600);
        a.lastOk = true;
        a.lastMessage = QStringLiteral("Backup done and verified: Parcels_GDB_20261116_120000.gdb");
        a.lastItem = QStringLiteral("D:/GIS/Backups/Parcels_GDB_20261116_120000.gdb");
        b.name = QStringLiteral("SDE nightly");
        b.kind = cartova::BackupScheduler::Kind::Database;
        b.source = QStringLiteral("sde_server");
        b.folder = QStringLiteral("E:/Backups/SDE");
        b.every = cartova::BackupScheduler::Every::Daily;
        b.at = QTime(2, 0);
        b.keep = 7;
        sched.setJobs({a, b});
        cartova::ScheduledBackupsDialog dlg(&sched);
        dlg.show();
        QApplication::processEvents();
        const bool ok = dlg.grab().save(QApplication::arguments().at(d + 1));
        sched.setJobs({});
        return ok ? 0 : 1;
    }
    // --symbol-shot <file.png>: render the Format Symbol dialog (documentation).
    if (const int d = QApplication::arguments().indexOf(QStringLiteral("--symbol-shot"));
        d >= 0 && d + 1 < QApplication::arguments().size()) {
        cartova::SymbolStyle st;
        st.fill = QColor(190, 232, 255);
        st.outline = QColor(64, 101, 235);
        st.width = 0.4;
        const QString kindArg = QApplication::arguments().value(d + 2);
        const auto kind = kindArg == QLatin1String("line")    ? cartova::FormatSymbolDialog::Kind::Line
                          : kindArg == QLatin1String("point") ? cartova::FormatSymbolDialog::Kind::Point
                                                              : cartova::FormatSymbolDialog::Kind::Polygon;
        cartova::FormatSymbolDialog dlg(kind, st, QStringLiteral("Parcels"));
        dlg.show();
        // Let the ArcGIS Pro style load and its pictures draw (background reading).
        QElapsedTimer waitTimer;
        waitTimer.start();
        while (waitTimer.elapsed() < 6000) {
            QApplication::processEvents(QEventLoop::AllEvents, 50);
            QThread::msleep(20);
        }
        if (auto *list = dlg.findChildren<QListWidget *>().value(1)) // the Pro styles list
            if (const QString pick = QApplication::arguments().value(d + 3); !pick.isEmpty())
                for (int i = 0; i < list->count(); ++i)
                    if (list->item(i)->text() == pick) {
                        list->setCurrentRow(i);
                        break;
                    }
        QApplication::processEvents();
        return dlg.grab().save(QApplication::arguments().at(d + 1)) ? 0 : 1;
    }

    for (const char *flag : {"--screenshot", "--start-page-shot", "--selftest", "--symbol-shot", "--dialog-shot"})
        if (QApplication::arguments().contains(QLatin1String(flag)))
            cartova::Motion::suspend(); // captures show the final state
    // --splash-shot <file.png>: render the splash screen and exit.
    if (const int ss = QApplication::arguments().indexOf(QStringLiteral("--splash-shot")); ss >= 0 && ss + 1 < QApplication::arguments().size()) {
        auto *sp = new cartova::Splash;
        sp->show();
        QApplication::processEvents();
        return sp->grab().save(QApplication::arguments().at(ss + 1)) ? 0 : 1;
    }
    // --start-page-shot <file.png>: render the start page (documentation / visual check) and exit.
    if (const int sp = QApplication::arguments().indexOf(QStringLiteral("--start-page-shot")); sp >= 0 && sp + 1 < QApplication::arguments().size()) {
        cartova::Theme::setMode(QApplication::arguments().contains(QStringLiteral("--dark")) ? cartova::Theme::Mode::Dark
                                                                                            : cartova::Theme::Mode::Light);
        cartova::StartPage page(QApplication::arguments().contains(QStringLiteral("--in-app")),
                                QApplication::arguments().contains(QStringLiteral("--open")) ? cartova::StartPage::Page::Open
                                                                                             : cartova::StartPage::Page::New);
        page.show();
        QApplication::processEvents();
        if (QApplication::arguments().contains(QStringLiteral("--create"))) {
            cartova::CreateProjectDialog c(QStringLiteral("Map"));
            c.show();
            QApplication::processEvents();
            return c.grab().save(QApplication::arguments().at(sp + 1)) ? 0 : 1;
        }
        return page.grab().save(QApplication::arguments().at(sp + 1)) ? 0 : 1;
    }

    // Screenshots: the theme is chosen before the window builds its icons.
    if (QApplication::arguments().contains(QStringLiteral("--screenshot")))
        cartova::Theme::setMode(QApplication::arguments().contains(QStringLiteral("--dark")) ? cartova::Theme::Mode::Dark
                                                                                            : cartova::Theme::Mode::Light);
    // GEOX splash while the main window is built (not for automated captures).
    QPointer<cartova::Splash> splash;
    if (!QApplication::arguments().contains(QStringLiteral("--screenshot")) && !QApplication::arguments().contains(QStringLiteral("--no-splash"))) {
        splash = new cartova::Splash;
        splash->show();
        cartova::Motion::fadeInWindow(splash, cartova::Motion::kNormal);
        for (int i = 0; i < 12; ++i) { // let it paint and fade in
            QApplication::processEvents();
            QThread::msleep(15);
        }
    }

    auto stage = [&splash](const QString &m) {
        if (splash) {
            splash->setMessage(m);
            QApplication::processEvents();
        }
    };
    stage(QObject::tr("Loading coordinate systems…"));
    cartova::crs::find(QStringLiteral("EPSG:4326")); // builds the coordinate-system list once
    stage(QObject::tr("Preparing the basemap…"));
    if (const cartova::BasemapDef *bm = cartova::basemaps::find(cartova::basemaps::defaultId());
        bm && !QApplication::arguments().contains(QStringLiteral("--screenshot")) && !QApplication::arguments().contains(QStringLiteral("--selftest")))
        cartova::TileFetcher::instance()->prefetch(*bm, QRectF(QPointF(-180, -85), QPointF(180, 85)), 0, 3); // the world, small scales
    stage(QObject::tr("Loading symbol fonts…"));
    cartova::styles::loadProFonts(); // ESRI fonts of the installed ArcGIS Pro (for Pro symbols)
    stage(QObject::tr("Building the workspace…"));
    cartova::MainWindow window;
    stage(QObject::tr("Ready"));
    // Crash report breadcrumbs: every command the user runs.
    for (QAction *a : window.findChildren<QAction *>())
        QObject::connect(a, &QAction::triggered, a, [a] {
            cartova::crash::note(QStringLiteral("Command: %1").arg(a->text().remove(QLatin1Char('&'))));
        });

    // --screenshot <file.png> [--dark] [--tab N]: render the main window to an image and exit.
    // Used for documentation and visual regression checks; never touches user settings.
    // --add <dataset> (repeatable): add every layer of the dataset at startup, without the picker.
    const QStringList args = QApplication::arguments();
    QStringList toAdd;
    for (int i = 0; i + 1 < args.size(); ++i)
        if (args[i] == QLatin1String("--add"))
            toAdd << args[i + 1];

    const int shotIdx = args.indexOf(QStringLiteral("--screenshot"));
    if (shotIdx >= 0 && shotIdx + 1 < args.size()) {
        const QString out = args.at(shotIdx + 1);
        cartova::Theme::setMode(args.contains(QStringLiteral("--dark")) ? cartova::Theme::Mode::Dark
                                                                        : cartova::Theme::Mode::Light);
        window.setProperty("cartova.unattended", true); // no save prompts when the capture quits
        if (const int ti = args.indexOf(QStringLiteral("--tab")); ti >= 0 && ti + 1 < args.size())
            window.setRibbonTab(args.at(ti + 1).toInt());
        window.resize(1600, 900);
        window.show();
        if (!toAdd.isEmpty()) {
            QStringList only; // --only <layer> (repeatable): add just these layers of the datasets
            for (int oi = args.indexOf(QStringLiteral("--only")); oi >= 0 && oi + 1 < args.size(); oi = args.indexOf(QStringLiteral("--only"), oi + 1))
                only << args.at(oi + 1);
            // --basemap-first <id>: the basemap is on the map before the data, as on a new map.
            if (const int bf = args.indexOf(QStringLiteral("--basemap-first")); bf >= 0 && bf + 1 < args.size())
                window.setBasemapById(args.at(bf + 1));
            window.addPaths(toAdd, false, only);
        }
        if (const int b = args.indexOf(QStringLiteral("--basemap")); b >= 0 && b + 1 < args.size())
            window.setBasemapById(args.at(b + 1));
        // --crs <id>: switch the map coordinate system once the data is loaded (reprojection test).
        if (const int c = args.indexOf(QStringLiteral("--crs")); c >= 0 && c + 1 < args.size()) {
            const QString crsId = args.at(c + 1);
            auto *waitLoad = new QTimer(&window);
            QObject::connect(waitLoad, &QTimer::timeout, &window, [&window, waitLoad, crsId] {
                if (window.pendingLoads() > 0)
                    return;
                waitLoad->stop();
                window.changeMapCrsById(crsId);
            });
            waitLoad->start(500);
        }
        // Wait until background loads finish (max ~2 minutes), then capture.
        auto *poll = new QTimer(&window);
        auto started = std::make_shared<qint64>(QDateTime::currentMSecsSinceEpoch());
        QObject::connect(poll, &QTimer::timeout, &window, [&window, out, poll, started]() {
            const bool timeUp = QDateTime::currentMSecsSinceEpoch() - *started > 120000;
            if (window.pendingLoads() > 0 && !timeUp)
                return;
            poll->stop();
            // --label <Layer>=<field>: label a layer before the capture.
            const QStringList a = QApplication::arguments();
            if (const int li = a.indexOf(QStringLiteral("--label")); li >= 0 && li + 1 < a.size()) {
                const QStringList kv = a.at(li + 1).split(QLatin1Char('='));
                if (kv.size() == 2)
                    window.labelLayerByName(kv[0], kv[1]);
            }
            // --group Name=Layer1,Layer2: group layers before the capture.
            if (const int gi = a.indexOf(QStringLiteral("--group")); gi >= 0 && gi + 1 < a.size())
                window.groupLayersByName(a.at(gi + 1).section(QLatin1Char('='), 0, 0),
                                         a.at(gi + 1).section(QLatin1Char('='), 1).split(QLatin1Char(',')));
            // --dock <objectName>: show and raise a dock (e.g. dock.create, dock.modify).
            for (int di = a.indexOf(QStringLiteral("--dock")); di >= 0 && di + 1 < a.size();
                 di = a.indexOf(QStringLiteral("--dock"), di + 1))
                if (auto *d = window.findChild<QDockWidget *>(a.at(di + 1))) {
                    d->show();
                    d->raise();
                }
            // --tool <Buffer_analysis>: open a GEOX tool in the Geoprocessing pane.
            if (const int pi = a.indexOf(QStringLiteral("--tool")); pi >= 0 && pi + 1 < a.size())
                if (auto *gp = window.findChild<cartova::GeoprocessingPane *>()) {
                    if (auto *d = window.findChild<QDockWidget *>(QStringLiteral("dock.geoprocessing"))) {
                        d->show();
                        d->raise();
                    }
                    gp->openToolByName(a.at(pi + 1));
                }
            if (const int ti = a.indexOf(QStringLiteral("--template")); ti >= 0 && ti + 1 < a.size())
                if (auto *cp = window.findChild<cartova::CreateFeaturesPane *>())
                    cp->selectTemplate(a.at(ti + 1));
            if (const int si = a.indexOf(QStringLiteral("--select")); si >= 0 && si + 1 < a.size())
                window.selectFirstFeatures(a.at(si + 1), 3);
            // --select-shape <polygon|lasso|circle|line|trace>:x,y;x,y;... (map units): draw a selection
            // shape with real mouse events on the map, like a user (Select drop-down test).
            // --click x,y (map units): one click of the Select tool there; the result and the selection
            // chip (overlapping features) go beside the screenshot.
            if (const int ci = a.indexOf(QStringLiteral("--click")); ci >= 0 && ci + 1 < a.size())
                if (auto *cv = window.findChild<cartova::MapCanvas *>()) {
                    for (int ui = a.indexOf(QStringLiteral("--unselectable")); ui >= 0 && ui + 1 < a.size();
                         ui = a.indexOf(QStringLiteral("--unselectable"), ui + 1))
                        window.setLayerSelectableForTest(a.at(ui + 1), false);
                    cv->setTool(cartova::MapCanvas::Tool::Select);
                    cv->setSelectShape(cartova::MapCanvas::SelectShape::Rectangle);
                    const QPointF sp = cv->toScreen(QPointF(a.at(ci + 1).section(QLatin1Char(','), 0, 0).toDouble(),
                                                            a.at(ci + 1).section(QLatin1Char(','), 1, 1).toDouble()));
                    QCursor::setPos(cv->mapToGlobal(sp.toPoint()));
                    QMouseEvent pr(QEvent::MouseButtonPress, sp, cv->mapToGlobal(sp), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                    QApplication::sendEvent(cv, &pr);
                    QMouseEvent rl(QEvent::MouseButtonRelease, sp, cv->mapToGlobal(sp), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
                    QApplication::sendEvent(cv, &rl);
                    QApplication::processEvents();
                    QStringList items;
                    if (auto *chip = cv->findChild<QToolButton *>(QStringLiteral("SelectionChip")); chip && chip->menu())
                        for (QAction *act : chip->menu()->actions())
                            items << (act->isSeparator() ? QStringLiteral("[") + act->text() + QStringLiteral("]") : act->text());
                    QFile res(out + QStringLiteral(".txt"));
                    if (res.open(QIODevice::WriteOnly | QIODevice::Text))
                        res.write(QStringLiteral("click: %1 selected; chip: %2\n").arg(window.totalSelectedForTest())
                                      .arg(items.isEmpty() ? QStringLiteral("none") : items.join(QStringLiteral(" | "))).toUtf8());
                }
            // --make-template <name> (after --select): the selection becomes a template;
            // --place-template <name>:x,y,deg;x,y,deg: draw it there (map units, rotation in degrees).
            if (const int mi = a.indexOf(QStringLiteral("--make-template")); mi >= 0 && mi + 1 < a.size()) {
                QStringList lines;
                const QString name = a.at(mi + 1);
                const QString target = a.indexOf(QStringLiteral("--select")) >= 0 ? a.at(a.indexOf(QStringLiteral("--select")) + 1) : QString();
                const int before = window.featureCountForTest(target);
                const QString e = window.addSelectionAsTemplateForTest(name);
                lines << QStringLiteral("make-template %1: %2").arg(name, e.isEmpty() ? QStringLiteral("ok") : e);
                if (const int pi = a.indexOf(QStringLiteral("--place-template")); pi >= 0 && pi + 1 < a.size())
                    for (const QString &spec : a.at(pi + 1).section(QLatin1Char(':'), 1).split(QLatin1Char(';'), Qt::SkipEmptyParts)) {
                        const QStringList v = spec.split(QLatin1Char(','));
                        const QString pe = window.placeTemplateForTest(a.at(pi + 1).section(QLatin1Char(':'), 0, 0),
                                                                       QPointF(v.value(0).toDouble(), v.value(1).toDouble()),
                                                                       v.value(2).toDouble());
                        lines << QStringLiteral("place %1: %2").arg(spec, pe.isEmpty() ? QStringLiteral("ok") : pe);
                    }
                window.zoomFullForTest();
                lines << QStringLiteral("features in %1: %2 -> %3").arg(target).arg(before).arg(window.featureCountForTest(target));
                lines << window.templateInfoForTest(name);
                QFile res(out + QStringLiteral(".txt"));
                if (res.open(QIODevice::WriteOnly | QIODevice::Text))
                    res.write((lines.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8());
            }
            // --unselectable <layer>: switch a layer off in List By Selection first (repeatable).
            for (int ui = a.indexOf(QStringLiteral("--unselectable")); ui >= 0 && ui + 1 < a.size();
                 ui = a.indexOf(QStringLiteral("--unselectable"), ui + 1))
                window.setLayerSelectableForTest(a.at(ui + 1), false);
            if (const int ss = a.indexOf(QStringLiteral("--select-shape")); ss >= 0 && ss + 1 < a.size())
                if (auto *cv = window.findChild<cartova::MapCanvas *>()) {
                    using S = cartova::MapCanvas::SelectShape;
                    const QString kind = a.at(ss + 1).section(QLatin1Char(':'), 0, 0).toLower();
                    QVector<QPointF> pts;
                    for (const QString &xy : a.at(ss + 1).section(QLatin1Char(':'), 1).split(QLatin1Char(';'), Qt::SkipEmptyParts))
                        pts << cv->toScreen(QPointF(xy.section(QLatin1Char(','), 0, 0).toDouble(), xy.section(QLatin1Char(','), 1, 1).toDouble()));
                    const S shape = kind == QLatin1String("polygon") ? S::Polygon : kind == QLatin1String("lasso") ? S::Lasso
                                  : kind == QLatin1String("circle")  ? S::Circle  : kind == QLatin1String("line")  ? S::Line
                                  : kind == QLatin1String("trace")   ? S::Trace   : S::Rectangle;
                    cv->setTool(cartova::MapCanvas::Tool::Select);
                    cv->setSelectShape(shape);
                    auto send = [cv](QEvent::Type t, const QPointF &p) {
                        const Qt::MouseButton b = t == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton;
                        const Qt::MouseButtons bs = t == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::MouseButtons(Qt::LeftButton);
                        QMouseEvent e(t, p, cv->mapToGlobal(p), b, bs, Qt::NoModifier);
                        QApplication::sendEvent(cv, &e);
                    };
                    if (!pts.isEmpty() && (shape == S::Lasso || shape == S::Circle)) {
                        send(QEvent::MouseButtonPress, pts.first());
                        for (int i = 1; i < pts.size(); ++i) {
                            QMouseEvent e(QEvent::MouseMove, pts[i], cv->mapToGlobal(pts[i]), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
                            QApplication::sendEvent(cv, &e);
                        }
                        send(QEvent::MouseButtonRelease, pts.last());
                    } else if (!pts.isEmpty() && shape == S::Trace) {
                        send(QEvent::MouseButtonPress, pts.first());
                        send(QEvent::MouseButtonRelease, pts.first());
                        for (int i = 1; i < pts.size(); ++i)
                            send(QEvent::MouseMove, pts[i]);
                        send(QEvent::MouseButtonPress, pts.last());
                        send(QEvent::MouseButtonRelease, pts.last());
                    } else {
                        for (const QPointF &p : pts) {
                            send(QEvent::MouseMove, p);
                            send(QEvent::MouseButtonPress, p);
                            send(QEvent::MouseButtonRelease, p);
                        }
                        if (!pts.isEmpty())
                            send(QEvent::MouseButtonDblClick, pts.last());
                    }
                    if (!a.contains(QStringLiteral("--keep-shape")))
                        cv->setTool(cartova::MapCanvas::Tool::Select);
                    QFile res(out + QStringLiteral(".txt")); // result beside the screenshot
                    if (res.open(QIODevice::WriteOnly | QIODevice::Text))
                        res.write(QStringLiteral("select-shape %1: %2 selected\n").arg(kind).arg(window.totalSelectedForTest()).toUtf8());
                }
            if (const int ci = a.indexOf(QStringLiteral("--command")); ci >= 0 && ci + 1 < a.size())
                window.triggerCommand(a.at(ci + 1));
            if (a.contains(QStringLiteral("--sketch")))
                window.demoSketch();
            if (const int ti = a.indexOf(QStringLiteral("--table")); ti >= 0 && ti + 1 < a.size())
                window.openAttributeTableByName(a.at(ti + 1));
            if (a.contains(QStringLiteral("--clip-test")) || a.contains(QStringLiteral("--clip-demo"))) {
                bool ok = false;
                const QString report = window.runClipTest(&ok, a.contains(QStringLiteral("--clip-test")));
                QFile f(QFileInfo(out).absolutePath() + QStringLiteral("/cliptest.log"));
                if (f.open(QIODevice::WriteOnly | QIODevice::Text))
                    f.write(report.toUtf8() + (ok ? "\nRESULT OK\n" : "\nRESULT FAILED\n"));
            }
            if (a.contains(QStringLiteral("--split-test"))) {
                bool ok = false;
                const QString report = window.runSplitTest(&ok);
                QFile f(QFileInfo(out).absolutePath() + QStringLiteral("/splittest.log"));
                if (f.open(QIODevice::WriteOnly | QIODevice::Text))
                    f.write(report.toUtf8() + (ok ? "\nRESULT OK\n" : "\nRESULT FAILED\n"));
            }
            if (a.contains(QStringLiteral("--draw-test"))) {
                bool ok = false;
                const QString report = window.runDrawTest(&ok);
                QFile f(QFileInfo(out).absolutePath() + QStringLiteral("/drawtest.log"));
                if (f.open(QIODevice::WriteOnly | QIODevice::Text))
                    f.write(report.toUtf8() + (ok ? "\nRESULT OK\n" : "\nRESULT FAILED\n"));
            }
            if (const int fi = a.indexOf(QStringLiteral("--filter")); fi >= 0 && fi + 1 < a.size())
                for (auto *t : window.findChildren<cartova::AttributeTableView *>())
                    t->setFilter(a.at(fi + 1));
            for (int pi = a.indexOf(QStringLiteral("--pro-symbol")); pi >= 0 && pi + 1 < a.size(); pi = a.indexOf(QStringLiteral("--pro-symbol"), pi + 1))
                window.applyProSymbol(a.at(pi + 1).section(QLatin1Char('='), 0, 0), a.at(pi + 1).section(QLatin1Char('='), 1));
            if (a.contains(QStringLiteral("--demo-bookmarks")))
                window.demoBookmarks();
            QWidget *dialog = nullptr;
            if (const int bi = a.indexOf(QStringLiteral("--bookmark-dialog")); bi >= 0 && bi + 1 < a.size())
                dialog = window.demoBookmarkDialog(a.at(bi + 1));
            QTimer::singleShot(1500, &window, [&window, out, dialog]() {
                (dialog ? dialog->grab() : window.grab()).save(out);
                QApplication::quit();
            });
        });
        poll->start(300);
        return app.exec();
    }

    // Like ArcGIS Pro: the start page comes first, on its own; the main window opens after the
    // project is chosen, behind an "Opening project" screen until everything is loaded.
    const bool hasProjectArg = std::any_of(args.cbegin() + 1, args.cend(), [](const QString &a) {
        return !a.startsWith(QLatin1String("--")) &&
               (a.endsWith(QLatin1String(".geox"), Qt::CaseInsensitive) || a.endsWith(QLatin1String(".cartova"), Qt::CaseInsensitive));
    });
    const bool startPageFirst = !hasProjectArg && toAdd.isEmpty() && !args.contains(QStringLiteral("--no-start-page"));
    if (splash)
        splash->finish(&window);
    if (startPageFirst) {
        if (!window.showStartPage(true))
            return 0;
        window.show();
    } else {
        window.show();
    }
    if (!toAdd.isEmpty())
        window.addPaths(toAdd, false);
    // "GEOX.exe project.geox" (file association; old .cartova projects too): open that project.
    bool opened = false;
    for (int i = 1; i < args.size(); ++i)
        if ((args[i].endsWith(QLatin1String(".geox"), Qt::CaseInsensitive) || args[i].endsWith(QLatin1String(".cartova"), Qt::CaseInsensitive)) &&
            !args[i].startsWith(QLatin1String("--"))) {
            window.openProjectFile(args[i]);
            opened = true;
            break;
        }
    // Shared bookmarks opened with GEOX: import them (after the project is chosen).
    QStringList bookmarkFiles;
    for (int i = 1; i < args.size(); ++i)
        if (args[i].endsWith(QLatin1String(".geobookmarks"), Qt::CaseInsensitive))
            bookmarkFiles << args[i];
    if (opened)
        window.beginLoadingGate(QObject::tr("Opening project…"));
    if (!bookmarkFiles.isEmpty())
        window.addPaths(bookmarkFiles, false);
    return app.exec();
}
