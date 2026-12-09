#pragma once

#include <optional>
#include <QSet>

#include "data/AttributeSource.h"
#include "data/Subtypes.h"
#include "map/MapLayer.h"

#include <QAbstractTableModel>
#include <QCache>
#include <QWidget>
#include <memory>

class QLabel;
class QLineEdit;
class QTabWidget;
class QTableView;
class QToolButton;

namespace cartova {

class AttributeSource;
class MapDocument;
class VectorLayer;

// Rows = features of a VectorLayer (all, or selected only); columns = OBJECTID + fields.
// Values are read lazily from the source and cached; coded-domain values show descriptions.
class AttributeTableModel : public QAbstractTableModel {
    Q_OBJECT
public:
    AttributeTableModel(std::shared_ptr<VectorLayer> layer, std::shared_ptr<AttributeSource> source,
                        QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = {}) const override;
    int columnCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QVariant headerData(int section, Qt::Orientation o, int role) const override;
    void sort(int column, Qt::SortOrder order) override;
    Qt::ItemFlags flags(const QModelIndex &index) const override;
    // Editing never writes to the source: it emits editRequested (validated), which becomes an
    // undoable pending edit in the edit session, saved with Save Edits (CR2 §6–7).
    bool setData(const QModelIndex &index, const QVariant &value, int role) override;

    bool isFieldEditable(int column) const;
    // Coded values (code, description) offered for a cell: subtype codes on the subtype field,
    // else the coded domain in effect for the row's subtype.
    QVector<QPair<QString, QString>> choices(const QModelIndex &index) const;
    QVariant rawValue(int row, int column) const; // stored or pending value (codes, not descriptions)
    QVariantMap rowMap(int row) const;            // field -> value
    // Validates edits (fid -> field -> value); returns problems, empty when valid.
    QStringList validate(const QHash<qint64, QVariantMap> &edits) const;
    void invalidate(); // source changed (save) or pending edits changed (undo/redo)
    const std::shared_ptr<VectorLayer> &layerPtr() const { return m_layer; }
    const SubtypeInfo &subtypes() const { return m_subtypes; }

Q_SIGNALS:
    void editRequested(const QHash<qint64, QVariantMap> &edits, const QString &label);
    void validationFailed(const QString &message);

public:
    void setShowSelectedOnly(bool on);
    // Definition filter of the table view (SQL WHERE on the stored values): only these feature
    // indexes are shown. An empty optional shows all.
    void setRowFilter(const std::optional<QSet<int>> &features);
    bool isFiltered() const { return m_filter.has_value(); }
    bool showSelectedOnly() const { return m_selectedOnly; }
    void rebuildRows();
    int featureIndex(int row) const { return m_rows.value(row, -1); }
    int rowOfFeature(int featureIndex) const;
    VectorLayer *layer() const { return m_layer.get(); }
    AttributeSource *source() const { return m_source.get(); }
    QVector<QVariant> columnValues(int column) const; // for statistics

private:
    QVariantList rowValues(int featureIndex) const;

    std::shared_ptr<VectorLayer> m_layer;
    std::shared_ptr<AttributeSource> m_source;
    QVector<int> m_rows;
    SubtypeInfo m_subtypes;
    mutable QHash<QString, DomainInfo> m_domains;
    bool m_selectedOnly = false;
    std::optional<QSet<int>> m_filter;
    mutable QCache<qint64, QVariantList> m_cache;
};

class AttributeTableView : public QWidget {
    Q_OBJECT
public:
    AttributeTableView(MapDocument *doc, std::shared_ptr<VectorLayer> layer, std::shared_ptr<AttributeSource> source,
                       QWidget *parent = nullptr);
    VectorLayer *layer() const;
    void syncFromLayer(); // layer selection changed elsewhere (map / other tools)
    AttributeTableModel *model() const { return m_model; }
    void setFilter(const QString &where); // as typed in the filter box + Enter

Q_SIGNALS:
    void zoomTo(const QRectF &extent);
    void editRequested(const std::shared_ptr<VectorLayer> &layer, const QHash<qint64, QVariantMap> &edits,
                       const QString &label);
    void deleteRequested(const std::shared_ptr<VectorLayer> &layer);
    void fieldsRequested(const std::shared_ptr<VectorLayer> &layer);

protected:
    bool eventFilter(QObject *obj, QEvent *ev) override;

private:
    void syncToLayer();
    void updateCount();
    void showHeaderMenu(const QPoint &pos);
    void showCellMenu(const QPoint &pos);
    void showStatistics(int column);
    void paste();
    void findReplace();
    void calculateField(int column);
    QVector<int> targetRows() const; // selected rows, or all shown rows when nothing is selected

    MapDocument *m_doc;
    AttributeTableModel *m_model;
    QTableView *m_view;
    QLabel *m_count;
    QToolButton *m_selectedOnly;
    QLineEdit *m_filterEdit = nullptr;
    void applyFilter();
    bool m_syncing = false;
};

// Docked attribute tables, one tab per layer (Pro's table views under the map).
class AttributeTablePane : public QWidget {
    Q_OBJECT
public:
    explicit AttributeTablePane(MapDocument *doc, QWidget *parent = nullptr);
    // Opens (or focuses) the table of a layer. Returns an error message on failure.
    QString openTable(const MapLayerPtr &layer);

Q_SIGNALS:
    void zoomTo(const QRectF &extent);
    void editRequested(const std::shared_ptr<VectorLayer> &layer, const QHash<qint64, QVariantMap> &edits,
                       const QString &label);
    void deleteRequested(const std::shared_ptr<VectorLayer> &layer);
    void fieldsRequested(const std::shared_ptr<VectorLayer> &layer);

private:
    MapDocument *m_doc;
    QTabWidget *m_tabs;
};

} // namespace cartova
