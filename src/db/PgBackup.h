#pragma once

#include "db/PgConnection.h"

#include <QString>
#include <QStringList>
#include <functional>

namespace cartova::pgbackup {

// Backup & restore of PostgreSQL / PostGIS databases, including Esri enterprise geodatabases and
// Cartova Enterprise databases (CR2 §4). Uses PostgreSQL's own pg_dump / pg_restore (custom
// format), which keep every table of the database, among them the geodatabase system tables that
// hold domains, subtypes, attribute rules and relationship classes (sde.gdb_items).
//
// Rules: a restore never writes into an existing database; it always creates a new one. The
// password is passed to the child process through its environment only (never a file or the
// command line).

// pg_dump / pg_restore: the copy shipped with Cartova (<app>/pg), else the newest installed
// PostgreSQL, else PATH. Empty when not found.
QString toolPath(const QString &name);

using Progress = std::function<void(const QString &line)>;

struct Result {
    bool ok = false;
    QString file;        // dump file (backup) or new database name (restore)
    QStringList log;
};

struct TableCount {
    QString schema, table;
    qint64 rows = -1;
};

// Backs up `info.database` to `dumpFile` (custom format), writes `<dumpFile>.manifest.json`
// (tables with exact row counts) and verifies the dump's table of contents. With `testRestore`,
// the dump is also restored into a temporary database, every row count is compared with the
// manifest, and the temporary database is dropped (needs the CREATEDB privilege).
Result backup(const PgConnectionInfo &info, const QString &password, const QString &dumpFile, bool testRestore,
              const Progress &progress = {});

// Restores `dumpFile` into a NEW database `newDatabase` (refused if it exists or is a protected
// read-only database), then compares row counts with the manifest when there is one.
Result restore(const PgConnectionInfo &info, const QString &password, const QString &dumpFile,
               const QString &newDatabase, bool noOwner, const Progress &progress = {});

// Preview of a dump: summary lines of its table of contents plus the manifest (if any).
QStringList preview(const QString &dumpFile, QString *error);

// Reads the manifest written next to a dump (or a File Geodatabase backup).
QList<TableCount> readManifest(const QString &manifestFile, QString *database = nullptr, QString *created = nullptr);

} // namespace cartova::pgbackup
