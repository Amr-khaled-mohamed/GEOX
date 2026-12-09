#pragma once

#include <QDialog>

namespace cartova {

// Data Design (Pro: Data ▸ Design ▸ Fields / Domains / Subtypes) for one layer.
// Read-only view of the source schema. Creating and editing fields, domains and subtypes
// is done on the PostGIS working copy (editing phases); sources are never altered.
class DataDesignDialog : public QDialog {
    Q_OBJECT
public:
    enum class Page { Fields, Domains, Subtypes };
    DataDesignDialog(const QString &source, const QString &layerName, const QString &title, Page page,
                     QWidget *parent = nullptr);
};

} // namespace cartova
