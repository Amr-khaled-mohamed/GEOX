#include "ui/panes/IdentifyPane.h"

#include "data/AttributeSource.h"
#include "data/VectorLayer.h"
#include "map/MapDocument.h"
#include "ui/Theme.h"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMenu>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace cartova {

namespace {
constexpr int kExtentRole = Qt::UserRole + 1;
constexpr int kMaxPerLayer = 50;
} // namespace

IdentifyPane::IdentifyPane(MapDocument *doc, QWidget *parent) : QWidget(parent), m_doc(doc)
{
    setObjectName("PaneBody");
    setAttribute(Qt::WA_StyledBackground);
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(8, 6, 8, 6);
    auto *form = new QFormLayout;
    m_from = new QComboBox(this);
    m_from->addItem(tr("Top-most layer"));
    m_from->addItem(tr("Visible layers"));
    m_from->addItem(tr("Selectable layers"));
    m_from->addItem(tr("All layers"));
    m_from->setCurrentIndex(1);
    form->addRow(tr("Identify from"), m_from);
    v->addLayout(form);
    m_summary = new QLabel(tr("Choose Map ▸ Identify, then click features on the map."), this);
    m_summary->setObjectName("PaneHint");
    m_summary->setWordWrap(true);
    v->addWidget(m_summary);
    m_tree = new QTreeWidget(this);
    m_tree->setColumnCount(2);
    m_tree->setHeaderLabels({tr("Field"), tr("Value")});
    m_tree->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    v->addWidget(m_tree, 1);

    connect(m_tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *it) {
        const QRectF r = it->data(0, kExtentRole).toRectF();
        if (!r.isNull() || r.width() > 0 || r.height() > 0)
            Q_EMIT zoomTo(r);
    });
    connect(m_tree, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        QTreeWidgetItem *it = m_tree->itemAt(pos);
        if (!it)
            return;
        QMenu menu(this);
        menu.addAction(Theme::icon("copy"), tr("Copy Value"), this,
                       [it] { QApplication::clipboard()->setText(it->text(1).isEmpty() ? it->text(0) : it->text(1)); });
        const QRectF r = it->data(0, kExtentRole).toRectF();
        if (r.width() > 0 || r.height() > 0 || !r.isNull())
            menu.addAction(Theme::icon("zoom-in"), tr("Zoom To Feature"), this, [this, r] { Q_EMIT zoomTo(r); });
        menu.exec(m_tree->viewport()->mapToGlobal(pos));
    });
}

void IdentifyPane::identify(const QPointF &, const QRectF &mapRect)
{
    m_tree->clear();
    const int mode = m_from->currentIndex();
    int total = 0;
    for (const MapLayerPtr &l : m_doc->layers()) {
        auto vl = std::dynamic_pointer_cast<VectorLayer>(l);
        if (!vl)
            continue;
        if ((mode == 1 || mode == 0) && !vl->drawn())
            continue;
        if (mode == 2 && !vl->selectable)
            continue;
        const QVector<int> hits = vl->featuresIntersecting(mapRect);
        if (hits.isEmpty())
            continue;
        QString err;
        auto src = AttributeSource::open(vl->source, vl->subLayer, &err);
        auto *layerItem = new QTreeWidgetItem(m_tree, {vl->name, tr("%n feature(s)", nullptr, hits.size())});
        layerItem->setIcon(0, Theme::icon("layers"));
        layerItem->setFirstColumnSpanned(false);
        for (int k = 0; k < hits.size() && k < kMaxPerLayer; ++k) {
            const int fi = hits[k];
            auto *featItem = new QTreeWidgetItem(layerItem, {QStringLiteral("%1 %2").arg(src ? src->fidColumn() : "FID").arg(vl->fid(fi)), QString()});
            featItem->setData(0, kExtentRole, vl->featureExtent(fi));
            if (src) {
                const QVariantList vals = src->row(vl->fid(fi));
                for (int c = 0; c < src->fields().size(); ++c) {
                    const FieldInfo &f = src->fields()[c];
                    const QVariant val = vals.value(c);
                    QString text = val.isNull() || !val.isValid() ? QStringLiteral("<Null>") : val.toString();
                    if (!f.domain.isEmpty() && !(val.isNull() || !val.isValid()))
                        text = QStringLiteral("%1 (%2)").arg(src->describe(f.domain, val), val.toString());
                    auto *fieldItem = new QTreeWidgetItem(featItem, {f.displayName(), text});
                    fieldItem->setToolTip(0, f.name);
                }
            }
        }
        total += hits.size();
        if (mode == 0)
            break; // top-most layer only
    }
    m_tree->expandToDepth(1);
    m_summary->setText(total ? tr("%n feature(s) identified. Double-click a feature to zoom to it.", nullptr, total)
                             : tr("No features found at this location."));
}

} // namespace cartova
