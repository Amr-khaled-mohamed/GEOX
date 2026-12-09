#include "ui/panes/ClipToolPane.h"

#include "data/VectorLayer.h"
#include "map/MapDocument.h"
#include "ui/Theme.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QRadioButton>
#include <QTabWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace cartova {

namespace {
// Pro-like method icons: the target (outlined square) and the clip area (green square); the
// part each method keeps is filled.
QIcon methodIcon(int m)
{
    QPixmap pm(28, 28);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF target(3, 3, 18, 18), clip(9, 9, 16, 16);
    const QColor green(112, 168, 0), fill(160, 210, 140);
    QPainterPath t, c;
    t.addRect(target);
    c.addRect(clip);
    p.setPen(Qt::NoPen);
    p.setBrush(fill);
    switch (m) {
    case 0: p.drawPath(t.subtracted(c)); break;  // Discard: the remainder
    case 1: p.drawPath(t.intersected(c)); break; // Preserve: the inside part
    case 2: p.drawPath(t.intersected(c)); break; // Contain
    default: p.drawPath(t); break;               // Split: both
    }
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(QColor(90, 90, 90), 1.2));
    p.drawRect(target);
    p.setPen(QPen(green, 1.6));
    p.drawRect(clip);
    if (m == 3) {
        p.setPen(QPen(QColor(60, 60, 60), 1.2, Qt::DashLine));
        p.drawPath(t.intersected(c));
    }
    return QIcon(pm);
}

const QColor kInput(255, 140, 0);   // Pro: input features, orange hatch
const QColor kTarget(0, 200, 90);   // Pro: target features, green hatch
const QColor kTargetEdge(0, 190, 170);
} // namespace

QString ClipToolPane::key(const QString &layerName, qint64 fid, int index)
{
    return fid >= 0 ? QStringLiteral("%1#%2").arg(layerName).arg(fid) : QStringLiteral("%1#i%2").arg(layerName).arg(index);
}

ClipToolPane::ClipToolPane(MapDocument *doc, EditSession *edit, QWidget *parent) : QWidget(parent), m_doc(doc), m_edit(edit)
{
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(6);
    m_info = new QLabel(this);
    m_info->setWordWrap(true);
    m_info->setObjectName("InfoBar");
    m_info->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);
    m_info->setMinimumHeight(m_info->fontMetrics().height() * 2 + 12);
    m_info->setStyleSheet("QLabel#InfoBar{background:#dbeafe;color:#1e3a5f;padding:6px;border-radius:2px}");
    v->addWidget(m_info);

    m_tabs = new QTabWidget(this);
    auto makeTree = [this] {
        auto *t = new QTreeWidget(this);
        t->setHeaderHidden(true);
        t->setIndentation(14);
        // Right-click a feature: Flash, Zoom To, Pan To, Only Select This, Unselect (Pro).
        t->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(t, &QTreeWidget::customContextMenuRequested, this, [this, t](const QPoint &pos) {
            QTreeWidgetItem *it = t->itemAt(pos);
            if (!it || !it->data(0, Qt::UserRole + 1).isValid())
                return;
            auto *raw = static_cast<VectorLayer *>(it->data(0, Qt::UserRole + 2).value<void *>());
            for (const MapLayerPtr &l : m_doc->layers())
                if (l.get() == raw)
                    Q_EMIT featureMenuRequested(t->viewport()->mapToGlobal(pos), std::dynamic_pointer_cast<VectorLayer>(l),
                                                it->data(0, Qt::UserRole + 1).toLongLong());
        });
        return t;
    };
    m_input = makeTree();
    m_target = makeTree();
    m_tabs->addTab(m_input, tr("Input Features"));
    m_tabs->addTab(m_target, tr("Target Features"));
    m_tabs->setTabToolTip(0, tr("Select the feature(s) to clip with on the map (hatched orange)"));
    m_tabs->setTabToolTip(1, tr("Select the feature(s) to clip on the map (hatched green)"));
    m_tabs->setMinimumHeight(160);
    v->addWidget(m_tabs, 1);

    auto *bufRow = new QHBoxLayout;
    bufRow->addWidget(new QLabel(tr("Buffer Distance:"), this));
    bufRow->addStretch(1);
    m_buffer = new QDoubleSpinBox(this);
    m_buffer->setRange(0, 1e9);
    m_buffer->setDecimals(3);
    m_buffer->setMinimumWidth(90);
    m_unit = new QComboBox(this);
    m_unit->addItems({tr("m"), tr("ft"), tr("km"), tr("map units")});
    bufRow->addWidget(m_buffer);
    bufRow->addWidget(m_unit);
    v->addLayout(bufRow);

    v->addWidget(new QLabel(tr("When clipping features"), this));
    m_methods = new QButtonGroup(this);
    const QList<QPair<QString, QString>> methods{{tr("Discard (Remainder)"), tr("Discard the area that intersects")},
                                                 {tr("Preserve"), tr("Preserve the area that intersects")},
                                                 {tr("Contain"), tr("Delete all features outside the clip area")},
                                                 {tr("Split"), tr("Preserve both areas")}};
    for (int i = 0; i < methods.size(); ++i) {
        auto *row = new QHBoxLayout;
        auto *rb = new QRadioButton(this);
        m_methods->addButton(rb, i);
        auto *icon = new QLabel(this);
        icon->setPixmap(methodIcon(i).pixmap(28, 28));
        auto *text = new QLabel(QStringLiteral("<b>%1</b><br><span style='color:gray'>%2</span>").arg(methods[i].first, methods[i].second), this);
        text->setBuddy(rb);
        row->addWidget(rb);
        row->addWidget(icon);
        row->addWidget(text, 1);
        v->addLayout(row);
    }
    m_methods->button(0)->setChecked(true);
    v->addStretch(0);

    auto *bottom = new QHBoxLayout;
    m_all = new QCheckBox(tr("Clip all editable features"), this);
    m_all->setChecked(false); // Pro: off, so input and target features are picked
    m_clip = new QPushButton(tr("Clip"), this);
    bottom->addWidget(m_all);
    bottom->addStretch(1);
    bottom->addWidget(m_clip);
    v->addLayout(bottom);

    connect(m_buffer, &QDoubleSpinBox::valueChanged, this, &ClipToolPane::refresh);
    connect(m_unit, &QComboBox::currentIndexChanged, this, &ClipToolPane::refresh);
    connect(m_methods, &QButtonGroup::idClicked, this, &ClipToolPane::refresh);
    connect(m_all, &QCheckBox::toggled, this, &ClipToolPane::refresh);
    connect(m_clip, &QPushButton::clicked, this, &ClipToolPane::clipRequested);
    connect(m_tabs, &QTabWidget::currentChanged, this, [this](int t) {
        showTabSelection(t);
        refresh();
    });
    connect(doc, &MapDocument::selectionChanged, this, [this] {
        if (!isVisible() || m_selecting)
            return;
        captureSelection();
        refresh();
    });
    refresh();
}

void ClipToolPane::reset()
{
    m_inputKeys.clear();
    m_targetKeys.clear();
    m_tabs->setCurrentIndex(0);
    captureSelection(); // what is selected now is the input (Pro: select the clip feature first)
    refresh();
}

double ClipToolPane::bufferMapUnits() const
{
    const double d = m_buffer->value();
    switch (m_unit->currentIndex()) {
    case 0: return d * m_unitsPerMeter;
    case 1: return d * 0.3048 * m_unitsPerMeter;
    case 2: return d * 1000 * m_unitsPerMeter;
    default: return d;
    }
}

int ClipToolPane::method() const { return std::max(0, m_methods->checkedId()); }
bool ClipToolPane::clipAll() const { return m_all->isChecked(); }

QStringList ClipToolPane::selectionKeys() const
{
    QStringList keys;
    for (const MapLayerPtr &l : m_doc->layers())
        if (auto vl = std::dynamic_pointer_cast<VectorLayer>(l); vl && vl->drawn())
            for (int i : vl->selectedIndexes())
                keys << key(vl->name, vl->fid(i), i);
    return keys;
}

void ClipToolPane::captureSelection()
{
    if (m_all->isChecked())
        return;
    const QStringList keys = selectionKeys();
    if (m_tabs->currentIndex() == 0) {
        m_inputKeys = keys;
        for (const QString &k : keys)
            m_targetKeys.removeAll(k);
    } else {
        m_targetKeys.clear();
        for (const QString &k : keys)
            if (!m_inputKeys.contains(k)) // an input is never its own target
                m_targetKeys << k;
    }
}

// Switching tabs selects that tab's features on the map, so Shift+click adds to them.
void ClipToolPane::showTabSelection(int tab)
{
    if (m_all->isChecked())
        return;
    m_selecting = true;
    for (const MapLayerPtr &l : m_doc->layers())
        if (auto vl = std::dynamic_pointer_cast<VectorLayer>(l); vl && vl->selectedCount())
            vl->clearSelection();
    QHash<VectorLayer *, QVector<int>> sel;
    QHash<VectorLayer *, std::shared_ptr<VectorLayer>> keep;
    for (const EditSession::FeatureRef &r : resolve(tab == 0 ? m_inputKeys : m_targetKeys)) {
        sel[r.layer.get()] << r.index;
        keep[r.layer.get()] = r.layer;
    }
    for (auto it = sel.cbegin(); it != sel.cend(); ++it)
        keep[it.key()]->select(it.value(), VectorLayer::SelectionMode::New);
    m_doc->notifySelectionChanged(nullptr);
    m_selecting = false;
}

QVector<EditSession::FeatureRef> ClipToolPane::resolve(const QStringList &keys) const
{
    QVector<EditSession::FeatureRef> out;
    for (const QString &k : keys) {
        const int hash = int(k.lastIndexOf(QLatin1Char('#')));
        const QString name = k.left(hash), id = k.mid(hash + 1);
        for (const MapLayerPtr &l : m_doc->layers()) {
            auto vl = std::dynamic_pointer_cast<VectorLayer>(l);
            if (!vl || vl->name != name)
                continue;
            const int i = id.startsWith(QLatin1Char('i')) ? id.mid(1).toInt() : vl->indexOfFid(id.toLongLong());
            if (i >= 0 && i < vl->featureCount() && !vl->isDeleted(i))
                out.append({vl, i});
            break;
        }
    }
    return out;
}

QVector<EditSession::FeatureRef> ClipToolPane::inputs() const { return m_all->isChecked() ? QVector<EditSession::FeatureRef>() : resolve(m_inputKeys); }

QVector<EditSession::FeatureRef> ClipToolPane::targets() const
{
    if (m_all->isChecked())
        return m_edit->clipCandidates(bufferMapUnits(), EditSession::ClipMethod(method()));
    return resolve(m_targetKeys);
}

QStringList ClipToolPane::targetLayerNames() const
{
    QStringList names;
    for (const EditSession::FeatureRef &t : targets())
        if (!names.contains(t.layer->name))
            names << t.layer->name;
    return names;
}

void ClipToolPane::fillTree(QTreeWidget *tree, const QVector<EditSession::FeatureRef> &refs)
{
    tree->clear();
    QHash<VectorLayer *, QTreeWidgetItem *> tops;
    for (const EditSession::FeatureRef &r : refs) {
        QTreeWidgetItem *&top = tops[r.layer.get()];
        if (!top) {
            top = new QTreeWidgetItem(tree, {r.layer->name});
            top->setExpanded(true);
        }
        const qint64 fid = r.layer->fid(r.index);
        auto *it = new QTreeWidgetItem(top, {fid >= 0 ? QString::number(fid) : tr("(new)")});
        it->setData(0, Qt::UserRole + 1, fid);
        it->setData(0, Qt::UserRole + 2, QVariant::fromValue<void *>(r.layer.get()));
    }
}

void ClipToolPane::refresh()
{
    m_tabs->setVisible(!m_all->isChecked());
    const QVector<EditSession::FeatureRef> in = m_all->isChecked() ? QVector<EditSession::FeatureRef>() : resolve(m_inputKeys);
    QString err;
    m_area = (m_all->isChecked() || !in.isEmpty()) ? m_edit->clipArea(bufferMapUnits(), &err, in) : QVector<QVector<QPointF>>();
    const QVector<EditSession::FeatureRef> tg = m_area.isEmpty() ? QVector<EditSession::FeatureRef>() : targets();
    fillTree(m_input, in);
    fillTree(m_target, tg);
    const bool all = m_all->isChecked();
    if (!all && in.isEmpty())
        m_info->setText(tr("ⓘ  Make a selection. With Input Features open, select the feature(s) to clip with on the map."));
    else if (m_area.isEmpty())
        m_info->setText(QStringLiteral("ⓘ  ") + (err.isEmpty() ? tr("Make a selection.") : err));
    else if (tg.isEmpty())
        m_info->setText(all ? tr("ⓘ  No visible editable feature touches the clip area.")
                            : tr("ⓘ  Open Target Features and select the feature(s) to clip on the map."));
    else
        m_info->setText(tr("ⓘ  %n input feature(s), ", nullptr, all ? 0 : int(in.size())) +
                        tr("%n target feature(s). Click Clip.", nullptr, int(tg.size())));
    m_clip->setEnabled(!m_area.isEmpty() && !tg.isEmpty());
    Q_EMIT previewChanged();
}

void ClipToolPane::paintOverlay(QPainter &p, const QTransform &w2s) const
{
    p.save();
    p.resetTransform();
    p.setRenderHint(QPainter::Antialiasing);
    auto draw = [&](const QVector<EditSession::FeatureRef> &refs, const QColor &hatch, const QPen &edge) {
        for (const EditSession::FeatureRef &r : refs) {
            QPainterPath path;
            path.setFillRule(Qt::OddEvenFill);
            for (const auto &part : r.layer->parts(r.index))
                path.addPolygon(QPolygonF(part));
            const QPainterPath sp = w2s.map(path);
            if (r.layer->isPolygon(r.index)) {
                // Pro-style hatch: thick diagonal lines every 9 px, clipped to the feature.
                p.save();
                p.setClipPath(sp);
                p.setPen(QPen(hatch, 2.0));
                const QRectF bb = sp.boundingRect();
                for (double x = bb.left() - bb.height(); x < bb.right(); x += 9)
                    p.drawLine(QPointF(x, bb.bottom()), QPointF(x + bb.height(), bb.top()));
                p.restore();
                p.setBrush(Qt::NoBrush);
                p.setPen(edge);
                p.drawPath(sp);
            } else {
                p.setBrush(Qt::NoBrush);
                p.setPen(QPen(hatch, 4, Qt::SolidLine, Qt::RoundCap));
                p.drawPath(sp);
            }
        }
    };
    if (!m_all->isChecked()) {
        draw(resolve(m_targetKeys), kTarget, QPen(kTargetEdge, 2, Qt::DashLine));
        draw(resolve(m_inputKeys), kInput, QPen(QColor(40, 40, 40), 1.5, Qt::DashLine));
    }
    if (!m_area.isEmpty() && (bufferMapUnits() > 0 || m_all->isChecked())) {
        QPainterPath path;
        path.setFillRule(Qt::OddEvenFill);
        for (const auto &r : m_area)
            path.addPolygon(QPolygonF(r));
        p.setBrush(m_all->isChecked() ? QBrush(QColor(255, 140, 0, 40)) : QBrush(Qt::NoBrush));
        p.setPen(QPen(kInput, 2, Qt::DashLine));
        p.drawPath(w2s.map(path));
    }
    p.restore();
}

} // namespace cartova
