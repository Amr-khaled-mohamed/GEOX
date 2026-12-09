#pragma once

#include "db/PgConnection.h"

#include <QString>
#include <QStringList>

namespace cartova::enterprise {

// Creates (or upgrades) a Cartova Enterprise database — ADR-0004 E2. Run once by an administrator
// with a PostgreSQL superuser login. Idempotent: safe to run again.
//  - database `dbName`, extension postgis, schemas `cartova` (system) and `data` (layers)
//  - group roles cartova_admin / cartova_editor / cartova_viewer with matching privileges
//  - cartova.audit (who changed what, old/new as JSONB) and the cartova.track_edits() trigger:
//    editor tracking columns, revision counter, audit row and NOTIFY cartova_edits (live refresh)
//  - optional login `testUser` (member of cartova_editor) with `testPassword`
struct SetupResult {
    bool ok = false;
    QStringList log;
};
SetupResult create(const PgConnectionInfo &admin, const QString &adminPassword, const QString &dbName,
                   const QString &testUser, const QString &testPassword);

// Makes a table "Enterprise-editable" (Pro: register as versioned + editor tracking):
// adds cartova_rev / created_by / created_at / modified_by / modified_at, GiST index, the trigger.
QString enableEditing(PgConnection &c, const QString &schema, const QString &table);

// Databases GEOX must never write to, listed in the QSettings "db/readOnly"
// adds more. Checked before every write path: Enable Editing, Import, Save, triggers.
bool isReadOnlyDatabase(const QString &database);
QString databaseOfSource(const QString &pgSource); // "dbname=..." of a PG: source (also URI form)
// True when a data source (PG: connection string, URI, path) points at a read-only database. Errs on
// the safe side: a source that merely mentions a read-only database name also counts.
bool isReadOnlySource(const QString &source);

// "esri" (Esri enterprise geodatabase: sde.gdb_items), "cartova" (Cartova Enterprise), or "" (plain database).
QString geodatabaseKind(PgConnection &c);

// Esri enterprise geodatabase contents as Pro shows them: feature datasets and their feature classes.
struct EsriItem {
    QString dataset;   // feature dataset name ("" = at the geodatabase root)
    QString name;      // feature class name as Pro shows it (db.owner.name)
    QString schema, table; // physical table
    bool postgisGeometry = false; // drawable through PostGIS (ST_Geometry storage is not)
};
QList<EsriItem> esriFeatureClasses(PgConnection &c);

} // namespace cartova::enterprise
