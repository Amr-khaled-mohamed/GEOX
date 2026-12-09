#pragma once

#include <QDateTime>
#include <QObject>
#include <QString>
#include <QTime>
#include <QVector>

class QTimer;

namespace cartova {

// Scheduled backups of any geodatabase: a File Geodatabase (.gdb folder, verified copy), a file
// dataset (GeoPackage, SQLite, Shapefile... copied and checked with GDAL) or a database
// connection (an Esri enterprise geodatabase / any PostgreSQL database, a complete pg_dump that
// Restore Database can restore). Every backup is a new, time-stamped item in the job's folder;
// only the job's own older items are removed, to keep the last N. Backups only READ the source.
//
// Jobs are stored in the user settings (not in a project): they run whenever GEOX is open, and,
// when the Windows task is registered, also while GEOX is closed (GEOX.exe --run-backups).
class BackupScheduler : public QObject {
    Q_OBJECT
public:
    enum class Kind { FileGdb, File, Database };
    enum class Every { Minutes, Hours, Daily, Weekly };
    struct Job {
        QString id;
        QString name;          // also the prefix of the backup items
        Kind kind = Kind::FileGdb;
        QString source;        // .gdb / file path, or the database connection name
        QString folder;        // where backups go
        Every every = Every::Daily;
        int interval = 1;      // N minutes / hours (Minutes, Hours)
        QTime at{2, 0};        // time of day (Daily, Weekly)
        int weekday = 5;       // 1 = Monday ... 7 (Weekly)
        int keep = 7;          // backups kept (0 = all)
        bool enabled = true;
        QDateTime created;     // first slot counted from here (no backup right on creation)
        QDateTime lastRun;
        bool lastOk = false;
        QString lastMessage;
        QString lastItem;      // path of the last backup made
    };

    explicit BackupScheduler(QObject *parent = nullptr);

    QVector<Job> jobs() const { return m_jobs; }
    void setJobs(const QVector<Job> &jobs); // saves them
    void reload();                          // re-read the settings (another GEOX may have run a job)
    static QDateTime nextRun(const Job &j, const QDateTime &now = QDateTime::currentDateTime());
    static QString describe(const Job &j);  // "Every day at 02:00, keep 7"
    static Kind kindOfPath(const QString &path);

    // Starts the timer (checks every minute; overdue jobs run shortly after GEOX starts).
    void start();
    bool isRunning() const { return !m_runningId.isEmpty(); }
    QString runningJob() const { return m_runningId; }
    // Runs a job now, off the UI thread. False when another job is running.
    bool runNow(const QString &id);
    // Runs every due job, one after another, on this thread (command line --run-backups).
    // Returns the number of failed jobs.
    int runDueBlocking(QStringList *log);

    // A backup, synchronously (any thread). `password`: for database jobs (from the credential store).
    struct Outcome {
        bool ok = false;
        QString item;
        QStringList log;
    };
    static Outcome execute(const Job &job, const QString &password);
    static QString passwordFor(const Job &job); // UI / main thread: from Windows Credential Manager

    // Windows Task Scheduler entry "GEOX Backups" (every 15 minutes, while the user is logged on).
    static bool windowsTaskExists();
    static QString setWindowsTask(bool on); // empty = done, else the error

Q_SIGNALS:
    void jobsChanged();
    void jobStarted(const QString &name);
    void jobFinished(const QString &name, bool ok, const QString &message);

private:
    void check();
    void finish(const QString &id, const Outcome &o);
    static void prune(const Job &job, QStringList *log);
    void save() const;
    QVector<Job> m_jobs;
    QTimer *m_timer = nullptr;
    QString m_runningId;
};

} // namespace cartova
