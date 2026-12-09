#pragma once

#include <QVariantMap>
#include <QWidget>

#include <memory>

class QCheckBox;
class QLabel;
class QPushButton;
class QTableWidget;
class QTreeWidget;

class QStackedWidget;

namespace cartova {

class MapDocument;
class VectorLayer;

// Attributes pane (Pro, Ctrl+Shift+T): the selected features grouped by layer on top; the fields
// of the current feature below, editable. Coded-value domains and the subtype field are drop-down
// lists showing descriptions; Apply writes the values.
class AttributesPane : public QWidget {
    Q_OBJECT
public:
    explicit AttributesPane(MapDocument *doc, QWidget *parent = nullptr);
    void refresh(); // selection changed

Q_SIGNALS:
    void applyRequested(const std::shared_ptr<cartova::VectorLayer> &layer, qint64 fid, const QVariantMap &values);
    // The layer row is current: the values go to every selected feature of the layer (Pro).
    void applyManyRequested(const std::shared_ptr<cartova::VectorLayer> &layer, const QHash<qint64, QVariantMap> &edits);
    void flashRequested(const std::shared_ptr<cartova::VectorLayer> &layer, qint64 fid);
    // Right-click on a feature: Flash, Zoom To, Pan To, Only Select This, Unselect (Pro).
    void featureMenuRequested(const QPoint &globalPos, const std::shared_ptr<cartova::VectorLayer> &layer, qint64 fid);

private:
    void showFeature();
    void apply();

    MapDocument *m_doc;
    QStackedWidget *m_body = nullptr;
    class EmptyState *m_empty = nullptr;
    QTreeWidget *m_features;
    QTableWidget *m_fields;
    QLabel *m_info;
    QPushButton *m_apply;
    QCheckBox *m_autoApply;
    std::weak_ptr<VectorLayer> m_layer;
    qint64 m_fid = -1;
    QList<qint64> m_multi; // layer row: all selected features of the layer
    QVariantMap m_original;
    QHash<qint64, QVariantMap> m_rowsByFid; // multi mode: each feature's current values
    bool m_loading = false;
};

} // namespace cartova
