#pragma once

#include <QDialog>

class QComboBox;
class QLineEdit;
class QTableWidget;
class QLabel;

namespace cartova {

// Catalog ▸ (geodatabase) ▸ New Feature Class / New Feature Dataset.
class NewFeatureClassDialog : public QDialog {
    Q_OBJECT
public:
    // featureDataset: "" = root, a name = inside that dataset, "?" = create a new dataset.
    NewFeatureClassDialog(const QString &gdbPath, const QString &featureDataset, const QString &defaultCrs,
                          QWidget *parent = nullptr);

private:
    void pickCrs();
    void datasetChanged();
    bool create();
    QString m_gdb;
    QLineEdit *m_name, *m_alias, *m_newDataset;
    QComboBox *m_geometry, *m_dataset;
    QLabel *m_crsLabel;
    QString m_crs;
    QTableWidget *m_fields;
};

// Catalog ▸ (feature class / table) ▸ Fields: add, rename, alias, nullable, default, domain, delete.
class FieldsDialog : public QDialog {
    Q_OBJECT
public:
    FieldsDialog(const QString &gdbPath, const QString &layer, QWidget *parent = nullptr);

private:
    void load();
    bool apply();
    QString m_gdb, m_layer;
    QTableWidget *m_table;
    QStringList m_domains;
    QStringList m_deleted;
};

// Catalog ▸ (geodatabase) ▸ Domains: list, create coded / range, delete.
class DomainsDialog : public QDialog {
    Q_OBJECT
public:
    DomainsDialog(const QString &gdbPath, QWidget *parent = nullptr);

private:
    void load();
    void newCoded();
    void newRange();
    void remove();
    QString m_gdb;
    QTableWidget *m_table;
};

} // namespace cartova
