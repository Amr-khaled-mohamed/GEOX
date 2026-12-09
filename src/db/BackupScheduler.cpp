#include "db/BackupScheduler.h"

#include "db/Credentials.h"
#include "db/PgBackup.h"
#include "gdb/GdbManager.h"
#include "ui/dialogs/DatabaseDialogs.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QPointer>
#include <QProcess>
#include <QRegularExpression>
#include <QSettings>
#include <QThread>
#include <QTimer>
#include <QUuid>

#include <gdal_priv.h>
#include <ogrsf_frmts.h>

namespace cartova {

namespace {
const char *kKey = "backups/jobs";
const QString kTaskName = QStringLiteral("GEOX Backups");

QString tr(const char *s) { return QCoreApplication::translate("BackupScheduler", s); }

QJsonObject toJson(const BackupScheduler::Job &j)
{
    return {{"id", j.id},
            {"name", j.name},
            {"kind", int(j.kind)},
            {"source", j.source},
            {"folder", j.folder},
            {"every", int(j.every)},
            {"interval", j.interval},
            {"at", j.at.toString(QStringLiteral("HH:mm"))},
            {"weekday", j.weekday},
            {"keep", j.keep},
            {"enabled", j.enabled},
            {"created", j.created.toString(Qt::ISODate)},
            {"lastRun", j.lastRun.toString(Qt::ISODate)},
            {"lastOk", j.lastOk},
            {"lastMessage", j.lastMessage},
            {"lastItem", j.lastItem}};
}

BackupScheduler::Job fromJson(const QJsonObject &o)
{
    BackupScheduler::Job j;
    j.id = o.value("id").toString();
    j.name = o.value("name").toString();
    j.kind = BackupScheduler::Kind(o.value("kind").toInt());
    j.source = o.value("source").toString();
    j.folder = o.value("folder").toString();
    j.every = BackupScheduler::Every(o.value("every").toInt(int(BackupScheduler::Every::Daily)));
    j.interval = std::max(1, o.value("interval").toInt(1));
    j.at = QTime::fromString(o.value("at").toString(), QStringLiteral("HH:mm"));
    if (!j.at.isValid())
        j.at = QTime(2, 0);
    j.weekday = std::clamp(o.value("weekday").toInt(5), 1, 7);
    j.keep = std::max(0, o.value("keep").toInt(7));
    j.enabled = o.value("enabled").toBool(true);
    j.created = QDateTime::fromString(o.value("created").toString(), Qt::ISODate);
    j.lastRun = QDateTime::fromString(o.value("lastRun").toString(), Qt::ISODate);
    j.lastOk = o.value("lastOk").toBool();
    j.lastMessage = o.value("lastMessage").toString();
    j.lastItem = o.value("lastItem").toString();
    return j;
}

QVector<BackupScheduler::Job> readJobs()
{
    QSettings s;
    s.sync();
    QVector<BackupScheduler::Job> out;
    for (const QJsonValue &v : QJsonDocument::fromJson(s.value(kKey).toByteArray()).array())
        out << fromJson(v.toObject());
    return out;
}

// Name used in backup item names: letters, digits, '_' and '-' only.
QString safeName(const QString &name)
{
    QString s = name;
    s.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9_\\-]+")), QStringLiteral("_"));
    return s.isEmpty() ? QStringLiteral("backup") : s;
}

// Layers and feature counts of a vector dataset (to verify a copy).
QStringList datasetSignature(const QString &path, QString *error)
{
    QStringList sig;
    GDALDatasetUniquePtr ds(GDALDataset::Open(path.toUtf8().constData(), GDAL_OF_VECTOR | GDAL_OF_READONLY));
    if (!ds) {
        *error = tr("Cannot open %1.").arg(QDir::toNativeSeparators(path));
        return sig;
    }
    for (OGRLayer *l : ds->GetLayers())
        sig << QStringLiteral("%1: %2").arg(QString::fromUtf8(l->GetName())).arg(l->GetFeatureCount(TRUE));
    return sig;
}
} // namespace

BackupScheduler::BackupScheduler(QObject *parent) : QObject(parent) { reload(); }

void BackupScheduler::reload()
{
    m_jobs = readJobs();
    Q_EMIT jobsChanged();
}

void BackupScheduler::setJobs(const QVector<Job> &jobs)
{
    m_jobs = jobs;
    for (Job &j : m_jobs) {
        if (j.id.isEmpty())
            j.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        if (!j.created.isValid())
            j.created = QDateTime::currentDateTime();
    }
    save();
    Q_EMIT jobsChanged();
}

void BackupScheduler::save() const
{
    QJsonArray a;
    for (const Job &j : m_jobs)
        a.append(toJson(j));
    QSettings s;
    s.setValue(kKey, QJsonDocument(a).toJson(QJsonDocument::Compact));
    s.sync();
}

BackupScheduler::Kind BackupScheduler::kindOfPath(const QString &path)
{
    const QString p = QDir::fromNativeSeparators(path);
    return p.endsWith(QLatin1String(".gdb"), Qt::CaseInsensitive) || p.endsWith(QLatin1String(".gdb/"), Qt::CaseInsensitive)
               ? Kind::FileGdb
               : Kind::File;
}

QDateTime BackupScheduler::nextRun(const Job &j, const QDateTime &now)
{
    const QDateTime base = j.lastRun.isValid() ? j.lastRun : (j.created.isValid() ? j.created : now);
    switch (j.every) {
    case Every::Minutes:
        return base.addSecs(qint64(std::max(1, j.interval)) * 60);
    case Every::Hours:
        return base.addSecs(qint64(std::max(1, j.interval)) * 3600);
    case Every::Daily:
    case Every::Weekly: {
        // The scheduled slot at or before `now`; due when the last run (or creation) is older.
        QDateTime slot(now.date(), j.at);
        if (j.every == Every::Daily) {
            if (slot > now)
                slot = slot.addDays(-1);
        } else {
            slot = slot.addDays(-((now.date().dayOfWeek() - j.weekday + 7) % 7));
            if (slot > now)
                slot = slot.addDays(-7);
        }
        if (base < slot)
            return slot;
        return slot.addDays(j.every == Every::Daily ? 1 : 7);
    }
    }
    return {};
}

QString BackupScheduler::describe(const Job &j)
{
    QString when;
    switch (j.every) {
    case Every::Minutes: when = tr("Every %1 min").arg(j.interval); break;
    case Every::Hours: when = j.interval == 1 ? tr("Every hour") : tr("Every %1 hours").arg(j.interval); break;
    case Every::Daily: when = tr("Every day at %1").arg(j.at.toString(QStringLiteral("HH:mm"))); break;
    case Every::Weekly:
        when = tr("Every %1 at %2").arg(QLocale().dayName(j.weekday), j.at.toString(QStringLiteral("HH:mm")));
        break;
    }
    return j.keep > 0 ? tr("%1, keep the last %2").arg(when).arg(j.keep) : tr("%1, keep all").arg(when);
}

void BackupScheduler::start()
{
    if (m_timer)
        return;
    m_timer = new QTimer(this);
    m_timer->setInterval(60 * 1000);
    connect(m_timer, &QTimer::timeout, this, &BackupScheduler::check);
    m_timer->start();
    QTimer::singleShot(90 * 1000, this, &BackupScheduler::check); // overdue jobs, shortly after start-up
}

void BackupScheduler::check()
{
    if (isRunning())
        return;
    reload(); // the Windows task (or another GEOX) may have run a job meanwhile
    const QDateTime now = QDateTime::currentDateTime();
    for (const Job &j : std::as_const(m_jobs))
        if (j.enabled && nextRun(j, now) <= now) {
            runNow(j.id);
            return; // one at a time
        }
}

QString BackupScheduler::passwordFor(const Job &job)
{
    if (job.kind != Kind::Database)
        return {};
    QString user, password;
    credentials::load(job.source, &user, &password);
    return password;
}

bool BackupScheduler::runNow(const QString &id)
{
    if (isRunning())
        return false;
    Job job;
    bool found = false;
    for (const Job &j : std::as_const(m_jobs))
        if (j.id == id) {
            job = j;
            found = true;
        }
    if (!found)
        return false;
    m_runningId = id;
    Q_EMIT jobStarted(job.name);
    const QString password = passwordFor(job); // stays in memory, given to pg_dump through its environment
    QPointer<BackupScheduler> self(this);
    QThread *t = QThread::create([self, job, password] {
        const Outcome o = execute(job, password);
        QMetaObject::invokeMethod(qApp, [self, id = job.id, o] {
            if (self)
                self->finish(id, o);
        });
    });
    connect(t, &QThread::finished, t, &QObject::deleteLater);
    t->start();
    return true;
}

void BackupScheduler::finish(const QString &id, const Outcome &o)
{
    m_runningId.clear();
    m_jobs = readJobs(); // keep edits made while it ran
    QString name;
    for (Job &j : m_jobs)
        if (j.id == id) {
            j.lastRun = QDateTime::currentDateTime();
            j.lastOk = o.ok;
            j.lastItem = o.item;
            j.lastMessage = o.log.isEmpty() ? QString() : o.log.last();
            name = j.name;
        }
    save();
    Q_EMIT jobsChanged();
    Q_EMIT jobFinished(name, o.ok, o.log.isEmpty() ? QString() : o.log.last());
}

int BackupScheduler::runDueBlocking(QStringList *log)
{
    int failed = 0;
    reload();
    const QDateTime now = QDateTime::currentDateTime();
    const QVector<Job> due = [&] {
        QVector<Job> d;
        for (const Job &j : std::as_const(m_jobs))
            if (j.enabled && nextRun(j, now) <= now)
                d << j;
        return d;
    }();
    for (const Job &j : due) {
        log->append(tr("Backup \"%1\"...").arg(j.name));
        const Outcome o = execute(j, passwordFor(j));
        *log += o.log;
        if (!o.ok)
            ++failed;
        m_jobs = readJobs();
        for (Job &x : m_jobs)
            if (x.id == j.id) {
                x.lastRun = QDateTime::currentDateTime();
                x.lastOk = o.ok;
                x.lastItem = o.item;
                x.lastMessage = o.log.isEmpty() ? QString() : o.log.last();
            }
        save();
    }
    return failed;
}

BackupScheduler::Outcome BackupScheduler::execute(const Job &job, const QString &password)
{
    Outcome o;
    if (job.folder.isEmpty() || job.source.isEmpty()) {
        o.log << tr("The backup has no source or folder.");
        return o;
    }
    QDir().mkpath(job.folder);
    // One backup of a job at a time, also across GEOX instances and the Windows task.
    QLockFile lock(QDir(job.folder).filePath(QStringLiteral(".%1.lock").arg(safeName(job.name))));
    lock.setStaleLockTime(6 * 3600 * 1000);
    if (!lock.tryLock(0)) {
        o.log << tr("Another backup of \"%1\" is running; skipped.").arg(job.name);
        return o;
    }
    const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss"));
    const QString base = QDir(job.folder).filePath(safeName(job.name) + QLatin1Char('_') + stamp);
    switch (job.kind) {
    case Kind::FileGdb: {
        o.item = base + QStringLiteral(".gdb");
        o.ok = gdb::backupTo(QDir::fromNativeSeparators(job.source), o.item, &o.log);
        break;
    }
    case Kind::File: {
        // The file and its companions (Shapefile .dbf/.shx/.prj..., GeoPackage -wal/-shm) into
        // a folder of their own, then the copy must open with the same layers and counts.
        const QFileInfo src(QDir::fromNativeSeparators(job.source));
        if (!src.exists()) {
            o.log << tr("%1 does not exist.").arg(QDir::toNativeSeparators(src.filePath()));
            break;
        }
        o.item = base;
        QDir().mkpath(o.item);
        QStringList files;
        const bool shp = src.suffix().compare(QLatin1String("shp"), Qt::CaseInsensitive) == 0;
        for (const QFileInfo &f : src.dir().entryInfoList(QDir::Files))
            if (f.fileName() == src.fileName() || (shp && f.completeBaseName() == src.completeBaseName()) ||
                f.fileName() == src.fileName() + QStringLiteral("-wal") || f.fileName() == src.fileName() + QStringLiteral("-shm"))
                files << f.absoluteFilePath();
        bool copied = true;
        for (const QString &f : std::as_const(files))
            if (!QFile::copy(f, QDir(o.item).filePath(QFileInfo(f).fileName()))) {
                o.log << tr("Cannot copy %1.").arg(QDir::toNativeSeparators(f));
                copied = false;
            }
        o.log << tr("Copied %n file(s) to %1.", nullptr, int(files.size())).arg(QDir::toNativeSeparators(o.item));
        if (!copied)
            break;
        QString e1, e2;
        const QStringList a = datasetSignature(src.absoluteFilePath(), &e1);
        const QStringList b = datasetSignature(QDir(o.item).filePath(src.fileName()), &e2);
        if (!e1.isEmpty() || !e2.isEmpty()) {
            o.log << e1 << e2;
            break;
        }
        o.ok = a == b && !a.isEmpty();
        o.log << (o.ok ? tr("Verified: %n layer(s) with the same feature counts.", nullptr, int(a.size()))
                       : tr("Verification FAILED: the copy differs (%1 / %2).").arg(a.join(QStringLiteral(", ")), b.join(QStringLiteral(", "))));
        break;
    }
    case Kind::Database: {
        PgConnectionInfo info;
        for (const PgConnectionInfo &c : dbconnections::load())
            if (c.name == job.source)
                info = c;
        if (info.name.isEmpty()) {
            o.log << tr("The database connection \"%1\" no longer exists.").arg(job.source);
            break;
        }
        o.item = base + QStringLiteral(".backup");
        const pgbackup::Result r = pgbackup::backup(info, password, o.item, false); // read-only on the server
        o.log += r.log;
        o.ok = r.ok;
        break;
    }
    }
    if (o.ok) {
        const bool partial = !o.log.isEmpty() && o.log.last().contains(QLatin1String("PARTIAL"));
        prune(job, &o.log);
        o.log << (partial ? tr("Backup done, PARTIAL (some tables need a user with more permission): %1")
                          : tr("Backup done and verified: %1"))
                     .arg(QFileInfo(o.item).fileName()); // the status line
    }
    else if (!o.log.isEmpty() && !o.log.last().contains(tr("FAILED")))
        o.log << tr("Backup FAILED.");
    return o;
}

// Keeps the job's newest `keep` backups; removes only items named <name>_yyyyMMdd_HHmmss[.gdb|.backup]
// and their .manifest.json / .log / .toc companions in the job's folder.
void BackupScheduler::prune(const Job &job, QStringList *log)
{
    if (job.keep <= 0)
        return;
    const QRegularExpression re(QStringLiteral("^%1_\\d{8}_\\d{6}(\\.gdb|\\.backup)?$").arg(QRegularExpression::escape(safeName(job.name))));
    QDir dir(job.folder);
    QStringList items;
    for (const QString &e : dir.entryList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot))
        if (re.match(e).hasMatch())
            items << e;
    std::sort(items.begin(), items.end(), std::greater<>()); // newest first (time stamp in the name)
    for (int i = job.keep; i < items.size(); ++i) {
        const QString path = dir.filePath(items[i]);
        if (QFileInfo(path).isDir())
            QDir(path).removeRecursively();
        else
            QFile::remove(path);
        for (const QString &ext : {QStringLiteral(".manifest.json"), QStringLiteral(".log"), QStringLiteral(".toc")})
            QFile::remove(path + ext);
        log->append(tr("Removed the old backup %1 (keeping the last %2).").arg(items[i]).arg(job.keep));
    }
}

bool BackupScheduler::windowsTaskExists()
{
#ifdef Q_OS_WIN
    QProcess p;
    p.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *a) { a->flags |= 0x08000000; });
    p.start(QStringLiteral("schtasks"), {QStringLiteral("/Query"), QStringLiteral("/TN"), kTaskName});
    return p.waitForFinished(15000) && p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
#else
    return false;
#endif
}

QString BackupScheduler::setWindowsTask(bool on)
{
#ifdef Q_OS_WIN
    QStringList args;
    if (on)
        args << QStringLiteral("/Create") << QStringLiteral("/F") << QStringLiteral("/SC") << QStringLiteral("MINUTE")
             << QStringLiteral("/MO") << QStringLiteral("15") << QStringLiteral("/TN") << kTaskName << QStringLiteral("/TR")
             << QStringLiteral("\"%1\" --run-backups").arg(QDir::toNativeSeparators(QCoreApplication::applicationFilePath()));
    else
        args << QStringLiteral("/Delete") << QStringLiteral("/F") << QStringLiteral("/TN") << kTaskName;
    QProcess p;
    p.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *a) { a->flags |= 0x08000000; });
    p.start(QStringLiteral("schtasks"), args);
    if (!p.waitForFinished(20000))
        return tr("schtasks did not answer.");
    if (p.exitCode() != 0)
        return QString::fromLocal8Bit(p.readAllStandardError() + p.readAllStandardOutput()).trimmed();
    return {};
#else
    Q_UNUSED(on);
    return tr("Only on Windows.");
#endif
}

} // namespace cartova
