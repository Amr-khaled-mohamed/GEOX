#include "ui/panes/AttributeTablePane.h"

#include "data/AttributeSource.h"
#include "data/VectorLayer.h"
#include "edit/Expression.h"
#include "edit/Validator.h"
#include "gp/GpTools.h"
#include "map/MapDocument.h"
#include "ui/Theme.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPushButton>
#include <QStyledItemDelegate>
#include <QClipboard>
#include <QDateTime>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QTabWidget>
#include <QTableView>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <numeric>

namespace cartova {

// ---------------------------------------------------------------------------
// Model
// ---------------------------------------------------------------------------
AttributeTableModel::AttributeTableModel(std::shared_ptr<VectorLayer> layer, std::shared_ptr<AttributeSource> source,
                                         QObject *parent)
    : QAbstractTableModel(parent), m_layer(std::move(layer)), m_source(std::move(source)), m_cache(20000)
{
    m_subtypes = readSubtypes(m_layer->catalogSource(), m_layer->catalogLayer());
    rebuildRows();
}

namespace {
// System-maintained fields are never edited by hand (as in Pro).
bool isSystemField(const QString &name)
{
    static const QStringList ro{"objectid", "shape_length", "shape_area", "shape__length", "shape__area", "globalid",
                                "created_user", "created_date", "last_edited_user", "last_edited_date", "cartova_rev",
                                "created_by", "created_at", "modified_by", "modified_at", "gid", "fid", "ogc_fid",
                                "gdb_geomattr_data"};
    return ro.contains(name.toLower());
}
bool sameValue(const QVariant &a, const QVariant &b)
{
    if (a.isNull() || b.isNull())
        return a.isNull() == b.isNull();
    return a.toString() == b.toString();
}
} // namespace

void AttributeTableModel::invalidate()
{
    m_cache.clear();
    if (rowCount() > 0)
        Q_EMIT dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1));
}

bool AttributeTableModel::isFieldEditable(int column) const
{
    if (column <= 0 || column > m_source->fields().size())
        return false;
    return !isSystemField(m_source->fields()[column - 1].name);
}

Qt::ItemFlags AttributeTableModel::flags(const QModelIndex &index) const
{
    Qt::ItemFlags f = QAbstractTableModel::flags(index);
    if (index.isValid() && isFieldEditable(index.column()))
        f |= Qt::ItemIsEditable;
    return f;
}

QVariant AttributeTableModel::rawValue(int row, int column) const
{
    const int fi = m_rows.value(row, -1);
    if (fi < 0)
        return {};
    if (column == 0)
        return m_layer->objectId(fi);
    const FieldInfo &f = m_source->fields()[column - 1];
    if (const QVariant auto_ = m_layer->computedValue(fi, f.name); auto_.isValid())
        return auto_; // ObjectID / Shape_Length / Shape_Area of new or reshaped features, like Pro
    if (m_layer->hasPendingAttributes(fi)) {
        const QVariantMap p = m_layer->pendingAttributes(fi);
        if (p.contains(f.name))
            return p.value(f.name);
    }
    return rowValues(fi).value(column - 1);
}

QVariantMap AttributeTableModel::rowMap(int row) const
{
    QVariantMap m;
    for (int c = 1; c < columnCount(); ++c)
        m.insert(m_source->fields()[c - 1].name, rawValue(row, c));
    return m;
}

QVector<QPair<QString, QString>> AttributeTableModel::choices(const QModelIndex &index) const
{
    QVector<QPair<QString, QString>> out;
    if (!index.isValid() || index.column() == 0)
        return out;
    const FieldInfo &f = m_source->fields()[index.column() - 1];
    if (m_subtypes.isValid() && f.name.compare(m_subtypes.field, Qt::CaseInsensitive) == 0) {
        for (auto c = m_subtypes.names.cbegin(); c != m_subtypes.names.cend(); ++c)
            out.append({QString::number(c.key()), c.value()});
        return out;
    }
    QVariant code;
    if (m_subtypes.isValid())
        for (int c = 0; c < m_source->fields().size(); ++c)
            if (m_source->fields()[c].name.compare(m_subtypes.field, Qt::CaseInsensitive) == 0)
                code = rawValue(index.row(), c + 1);
    const QString dn = effectiveDomain(m_subtypes, code, f);
    if (dn.isEmpty())
        return out;
    auto it = m_domains.constFind(dn); // per-cell lookups: cache the domain definitions
    if (it == m_domains.cend())
        it = m_domains.insert(dn, m_source->domain(dn));
    if (it->type.contains(QLatin1String("Coded"), Qt::CaseInsensitive))
        out = it->codes;
    return out;
}

QStringList AttributeTableModel::validate(const QHash<qint64, QVariantMap> &edits) const
{
    QStringList problems;
    for (auto it = edits.cbegin(); it != edits.cend(); ++it) {
        const int fi = m_layer->indexOfFid(it.key());
        const int row = rowOfFeature(fi);
        QVariantMap current;
        if (row >= 0) {
            current = rowMap(row);
        } else if (fi >= 0) {
            const QVariantList vals = rowValues(fi);
            for (int c = 0; c < m_source->fields().size(); ++c)
                current.insert(m_source->fields()[c].name, vals.value(c));
        }
        for (const QString &p : validateRow(*m_source, m_subtypes, current, it.value()))
            problems << QObject::tr("ObjectID %1: %2").arg(it.key()).arg(p);
        if (problems.size() > 20)
            break;
    }
    return problems;
}

bool AttributeTableModel::setData(const QModelIndex &index, const QVariant &value, int role)
{
    if (role != Qt::EditRole || !index.isValid() || !isFieldEditable(index.column()))
        return false;
    const int fi = m_rows.value(index.row(), -1);
    if (fi < 0)
        return false;
    const FieldInfo &f = m_source->fields()[index.column() - 1];
    QVariant v = value;
    if (v.typeId() == QMetaType::QString && (v.toString().isEmpty() || v.toString() == QLatin1String("<Null>")))
        v = QVariant(); // an emptied cell is <Null>
    if (sameValue(v, rawValue(index.row(), index.column())))
        return false;
    const QHash<qint64, QVariantMap> edit{{m_layer->fid(fi), QVariantMap{{f.name, v}}}};
    if (const QStringList problems = validate(edit); !problems.isEmpty()) {
        Q_EMIT validationFailed(problems.join(QLatin1Char('\n')));
        return false;
    }
    Q_EMIT editRequested(edit, QObject::tr("Edit %1").arg(f.displayName()));
    return true;
}

void AttributeTableModel::rebuildRows()
{
    beginResetModel();
    m_rows.clear();
    if (m_selectedOnly) {
        m_rows = m_layer->selectedIndexes();
    } else {
        m_rows.resize(m_layer->featureCount());
        std::iota(m_rows.begin(), m_rows.end(), 0);
    }
    if (m_filter)
        m_rows.erase(std::remove_if(m_rows.begin(), m_rows.end(), [this](int fi) { return !m_filter->contains(fi); }), m_rows.end());
    endResetModel();
}

void AttributeTableModel::setRowFilter(const std::optional<QSet<int>> &features)
{
    m_filter = features;
    rebuildRows();
}

void AttributeTableModel::setShowSelectedOnly(bool on)
{
    m_selectedOnly = on;
    rebuildRows();
}

int AttributeTableModel::rowOfFeature(int featureIndex) const { return m_rows.indexOf(featureIndex); }

int AttributeTableModel::rowCount(const QModelIndex &parent) const { return parent.isValid() ? 0 : m_rows.size(); }

int AttributeTableModel::columnCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : m_source->fields().size() + 1;
}

QVariantList AttributeTableModel::rowValues(int featureIndex) const
{
    const qint64 fid = m_layer->fid(featureIndex);
    if (QVariantList *cached = m_cache.object(fid))
        return *cached;
    auto *vals = new QVariantList(m_source->row(fid));
    m_cache.insert(fid, vals);
    return *vals;
}

QVariant AttributeTableModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid())
        return {};
    const int fi = m_rows.value(index.row(), -1);
    if (fi < 0)
        return {};
    if (index.column() == 0) {
        if (role == Qt::DisplayRole)
            return m_layer->objectId(fi);
        if (role == Qt::TextAlignmentRole)
            return int(Qt::AlignRight | Qt::AlignVCenter);
        return {};
    }
    const int col = index.column() - 1;
    const FieldInfo &f = m_source->fields()[col];
    if (role == Qt::EditRole)
        return rawValue(index.row(), index.column());
    if (role == Qt::FontRole && m_layer->hasPendingAttributes(fi) && m_layer->pendingAttributes(fi).contains(f.name)) {
        QFont bold;
        bold.setBold(true); // unsaved edit
        return bold;
    }
    if (role == Qt::DisplayRole || role == Qt::ToolTipRole) {
        const QVariant v = rawValue(index.row(), index.column());
        if (v.isNull() || !v.isValid())
            return role == Qt::DisplayRole ? QStringLiteral("<Null>") : QVariant();
        if (m_subtypes.isValid() && f.name.compare(m_subtypes.field, Qt::CaseInsensitive) == 0)
            return m_subtypes.names.value(v.toLongLong(), v.toString()); // subtype description
        if (!f.domain.isEmpty() || m_subtypes.isValid()) { // the coded-value description, like Pro
            const auto codes = choices(index);
            for (const auto &c : codes)
                if (c.first == v.toString() || (f.numeric && c.first.toDouble() == v.toDouble()))
                    return c.second;
            if (!f.domain.isEmpty())
                return m_source->describe(f.domain, v);
        }
        if (v.typeId() == QMetaType::QDateTime)
            return v.toDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
        return v;
    }
    if (role == Qt::ForegroundRole) {
        const QVariant v = rawValue(index.row(), index.column());
        if (v.isNull() || !v.isValid())
            return Theme::tokens().textMuted; // null highlighting (spec §10)
    }
    if (role == Qt::TextAlignmentRole && f.numeric)
        return int(Qt::AlignRight | Qt::AlignVCenter);
    return {};
}

QVariant AttributeTableModel::headerData(int section, Qt::Orientation o, int role) const
{
    if (o != Qt::Horizontal)
        return role == Qt::DisplayRole ? QVariant(section + 1) : QVariant();
    if (section == 0)
        return role == Qt::DisplayRole ? m_source->fidColumn() : QVariant();
    const FieldInfo &f = m_source->fields()[section - 1];
    if (role == Qt::DisplayRole)
        return f.displayName();
    if (role == Qt::ToolTipRole) {
        QString tip = QStringLiteral("%1\n%2").arg(f.name, f.typeName);
        if (f.width)
            tip += QStringLiteral(" (%1%2)").arg(f.width).arg(f.precision ? QStringLiteral(",%1").arg(f.precision) : QString());
        if (!f.domain.isEmpty())
            tip += QObject::tr("\nDomain: %1").arg(f.domain);
        return tip;
    }
    return {};
}

QVector<QVariant> AttributeTableModel::columnValues(int column) const
{
    QVector<qint64> fids;
    fids.reserve(m_rows.size());
    for (int fi : m_rows)
        fids.append(m_layer->fid(fi));
    if (column == 0) {
        QVector<QVariant> out;
        for (qint64 f : fids)
            out.append(f);
        return out;
    }
    return m_source->column(m_source->fields()[column - 1].name, fids);
}

void AttributeTableModel::sort(int column, Qt::SortOrder order)
{
    const QVector<QVariant> vals = columnValues(column);
    QVector<int> idx(m_rows.size());
    std::iota(idx.begin(), idx.end(), 0);
    auto less = [&](int a, int b) {
        const QVariant &x = vals[a], &y = vals[b];
        const QPartialOrdering c = QVariant::compare(x, y);
        if (c == QPartialOrdering::Unordered)
            return x.toString().localeAwareCompare(y.toString()) < 0;
        return c == QPartialOrdering::Less;
    };
    std::stable_sort(idx.begin(), idx.end(), [&](int a, int b) {
        // Nulls always last; numbers compare numerically, everything else as text.
        const bool na = vals[a].isNull(), nb = vals[b].isNull();
        if (na != nb)
            return nb;
        return order == Qt::AscendingOrder ? less(a, b) : less(b, a);
    });
    beginResetModel();
    QVector<int> rows;
    rows.reserve(idx.size());
    for (int i : idx)
        rows.append(m_rows[i]);
    m_rows = rows;
    endResetModel();
}

// ---------------------------------------------------------------------------
// Cell editor: drop-down for subtype / coded-domain fields (descriptions shown, codes stored)
// ---------------------------------------------------------------------------
namespace {
class TableDelegate : public QStyledItemDelegate {
public:
    TableDelegate(AttributeTableModel *model, QObject *parent) : QStyledItemDelegate(parent), m_model(model) {}
    QWidget *createEditor(QWidget *parent, const QStyleOptionViewItem &opt, const QModelIndex &index) const override
    {
        const auto codes = m_model->choices(index);
        if (codes.isEmpty())
            return QStyledItemDelegate::createEditor(parent, opt, index);
        auto *combo = new QComboBox(parent);
        combo->addItem(QStringLiteral("<Null>"), QVariant());
        for (const auto &c : codes)
            combo->addItem(c.second, c.first);
        return combo;
    }
    void setEditorData(QWidget *editor, const QModelIndex &index) const override
    {
        if (auto *combo = qobject_cast<QComboBox *>(editor)) {
            const QVariant v = index.data(Qt::EditRole);
            int cur = 0;
            for (int i = 1; i < combo->count(); ++i)
                if (!v.isNull() && (combo->itemData(i).toString() == v.toString() ||
                                    combo->itemData(i).toDouble() == v.toDouble() && !v.toString().isEmpty() &&
                                        combo->itemData(i).toString().toDouble() == v.toDouble()))
                    cur = i;
            combo->setCurrentIndex(cur);
            combo->showPopup();
            return;
        }
        if (auto *line = qobject_cast<QLineEdit *>(editor)) {
            const QVariant v = index.data(Qt::EditRole);
            line->setText(v.isNull() ? QString() : v.typeId() == QMetaType::QDateTime
                                                       ? v.toDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"))
                                                       : v.toString());
            return;
        }
        QStyledItemDelegate::setEditorData(editor, index);
    }
    void setModelData(QWidget *editor, QAbstractItemModel *model, const QModelIndex &index) const override
    {
        if (auto *combo = qobject_cast<QComboBox *>(editor)) {
            model->setData(index, combo->currentData(), Qt::EditRole);
            return;
        }
        if (auto *line = qobject_cast<QLineEdit *>(editor)) {
            model->setData(index, line->text(), Qt::EditRole);
            return;
        }
        QStyledItemDelegate::setModelData(editor, model, index);
    }

private:
    AttributeTableModel *m_model;
};
} // namespace

// ---------------------------------------------------------------------------
// One table tab
// ---------------------------------------------------------------------------
AttributeTableView::AttributeTableView(MapDocument *doc, std::shared_ptr<VectorLayer> layer,
                                       std::shared_ptr<AttributeSource> source, QWidget *parent)
    : QWidget(parent), m_doc(doc), m_model(new AttributeTableModel(std::move(layer), std::move(source), this))
{
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);

    auto *bar = new QWidget(this);
    bar->setObjectName("MapBottomBar");
    bar->setAttribute(Qt::WA_StyledBackground);
    auto *h = new QHBoxLayout(bar);
    h->setContentsMargins(4, 2, 4, 2);
    auto addButton = [&](const char *icon, const QString &tip) {
        auto *b = new QToolButton(bar);
        b->setIcon(Theme::icon(icon));
        b->setToolTip(tip);
        b->setAutoRaise(true);
        h->addWidget(b);
        return b;
    };
    QToolButton *zoomSel = addButton("zoom-in", tr("Zoom To Selection"));
    QToolButton *switchSel = addButton("refresh-cw", tr("Switch Selection"));
    QToolButton *clearSel = addButton("circle-x", tr("Clear Selection"));
    QToolButton *selAll = addButton("list-checks", tr("Select All"));
    QToolButton *copySel = addButton("copy", tr("Copy Selected Rows"));
    QToolButton *exportBtn = addButton("file-output", tr("Export Table to Excel / CSV (selected rows only when there is a selection)"));
    auto *sep = new QLabel(QStringLiteral("|"), bar);
    sep->setObjectName("PaneHint");
    h->addWidget(sep);
    QToolButton *deleteBtn = addButton("trash-2", tr("Delete Selection (Delete) — removes the selected features, undoable"));
    QToolButton *calcBtn = addButton("calculator", tr("Calculate Field — set a value or an expression on the selected (or all) rows"));
    QToolButton *findBtn = addButton("search", tr("Find & Replace (Ctrl+F / Ctrl+H)"));
    QToolButton *fieldsBtn = addButton("columns-2", tr("Fields — add, alter or delete fields"));
    h->addStretch();
    m_count = new QLabel(bar);
    h->addWidget(m_count);
    v->addWidget(bar);

    m_view = new QTableView(this);
    m_view->setModel(m_model);
    m_view->setItemDelegate(new TableDelegate(m_model, m_view));
    // Pro: double-click / F2 / typing edits a cell; edits are pending until Save (Ctrl+S), Ctrl+Z undoes.
    m_view->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed |
                            QAbstractItemView::AnyKeyPressed);
    m_view->installEventFilter(this);
    m_view->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_view->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_view->setAlternatingRowColors(true);
    m_view->setSortingEnabled(true);
    m_view->horizontalHeader()->setSortIndicatorShown(true);
    m_view->horizontalHeader()->setSectionsMovable(true); // reorder columns
    m_view->horizontalHeader()->setContextMenuPolicy(Qt::CustomContextMenu);
    m_view->setContextMenuPolicy(Qt::CustomContextMenu);
    m_view->verticalHeader()->setDefaultSectionSize(22);
    m_view->sortByColumn(0, Qt::AscendingOrder);
    v->addWidget(m_view, 1);

    auto *bottom = new QWidget(this);
    bottom->setObjectName("MapBottomBar");
    bottom->setAttribute(Qt::WA_StyledBackground);
    auto *bh = new QHBoxLayout(bottom);
    bh->setContentsMargins(4, 1, 4, 1);
    auto *showAll = new QToolButton(bottom);
    showAll->setText(tr("Show all records"));
    showAll->setCheckable(true);
    showAll->setChecked(true);
    showAll->setAutoRaise(true);
    m_selectedOnly = new QToolButton(bottom);
    m_selectedOnly->setText(tr("Show selected records"));
    m_selectedOnly->setCheckable(true);
    m_selectedOnly->setAutoRaise(true);
    bh->addWidget(showAll);
    bh->addWidget(m_selectedOnly);
    bh->addSpacing(12);
    m_filterEdit = new QLineEdit(bottom);
    m_filterEdit->setClearButtonEnabled(true);
    m_filterEdit->setPlaceholderText(tr("Filter: SQL WHERE, e.g. \"STATUS\" = 'Open' AND \"LANES\" >= 2  (Enter)"));
    m_filterEdit->setToolTip(tr("Shows only the records that match the expression (stored values; pending edits are "
                                "matched after Save). Empty + Enter shows all records again."));
    m_filterEdit->setMinimumWidth(260);
    m_filterEdit->setMaximumWidth(520);
    bh->addWidget(m_filterEdit, 1);
    connect(m_filterEdit, &QLineEdit::returnPressed, this, &AttributeTableView::applyFilter);
    connect(m_filterEdit, &QLineEdit::textChanged, this, [this](const QString &t) {
        if (t.isEmpty() && m_model->isFiltered())
            applyFilter();
    });
    bh->addStretch();
    v->addWidget(bottom);

    VectorLayer *vl = m_model->layer();
    connect(zoomSel, &QToolButton::clicked, this, [this, vl] {
        if (vl->selectedCount())
            Q_EMIT zoomTo(vl->selectionExtent());
    });
    connect(switchSel, &QToolButton::clicked, this, [this, vl] {
        vl->switchSelection();
        m_doc->notifySelectionChanged(vl);
    });
    connect(clearSel, &QToolButton::clicked, this, [this, vl] {
        vl->clearSelection();
        m_doc->notifySelectionChanged(vl);
    });
    connect(selAll, &QToolButton::clicked, this, [this, vl] {
        vl->selectAll();
        m_doc->notifySelectionChanged(vl);
    });
    connect(copySel, &QToolButton::clicked, this, [this] {
        QStringList lines;
        QStringList header;
        for (int c = 0; c < m_model->columnCount(); ++c)
            header << m_model->headerData(c, Qt::Horizontal, Qt::DisplayRole).toString();
        lines << header.join('\t');
        for (const QModelIndex &r : m_view->selectionModel()->selectedRows()) {
            QStringList cells;
            for (int c = 0; c < m_model->columnCount(); ++c)
                cells << m_model->data(m_model->index(r.row(), c), Qt::DisplayRole).toString();
            lines << cells.join('\t');
        }
        QApplication::clipboard()->setText(lines.join('\n'));
    });
    connect(exportBtn, &QToolButton::clicked, this, [this, vl] {
        QString path = QFileDialog::getSaveFileName(this, tr("Export Table"), vl->name + ".xlsx",
                                                    tr("Excel (*.xlsx);;OpenDocument (*.ods);;CSV (*.csv)"));
        if (path.isEmpty())
            return;
        QVector<qint64> fids;
        for (int i : vl->selectedIndexes())
            fids << vl->fid(i);
        const gp::Result r = gp::exportTable(vl->source, vl->subLayer, path, fids);
        QMessageBox::information(this, tr("Export Table"), r.messages.join("\n"));
    });
    connect(showAll, &QToolButton::clicked, this, [this, showAll] {
        showAll->setChecked(true);
        m_selectedOnly->setChecked(false);
        m_model->setShowSelectedOnly(false);
        syncFromLayer();
    });
    connect(m_selectedOnly, &QToolButton::clicked, this, [this, showAll] {
        showAll->setChecked(false);
        m_selectedOnly->setChecked(true);
        m_model->setShowSelectedOnly(true);
        syncFromLayer();
    });
    connect(m_view->selectionModel(), &QItemSelectionModel::selectionChanged, this, &AttributeTableView::syncToLayer);
    connect(m_view->verticalHeader(), &QHeaderView::sectionDoubleClicked, this, [this](int row) {
        const int fi = m_model->featureIndex(row); // double-click the row header: zoom to the feature
        if (fi >= 0)
            Q_EMIT zoomTo(m_model->layer()->featureExtent(fi));
    });
    connect(m_model, &AttributeTableModel::editRequested, this,
            [this](const QHash<qint64, QVariantMap> &edits, const QString &label) {
                Q_EMIT editRequested(m_model->layerPtr(), edits, label);
            });
    connect(m_model, &AttributeTableModel::validationFailed, this,
            [this](const QString &msg) { QMessageBox::warning(this, tr("Invalid value"), msg); });
    connect(deleteBtn, &QToolButton::clicked, this, [this] { Q_EMIT deleteRequested(m_model->layerPtr()); });
    connect(calcBtn, &QToolButton::clicked, this, [this] {
        const QModelIndex cur = m_view->currentIndex();
        calculateField(cur.isValid() ? cur.column() : -1);
    });
    connect(findBtn, &QToolButton::clicked, this, &AttributeTableView::findReplace);
    connect(fieldsBtn, &QToolButton::clicked, this, [this] { Q_EMIT fieldsRequested(m_model->layerPtr()); });
    connect(m_doc, &MapDocument::appearanceChanged, this, [this] { m_model->invalidate(); }); // undo / redo / save
    connect(m_view->horizontalHeader(), &QHeaderView::customContextMenuRequested, this,
            &AttributeTableView::showHeaderMenu);
    connect(m_view, &QTableView::customContextMenuRequested, this, &AttributeTableView::showCellMenu);
    connect(m_doc, &MapDocument::selectionChanged, this, [this](MapLayer *l) {
        if (!l || l == m_model->layer())
            syncFromLayer();
    });

    syncFromLayer();
}

VectorLayer *AttributeTableView::layer() const { return m_model->layer(); }

void AttributeTableView::updateCount()
{
    const VectorLayer *vl = m_model->layer();
    m_count->setText(tr("%L1 of %L2 selected").arg(vl->selectedCount()).arg(vl->featureCount()) +
                     (m_model->isFiltered() ? tr(" · %L1 shown (filtered)").arg(m_model->rowCount()) : QString()));
}

void AttributeTableView::setFilter(const QString &where)
{
    m_filterEdit->setText(where);
    applyFilter();
}

void AttributeTableView::applyFilter()
{
    const QString where = m_filterEdit->text().trimmed();
    m_filterEdit->setStyleSheet(QString());
    if (where.isEmpty()) {
        m_model->setRowFilter(std::nullopt);
    } else {
        QString err;
        const QVector<qint64> fids = m_model->source()->query(where, &err);
        if (!err.isEmpty()) {
            m_filterEdit->setStyleSheet(QStringLiteral("border: 1px solid %1;").arg(Theme::tokens().error.name()));
            m_filterEdit->setToolTip(err);
            return;
        }
        QSet<int> keep;
        const VectorLayer *vl = m_model->layer();
        for (qint64 f : fids)
            if (const int i = vl->indexOfFid(f); i >= 0)
                keep.insert(i);
        m_model->setRowFilter(keep);
    }
    syncFromLayer();
    updateCount();
}

void AttributeTableView::syncToLayer()
{
    if (m_syncing)
        return;
    QVector<int> idx;
    for (const QModelIndex &r : m_view->selectionModel()->selectedRows())
        idx.append(m_model->featureIndex(r.row()));
    VectorLayer *vl = m_model->layer();
    if (m_model->showSelectedOnly())
        return; // in "selected only" view the rows ARE the selection; don't shrink it on click
    vl->select(idx, VectorLayer::SelectionMode::New);
    m_syncing = true;
    m_doc->notifySelectionChanged(vl);
    m_syncing = false;
    updateCount();
}

void AttributeTableView::syncFromLayer()
{
    if (m_syncing)
        return;
    m_syncing = true;
    VectorLayer *vl = m_model->layer();
    if (m_model->showSelectedOnly())
        m_model->rebuildRows();
    QItemSelection sel;
    const int rows = m_model->rowCount();
    // Build contiguous ranges (fast for large selections).
    int start = -1;
    for (int r = 0; r <= rows; ++r) {
        const bool s = r < rows && vl->isSelected(m_model->featureIndex(r));
        if (s && start < 0)
            start = r;
        if (!s && start >= 0) {
            sel.select(m_model->index(start, 0), m_model->index(r - 1, m_model->columnCount() - 1));
            start = -1;
        }
    }
    m_view->selectionModel()->select(sel, QItemSelectionModel::ClearAndSelect);
    m_syncing = false;
    updateCount();
}

void AttributeTableView::showHeaderMenu(const QPoint &pos)
{
    const int col = m_view->horizontalHeader()->logicalIndexAt(pos);
    if (col < 0)
        return;
    QMenu menu(this);
    menu.addAction(tr("Sort Ascending"), this, [this, col] { m_view->sortByColumn(col, Qt::AscendingOrder); });
    menu.addAction(tr("Sort Descending"), this, [this, col] { m_view->sortByColumn(col, Qt::DescendingOrder); });
    menu.addSeparator();
    menu.addAction(tr("Statistics"), this, [this, col] { showStatistics(col); });
    QAction *calc = menu.addAction(Theme::icon("calculator"), tr("Calculate Field..."), this, [this, col] { calculateField(col); });
    calc->setEnabled(m_model->isFieldEditable(col));
    menu.addAction(Theme::icon("search"), tr("Find && Replace..."), this, &AttributeTableView::findReplace);
    menu.addAction(Theme::icon("columns-2"), tr("Fields View..."), this, [this] { Q_EMIT fieldsRequested(m_model->layerPtr()); });
    menu.addSeparator();
    menu.addAction(tr("Hide Field"), this, [this, col] { m_view->hideColumn(col); });
    menu.addAction(tr("Show All Fields"), this, [this] {
        for (int c = 0; c < m_model->columnCount(); ++c)
            m_view->showColumn(c);
    });
    menu.exec(m_view->horizontalHeader()->viewport()->mapToGlobal(pos));
}

void AttributeTableView::showCellMenu(const QPoint &pos)
{
    const QModelIndex idx = m_view->indexAt(pos);
    if (!idx.isValid())
        return;
    const int fi = m_model->featureIndex(idx.row());
    QMenu menu(this);
    menu.addAction(Theme::icon("zoom-in"), tr("Zoom To"), this,
                   [this, fi] { Q_EMIT zoomTo(m_model->layer()->featureExtent(fi)); });
    menu.addAction(Theme::icon("copy"), tr("Copy Cell"), this, [idx] {
        QApplication::clipboard()->setText(idx.data(Qt::DisplayRole).toString());
    });
    menu.addAction(Theme::icon("copy"), tr("Copy Feature ID"), this,
                   [this, fi] { QApplication::clipboard()->setText(QString::number(m_model->layer()->fid(fi))); });
    menu.addAction(Theme::icon("clipboard"), tr("Paste (Ctrl+V)"), this, &AttributeTableView::paste)
        ->setEnabled(m_model->isFieldEditable(idx.column()));
    menu.addAction(tr("Set to <Null>"), this, [this, idx] {
        QHash<qint64, QVariantMap> edits;
        const FieldInfo &f = m_model->source()->fields()[idx.column() - 1];
        for (int r : targetRows())
            edits[m_model->layer()->fid(m_model->featureIndex(r))].insert(f.name, QVariant());
        if (const QStringList p = m_model->validate(edits); !p.isEmpty())
            QMessageBox::warning(this, tr("Invalid value"), p.join('\n'));
        else
            Q_EMIT editRequested(m_model->layerPtr(), edits, tr("Set %1 to Null").arg(f.displayName()));
    })->setEnabled(m_model->isFieldEditable(idx.column()));
    menu.addSeparator();
    menu.addAction(Theme::icon("trash-2"), tr("Delete Selection"), this, [this] { Q_EMIT deleteRequested(m_model->layerPtr()); });
    menu.addSeparator();
    menu.addAction(Theme::icon("circle-x"), tr("Clear Selection"), this, [this] {
        m_model->layer()->clearSelection();
        m_doc->notifySelectionChanged(m_model->layer());
    });
    menu.addAction(Theme::icon("file-text"), tr("Statistics"), this, [this, idx] { showStatistics(idx.column()); });
    menu.exec(m_view->viewport()->mapToGlobal(pos));
}

bool AttributeTableView::eventFilter(QObject *obj, QEvent *ev)
{
    if (obj == m_view && ev->type() == QEvent::KeyPress) { // the cell editor gets its own keys
        auto *ke = static_cast<QKeyEvent *>(ev);
        if (ke->matches(QKeySequence::Paste)) {
            paste();
            return true;
        }
        if (ke->matches(QKeySequence::Copy)) {
            // One row: the current cell (Pro); several rows: the rows as tab-separated text.
            const QModelIndex cur = m_view->currentIndex();
            const QModelIndexList sel = m_view->selectionModel()->selectedRows();
            if (sel.size() <= 1 && cur.isValid()) {
                QApplication::clipboard()->setText(cur.data(Qt::DisplayRole).toString());
            } else {
                QStringList lines;
                for (const QModelIndex &r : sel) {
                    QStringList cells;
                    for (int c = 0; c < m_model->columnCount(); ++c)
                        if (!m_view->isColumnHidden(c))
                            cells << m_model->data(m_model->index(r.row(), c), Qt::DisplayRole).toString();
                    lines << cells.join(QLatin1Char(9));
                }
                QApplication::clipboard()->setText(lines.join(QLatin1Char(10)));
            }
            return true;
        }
        if (ke->matches(QKeySequence::Find) || ke->matches(QKeySequence::Replace) ||
            (ke->key() == Qt::Key_H && ke->modifiers() == Qt::ControlModifier)) {
            findReplace();
            return true;
        }
        if (ke->key() == Qt::Key_Delete && ke->modifiers() == Qt::NoModifier) {
            Q_EMIT deleteRequested(m_model->layerPtr());
            return true;
        }
    }
    return QWidget::eventFilter(obj, ev);
}

QVector<int> AttributeTableView::targetRows() const
{
    QVector<int> rows;
    for (const QModelIndex &r : m_view->selectionModel()->selectedRows())
        rows.append(r.row());
    if (rows.isEmpty())
        for (int r = 0; r < m_model->rowCount(); ++r)
            rows.append(r);
    std::sort(rows.begin(), rows.end());
    return rows;
}

void AttributeTableView::paste()
{
    // Pro: a single value pastes into the current field of every selected row; a block copied from a
    // spreadsheet (tabs / lines) pastes cell by cell from the current cell downwards.
    const QModelIndex cur = m_view->currentIndex();
    if (!cur.isValid())
        return;
    QString text = QApplication::clipboard()->text();
    if (text.endsWith('\n'))
        text.chop(1);
    text.remove('\r');
    if (text.isNull())
        return;
    const QStringList lines = text.split('\n');
    QHash<qint64, QVariantMap> edits;
    auto put = [&](int row, int col, const QString &value) {
        if (row >= m_model->rowCount() || col >= m_model->columnCount() || !m_model->isFieldEditable(col))
            return;
        const QString field = m_model->source()->fields()[col - 1].name;
        QVariant v = value.isEmpty() || value == QLatin1String("<Null>") ? QVariant() : QVariant(value);
        // A pasted description of a coded value / subtype becomes its code.
        if (!v.isNull())
            for (const auto &c : m_model->choices(m_model->index(row, col)))
                if (c.second == value)
                    v = c.first;
        edits[m_model->layer()->fid(m_model->featureIndex(row))].insert(field, v);
    };
    if (lines.size() == 1 && !lines.first().contains('\t')) {
        const QModelIndexList sel = m_view->selectionModel()->selectedRows();
        if (sel.isEmpty())
            put(cur.row(), cur.column(), lines.first());
        for (const QModelIndex &r : sel)
            put(r.row(), cur.column(), lines.first());
    } else {
        for (int i = 0; i < lines.size(); ++i) {
            const QStringList cells = lines[i].split('\t');
            for (int j = 0; j < cells.size(); ++j)
                put(cur.row() + i, cur.column() + j, cells[j]);
        }
    }
    if (edits.isEmpty())
        return;
    if (const QStringList p = m_model->validate(edits); !p.isEmpty()) {
        QMessageBox::warning(this, tr("Paste"), tr("Nothing was pasted:\n") + p.join('\n'));
        return;
    }
    Q_EMIT editRequested(m_model->layerPtr(), edits, tr("Paste %n value(s)", nullptr, int(edits.size())));
}

void AttributeTableView::findReplace()
{
    QDialog dlg(this);
    dlg.setWindowTitle(tr("Find & Replace — %1").arg(m_model->layer()->name));
    auto *form = new QFormLayout(&dlg);
    auto *find = new QLineEdit(&dlg);
    auto *repl = new QLineEdit(&dlg);
    auto *field = new QComboBox(&dlg);
    field->addItem(tr("All fields"), -1);
    for (int c = 1; c < m_model->columnCount(); ++c)
        field->addItem(m_model->headerData(c, Qt::Horizontal, Qt::DisplayRole).toString(), c);
    if (const QModelIndex cur = m_view->currentIndex(); cur.isValid() && cur.column() > 0)
        field->setCurrentIndex(cur.column());
    auto *matchCase = new QCheckBox(tr("Match case"), &dlg);
    auto *whole = new QCheckBox(tr("Match whole cell"), &dlg);
    auto *selOnly = new QCheckBox(tr("Selected records only"), &dlg);
    selOnly->setChecked(!m_view->selectionModel()->selectedRows().isEmpty());
    selOnly->setEnabled(selOnly->isChecked());
    form->addRow(tr("Find what:"), find);
    form->addRow(tr("Replace with:"), repl);
    form->addRow(tr("Search in:"), field);
    form->addRow(matchCase);
    form->addRow(whole);
    form->addRow(selOnly);
    auto *status = new QLabel(&dlg);
    status->setObjectName("PaneHint");
    form->addRow(status);
    auto *buttons = new QDialogButtonBox(&dlg);
    QPushButton *findNext = buttons->addButton(tr("Find Next"), QDialogButtonBox::ActionRole);
    QPushButton *replAll = buttons->addButton(tr("Replace All"), QDialogButtonBox::ActionRole);
    buttons->addButton(QDialogButtonBox::Close);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);

    auto matches = [&](const QString &cell) {
        const Qt::CaseSensitivity cs = matchCase->isChecked() ? Qt::CaseSensitive : Qt::CaseInsensitive;
        return whole->isChecked() ? cell.compare(find->text(), cs) == 0 : cell.contains(find->text(), cs);
    };
    auto rows = [&] {
        QVector<int> r;
        if (selOnly->isChecked()) {
            for (const QModelIndex &i : m_view->selectionModel()->selectedRows())
                r.append(i.row());
            std::sort(r.begin(), r.end());
        } else {
            for (int i = 0; i < m_model->rowCount(); ++i)
                r.append(i);
        }
        return r;
    };
    auto columns = [&] {
        QVector<int> c;
        if (field->currentData().toInt() > 0)
            c.append(field->currentData().toInt());
        else
            for (int i = 1; i < m_model->columnCount(); ++i)
                if (!m_view->isColumnHidden(i))
                    c.append(i);
        return c;
    };
    connect(findNext, &QPushButton::clicked, &dlg, [&] {
        if (find->text().isEmpty())
            return;
        const QModelIndex cur = m_view->currentIndex();
        const QVector<int> rs = rows(), cs = columns();
        // Search after the current cell, wrapping around.
        QVector<QModelIndex> order;
        for (int r : rs)
            for (int c : cs)
                order.append(m_model->index(r, c));
        int start = 0;
        for (int i = 0; i < order.size(); ++i)
            if (order[i] == cur)
                start = i + 1;
        for (int k = 0; k < order.size(); ++k) {
            const QModelIndex idx = order[(start + k) % order.size()];
            if (matches(idx.data(Qt::DisplayRole).toString())) {
                m_view->selectionModel()->setCurrentIndex(idx, QItemSelectionModel::NoUpdate);
                m_view->scrollTo(idx);
                status->setText(tr("Found in row %1.").arg(idx.row() + 1));
                return;
            }
        }
        status->setText(tr("No match."));
    });
    connect(replAll, &QPushButton::clicked, &dlg, [&] {
        if (find->text().isEmpty())
            return;
        QHash<qint64, QVariantMap> edits;
        int skipped = 0;
        const Qt::CaseSensitivity cs = matchCase->isChecked() ? Qt::CaseSensitive : Qt::CaseInsensitive;
        for (int r : rows()) {
            for (int c : columns()) {
                const QModelIndex idx = m_model->index(r, c);
                const QVariant raw = idx.data(Qt::EditRole);
                if (raw.isNull())
                    continue;
                const QString cell = raw.toString();
                if (!matches(cell))
                    continue;
                if (!m_model->isFieldEditable(c)) {
                    ++skipped;
                    continue;
                }
                QString now = whole->isChecked() ? repl->text() : QString(cell).replace(find->text(), repl->text(), cs);
                edits[m_model->layer()->fid(m_model->featureIndex(r))].insert(m_model->source()->fields()[c - 1].name,
                                                                             now.isEmpty() ? QVariant() : QVariant(now));
            }
        }
        if (edits.isEmpty()) {
            status->setText(skipped ? tr("Matches are only in read-only fields.") : tr("No match."));
            return;
        }
        if (const QStringList p = m_model->validate(edits); !p.isEmpty()) {
            QMessageBox::warning(&dlg, tr("Replace All"), tr("Nothing was replaced:\n") + p.join('\n'));
            return;
        }
        int n = 0;
        for (const QVariantMap &m : std::as_const(edits))
            n += m.size();
        Q_EMIT editRequested(m_model->layerPtr(), edits, tr("Replace All (%1)").arg(n));
        status->setText(tr("Replaced %1 value(s) in %2 record(s). Ctrl+Z undoes; Save writes.").arg(n).arg(edits.size()));
    });
    dlg.exec();
}

void AttributeTableView::calculateField(int column)
{
    QDialog dlg(this);
    dlg.setWindowTitle(tr("Calculate Field — %1").arg(m_model->layer()->name));
    auto *form = new QFormLayout(&dlg);
    auto *field = new QComboBox(&dlg);
    for (int c = 1; c < m_model->columnCount(); ++c)
        if (m_model->isFieldEditable(c))
            field->addItem(m_model->headerData(c, Qt::Horizontal, Qt::DisplayRole).toString(), c);
    if (const int i = field->findData(column); i >= 0)
        field->setCurrentIndex(i);
    auto *expr = new QLineEdit(&dlg);
    expr->setPlaceholderText(tr("A value, or an expression with !FIELD! references, e.g.  !ROAD_NAME! + \" North\"  or  !LENGTH! * 2"));
    expr->setToolTip(tr("Functions: upper, lower, title, trim, len, left, right, mid, replace, concat, coalesce, "
                        "str, number, round, abs, floor, ceil, int, now, today"));
    auto *funcList = new QComboBox(&dlg);
    funcList->addItem(tr("Insert function..."));
    for (const char *f : {"upper()", "lower()", "title()", "trim()", "len()", "left(, 3)", "right(, 3)", "mid(, 1, 3)",
                          "replace(, 'a', 'b')", "concat(, )", "coalesce(, '')", "round(, 2)", "abs()", "int()", "number()",
                          "str()", "now()", "today()"})
        funcList->addItem(QString::fromLatin1(f));
    connect(funcList, &QComboBox::activated, &dlg, [&](int i) {
        if (i > 0)
            expr->insert(funcList->itemText(i));
        funcList->setCurrentIndex(0);
    });
    auto *fieldList = new QComboBox(&dlg);
    fieldList->addItem(tr("Insert field..."));
    for (const FieldInfo &f : m_model->source()->fields())
        fieldList->addItem(f.name);
    connect(fieldList, &QComboBox::activated, &dlg, [&](int i) {
        if (i > 0)
            expr->insert(QStringLiteral("!%1!").arg(fieldList->itemText(i)));
        fieldList->setCurrentIndex(0);
    });
    const int target = m_view->selectionModel()->selectedRows().size();
    form->addRow(tr("Field:"), field);
    form->addRow(tr("Expression:"), expr);
    form->addRow(QString(), fieldList);
    form->addRow(QString(), funcList);
    form->addRow(new QLabel(target ? tr("Applies to the %1 selected record(s).").arg(target)
                                   : tr("Applies to all %1 records shown.").arg(m_model->rowCount()), &dlg));
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (dlg.exec() != QDialog::Accepted || field->count() == 0)
        return;
    const int col = field->currentData().toInt();
    const FieldInfo &f = m_model->source()->fields()[col - 1];
    QString err;
    QHash<qint64, QVariantMap> edits;
    for (int r : targetRows()) {
        const QVariant v = evaluateExpression(expr->text(), m_model->rowMap(r), f.numeric, &err);
        if (!err.isEmpty()) {
            QMessageBox::warning(this, tr("Calculate Field"), err);
            return;
        }
        edits[m_model->layer()->fid(m_model->featureIndex(r))].insert(f.name, v);
    }
    if (const QStringList p = m_model->validate(edits); !p.isEmpty()) {
        QMessageBox::warning(this, tr("Calculate Field"), tr("Nothing was calculated:\n") + p.join('\n'));
        return;
    }
    Q_EMIT editRequested(m_model->layerPtr(), edits, tr("Calculate %1").arg(f.displayName()));
}

void AttributeTableView::showStatistics(int column)
{
    const QVector<QVariant> vals = m_model->columnValues(column);
    const QString title = m_model->headerData(column, Qt::Horizontal, Qt::DisplayRole).toString();
    qint64 nulls = 0, n = 0;
    double sum = 0, sum2 = 0, mn = 0, mx = 0;
    bool numeric = true;
    QHash<QString, int> distinct;
    for (const QVariant &v : vals) {
        if (v.isNull() || !v.isValid()) {
            ++nulls;
            continue;
        }
        distinct[v.toString()]++;
        bool ok = false;
        const double d = v.toDouble(&ok);
        if (!ok) {
            numeric = false;
            continue;
        }
        mn = n ? std::min(mn, d) : d;
        mx = n ? std::max(mx, d) : d;
        sum += d;
        sum2 += d * d;
        ++n;
    }
    const QLocale loc;
    QString text = tr("Field: %1\nRecords: %L2\nNulls: %L3\nDistinct values: %L4")
                       .arg(title).arg(vals.size()).arg(nulls).arg(distinct.size());
    if (numeric && n > 0) {
        const double mean = sum / n;
        const double sd = std::sqrt(std::max(0.0, sum2 / n - mean * mean));
        text += tr("\n\nMinimum: %1\nMaximum: %2\nSum: %3\nMean: %4\nStandard deviation: %5")
                    .arg(loc.toString(mn, 'g', 12), loc.toString(mx, 'g', 12), loc.toString(sum, 'g', 12),
                         loc.toString(mean, 'g', 12), loc.toString(sd, 'g', 12));
    }
    QMessageBox::information(this, tr("Statistics — %1").arg(title), text);
}

// ---------------------------------------------------------------------------
// Pane
// ---------------------------------------------------------------------------
AttributeTablePane::AttributeTablePane(MapDocument *doc, QWidget *parent) : QWidget(parent), m_doc(doc)
{
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    m_tabs = new QTabWidget(this);
    m_tabs->setDocumentMode(true);
    m_tabs->setTabsClosable(true);
    v->addWidget(m_tabs);
    connect(m_tabs, &QTabWidget::tabCloseRequested, this, [this](int i) {
        QWidget *w = m_tabs->widget(i);
        m_tabs->removeTab(i);
        w->deleteLater();
    });
    // Close the tables of layers that were removed from the map.
    connect(m_doc, &MapDocument::layersChanged, this, [this] {
        for (int i = m_tabs->count() - 1; i >= 0; --i) {
            auto *t = static_cast<AttributeTableView *>(m_tabs->widget(i));
            if (m_doc->indexOf(t->layer()) < 0) {
                m_tabs->removeTab(i);
                t->deleteLater();
            }
        }
    });
}

QString AttributeTablePane::openTable(const MapLayerPtr &layer)
{
    auto vl = std::dynamic_pointer_cast<VectorLayer>(layer);
    if (!vl)
        return tr("Only feature layers have attribute tables.");
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (static_cast<AttributeTableView *>(m_tabs->widget(i))->layer() == vl.get()) {
            m_tabs->setCurrentIndex(i);
            return {};
        }
    }
    QString err;
    auto src = AttributeSource::open(vl->source, vl->subLayer, &err);
    if (!src)
        return err;
    auto *view = new AttributeTableView(m_doc, vl, src, m_tabs);
    connect(view, &AttributeTableView::zoomTo, this, &AttributeTablePane::zoomTo);
    connect(view, &AttributeTableView::editRequested, this, &AttributeTablePane::editRequested);
    connect(view, &AttributeTableView::deleteRequested, this, &AttributeTablePane::deleteRequested);
    connect(view, &AttributeTableView::fieldsRequested, this, &AttributeTablePane::fieldsRequested);
    m_tabs->addTab(view, Theme::icon("table"), vl->name);
    m_tabs->setCurrentWidget(view);
    return {};
}

} // namespace cartova
