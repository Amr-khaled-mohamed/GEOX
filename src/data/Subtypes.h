#pragma once

#include <QHash>
#include <QMap>
#include <QVariant>
#include <QString>

namespace cartova {

// Subtypes of an Esri feature class (File Geodatabase or enterprise geodatabase), read from the
// geodatabase's own catalogue (GDB_Items definition XML), as ArcGIS Pro does.
struct SubtypeInfo {
    QString field;               // e.g. "SUBTYPE_CD"
    QMap<qint64, QString> names; // code -> name ("Junction Island")
    qint64 defaultCode = 0;      // DefaultSubtypeCode
    // Per subtype: field -> domain name, and field -> default value (ArcGIS "subtype field info").
    QHash<qint64, QHash<QString, QString>> domains;
    QHash<qint64, QHash<QString, QString>> defaults;
    bool isValid() const { return !field.isEmpty() && !names.isEmpty(); }
    // Editor tracking of the class (ArcGIS: Enable Editor Tracking), from the same definition.
    bool editorTracking = false;
    QString creatorField, createdAtField, editorField, editedAtField;
    bool trackingUtc = true;
    // Domain of `fieldName` for subtype `code` (case-insensitive field match); empty if none.
    QString domainFor(qint64 code, const QString &fieldName) const;
    QVariantMap defaultsFor(qint64 code) const;
};

// `source` = dataset path (.gdb folder) or "PG:... tables=owner.table"; `layerName` = feature class.
SubtypeInfo readSubtypes(const QString &source, const QString &layerName);

} // namespace cartova
