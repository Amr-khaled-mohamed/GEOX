#pragma once

#include <QDialog>
#include <QRectF>
#include <QStringList>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QStandardItem;
class QStandardItemModel;
class QTreeView;

namespace cartova {

class CrsFilterModel;

// Coordinate system picker modelled on ArcGIS Pro's "XY Coordinate Systems Available":
// search by name or WKID, a grouped tree (Geographic / Projected ▸ UTM, National Grids,
// World...), Favorites, the map's current CRS and the CRS of its layers, filtering by the
// current map extent, and a details panel with WKT.
class CrsPickerDialog : public QDialog {
    Q_OBJECT
public:
    CrsPickerDialog(const QString &currentId, const QStringList &layerCrsIds, const QRectF &mapExtentLonLat,
                    QWidget *parent = nullptr);

    QString selectedId() const { return m_selected; }

private:
    void buildModel();
    void applyFilter();
    void showDetails(const QString &id);
    void toggleFavorite();
    QStandardItem *makeLeaf(const QString &id) const;

    QString m_current;
    QStringList m_layerCrs;
    QRectF m_mapExtent;
    QString m_selected;
    QStringList m_favorites;

    QLineEdit *m_search;
    QComboBox *m_typeFilter;
    QCheckBox *m_extentFilter;
    QTreeView *m_tree;
    QStandardItemModel *m_model;
    CrsFilterModel *m_proxy;
    QLabel *m_currentLabel;
    QLabel *m_details;
    QPlainTextEdit *m_wkt;
    QComboBox *m_wktFlavour;
    QPushButton *m_favButton;
    QPushButton *m_ok;
};

} // namespace cartova
