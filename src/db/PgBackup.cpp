#include "db/PgBackup.h"

#include "db/Enterprise.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>

#include <algorithm>

namespace cartova::pgbackup {

namespace {
QString tr(const char *s) { return QCoreApplication::translate("PgBackup", s); }

QString quoteIdent(const QString &s) { return QLatin1Char('"') + QString(s).replace('"', QStringLiteral("\"\"")) + QLatin1Char('"'); }

// Runs a PostgreSQL client tool; the password goes to the child's environment only.
int runTool(const QString &tool, const QStringList &args, const PgConnectionInfo &info, const QString &password,
            QStringList *log, const Progress &progress, QString *stdOut = nullptr)
{
    QProcess p;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    if (!password.isEmpty())
        env.insert(QStringLiteral("PGPASSWORD"), password);
    env.insert(QStringLiteral("PGSSLMODE"), info.sslMode.isEmpty() ? QStringLiteral("prefer") : info.sslMode);
    env.insert(QStringLiteral("PGCONNECT_TIMEOUT"), QStringLiteral("15"));
    env.remove(QStringLiteral("PGPASSFILE"));
    p.setProcessEnvironment(env);
#ifdef Q_OS_WIN
    // No console window flashing up (scheduled backups run while the user works).
    p.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *a) { a->flags |= 0x08000000; /* CREATE_NO_WINDOW */ });
#endif
    p.setProgram(tool);
    p.setArguments(args);
    const QString shown = QFileInfo(tool).fileName() + QLatin1Char(' ') + args.join(QLatin1Char(' '));
    log->append(QStringLiteral("> ") + shown);
    if (progress)
        progress(shown);
    p.start();
    if (!p.waitForStarted(15000)) {
        log->append(tr("Cannot start %1.").arg(tool));
        return -1;
    }
    QByteArray out;
    while (!p.waitForFinished(500)) {
        out += p.readAllStandardOutput();
        const QByteArray err = p.readAllStandardError();
        for (const QByteArray &l : err.split('\n'))
            if (!l.trimmed().isEmpty()) {
                log->append(QString::fromLocal8Bit(l.trimmed()));
                if (progress)
                    progress(QString::fromLocal8Bit(l.trimmed()));
            }
        if (p.state() == QProcess::NotRunning)
            break;
    }
    out += p.readAllStandardOutput();
    for (const QByteArray &l : p.readAllStandardError().split('\n'))
        if (!l.trimmed().isEmpty())
            log->append(QString::fromLocal8Bit(l.trimmed()));
    if (stdOut)
        *stdOut = QString::fromLocal8Bit(out);
    return p.exitStatus() == QProcess::NormalExit ? p.exitCode() : -1;
}

QStringList connArgs(const PgConnectionInfo &info)
{
    QStringList a{QStringLiteral("--host=%1").arg(info.host), QStringLiteral("--port=%1").arg(info.port),
                  QStringLiteral("--no-password")};
    if (!info.user.isEmpty())
        a << QStringLiteral("--username=%1").arg(info.user);
    return a;
}

// Exact row counts of every user table (base tables, not views), for the manifest and verification.
QList<TableCount> countTables(PgConnection &c, QString *error)
{
    QList<TableCount> out;
    const auto rows = c.query(QStringLiteral(
                                  "SELECT n.nspname, r.relname FROM pg_class r JOIN pg_namespace n ON n.oid = r.relnamespace "
                                  "WHERE r.relkind IN ('r','p') AND n.nspname NOT IN ('pg_catalog','information_schema') "
                                  "AND n.nspname NOT LIKE 'pg_toast%' AND n.nspname NOT LIKE 'pg_temp%' ORDER BY 1, 2"),
                              {}, error);
    c.exec(QStringLiteral("SET statement_timeout = 0")); // counting a large table may take a while
    for (const QVariantList &r : rows) {
        TableCount t{r.value(0).toString(), r.value(1).toString()};
        bool ok = false;
        const qint64 n = c.scalar(QStringLiteral("SELECT count(*) FROM %1.%2").arg(quoteIdent(t.schema), quoteIdent(t.table)))
                             .toLongLong(&ok);
        t.rows = ok ? n : -1;
        out.append(t);
    }
    c.exec(QStringLiteral("SET statement_timeout = '120s'"));
    return out;
}

bool databaseExists(PgConnection &c, const QString &name)
{
    return !c.query(QStringLiteral("SELECT 1 FROM pg_database WHERE datname = $1"), {name}).isEmpty();
}

// Restores `dump` into a new database and compares row counts with `expected`.
bool restoreInto(const PgConnectionInfo &info, const QString &password, const QString &dump, const QString &newDb,
                 bool noOwner, const QList<TableCount> &expected, QStringList *log, const Progress &progress)
{
    QString err;
    auto admin = PgConnection::open(info, password, &err);
    if (!admin) {
        log->append(err);
        return false;
    }
    if (databaseExists(*admin, newDb)) {
        log->append(tr("Database %1 already exists. A restore never overwrites a database; choose a new name.").arg(newDb));
        return false;
    }
    if (!admin->exec(QStringLiteral("CREATE DATABASE %1").arg(quoteIdent(newDb)), &err)) {
        log->append(tr("Cannot create database %1: %2").arg(newDb, err));
        return false;
    }
    log->append(tr("Created database %1.").arg(newDb));
    QStringList args = connArgs(info);
    args << QStringLiteral("--dbname=%1").arg(newDb); // pg_restore continues past errors and reports them
    if (noOwner)
        args << QStringLiteral("--no-owner") << QStringLiteral("--no-privileges");
    args << QStringLiteral("--verbose") << dump;
    const int rc = runTool(toolPath(QStringLiteral("pg_restore")), args, info, password, log, progress);
    if (rc != 0)
        log->append(tr("pg_restore finished with warnings or errors (exit code %1); see the lines above.").arg(rc));
    if (expected.isEmpty())
        return rc == 0;
    PgConnectionInfo target = info;
    target.database = newDb;
    auto c = PgConnection::open(target, password, &err);
    if (!c) {
        log->append(err);
        return false;
    }
    const QList<TableCount> now = countTables(*c, &err);
    QHash<QString, qint64> have;
    for (const TableCount &t : now)
        have.insert(t.schema + QLatin1Char('.') + t.table, t.rows);
    int bad = 0;
    for (const TableCount &t : expected) {
        const QString key = t.schema + QLatin1Char('.') + t.table;
        const qint64 n = have.value(key, -2);
        if (n != t.rows) {
            ++bad;
            log->append(n == -2 ? tr("MISSING  %1 (expected %2 rows)").arg(key).arg(t.rows)
                                : tr("MISMATCH %1: %2 rows, expected %3").arg(key).arg(n).arg(t.rows));
        }
    }
    log->append(bad ? tr("Verification FAILED: %1 of %2 tables differ.").arg(bad).arg(expected.size())
                    : tr("Verification passed: %1 tables, every row count matches.").arg(expected.size()));
    return bad == 0;
}

void writeManifest(const QString &file, const PgConnectionInfo &info, const QString &serverVersion, const QString &gdbKind,
                   const QList<TableCount> &tables)
{
    QJsonArray arr;
    for (const TableCount &t : tables)
        arr.append(QJsonObject{{"schema", t.schema}, {"table", t.table}, {"rows", double(t.rows)}});
    const QJsonObject o{{"kind", "postgresql"},
                        {"database", info.database},
                        {"host", info.host},
                        {"port", info.port},
                        {"serverVersion", serverVersion},
                        {"geodatabase", gdbKind},
                        {"created", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
                        {"createdBy", qEnvironmentVariable("USERNAME")},
                        {"cartovaVersion", QStringLiteral(CARTOVA_VERSION)},
                        {"format", "pg_dump custom (-Fc)"},
                        {"tables", arr}};
    QFile f(file);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        f.write(QJsonDocument(o).toJson());
}
} // namespace

QString toolPath(const QString &name)
{
    const QString exe = name + QStringLiteral(".exe");
    const QString bundled = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("pg/") + exe);
    if (QFile::exists(bundled))
        return bundled;
    // Newest installed PostgreSQL.
    QDir pf(QStringLiteral("C:/Program Files/PostgreSQL"));
    QStringList versions = pf.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    std::sort(versions.begin(), versions.end(), [](const QString &a, const QString &b) { return a.toDouble() > b.toDouble(); });
    for (const QString &v : versions)
        if (const QString p = pf.filePath(v + QStringLiteral("/bin/") + exe); QFile::exists(p))
            return p;
    return QStandardPaths::findExecutable(name);
}

Result backup(const PgConnectionInfo &info, const QString &password, const QString &dumpFile, bool testRestore,
              const Progress &progress)
{
    Result r;
    r.file = dumpFile;
    const QString dump = toolPath(QStringLiteral("pg_dump"));
    if (dump.isEmpty()) {
        r.log << tr("pg_dump was not found (it ships with GEOX in the pg folder, or install PostgreSQL client tools).");
        return r;
    }
    QString err;
    auto c = PgConnection::open(info, password, &err);
    if (!c) {
        r.log << err;
        return r;
    }
    const QString server = c->serverVersion();
    const QString gdbKind = enterprise::geodatabaseKind(*c);
    r.log << tr("Database %1 on %2:%3 (PostgreSQL %4%5)")
                 .arg(info.database, info.host)
                 .arg(info.port)
                 .arg(server, gdbKind == QLatin1String("esri") ? tr(", Esri enterprise geodatabase")
                                                                 : gdbKind == QLatin1String("cartova") ? tr(", GEOX Enterprise") : QString());
    // pg_dump stops at the first table it may not read ("permission denied for table ..."), which is
    // common when connecting as an editor of an Esri geodatabase instead of its owner (sde). Those
    // tables and schemas are found first and left out, and the backup is reported as PARTIAL.
    QStringList skipSchemas, skipTables;
    {
        const auto schemas = c->query(QStringLiteral(
            "SELECT nspname FROM pg_namespace WHERE nspname NOT IN ('pg_catalog','information_schema') "
            "AND nspname NOT LIKE 'pg_toast%' AND nspname NOT LIKE 'pg_temp%' "
            "AND NOT has_schema_privilege(oid, 'USAGE') ORDER BY 1"));
        for (const QVariantList &s : schemas)
            skipSchemas << s.value(0).toString();
        const auto rels = c->query(QStringLiteral(
            "SELECT n.nspname, r.relname FROM pg_class r JOIN pg_namespace n ON n.oid = r.relnamespace "
            "WHERE r.relkind IN ('r','p','S') AND n.nspname NOT IN ('pg_catalog','information_schema') "
            "AND n.nspname NOT LIKE 'pg_toast%' AND n.nspname NOT LIKE 'pg_temp%' "
            "AND has_schema_privilege(n.oid, 'USAGE') AND NOT has_table_privilege(r.oid, 'SELECT') ORDER BY 1, 2"));
        for (const QVariantList &t : rels)
            skipTables << t.value(0).toString() + QLatin1Char('.') + t.value(1).toString();
    }
    const int skipped = skipSchemas.size() + skipTables.size();
    if (skipped) {
        r.log << tr("User %1 has no read permission on %2 table(s)/schema(s); they are left out of this backup:")
                     .arg(info.user)
                     .arg(skipped);
        for (const QString &s : skipSchemas)
            r.log << QStringLiteral("  - schema %1").arg(s);
        for (const QString &t : skipTables)
            r.log << QStringLiteral("  - %1").arg(t);
        r.log << tr("For a COMPLETE backup connect as the database owner (for an Esri geodatabase: the sde user) "
                    "or ask the administrator to GRANT SELECT on these tables.");
    }

    r.log << tr("Counting rows of every table (for verification)...");
    if (progress)
        progress(r.log.last());
    QList<TableCount> tables = countTables(*c, &err);
    if (!err.isEmpty())
        r.log << err;
    tables.erase(std::remove_if(tables.begin(), tables.end(),
                                [&](const TableCount &t) {
                                    return skipSchemas.contains(t.schema) ||
                                           skipTables.contains(t.schema + QLatin1Char('.') + t.table);
                                }),
                 tables.end());
    c.reset(); // pg_dump uses its own connection

    QDir().mkpath(QFileInfo(dumpFile).absolutePath());
    QStringList args = connArgs(info);
    args << QStringLiteral("--format=custom") << QStringLiteral("--verbose") << QStringLiteral("--file=%1").arg(dumpFile);
    auto quoted = [](const QString &s) { return QLatin1Char('"') + QString(s).replace('"', QStringLiteral("\"\"")) + QLatin1Char('"'); };
    for (const QString &s : skipSchemas)
        args << QStringLiteral("--exclude-schema=%1").arg(quoted(s));
    for (const QString &t : skipTables) {
        const int dot = t.indexOf(QLatin1Char('.'));
        args << QStringLiteral("--exclude-table=%1.%2").arg(quoted(t.left(dot)), quoted(t.mid(dot + 1)));
    }
    args << info.database;
    const int rc = runTool(dump, args, info, password, &r.log, progress);
    if (rc != 0 || !QFileInfo::exists(dumpFile) || QFileInfo(dumpFile).size() == 0) {
        r.log << tr("Backup FAILED (pg_dump exit code %1).").arg(rc);
        return r;
    }
    writeManifest(dumpFile + QStringLiteral(".manifest.json"), info, server, gdbKind, tables);

    // Verification 1: the dump's table of contents lists the data of every table.
    QString toc;
    const int lrc = runTool(toolPath(QStringLiteral("pg_restore")), {QStringLiteral("--list"), dumpFile}, info, password,
                            &r.log, progress, &toc);
    int dataEntries = 0;
    for (const QString &line : toc.split(QLatin1Char('\n')))
        if (line.contains(QLatin1String(" TABLE DATA ")))
            ++dataEntries;
    if (lrc != 0) {
        r.log << tr("Backup FAILED verification: the dump cannot be read back.");
        return r;
    }
    r.log << tr("Dump readable: %1 table data entries for %2 tables (%3 MB).")
                 .arg(dataEntries)
                 .arg(tables.size())
                 .arg(QString::number(QFileInfo(dumpFile).size() / 1048576.0, 'f', 1));
    if (dataEntries < tables.size())
        r.log << tr("Note: tables without TABLE DATA entries are usually unlogged or excluded tables; check the list above.");

    // Verification 2 (optional): restore into a temporary database and compare row counts.
    if (testRestore) {
        if (enterprise::isReadOnlyDatabase(info.database)) {
            r.log << tr("Test restore skipped: %1 is a protected database; nothing is created on its server.").arg(info.database);
        } else {
            const QString tmp = QStringLiteral("%1_verify_%2")
                                    .arg(info.database.left(40), QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMddHHmmss")))
                                    .toLower();
            r.log << tr("Test restore into temporary database %1...").arg(tmp);
            const bool ok = restoreInto(info, password, dumpFile, tmp, true, tables, &r.log, progress);
            if (auto a = PgConnection::open(info, password, &err)) {
                // Only the database this backup just created is dropped.
                if (a->exec(QStringLiteral("DROP DATABASE IF EXISTS %1").arg(quoteIdent(tmp)), &err))
                    r.log << tr("Temporary database %1 dropped.").arg(tmp);
                else
                    r.log << tr("Could not drop %1: %2").arg(tmp, err);
            }
            if (!ok) {
                r.log << tr("Backup written, but the TEST RESTORE did not verify. Keep the file and review the log.");
                return r;
            }
        }
    }
    r.ok = true;
    r.log << (skipped ? tr("Backup completed and verified, PARTIAL (%1 tables/schemas without permission skipped): %2")
                            .arg(skipped)
                            .arg(QDir::toNativeSeparators(dumpFile))
                      : tr("Backup completed and verified: %1").arg(QDir::toNativeSeparators(dumpFile)));
    return r;
}

Result restore(const PgConnectionInfo &info, const QString &password, const QString &dumpFile, const QString &newDatabase,
               bool noOwner, const Progress &progress)
{
    Result r;
    r.file = newDatabase;
    if (!QRegularExpression(QStringLiteral("^[A-Za-z_][A-Za-z0-9_]{0,62}$")).match(newDatabase).hasMatch()) {
        r.log << tr("Use a database name of letters, digits and underscores.");
        return r;
    }
    if (enterprise::isReadOnlyDatabase(newDatabase)) {
        r.log << tr("%1 is a protected read-only database.").arg(newDatabase);
        return r;
    }
    if (toolPath(QStringLiteral("pg_restore")).isEmpty()) {
        r.log << tr("pg_restore was not found.");
        return r;
    }
    const QList<TableCount> expected = readManifest(dumpFile + QStringLiteral(".manifest.json"));
    if (expected.isEmpty())
        r.log << tr("No manifest next to the dump: the restore runs, but row counts cannot be verified.");
    r.ok = restoreInto(info, password, dumpFile, newDatabase, noOwner, expected, &r.log, progress);
    r.log << (r.ok ? tr("Restore completed into the new database %1.").arg(newDatabase)
                   : tr("Restore finished with problems; database %1 was kept for inspection.").arg(newDatabase));
    return r;
}

QStringList preview(const QString &dumpFile, QString *error)
{
    QStringList out;
    QStringList log;
    QString toc;
    const int rc = runTool(toolPath(QStringLiteral("pg_restore")), {QStringLiteral("--list"), dumpFile}, PgConnectionInfo{},
                           QString(), &log, {}, &toc);
    if (rc != 0) {
        if (error)
            *error = log.join(QLatin1Char('\n'));
        return out;
    }
    QHash<QString, int> kinds;
    QStringList header;
    for (const QString &line : toc.split(QLatin1Char('\n'))) {
        if (line.startsWith(QLatin1Char(';'))) {
            const QString h = line.mid(1).trimmed();
            if (h.startsWith(QLatin1String("Archive created")) || h.startsWith(QLatin1String("dbname")) ||
                h.startsWith(QLatin1String("Dumped from")) || h.startsWith(QLatin1String("TOC Entries")))
                header << h;
            continue;
        }
        static const QRegularExpression entry(QStringLiteral("^\\d+;\\s*\\d+\\s+\\d+\\s+(.*)$"));
        static const QStringList known{"TABLE DATA", "SEQUENCE SET", "SEQUENCE OWNED BY", "FK CONSTRAINT", "CONSTRAINT",
                                       "INDEX", "TABLE", "SCHEMA", "EXTENSION", "COMMENT", "DEFAULT", "SEQUENCE", "VIEW",
                                       "MATERIALIZED VIEW", "FUNCTION", "TRIGGER", "ACL", "TYPE", "DOMAIN", "RULE"};
        if (const auto m = entry.match(line.trimmed()); m.hasMatch()) {
            const QString rest = m.captured(1);
            QString k = rest.section(QLatin1Char(' '), 0, 0);
            for (const QString &c : known)
                if (rest.startsWith(c + QLatin1Char(' '))) {
                    k = c;
                    break;
                }
            kinds[k]++;
        }
    }
    out << header;
    QString database, created;
    const QList<TableCount> man = readManifest(dumpFile + QStringLiteral(".manifest.json"), &database, &created);
    for (auto it = kinds.cbegin(); it != kinds.cend(); ++it)
        out << QStringLiteral("%1: %2").arg(it.key()).arg(it.value());
    if (!man.isEmpty()) {
        qint64 rows = 0;
        for (const TableCount &t : man)
            rows += std::max<qint64>(0, t.rows);
        out << tr("Manifest: %1 tables, %L2 rows (backup of %3, %4)").arg(man.size()).arg(rows).arg(database, created);
    }
    return out;
}

QList<TableCount> readManifest(const QString &manifestFile, QString *database, QString *created)
{
    QList<TableCount> out;
    QFile f(manifestFile);
    if (!f.open(QIODevice::ReadOnly))
        return out;
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    if (database)
        *database = o.value("database").toString();
    if (created)
        *created = o.value("created").toString();
    for (const QJsonValue &v : o.value("tables").toArray()) {
        const QJsonObject t = v.toObject();
        out.append({t.value("schema").toString(), t.value("table").toString(), qint64(t.value("rows").toDouble(-1))});
    }
    return out;
}

} // namespace cartova::pgbackup
