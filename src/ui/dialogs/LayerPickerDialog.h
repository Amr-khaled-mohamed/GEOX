#pragma once

#include "data/DatasetInspector.h"

#include <QDialog>

class QListWidget;

namespace cartova {

// Shown when a dataset holds more than one layer (File Geodatabase, GeoPackage,
// KML, DXF, NetCDF...): the user ticks which layers to add. All are ticked by default.
class LayerPickerDialog : public QDialog {
    Q_OBJECT
public:
    LayerPickerDialog(const DatasetContents &contents, QWidget *parent = nullptr);
    QList<DatasetItem> selectedItems() const;

private:
    DatasetContents m_contents;
    QListWidget *m_list;
};

} // namespace cartova
