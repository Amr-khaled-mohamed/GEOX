#pragma once

#include <QColor>
#include <QIcon>
#include <QPoint>
#include <QRectF>
#include <QWidget>

class QLabel;
class QLineEdit;
class QStandardItem;
class QStandardItemModel;
class QSortFilterProxyModel;
class QToolButton;
class QTreeView;
class QFrame;
class QModelIndex;

class QMimeData;

namespace cartova {

class MapDocument;
class VectorLayer;

// Contents pane (ui-inventory §4): the map's layers in drawing order,
// visibility check boxes, search, and per-layer context menu.
class ContentsPane : public QWidget {
    Q_OBJECT
public:
    explicit ContentsPane(MapDocument *doc, QWidget *parent = nullptr);

    void refreshIcons();
    int selectedLayerIndex() const;

Q_SIGNALS:
    void zoomToExtentRequested(const QRectF &extent);
    void addDataRequested();
    void mapPropertiesRequested();
    void currentLayerChanged(int layerIndex); // -1 when the map node / nothing is current
    // Context-menu commands handled by MainWindow: "symbology", "export", "define_projection",
    // "project", "metadata", "properties", "copy", "paste".
    void layerCommand(const QString &command, int layerIndex);
    void focusMapRequested(); // Esc in Contents returns focus to the map (Pro)
    void dataDropped(const QMimeData *mime, int position); // files / Catalog items dropped on Contents (drawing-order index)

protected:
    bool eventFilter(QObject *obj, QEvent *event) override;

private:
    void rebuild();
    QStandardItem *layerItem(int index) const;
    QList<int> selectedLayers() const;
    int dropTarget(const QPoint &pos) const;
    void showDropIndicator(const QPoint &pos);
    bool onCheckBox(const QModelIndex &idx, const QPoint &pos) const;
    void showContextMenu(const QPoint &pos);
    void onItemChanged(QStandardItem *item);
    void showProperties(int index);
    void refreshLegend();
    void addLegend(QStandardItem *layerItem, int index);
    QIcon swatch(const VectorLayer &vl, const QColor &fill) const;

    MapDocument *m_doc;
    QLineEdit *m_search;
    QList<QToolButton *> m_listBy;
    QLabel *m_viewTitle;
    QTreeView *m_tree;
    QStandardItemModel *m_model;
    QSortFilterProxyModel *m_proxy;
    QLabel *m_hint;
    bool m_rebuilding = false;
    bool m_legendPending = false;
    int m_view = 0; // List By: 0 drawing order, 1 data source, 2 selection, 3 editing, 4 snapping, 5 labeling
    int m_dragFrom = -1;
    QString m_dragGroup; // dragging a whole group layer
    QPoint m_dragStart;
    bool m_dragging = false;
    QFrame *m_dropLine = nullptr;
};

} // namespace cartova
