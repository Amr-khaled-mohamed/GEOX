#pragma once

#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVector>

namespace cartova::gdb {

// File Geodatabase schema management through GDAL's OpenFileGDB driver (GDAL >= 3.6).
// What GDAL supports here was checked on the installed build (see docs/DATA_PROVIDER_COMPATIBILITY.md):
// create database, feature datasets (as the FEATURE_DATASET of a new class), feature classes,
// tables, fields (add / alter name, type, nullable, default, domain, alias / delete), coded and
// range domains, rename and delete of classes. Subtypes and attribute rules cannot be written.
//
// Every function returns an error message, empty on success. Destructive operations are the
// caller's responsibility to confirm; `backupBeforeChange()` makes a verified copy first.

struct FieldSpec {
    QString name;
    QString alias;
    QString type = QStringLiteral("String"); // String, Integer, Integer64, Real, Date, DateTime
    int width = 0;                           // String length (0 = default 255)
    int precision = 0;
    bool nullable = true;
    QString defaultValue;                    // SQL literal, e.g. 'N/A' or 0
    QString domain;
};

struct ItemInfo {
    QString name;      // feature class / table / feature dataset name
    QString dataset;   // owning feature dataset ("" = root)
    QString kind;      // "FeatureDataset", "FeatureClass", "Table"
    QString geometry;  // geometry type for feature classes
    QString crs;       // coordinate system name
    qint64 count = -1; // records
};

QString createFileGdb(const QString &path);
// Lists feature datasets, feature classes and tables from GDB_Items (Catalog tree).
QVector<ItemInfo> contents(const QString &gdbPath, QString *error = nullptr);
// A feature dataset exists in a File Geodatabase only with its spatial reference; GDAL creates it
// with the first feature class placed in it. `firstClass` is that class (required).
QString createFeatureClass(const QString &gdbPath, const QString &name, const QString &geometryType,
                           const QString &crsId, const QString &featureDataset, const QVector<FieldSpec> &fields,
                           const QString &alias = {});
QString createTable(const QString &gdbPath, const QString &name, const QVector<FieldSpec> &fields);
QString addField(const QString &gdbPath, const QString &layer, const FieldSpec &field);
// Alter name / alias / nullable / default / domain of an existing field (type changes refused when data exists).
QString alterField(const QString &gdbPath, const QString &layer, const QString &field, const FieldSpec &to);
QString deleteField(const QString &gdbPath, const QString &layer, const QString &field);
QString renameLayer(const QString &gdbPath, const QString &layer, const QString &newName);
QString deleteLayer(const QString &gdbPath, const QString &layer);

// Coded-value / range domains.
QString createCodedDomain(const QString &gdbPath, const QString &name, const QString &description,
                          const QString &fieldType, const QVector<QPair<QString, QString>> &codes);
QString createRangeDomain(const QString &gdbPath, const QString &name, const QString &description,
                          const QString &fieldType, double minValue, double maxValue);
QString deleteDomain(const QString &gdbPath, const QString &name);

// True when another program (ArcGIS, another Cartova) holds a write lock on the geodatabase.
bool isLocked(const QString &gdbPath, QStringList *lockFiles = nullptr);
// Copies the whole .gdb folder next to it (name_backup_yyyyMMdd_HHmmss.gdb) and verifies that the
// copy opens with the same items and record counts. Returns the backup path, or empty + error.
QString backupBeforeChange(const QString &gdbPath, QString *error);

// Catalog copy (drag a class / table / layer onto a geodatabase or feature dataset): copies one
// layer of any GDAL source (another .gdb, a shapefile, a GeoPackage, a "PG:" database layer) into
// `targetGdb` as `newName`, inside `featureDataset` when given (projected to the dataset's
// coordinate system). Field domains travel with the fields when the source has them. The source
// is only read; the copy is verified by record count. Returns false on failure (see `log`).
bool copyLayer(const QString &source, const QString &sourceLayer, const QString &targetGdb,
               const QString &featureDataset, const QString &newName, QStringList *log);
// Moves a feature class into a feature dataset (or to the root when `featureDataset` is empty), in
// the same geodatabase: verified backup, copy (projected to the dataset's coordinate system),
// verify the record count, delete the original, give the copy the original name. Classes with
// subtypes are refused (a GDAL copy cannot keep them). `backup` receives the backup path.
bool moveToFeatureDataset(const QString &gdbPath, const QString &layer, const QString &featureDataset, QStringList *log,
                          QString *backup = nullptr);
// A free name for `name` in the geodatabase (name, name_1, name_2, ...).
QString uniqueName(const QString &gdbPath, const QString &name);

// Backup to an explicit location (CR2 §4): copies the .gdb folder, verifies that the copy opens
// with the same items and record counts, and writes `<target>.manifest.json` (items, counts,
// source, time) and `<target>.log`. A File Geodatabase copy keeps everything stored in it:
// domains, subtypes, attribute rules, relationship classes, topology. Returns false on failure.
bool backupTo(const QString &gdbPath, const QString &targetGdb, QStringList *log);
// Restores a backup to a NEW location (the target must not exist; nothing is overwritten) and
// verifies it against the backup's manifest (or the backup itself when it has none).
bool restoreTo(const QString &backupGdb, const QString &targetGdb, QStringList *log);
// Preview of a backup: manifest header and each item with its record count.
QStringList previewBackup(const QString &backupGdb, QString *error);

} // namespace cartova::gdb
