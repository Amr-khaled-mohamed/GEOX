#include "ui/dialogs/PasteSpecialDialog.h"

#include "map/MapDocument.h"
#include "ui/panes/CreateFeaturesPane.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QLabel>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace cartova {

namespace {
constexpr int kLayerIndexRole = Qt::UserRole + 1;
constexpr int kValuesRole = Qt::UserRole + 2;
} // namespace

PasteSpecialDialog::PasteSpecialDialog(MapDocument *doc, VectorLayer::GeometryKind kind, int count, QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("Paste Special"));
    resize(420, 480);
    auto *v = new QVBoxLayout(this);
    v->addWidget(new QLabel(tr("Paste %n copied feature(s) into this layer and template:", nullptr, count), this));
    m_tree = new QTreeWidget(this);
    m_tree->setHeaderHidden(true);
    m_tree->setIconSize(QSize(24, 18));
    v->addWidget(m_tree, 1);
    QFont bold = m_tree->font();
    bold.setBold(true);
    QTreeWidgetItem *first = nullptr;
    for (const MapLayerPtr &l : doc->layers()) {
        auto vl = std::dynamic_pointer_cast<VectorLayer>(l);
        if (!vl || vl->geometryKind() != kind)
            continue;
        const int li = int(m_layers.size());
        m_layers << vl;
        auto *grp = new QTreeWidgetItem(m_tree, {vl->name});
        grp->setFont(0, bold);
        grp->setFlags(Qt::ItemIsEnabled);
        for (const CreateFeaturesPane::FeatureTemplate &t : CreateFeaturesPane::templatesFor(vl)) {
            auto *it = new QTreeWidgetItem(grp, {t.name});
            it->setIcon(0, t.icon);
            it->setData(0, kLayerIndexRole, li);
            it->setData(0, kValuesRole, t.values);
            QStringList tip;
            for (auto k = t.values.cbegin(); k != t.values.cend(); ++k)
                tip << QStringLiteral("%1 = %2").arg(k.key(), k.value().toString());
            it->setToolTip(0, tip.join(QLatin1Char('\n')));
            if (!first)
                first = it;
        }
        grp->setExpanded(true);
    }
    m_keep = new QCheckBox(tr("Keep the attribute values of the copied features (the template sets the rest)"), this);
    m_keep->setChecked(true);
    v->addWidget(m_keep);
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    bb->button(QDialogButtonBox::Ok)->setText(tr("Paste"));
    v->addWidget(bb);
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *it) {
        if (it->data(0, kLayerIndexRole).isValid())
            accept();
    });
    auto sync = [this, bb] {
        bb->button(QDialogButtonBox::Ok)->setEnabled(m_tree->currentItem() && m_tree->currentItem()->data(0, kLayerIndexRole).isValid());
    };
    connect(m_tree, &QTreeWidget::currentItemChanged, this, sync);
    if (first)
        m_tree->setCurrentItem(first);
    sync();
}

std::shared_ptr<VectorLayer> PasteSpecialDialog::layer() const
{
    const QTreeWidgetItem *it = m_tree->currentItem();
    return it && it->data(0, kLayerIndexRole).isValid() ? m_layers.value(it->data(0, kLayerIndexRole).toInt()) : nullptr;
}

QVariantMap PasteSpecialDialog::templateValues() const
{
    const QTreeWidgetItem *it = m_tree->currentItem();
    return it ? it->data(0, kValuesRole).toMap() : QVariantMap();
}

bool PasteSpecialDialog::keepAttributes() const { return m_keep->isChecked(); }

} // namespace cartova
