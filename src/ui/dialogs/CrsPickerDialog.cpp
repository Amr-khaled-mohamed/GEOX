#include "ui/dialogs/CrsPickerDialog.h"

#include "core/Crs.h"
#include "ui/Theme.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMap>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QSortFilterProxyModel>
#include <QSplitter>
#include <QStandardItemModel>
#include <QTimer>
#include <QTreeView>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>

namespace cartova {

namespace {
constexpr int kIdRole = Qt::UserRole + 1;      // "EPSG:4326" on leaves
constexpr int kSearchRole = Qt::UserRole + 2;  // lower-case "name code authority" on leaves
constexpr int kTypeRole = Qt::UserRole + 3;    // 1 geographic, 2 projected
constexpr int kBoundsRole = Qt::UserRole + 4;  // QRectF area of use
} // namespace

// Filters leaves by text (name or WKID), type and map extent; groups stay when a child matches.
class CrsFilterModel : public QSortFilterProxyModel {
public:
    using QSortFilterProxyModel::QSortFilterProxyModel;
    QString text;
    int type = 0; // 0 all, 1 geographic, 2 projected
    QRectF extent;
    bool useExtent = false;

    void refresh() { invalidateFilter(); }

protected:
    bool filterAcceptsRow(int row, const QModelIndex &parent) const override
    {
        const QModelIndex idx = sourceModel()->index(row, 0, parent);
        const QVariant id = idx.data(kIdRole);
        if (!id.isValid())
            return false; // groups: accepted only through recursive filtering of their children
        if (type != 0 && idx.data(kTypeRole).toInt() != type)
            return false;
        if (useExtent) {
            const QRectF b = idx.data(kBoundsRole).toRectF();
            if (b.isNull() || !(b.left() <= extent.right() && extent.left() <= b.right() &&
                                b.top() <= extent.bottom() && extent.top() <= b.bottom()))
                return false;
        }
        if (text.isEmpty())
            return true;
        const QString hay = idx.data(kSearchRole).toString();
        // Every word must match: "egypt belt" finds "Egyptian 1907 / Red Belt".
        for (const QString &word : text.split(QLatin1Char(' '), Qt::SkipEmptyParts))
            if (!hay.contains(word))
                return false;
        return true;
    }
};

CrsPickerDialog::CrsPickerDialog(const QString &currentId, const QStringList &layerCrsIds,
                                 const QRectF &mapExtentLonLat, QWidget *parent)
    : QDialog(parent), m_current(currentId), m_layerCrs(layerCrsIds), m_mapExtent(mapExtentLonLat),
      m_selected(currentId)
{
    setWindowTitle(tr("Coordinate System"));
    resize(900, 640);
    m_favorites = QSettings().value("crs/favorites").toStringList();

    auto *v = new QVBoxLayout(this);

    m_currentLabel = new QLabel(this);
    m_currentLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    v->addWidget(m_currentLabel);

    auto *searchRow = new QHBoxLayout;
    m_search = new QLineEdit(this);
    m_search->setPlaceholderText(tr("Search by name or WKID (e.g. 22992, \"Red Belt\", \"UTM 36N\")"));
    m_search->setClearButtonEnabled(true);
    m_search->addAction(Theme::icon("search"), QLineEdit::LeadingPosition);
    searchRow->addWidget(m_search, 1);
    m_typeFilter = new QComboBox(this);
    m_typeFilter->addItems({tr("All XY systems"), tr("Geographic only"), tr("Projected only")});
    searchRow->addWidget(m_typeFilter);
    m_extentFilter = new QCheckBox(tr("Filter by map extent"), this);
    m_extentFilter->setEnabled(!m_mapExtent.isNull());
    searchRow->addWidget(m_extentFilter);
    v->addLayout(searchRow);

    auto *split = new QSplitter(Qt::Horizontal, this);
    m_model = new QStandardItemModel(this);
    m_proxy = new CrsFilterModel(this);
    m_proxy->setSourceModel(m_model);
    m_proxy->setRecursiveFilteringEnabled(true);
    m_proxy->setAutoAcceptChildRows(false);
    m_proxy->extent = m_mapExtent;

    m_tree = new QTreeView(split);
    m_tree->setModel(m_proxy);
    m_tree->setHeaderHidden(true);
    m_tree->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_tree->setUniformRowHeights(true);

    auto *right = new QWidget(split);
    auto *rv = new QVBoxLayout(right);
    rv->setContentsMargins(8, 0, 0, 0);
    m_details = new QLabel(right);
    m_details->setWordWrap(true);
    m_details->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_details->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    rv->addWidget(m_details);
    auto *wktRow = new QHBoxLayout;
    wktRow->addWidget(new QLabel(tr("WKT:"), right));
    m_wktFlavour = new QComboBox(right);
    m_wktFlavour->addItems({QStringLiteral("WKT2 (ISO 19162)"), QStringLiteral("WKT1 ESRI (.prj)")});
    wktRow->addWidget(m_wktFlavour);
    wktRow->addStretch();
    auto *copy = new QPushButton(tr("Copy"), right);
    wktRow->addWidget(copy);
    rv->addLayout(wktRow);
    m_wkt = new QPlainTextEdit(right);
    m_wkt->setReadOnly(true);
    m_wkt->setLineWrapMode(QPlainTextEdit::NoWrap);
    QFont mono(QStringLiteral("Consolas"));
    mono.setPointSize(8);
    m_wkt->setFont(mono);
    rv->addWidget(m_wkt, 1);
    m_favButton = new QPushButton(right);
    rv->addWidget(m_favButton, 0, Qt::AlignLeft);
    split->setStretchFactor(0, 3);
    split->setStretchFactor(1, 2);
    v->addWidget(split, 1);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_ok = buttons->button(QDialogButtonBox::Ok);
    v->addWidget(buttons);

    buildModel();

    // Debounce typing: the catalogue holds ~11,000 systems.
    auto *timer = new QTimer(this);
    timer->setSingleShot(true);
    timer->setInterval(200);
    connect(m_search, &QLineEdit::textChanged, timer, qOverload<>(&QTimer::start));
    connect(timer, &QTimer::timeout, this, &CrsPickerDialog::applyFilter);
    connect(m_typeFilter, &QComboBox::currentIndexChanged, this, &CrsPickerDialog::applyFilter);
    connect(m_extentFilter, &QCheckBox::toggled, this, &CrsPickerDialog::applyFilter);
    connect(m_tree->selectionModel(), &QItemSelectionModel::currentChanged, this, [this](const QModelIndex &idx) {
        const QVariant id = idx.data(kIdRole);
        if (id.isValid()) {
            m_selected = id.toString();
            showDetails(m_selected);
        }
    });
    connect(m_tree, &QTreeView::doubleClicked, this, [this](const QModelIndex &idx) {
        if (idx.data(kIdRole).isValid())
            accept();
    });
    connect(m_wktFlavour, &QComboBox::currentIndexChanged, this, [this] { showDetails(m_selected); });
    connect(copy, &QPushButton::clicked, this, [this] { QApplication::clipboard()->setText(m_wkt->toPlainText()); });
    connect(m_favButton, &QPushButton::clicked, this, &CrsPickerDialog::toggleFavorite);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    m_currentLabel->setText(tr("<b>Current XY:</b> %1").arg(crs::displayName(m_current).toHtmlEscaped()));
    showDetails(m_selected);
    m_search->setFocus();
}

QStandardItem *CrsPickerDialog::makeLeaf(const QString &id) const
{
    const CrsInfo *c = crs::find(id);
    const QString name = c ? c->name : id;
    auto *item = new QStandardItem(Theme::icon(c && c->isGeographic() ? "globe" : "map"),
                                   QStringLiteral("%1   [%2]").arg(name, id));
    item->setData(id, kIdRole);
    item->setData(QStringLiteral("%1 %2 %3").arg(name, id, c ? c->code : QString()).toLower(), kSearchRole);
    item->setData(c && c->isGeographic() ? 1 : 2, kTypeRole);
    if (c)
        item->setData(c->areaBounds, kBoundsRole);
    item->setToolTip(c ? c->areaName : QString());
    return item;
}

void CrsPickerDialog::buildModel()
{
    m_model->clear();
    auto group = [](const QString &title, const char *icon) {
        auto *g = new QStandardItem(Theme::icon(icon), title);
        g->setSelectable(false);
        return g;
    };

    // Favorites / Current / Layers first, like Pro.
    auto *fav = group(tr("Favorites"), "bookmark");
    for (const QString &id : std::as_const(m_favorites))
        fav->appendRow(makeLeaf(id));
    m_model->appendRow(fav);

    auto *cur = group(tr("Current Map"), "map");
    cur->appendRow(makeLeaf(m_current));
    m_model->appendRow(cur);

    if (!m_layerCrs.isEmpty()) {
        auto *lay = group(tr("Layers"), "layers");
        QStringList seen;
        for (const QString &id : std::as_const(m_layerCrs))
            if (!id.isEmpty() && !seen.contains(id)) {
                seen << id;
                lay->appendRow(makeLeaf(id));
            }
        m_model->appendRow(lay);
    }

    // Catalogue tree: Geographic / Projected ▸ group ▸ sub-group ▸ systems (sorted by name).
    QMap<QString, QStandardItem *> groups;
    auto groupFor = [&](const QStringList &path) {
        QStandardItem *parent = nullptr;
        QString key;
        for (const QString &part : path) {
            key += QLatin1Char('/') + part;
            QStandardItem *g = groups.value(key);
            if (!g) {
                g = group(part, "folder");
                if (parent)
                    parent->appendRow(g);
                else
                    m_model->appendRow(g);
                groups.insert(key, g);
            }
            parent = g;
        }
        return parent;
    };
    QList<const CrsInfo *> sorted;
    for (const CrsInfo &c : crs::catalogue())
        sorted.append(&c);
    std::sort(sorted.begin(), sorted.end(), [](const CrsInfo *a, const CrsInfo *b) {
        return QString::localeAwareCompare(a->name, b->name) < 0;
    });
    for (const CrsInfo *c : std::as_const(sorted))
        groupFor(crs::groupPath(*c))->appendRow(makeLeaf(c->id()));

    // Sort group nodes alphabetically (leaves already sorted).
    for (QStandardItem *g : std::as_const(groups))
        g->sortChildren(0);

    m_tree->expand(m_proxy->index(0, 0));
    m_tree->expand(m_proxy->index(1, 0));
    m_tree->expand(m_proxy->index(2, 0));
}

void CrsPickerDialog::applyFilter()
{
    m_proxy->text = m_search->text().trimmed().toLower();
    m_proxy->type = m_typeFilter->currentIndex();
    m_proxy->useExtent = m_extentFilter->isChecked();
    m_proxy->refresh();
    const bool filtering = !m_proxy->text.isEmpty() || m_proxy->useExtent || m_proxy->type != 0;
    // Expanding thousands of nodes is slow; only expand when the result set is small.
    if (filtering) {
        int leaves = 0;
        std::function<void(const QModelIndex &)> count = [&](const QModelIndex &parent) {
            for (int r = 0; r < m_proxy->rowCount(parent) && leaves < 400; ++r) {
                const QModelIndex i = m_proxy->index(r, 0, parent);
                if (i.data(kIdRole).isValid())
                    ++leaves;
                else
                    count(i);
            }
        };
        count({});
        if (leaves < 400)
            m_tree->expandAll();
    } else {
        m_tree->collapseAll();
        for (int r = 0; r < 3; ++r)
            m_tree->expand(m_proxy->index(r, 0));
    }
}

void CrsPickerDialog::showDetails(const QString &id)
{
    const CrsInfo *c = crs::find(id);
    if (c) {
        QString html = QStringLiteral("<b>%1</b><br>").arg(c->name.toHtmlEscaped());
        html += tr("WKID: <b>%1</b> &nbsp; Authority: %2<br>").arg(c->code, c->authority);
        html += tr("Type: %1<br>").arg(c->isGeographic() ? tr("Geographic") : tr("Projected"));
        if (!c->method.isEmpty())
            html += tr("Projection: %1<br>").arg(c->method.toHtmlEscaped());
        html += tr("Units: %1<br>").arg(c->isGeographic() ? tr("degrees")
                                                          : tr("%1 m per unit").arg(crs::metersPerUnit(id)));
        html += tr("Area of use: %1").arg(c->areaName.toHtmlEscaped());
        if (!c->areaBounds.isNull())
            html += QStringLiteral("<br><small>%1°, %2° → %3°, %4°</small>")
                        .arg(c->areaBounds.left(), 0, 'f', 2)
                        .arg(c->areaBounds.top(), 0, 'f', 2)
                        .arg(c->areaBounds.right(), 0, 'f', 2)
                        .arg(c->areaBounds.bottom(), 0, 'f', 2);
        m_details->setText(html);
    } else {
        m_details->setText(id.toHtmlEscaped());
    }
    m_wkt->setPlainText(crs::wkt(id, m_wktFlavour->currentIndex() == 1));
    m_favButton->setText(m_favorites.contains(id) ? tr("Remove from Favorites") : tr("Add to Favorites"));
    m_ok->setEnabled(!id.isEmpty());
}

void CrsPickerDialog::toggleFavorite()
{
    if (m_selected.isEmpty())
        return;
    if (m_favorites.contains(m_selected))
        m_favorites.removeAll(m_selected);
    else
        m_favorites.append(m_selected);
    QSettings().setValue("crs/favorites", m_favorites);

    // Rebuild only the Favorites node.
    QStandardItem *fav = m_model->item(0);
    fav->removeRows(0, fav->rowCount());
    for (const QString &id : std::as_const(m_favorites))
        fav->appendRow(makeLeaf(id));
    showDetails(m_selected);
}

} // namespace cartova
