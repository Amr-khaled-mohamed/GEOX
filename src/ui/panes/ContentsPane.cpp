#include "ui/panes/ContentsPane.h"
#include "symbology/Cim.h"

#include "data/VectorLayer.h"
#include "map/MapDocument.h"
#include "ui/Theme.h"

#include <QApplication>
#include <QButtonGroup>
#include <QDir>
#include <QFileInfo>
#include <QFrame>
#include <QInputDialog>
#include <QDropEvent>
#include <QMimeData>
#include <QKeyEvent>
#include <QMap>
#include <QMouseEvent>
#include <functional>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QSortFilterProxyModel>
#include <QStandardItemModel>
#include <QPainter>
#include <QTimer>
#include <QPixmap>
#include <QSet>
#include "data/VectorLayer.h"
#include <algorithm>
#include <QToolButton>
#include <QTreeView>
#include <QVBoxLayout>

namespace cartova {

namespace {
constexpr int kLayerIndexRole = Qt::UserRole + 1;
constexpr int kLegendClassRole = Qt::UserRole + 7; // legend row: class index (-1 single, -2 others)
constexpr int kGroupRole = Qt::UserRole + 8;       // group layer row: group name

struct ListByView {
    const char *icon;
    const char *text;
    bool available;
};
const ListByView kViews[] = {
    {"layers", QT_TRANSLATE_NOOP("ContentsPane", "List By Drawing Order"), true},
    {"database", QT_TRANSLATE_NOOP("ContentsPane", "List By Data Source"), true},
    {"mouse-pointer-2", QT_TRANSLATE_NOOP("ContentsPane", "List By Selection"), true},
    {"pencil", QT_TRANSLATE_NOOP("ContentsPane", "List By Editing"), true},
    {"magnet", QT_TRANSLATE_NOOP("ContentsPane", "List By Snapping"), true},
    {"tags", QT_TRANSLATE_NOOP("ContentsPane", "List By Labeling"), true},
};
const char *kViewTitles[] = {QT_TRANSLATE_NOOP("ContentsPane", "Drawing Order"),
                             QT_TRANSLATE_NOOP("ContentsPane", "Data Source"),
                             QT_TRANSLATE_NOOP("ContentsPane", "Selection"),
                             QT_TRANSLATE_NOOP("ContentsPane", "Editing"),
                             QT_TRANSLATE_NOOP("ContentsPane", "Snapping"),
                             QT_TRANSLATE_NOOP("ContentsPane", "Labeling")};

// Where a layer's data lives, for List By Data Source (folder / geodatabase / database).
QString sourceGroup(const MapLayer &l)
{
    if (l.source.startsWith(QLatin1String("PG:"), Qt::CaseInsensitive)) {
        const QString db = l.source.section(QStringLiteral("dbname="), 1).section(QLatin1Char(' '), 0, 0);
        const QString host = l.source.section(QStringLiteral("host="), 1).section(QLatin1Char(' '), 0, 0);
        return QStringLiteral("%1 (%2)").arg(db, host);
    }
    if (l.source.endsWith(QLatin1String(".gdb"), Qt::CaseInsensitive) ||
        l.source.endsWith(QLatin1String(".gpkg"), Qt::CaseInsensitive))
        return QDir::toNativeSeparators(l.source);
    return QDir::toNativeSeparators(QFileInfo(l.source).absolutePath());
}

QString layerIcon(const MapLayer &layer)
{
    if (layer.kind() == MapLayer::Kind::Raster)
        return QStringLiteral("image");
    switch (static_cast<const VectorLayer &>(layer).geometryKind()) {
    case VectorLayer::GeometryKind::Point: return QStringLiteral("map-pin");
    case VectorLayer::GeometryKind::Line: return QStringLiteral("spline");
    case VectorLayer::GeometryKind::Polygon: return QStringLiteral("square-stack");
    default: return QStringLiteral("layers");
    }
}
} // namespace

ContentsPane::ContentsPane(MapDocument *doc, QWidget *parent) : QWidget(parent), m_doc(doc)
{
    setObjectName("PaneBody");
    setAttribute(Qt::WA_StyledBackground);
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(8, 6, 8, 6);
    v->setSpacing(6);

    m_search = new QLineEdit(this);
    m_search->setPlaceholderText(tr("Search"));
    m_search->setClearButtonEnabled(true);
    v->addWidget(m_search);

    auto *row = new QHBoxLayout;
    row->setSpacing(2);
    auto *group = new QButtonGroup(this);
    for (const ListByView &view : kViews) {
        auto *b = new QToolButton(this);
        b->setAutoRaise(true);
        b->setCheckable(true);
        b->setIconSize(QSize(20, 20));
        b->setEnabled(view.available);
        b->setToolTip(tr(view.text));
        group->addButton(b, m_listBy.size());
        m_listBy.append(b);
        row->addWidget(b);
    }
    m_listBy.first()->setChecked(true);
    connect(group, &QButtonGroup::idClicked, this, [this](int id) {
        m_view = id;
        m_viewTitle->setText(tr(kViewTitles[id]));
        rebuild();
    });
    row->addStretch();
    v->addLayout(row);

    m_viewTitle = new QLabel(tr("Drawing Order"), this);
    m_viewTitle->setObjectName("PaneSection");
    v->addWidget(m_viewTitle);

    m_model = new QStandardItemModel(this);
    m_proxy = new QSortFilterProxyModel(this);
    m_proxy->setSourceModel(m_model);
    m_proxy->setFilterCaseSensitivity(Qt::CaseInsensitive);
    m_proxy->setRecursiveFilteringEnabled(true);

    m_tree = new QTreeView(this);
    m_tree->setModel(m_proxy);
    m_tree->setHeaderHidden(true);
    m_tree->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    m_tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_tree->installEventFilter(this);
    m_tree->viewport()->installEventFilter(this);
    m_tree->viewport()->setAcceptDrops(true); // data dragged from the Catalog / Explorer
    m_dropLine = new QFrame(m_tree->viewport());
    m_dropLine->setStyleSheet(QStringLiteral("background: palette(highlight);"));
    m_dropLine->hide();
    v->addWidget(m_tree, 1);

    m_hint = new QLabel(this);
    m_hint->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum); // never clipped
    m_hint->setObjectName("PaneHint");
    m_hint->setWordWrap(true);
    m_hint->setText(tr("This map has no layers. Use Map ▸ Add Data, or drag files "
                       "(Shapefile, File Geodatabase, GeoPackage, KML, GeoTIFF...) onto the map."));
    v->addWidget(m_hint);

    connect(m_search, &QLineEdit::textChanged, m_proxy, &QSortFilterProxyModel::setFilterFixedString);
    connect(m_tree, &QTreeView::customContextMenuRequested, this, &ContentsPane::showContextMenu);
    connect(m_model, &QStandardItemModel::itemChanged, this, &ContentsPane::onItemChanged);
    connect(m_tree, &QTreeView::doubleClicked, this, [this](const QModelIndex &idx) {
        const QVariant v = idx.data(kLayerIndexRole);
        if (!v.isValid())
            return;
        if (idx.data(kLegendClassRole).isValid())
            Q_EMIT layerCommand(QStringLiteral("symbology"), v.toInt()); // Pro: clicking a legend swatch opens the symbol
        else
            showProperties(v.toInt());
    });
    connect(m_doc, &MapDocument::layersChanged, this, &ContentsPane::rebuild);
    // List By Selection shows selected counts: refresh when the selection changes.
    connect(m_doc, &MapDocument::selectionChanged, this, [this] {
        if (m_view == 2)
            m_doc->notifyAppearanceChanged();
    });
    // Symbology changes redraw the legend (keeps the current layer selected).
    connect(m_doc, &MapDocument::appearanceChanged, this, [this] {
        if (m_legendPending)
            return;
        m_legendPending = true;
        QTimer::singleShot(0, this, [this] { // never rebuild inside the model's own signal
            m_legendPending = false;
            refreshLegend();
        });
    });

    refreshIcons(); // sets the List-By icons and builds the tree
    connect(m_tree->selectionModel(), &QItemSelectionModel::currentChanged, this,
            [this] { Q_EMIT currentLayerChanged(selectedLayerIndex()); });
}

void ContentsPane::refreshLegend()
{
    const int cur = selectedLayerIndex();
    rebuild();
    if (cur >= 0)
        if (QStandardItem *it = layerItem(cur))
            m_tree->setCurrentIndex(m_proxy->mapFromSource(it->index()));
}

// The Contents row of a layer (directly under the map, or inside a group / data source node).
QStandardItem *ContentsPane::layerItem(int index) const
{
    QStandardItem *map = m_model->item(0);
    if (!map)
        return nullptr;
    for (int r = 0; r < map->rowCount(); ++r) {
        QStandardItem *c = map->child(r);
        if (c->data(kLayerIndexRole).isValid() && c->data(kLayerIndexRole).toInt() == index)
            return c;
        for (int k = 0; k < c->rowCount(); ++k)
            if (QStandardItem *g = c->child(k); g->data(kLayerIndexRole).isValid() && !g->data(kLegendClassRole).isValid() &&
                                                  g->data(kLayerIndexRole).toInt() == index)
                return g;
    }
    return nullptr;
}

void ContentsPane::rebuild()
{
    m_rebuilding = true;
    m_model->clear();
    auto *mapItem = new QStandardItem(Theme::icon("map"), tr("Map"));
    mapItem->setEditable(false);
    m_model->appendRow(mapItem);
    QMap<QString, QStandardItem *> groups; // List By Data Source
    for (int i = 0; i < m_doc->count(); ++i) {
        const MapLayer &l = *m_doc->at(i);
        auto vl = std::dynamic_pointer_cast<VectorLayer>(m_doc->at(i));
        // Selection / Editing / Snapping / Labeling only list feature layers (as Pro).
        if (m_view >= 2 && !vl)
            continue;
        QString text = l.name;
        if (m_view == 2 && vl && vl->selectedCount() > 0)
            text += QStringLiteral("  (%1)").arg(vl->selectedCount());
        auto *item = new QStandardItem(Theme::icon(l.warning.isEmpty() ? layerIcon(l) : QStringLiteral("info")), text);
        item->setEditable(false);
        item->setCheckable(true);
        bool on = l.visible;
        switch (m_view) {
        case 2: on = l.selectable; break;
        case 3: on = vl && vl->isEditable(); break;
        case 4: on = l.snappable; break;
        case 5: on = vl && vl->labelStyle().enabled; break;
        default: break;
        }
        item->setCheckState(on ? Qt::Checked : Qt::Unchecked);
        item->setData(i, kLayerIndexRole);
        QString tip = l.source.startsWith(QLatin1String("PG:")) ? l.source.section(QStringLiteral(" tables="), 1)
                                                               : l.source + (l.subLayer.isEmpty() ? QString() : QStringLiteral(" ▸ ") + l.subLayer);
        if (!l.warning.isEmpty())
            tip += QStringLiteral("\n⚠ ") + l.warning;
        static const char *viewTips[] = {nullptr, nullptr,
                                         QT_TRANSLATE_NOOP("ContentsPane", "Check box: layer is selectable"),
                                         QT_TRANSLATE_NOOP("ContentsPane", "Check box: layer is editable"),
                                         QT_TRANSLATE_NOOP("ContentsPane", "Check box: snapping to this layer"),
                                         QT_TRANSLATE_NOOP("ContentsPane", "Check box: labels on")};
        if (viewTips[m_view])
            tip += QLatin1Char('\n') + tr(viewTips[m_view]);
        item->setToolTip(tip);
        QStandardItem *parent = mapItem;
        if (m_view == 0 && !l.group.isEmpty()) {
            // Group layer node (Pro): created at the group's first member; its box is the group's visibility.
            QStandardItem *gi = nullptr;
            const int last = mapItem->rowCount() - 1;
            if (last >= 0 && mapItem->child(last)->data(kGroupRole).toString() == l.group)
                gi = mapItem->child(last);
            if (!gi) {
                gi = new QStandardItem(Theme::icon("square-stack"), l.group);
                gi->setEditable(false);
                gi->setCheckable(true);
                gi->setCheckState(l.groupVisible ? Qt::Checked : Qt::Unchecked);
                gi->setData(l.group, kGroupRole);
                gi->setToolTip(tr("Group layer %1").arg(l.group));
                mapItem->appendRow(gi);
            }
            parent = gi;
        }
        if (m_view == 1) {
            const QString g = sourceGroup(l);
            QStandardItem *&gi = groups[g];
            if (!gi) {
                const bool db = l.source.startsWith(QLatin1String("PG:"));
                gi = new QStandardItem(Theme::icon(db || g.endsWith(QLatin1String(".gdb"), Qt::CaseInsensitive) ? "database" : "folder"), g);
                gi->setEditable(false);
                gi->setToolTip(g);
                mapItem->appendRow(gi);
            }
            parent = gi;
        }
        parent->appendRow(item);
        if (m_view == 0)
            addLegend(item, i);
    }
    m_tree->expandAll();
    m_hint->setVisible(m_doc->count() == 0);
    m_rebuilding = false;
    Q_EMIT currentLayerChanged(-1); // the model was rebuilt: no current layer
}

// Pro keyboard and mouse behaviour of the Contents pane (doc.esri.com, Contents pane shortcuts).
bool ContentsPane::eventFilter(QObject *obj, QEvent *event)
{
    if (obj == m_tree->viewport() && event->type() == QEvent::DragLeave)
        m_dropLine->hide();
    if (obj == m_tree->viewport() &&
        (event->type() == QEvent::DragEnter || event->type() == QEvent::DragMove || event->type() == QEvent::Drop)) {
        auto *de = static_cast<QDropEvent *>(event);
        const QMimeData *mime = de->mimeData();
        if (!mime->hasUrls() && !mime->hasFormat(QStringLiteral("application/x-cartova-catalog")))
            return false;
        de->acceptProposedAction();
        if (m_view == 0 && event->type() != QEvent::Drop)
            showDropIndicator(de->position().toPoint()); // where the data will go
        if (event->type() == QEvent::Drop) {
            m_dropLine->hide();
            Q_EMIT dataDropped(mime, m_view == 0 ? dropTarget(de->position().toPoint()) : 0);
        }
        return true;
    }
    if (obj == m_tree && event->type() == QEvent::KeyPress) {
        auto *ke = static_cast<QKeyEvent *>(event);
        const QList<int> layers = selectedLayers();
        const int cur = selectedLayerIndex();
        switch (ke->key()) {
        case Qt::Key_Space: // turn selected layers on/off (Ctrl: the whole level)
            if (m_view == 0) {
                QList<int> targets = layers;
                if (ke->modifiers() & Qt::ControlModifier)
                    for (int i = 0; i < m_doc->count(); ++i)
                        targets << i;
                const bool on = cur >= 0 && !m_doc->at(cur)->visible;
                for (int i : std::as_const(targets))
                    m_doc->setVisible(i, on);
                return true;
            }
            break;
        case Qt::Key_G:
            if ((ke->modifiers() & Qt::ControlModifier) && m_view == 0 && !layers.isEmpty()) {
                m_doc->groupLayers(layers); // Ctrl+G: group the selected layers (Pro)
                return true;
            }
            break;
        case Qt::Key_F2:
            if (cur >= 0) {
                bool ok = false;
                const QString name = QInputDialog::getText(this, tr("Rename"), tr("Layer name:"), QLineEdit::Normal,
                                                           m_doc->at(cur)->name, &ok);
                if (ok && !name.trimmed().isEmpty())
                    m_doc->renameLayer(cur, name.trimmed());
                return true;
            }
            break;
        case Qt::Key_Return:
        case Qt::Key_Enter:
            if (cur >= 0) {
                showProperties(cur);
                return true;
            }
            break;
        case Qt::Key_Delete:
            if (!layers.isEmpty()) {
                QList<int> sorted = layers;
                std::sort(sorted.begin(), sorted.end(), std::greater<int>());
                for (int i : sorted)
                    m_doc->removeLayer(i); // from the map only; data is never deleted
                return true;
            }
            break;
        case Qt::Key_Escape:
            Q_EMIT focusMapRequested();
            return true;
        default: break;
        }
    }
    if (obj == m_tree->viewport()) {
        auto *me = static_cast<QMouseEvent *>(event);
        switch (event->type()) {
        case QEvent::MouseButtonPress:
            if (me->button() == Qt::LeftButton) {
                const QModelIndex idx = m_tree->indexAt(me->position().toPoint());
                const QVariant li = idx.data(kLayerIndexRole);
                // Alt+click a layer name: zoom to the layer (Pro).
                if (li.isValid() && (me->modifiers() & Qt::AltModifier) && !onCheckBox(idx, me->position().toPoint())) {
                    if (MapLayerPtr l = m_doc->at(li.toInt()); l && !l->extent.isNull())
                        Q_EMIT zoomToExtentRequested(l->extent);
                    return true;
                }
                m_dragFrom = (m_view == 0 && li.isValid() && !idx.data(kLegendClassRole).isValid()) ? li.toInt() : -1;
                m_dragGroup = (m_view == 0 && !li.isValid()) ? idx.data(kGroupRole).toString() : QString();
                if (!m_dragGroup.isEmpty() && !onCheckBox(idx, me->position().toPoint()))
                    m_dragFrom = m_doc->groupMembers(m_dragGroup).value(0, -1);
                else
                    m_dragGroup.clear();
                m_dragStart = me->position().toPoint();
                m_dragging = false;
            }
            break;
        case QEvent::MouseMove:
            if (m_dragFrom >= 0 && (me->buttons() & Qt::LeftButton)) {
                if (!m_dragging && (me->position().toPoint() - m_dragStart).manhattanLength() > QApplication::startDragDistance()) {
                    m_dragging = true;
                    m_tree->viewport()->setCursor(Qt::DragMoveCursor);
                }
                if (m_dragging) {
                    showDropIndicator(me->position().toPoint());
                    return true;
                }
            }
            break;
        case QEvent::MouseButtonRelease:
            if (m_dragging) {
                const QPoint at = me->position().toPoint();
                const int to = dropTarget(at);
                const int from = m_dragFrom;
                const QString draggedGroup = m_dragGroup;
                m_dragging = false;
                m_dragFrom = -1;
                m_dragGroup.clear();
                m_tree->viewport()->unsetCursor();
                m_dropLine->hide();
                const QModelIndex over = m_tree->indexAt(at);
                const QString overGroup = over.data(kLayerIndexRole).isValid() ? QString() : over.data(kGroupRole).toString();
                if (!draggedGroup.isEmpty()) {
                    m_doc->moveGroup(draggedGroup, to); // a whole group moves together
                } else if (!overGroup.isEmpty() && m_tree->visualRect(over).contains(at) &&
                           at.y() > m_tree->visualRect(over).top() + m_tree->visualRect(over).height() / 3) {
                    m_doc->moveIntoGroup(from, overGroup); // dropped onto a group: into it, at its top
                } else if (to >= 0 && to != from) {
                    m_doc->moveLayer(from, to > from ? to - 1 : to);
                }
                return true;
            }
            m_dragFrom = -1;
            break;
        default: break;
        }
    }
    return QWidget::eventFilter(obj, event);
}

bool ContentsPane::onCheckBox(const QModelIndex &idx, const QPoint &pos) const
{
    const QRect r = m_tree->visualRect(idx);
    return pos.x() < r.left() + 22; // check box sits at the start of the row
}

// Drawing order position a drop at `pos` means: insert before that layer (count = to the bottom).
int ContentsPane::dropTarget(const QPoint &pos) const
{
    QModelIndex idx = m_tree->indexAt(pos);
    while (idx.isValid() && idx.data(kLegendClassRole).isValid())
        idx = idx.parent(); // dropped on a legend row: use its layer
    if (!idx.isValid())
        return m_doc->count();
    const QVariant li = idx.data(kLayerIndexRole);
    if (!li.isValid() && idx.data(kGroupRole).isValid()) { // a group row: before / after the whole group
        const QList<int> m = m_doc->groupMembers(idx.data(kGroupRole).toString());
        if (m.isEmpty())
            return 0;
        const QRect gr = m_tree->visualRect(idx);
        return pos.y() > gr.center().y() && !m_tree->isExpanded(idx) ? m.last() + 1 : m.first();
    }
    if (!li.isValid())
        return 0; // the Map node: top
    const QRect r = m_tree->visualRect(idx);
    return pos.y() > r.center().y() ? li.toInt() + 1 : li.toInt();
}

void ContentsPane::showDropIndicator(const QPoint &pos)
{
    const int to = dropTarget(pos);
    int y = 0;
    if (to >= m_doc->count()) {
        const QModelIndex last = m_proxy->mapFromSource(m_model->item(0)->child(m_model->item(0)->rowCount() - 1)->index());
        QModelIndex deepest = last;
        while (m_tree->isExpanded(deepest) && m_proxy->rowCount(deepest) > 0)
            deepest = m_proxy->index(m_proxy->rowCount(deepest) - 1, 0, deepest);
        y = m_tree->visualRect(deepest).bottom();
    } else if (QStandardItem *it = layerItem(to)) {
        QModelIndex at = m_proxy->mapFromSource(it->index());
        // The first member of a group: the line goes above the group row (unless dragging into it).
        if (it->parent() && it->parent()->data(kGroupRole).isValid() && it->row() == 0 && m_dragGroup.isEmpty() == false)
            at = at.parent();
        y = m_tree->visualRect(at).top();
    }
    m_dropLine->setGeometry(16, y - 1, m_tree->viewport()->width() - 20, 3);
    m_dropLine->show();
    m_dropLine->raise();
}

QList<int> ContentsPane::selectedLayers() const
{
    QList<int> out;
    for (const QModelIndex &i : m_tree->selectionModel()->selectedRows()) {
        const QVariant v = i.data(kLayerIndexRole);
        if (v.isValid() && !i.data(kLegendClassRole).isValid() && !out.contains(v.toInt()))
            out << v.toInt();
    }
    return out;
}

// Pro: the layer's symbology is listed under it — one swatch for Single Symbol; for Unique Values /
// Graduated Colors the field name, a swatch + label per class and "<all other values>".
QIcon ContentsPane::swatch(const VectorLayer &vl, const QColor &fill) const
{
    const qreal dpr = devicePixelRatioF();
    QPixmap pm(QSize(20, 14) * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    const VectorLayer::Symbol sym = vl.symbol();
    QColor outline = sym.outline.isValid() ? sym.outline : QColor(80, 80, 80);
    switch (vl.geometryKind()) {
    case VectorLayer::GeometryKind::Point:
        p.setPen(QPen(outline, 1));
        p.setBrush(fill);
        p.drawEllipse(QRectF(5, 2, 10, 10));
        break;
    case VectorLayer::GeometryKind::Line:
        p.setPen(QPen(fill.isValid() ? fill : outline, std::clamp(sym.outlineWidth * 1.5, 1.5, 4.0)));
        p.drawLine(QPointF(2, 7), QPointF(18, 7));
        break;
    default: {
        QColor f = fill;
        if (f.isValid() && vl.renderer() == VectorLayer::Renderer::SingleSymbol)
            f.setAlpha(std::max(sym.fillAlpha, 40));
        p.setPen(QPen(outline, std::clamp(sym.outlineWidth, 1.0, 2.5)));
        p.setBrush(f.isValid() ? QBrush(f) : QBrush(Qt::NoBrush));
        p.drawRect(QRectF(1.5, 1.5, 17, 11));
        break;
    }
    }
    return QIcon(pm);
}

void ContentsPane::addLegend(QStandardItem *layerItem, int index)
{
    auto vl = std::dynamic_pointer_cast<VectorLayer>(m_doc->at(index));
    if (!vl || vl->geometryKind() == VectorLayer::GeometryKind::None)
        return;
    auto row = [&](const QIcon &icon, const QString &text, int cls) {
        auto *it = new QStandardItem(icon, text);
        it->setEditable(false);
        it->setData(index, kLayerIndexRole);
        it->setData(cls, kLegendClassRole);
        it->setToolTip(tr("Double-click to change the symbol"));
        layerItem->appendRow(it);
        return it;
    };
    if (vl->renderer() == VectorLayer::Renderer::SingleSymbol || vl->classes().isEmpty()) {
        row(vl->symbol().cim.isEmpty() ? swatch(*vl, vl->symbol().fill)
                                       : QIcon(QPixmap::fromImage(cim::preview(vl->symbol().cim, QSize(20, 14)))), // Pro symbol
            QString(), -1);
        return;
    }
    auto *field = new QStandardItem(vl->rendererField().toUpper());
    field->setEditable(false);
    field->setSelectable(false);
    field->setData(index, kLayerIndexRole);
    layerItem->appendRow(field);
    const auto &classes = vl->classes();
    for (int c = 0; c < classes.size(); ++c)
        if (classes[c].visible)
            row(classes[c].cim.isEmpty() ? swatch(*vl, classes[c].color) : QIcon(QPixmap::fromImage(cim::preview(classes[c].cim, QSize(20, 14)))),
                classes[c].label.isEmpty() ? classes[c].value.toString() : classes[c].label, c);
    if (vl->renderer() == VectorLayer::Renderer::UniqueValues)
        row(swatch(*vl, QColor(130, 130, 130)), tr("<all other values>"), -2);
}

void ContentsPane::refreshIcons()
{
    for (int i = 0; i < m_listBy.size(); ++i)
        m_listBy[i]->setIcon(Theme::icon(kViews[i].icon));
    rebuild();
}

int ContentsPane::selectedLayerIndex() const
{
    const QModelIndex idx = m_tree->currentIndex();
    const QVariant v = idx.data(kLayerIndexRole);
    return v.isValid() ? v.toInt() : -1;
}

void ContentsPane::onItemChanged(QStandardItem *item)
{
    if (m_rebuilding)
        return;
    const QVariant v = item->data(kLayerIndexRole);
    if (!v.isValid()) {
        if (item->data(kGroupRole).isValid()) // a group's box: the whole group on/off
            m_doc->setGroupVisible(item->data(kGroupRole).toString(), item->checkState() == Qt::Checked);
        return;
    }
    const int i = v.toInt();
    const bool on = item->checkState() == Qt::Checked;
    const Qt::KeyboardModifiers mods = QApplication::keyboardModifiers();
    switch (m_view) {
    case 2: Q_EMIT layerCommand(QStringLiteral("toggle_selectable"), i); return;
    case 3: Q_EMIT layerCommand(QStringLiteral("toggle_editable"), i); return;
    case 4: Q_EMIT layerCommand(QStringLiteral("toggle_snappable"), i); return;
    case 5: Q_EMIT layerCommand(QStringLiteral("label"), i); return;
    default: break;
    }
    if (mods & Qt::AltModifier) {
        // Alt+click: this layer only (all others off) — Pro.
        for (int k = 0; k < m_doc->count(); ++k)
            m_doc->setVisible(k, k == i);
    } else if (mods & Qt::ControlModifier) {
        // Ctrl+click: every layer at this level follows.
        for (int k = 0; k < m_doc->count(); ++k)
            m_doc->setVisible(k, on);
    } else {
        m_doc->setVisible(i, on);
    }
}

void ContentsPane::showProperties(int index)
{
    MapLayerPtr l = m_doc->at(index);
    if (!l)
        return;
    QMessageBox box(this);
    box.setWindowTitle(tr("Layer Properties — %1").arg(l->name));
    box.setIcon(QMessageBox::Information);
    box.setText(l->details());
    box.exec();
}

void ContentsPane::showContextMenu(const QPoint &pos)
{
    const QModelIndex idx = m_tree->indexAt(pos);
    if (!idx.isValid())
        return;
    QMenu menu(this);
    // Items not implemented yet stay visible but disabled, with the phase in the tooltip.
    menu.setToolTipsVisible(true);
    auto planned = [](QMenu *m, const char *icon, const QString &text, const QString &phase,
                      const QKeySequence &key = {}) {
        QAction *a = m->addAction(Theme::icon(icon), text);
        a->setEnabled(false);
        a->setToolTip(tr("Planned for %1").arg(phase));
        if (!key.isEmpty())
            a->setShortcut(key);
        return a;
    };
    auto cmd = [this](const QString &c, int i) { return [this, c, i] { Q_EMIT layerCommand(c, i); }; };

    const QVariant v = idx.data(kLayerIndexRole);
    if (!v.isValid() && idx.data(kGroupRole).isValid()) { // a group layer
        const QString g = idx.data(kGroupRole).toString();
        menu.addAction(Theme::icon("square-stack"), tr("Ungroup"), this, [this, g] { m_doc->ungroup(g); });
        menu.addAction(Theme::icon("pencil"), tr("Rename"), this, [this, g] {
            bool ok = false;
            const QString n = QInputDialog::getText(this, tr("Rename"), tr("Group name:"), QLineEdit::Normal, g, &ok);
            if (ok)
                m_doc->renameGroup(g, n);
        })->setShortcut(QKeySequence(Qt::Key_F2));
        menu.addAction(Theme::icon("circle-x"), tr("Remove"), this, [this, g] {
            QList<int> m = m_doc->groupMembers(g);
            std::sort(m.begin(), m.end(), std::greater<int>());
            for (int k : m)
                m_doc->removeLayer(k);
        });
        menu.addSeparator();
        menu.addAction(Theme::icon("zoom-in"), tr("Zoom To Layer"), this, [this, g] {
            QRectF e;
            for (int k : m_doc->groupMembers(g))
                if (MapLayerPtr l = m_doc->at(k); l && !l->extent.isNull())
                    e = e.isNull() ? l->extent : e.united(l->extent);
            if (!e.isNull())
                Q_EMIT zoomToExtentRequested(e);
        });
        menu.exec(m_tree->viewport()->mapToGlobal(pos));
        return;
    }
    if (!v.isValid()) { // the map node
        menu.addAction(Theme::icon("layers"), tr("Add Data..."), this, &ContentsPane::addDataRequested);
        menu.addAction(Theme::icon("clipboard"), tr("Paste"), this, cmd("paste", -1));
        menu.addSeparator();
        menu.addAction(Theme::icon("globe"), tr("Zoom To All Layers"), this, [this] {
            const QRectF e = m_doc->fullExtent();
            if (!e.isNull())
                Q_EMIT zoomToExtentRequested(e);
        });
        menu.addSeparator();
        menu.addAction(Theme::icon("settings"), tr("Properties (Coordinate System)..."), this,
                       &ContentsPane::mapPropertiesRequested);
        menu.exec(m_tree->viewport()->mapToGlobal(pos));
        return;
    }

    const int i = v.toInt();
    MapLayerPtr l = m_doc->at(i);
    const bool vector = l->kind() == MapLayer::Kind::Vector;

    // Same structure and order as ArcGIS Pro's feature-layer context menu.
    menu.addAction(Theme::icon("copy"), tr("Copy"), this, cmd("copy", i));
    QAction *remove = menu.addAction(Theme::icon("circle-x"), tr("Remove"), this, [this, i] {
        QList<int> sel = selectedLayers();
        if (!sel.contains(i))
            sel = {i};
        std::sort(sel.begin(), sel.end(), std::greater<int>());
        for (int k : sel)
            m_doc->removeLayer(k);
    });
    remove->setShortcut(QKeySequence(Qt::Key_Delete));
    QAction *rename = menu.addAction(Theme::icon("pencil"), tr("Rename"), this, [this, i] {
        bool ok = false;
        const QString name = QInputDialog::getText(this, tr("Rename"), tr("Layer name:"), QLineEdit::Normal,
                                                   m_doc->at(i)->name, &ok);
        if (ok && !name.trimmed().isEmpty())
            m_doc->renameLayer(i, name.trimmed());
    });
    rename->setShortcut(QKeySequence(Qt::Key_F2));
    menu.addAction(Theme::icon("square-stack"), tr("Group"), this, [this, i] {
        QList<int> sel = selectedLayers();
        if (!sel.contains(i))
            sel = {i};
        m_doc->groupLayers(sel);
    })->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_G));
    if (!l->group.isEmpty())
        menu.addAction(Theme::icon("square-stack"), tr("Remove From Group"), this, [this, i] {
            // Out of the group, just above it.
            const QString g = m_doc->at(i)->group;
            const int first = m_doc->groupMembers(g).value(0, i);
            m_doc->at(i)->group.clear();
            m_doc->at(i)->groupVisible = true;
            if (first != i)
                m_doc->moveLayer(i, first);
            else
                Q_EMIT m_doc->layersChanged();
        });
    menu.addSeparator();
    if (vector) {
        QAction *table = menu.addAction(Theme::icon("table"), tr("Attribute Table"), this, cmd("table", i));
        table->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_T));
        planned(&menu, "list-checks", tr("Data Engineering"), tr("Phase 6"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_D));
        menu.addSeparator();
        QMenu *design = menu.addMenu(Theme::icon("settings"), tr("Data Design"));
        design->addAction(Theme::icon("table"), tr("Fields"), this, cmd("fields", i));
        design->addAction(Theme::icon("list-checks"), tr("Domains"), this, cmd("domains", i));
        design->addAction(Theme::icon("tags"), tr("Subtypes"), this, cmd("subtypes", i));
        planned(design, "list", tr("Contingent Values"), tr("a later phase"));
        menu.addSeparator();
        QMenu *chart = menu.addMenu(Theme::icon("file-text"), tr("Create Chart"));
        planned(chart, "file-text", tr("Bar Chart"), tr("Phase 19"));
        planned(chart, "file-text", tr("Histogram"), tr("Phase 19"));
        planned(&menu, "file-text", tr("New Report"), tr("Phase 19"));
        menu.addSeparator();
        QMenu *joins = menu.addMenu(Theme::icon("merge"), tr("Joins and Relates"));
        planned(joins, "merge", tr("Add Join"), tr("Phase 13"));
        planned(joins, "network", tr("Add Relate"), tr("Phase 13"));
        menu.addSeparator();
    }
    menu.addAction(Theme::icon("zoom-in"), tr("Zoom To Layer"), this, [this, l] { Q_EMIT zoomToExtentRequested(l->extent); });
    planned(&menu, "zoom-out", tr("Zoom To Make Visible"), tr("Phase 5 (visibility scale ranges)"));
    menu.addSeparator();
    if (vector) {
        QMenu *sel = menu.addMenu(Theme::icon("mouse-pointer-2"), tr("Selection"));
        sel->addAction(Theme::icon("mouse-pointer-2"), tr("Select All"), this, cmd("select_all", i));
        sel->addAction(Theme::icon("circle-x"), tr("Clear Selection"), this, cmd("clear_selection", i));
        sel->addAction(Theme::icon("refresh-cw"), tr("Switch Selection"), this, cmd("switch_selection", i));
        sel->addAction(Theme::icon("zoom-in"), tr("Zoom To Selection"), this, cmd("zoom_selection", i));
        sel->addSeparator();
        QAction *selectable = sel->addAction(tr("Selectable"), this, cmd("toggle_selectable", i));
        selectable->setCheckable(true);
        selectable->setChecked(l->selectable);
        QAction *snappable = sel->addAction(tr("Snappable"), this, cmd("toggle_snappable", i));
        snappable->setCheckable(true);
        snappable->setChecked(l->snappable);
        planned(sel, "layers", tr("Make Layer From Selected Features"), tr("Phase 13"));
        menu.addSeparator();
        {
            auto vl = std::dynamic_pointer_cast<VectorLayer>(l);
            QAction *lab = menu.addAction(Theme::icon("tags"), tr("Label"), this, cmd("label", i));
            lab->setCheckable(true);
            lab->setChecked(vl && vl->labelStyle().enabled);
            menu.addAction(Theme::icon("tags"), tr("Labeling Properties..."), this, cmd("label_props", i));
        }
        QMenu *conv = menu.addMenu(Theme::icon("tags"), tr("Convert Labels"));
        planned(conv, "tags", tr("Convert Labels To Annotation"), tr("a later phase"));
        menu.addSeparator();
    }
    menu.addAction(Theme::icon("pen-tool"), tr("Symbology"), this, cmd("symbology", i));
    if (vector)
        menu.addAction(Theme::icon("file-input"), tr("Import Symbology (.lyrx / .aprx)..."), this, cmd("import_symbology", i));
    menu.addSeparator();
    planned(&menu, "info", tr("Disable Pop-ups"), tr("Phase 5 (Identify / pop-ups)"));
    planned(&menu, "info", tr("Configure Pop-ups"), tr("Phase 5 (Identify / pop-ups)"));
    menu.addSeparator();
    QMenu *dataMenu = menu.addMenu(Theme::icon("database"), tr("Data"));
    if (vector) {
        dataMenu->addAction(Theme::icon("file-output"), tr("Export Features..."), this, cmd("export", i));
        dataMenu->addAction(Theme::icon("table"), tr("Export Table (Excel / CSV)..."), this, cmd("export_table", i));
    } else {
        dataMenu->addAction(Theme::icon("file-output"), tr("Export Raster (Project Raster)..."), this, cmd("project", i));
    }
    dataMenu->addAction(Theme::icon("globe"), tr("Define Projection..."), this, cmd("define_projection", i));
    if (vector)
        dataMenu->addAction(Theme::icon("globe"), tr("Project..."), this, cmd("project", i));
    planned(dataMenu, "wrench", tr("Repair Data Source"), tr("Phase 4"));
    menu.addSeparator();
    QMenu *share = menu.addMenu(Theme::icon("file-output"), tr("Sharing"));
    planned(share, "file-output", tr("Share As Layer Package"), tr("Phase 19"));
    menu.addSeparator();
    menu.addAction(Theme::icon("file-text"), tr("View Metadata"), this, cmd("metadata", i));
    planned(&menu, "pencil", tr("Edit Metadata"), tr("Phase 6"));
    menu.addSeparator();
    menu.addAction(Theme::icon("settings"), tr("Properties"), this, [this, i] { showProperties(i); });
    menu.addSeparator();
    auto *up = menu.addAction(Theme::icon("arrow-left"), tr("Move Up"), this, [this, i] { m_doc->moveLayer(i, i - 1); });
    up->setEnabled(i > 0);
    auto *down = menu.addAction(Theme::icon("arrow-right"), tr("Move Down"), this, [this, i] { m_doc->moveLayer(i, i + 1); });
    down->setEnabled(i < m_doc->count() - 1);

    menu.exec(m_tree->viewport()->mapToGlobal(pos));
}

} // namespace cartova
