#pragma once

#include <QHash>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVector>
#include <memory>

class GDALDataset;
class OGRLayer;

namespace cartova {

// Field schema, including the Esri-style alias and the coded-value domain if any.
struct FieldInfo {
    QString name;
    QString alias;          // alternative name (File Geodatabase alias); empty if none
    QString typeName;       // "Integer", "Real", "String", "Date", ...
    int width = 0;
    int precision = 0;
    bool nullable = true;
    bool numeric = false;
    QString domain;         // field domain name, if any
    QString displayName() const { return alias.isEmpty() ? name : alias; }
};

// A field domain (File Geodatabase / GeoPackage): coded values or a numeric range.
struct DomainInfo {
    QString name;
    QString description;
    QString type;               // "Coded Values" / "Range" / "Glob"
    QString fieldType;
    QVector<QPair<QString, QString>> codes; // code -> description
    QString minValue, maxValue;
};

// Read-only attribute access for one vector layer, on the GUI thread.
// Opens its own GDAL handle; nothing is ever written to the source.
class AttributeSource {
public:
    static std::shared_ptr<AttributeSource> open(const QString &source, const QString &layerName, QString *error);
    ~AttributeSource();

    const QVector<FieldInfo> &fields() const { return m_fields; }
    QString fidColumn() const { return m_fidColumn; }

    // Values of one feature (in field order). Missing feature => empty list.
    QVariantList row(qint64 fid);
    // One field for many features (index-aligned to `fids`). Used for symbology and statistics.
    QVector<QVariant> column(const QString &field, const QVector<qint64> &fids);
    // OGR SQL WHERE clause -> matching FIDs.
    QVector<qint64> query(const QString &where, QString *error);
    // Distinct values of a field (for the Select By Attributes value helper), capped.
    QStringList distinctValues(const QString &field, int max = 500);

    QStringList domainNames() const;
    DomainInfo domain(const QString &name) const;
    // Code -> description for a coded-value domain (cached).
    QString describe(const QString &domain, const QVariant &code);

    // Subtype field and its codes (File Geodatabase), when GDAL exposes them.
    QString subtypeField() const { return m_subtypeField; }

private:
    AttributeSource() = default;
    QVariant valueOf(void *feature, int field) const;

    GDALDataset *m_ds = nullptr;
    OGRLayer *m_layer = nullptr;
    QVector<FieldInfo> m_fields;
    QString m_fidColumn;
    QString m_subtypeField;
    bool m_randomRead = false;
    QHash<qint64, QVariantList> m_cache; // all rows, when the driver has no fast random read
    QHash<QString, QHash<QString, QString>> m_domainCache;
};

} // namespace cartova
