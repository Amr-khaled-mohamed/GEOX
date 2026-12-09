#include "ui/panes/AttributesPane.h"

#include "data/AttributeSource.h"
#include "data/Subtypes.h"
#include "data/VectorLayer.h"
#include "edit/Validator.h"

#include <QMessageBox>
#include "map/MapDocument.h"
#include "ui/Theme.h"

#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QSet>
#include <QSplitter>
#include <QStackedWidget>
#include "ui/EmptyState.h"
#include <QTableWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace cartova {

namespace {
constexpr int kFidRole = Qt::UserRole + 1;
constexpr int kLayerRole = Qt::UserRole + 2;
constexpr int kFieldRole = Qt::UserRole + 3;
constexpr int kCodesRole = Qt::UserRole + 4; // combo: codes in item data
} // namespace

AttributesPane::AttributesPane(MapDocument *doc, QWidget *parent) : QWidget(parent), m_doc(doc)
{
    setObjectName("PaneBody");
    setAttribute(Qt::WA_StyledBackground);
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(8, 6, 8, 6);
    auto *split = new QSplitter(Qt::Vertical, this);
    m_features = new QTreeWidget(split);
    m_features->setHeaderHidden(true);
    m_fields = new QTableWidget(0, 2, split);
    m_fields->setHorizontalHeaderLabels({tr("Field"), tr("Value")});
    m_fields->horizontalHeader()->setStretchLastSection(true);
    m_fields->verticalHeader()->hide();
    m_fields->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed |
                              QAbstractItemView::AnyKeyPressed);
    split->setStretchFactor(1, 3);
    // Nothing selected: an empty state instead of an empty table.
    m_body = new QStackedWidget(this);
    m_body->addWidget(split);
    m_empty = new EmptyState(QStringLiteral("illus-select.svg"), tr("Nothing selected yet."),
                             tr("Select features on the map (or in the attribute table) to see and edit their attributes here."), m_body);
    m_empty->setIllustrationWidth(170);
    m_body->addWidget(m_empty);
    v->addWidget(m_body, 1);
    m_info = new QLabel(this);
    m_info->setObjectName("PaneHint");
    m_info->setWordWrap(true);
    v->addWidget(m_info);
    auto *row = new QHBoxLayout;
    m_autoApply = new QCheckBox(tr("Auto Apply"), this);
    m_apply = new QPushButton(tr("Apply"), this);
    m_apply->setEnabled(false);
    row->addWidget(m_autoApply);
    row->addStretch();
    row->addWidget(m_apply);
    v->addLayout(row);

    connect(m_features, &QTreeWidget::currentItemChanged, this, [this] { showFeature(); });
    m_features->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_features, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        QTreeWidgetItem *it = m_features->itemAt(pos);
        if (!it || !it->data(0, kFidRole).isValid())
            return;
        auto *raw = static_cast<VectorLayer *>(it->data(0, kLayerRole).value<void *>());
        for (const MapLayerPtr &l : m_doc->layers())
            if (l.get() == raw)
                Q_EMIT featureMenuRequested(m_features->viewport()->mapToGlobal(pos), std::dynamic_pointer_cast<VectorLayer>(l),
                                            it->data(0, kFidRole).toLongLong());
    });
    connect(m_features, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *it) {
        if (auto l = m_layer.lock(); l && it->data(0, kFidRole).isValid())
            Q_EMIT flashRequested(l, it->data(0, kFidRole).toLongLong());
    });
    connect(m_fields, &QTableWidget::itemChanged, this, [this] {
        if (m_loading)
            return;
        m_apply->setEnabled(true);
        if (m_autoApply->isChecked())
            apply();
    });
    connect(m_apply, &QPushButton::clicked, this, &AttributesPane::apply);
    connect(doc, &MapDocument::selectionChanged, this, &AttributesPane::refresh);
    connect(doc, &MapDocument::layersChanged, this, &AttributesPane::refresh);
    refresh();
}

void AttributesPane::refresh()
{
    const qint64 keepFid = m_fid;
    m_features->clear();
    QTreeWidgetItem *keep = nullptr;
    int total = 0;
    for (const MapLayerPtr &l : m_doc->layers()) {
        auto vl = std::dynamic_pointer_cast<VectorLayer>(l);
        if (!vl || vl->selectedCount() == 0)
            continue;
        auto *top = new QTreeWidgetItem(m_features, {QStringLiteral("%1 (%2)").arg(vl->name).arg(vl->selectedCount())});
        top->setIcon(0, Theme::icon("layers"));
        top->setData(0, kLayerRole, QVariant::fromValue<void *>(vl.get()));
        top->setToolTip(0, tr("Select this row to edit all %1 selected features of %2 at once").arg(vl->selectedCount()).arg(vl->name));
        for (int i : vl->selectedIndexes()) {
            if (++total > 2000)
                break; // Pro also lists a bounded number
            auto *it = new QTreeWidgetItem(top, {QString::number(vl->objectId(i))});
            it->setData(0, kFidRole, vl->fid(i));
            it->setData(0, kLayerRole, QVariant::fromValue<void *>(vl.get()));
            if (vl->fid(i) == keepFid)
                keep = it;
        }
    }
    m_features->expandAll();
    m_body->setCurrentWidget(m_features->topLevelItemCount() ? static_cast<QWidget *>(m_features->parentWidget()) : m_empty);
    m_info->setVisible(m_features->topLevelItemCount() > 0);
    if (!keep && m_features->topLevelItemCount() > 0 && m_features->topLevelItem(0)->childCount() > 0)
        keep = m_features->topLevelItem(0)->child(0);
    if (keep)
        m_features->setCurrentItem(keep);
    else
        showFeature();
}

void AttributesPane::showFeature()
{
    m_loading = true;
    m_fields->setRowCount(0);
    m_apply->setEnabled(false);
    m_original.clear();
    m_rowsByFid.clear();
    m_multi.clear();
    m_fid = -1;
    m_layer.reset();
    QTreeWidgetItem *it = m_features->currentItem();
    const bool layerRow = it && !it->data(0, kFidRole).isValid() && it->data(0, kLayerRole).isValid();
    if (!it || (!it->data(0, kFidRole).isValid() && !layerRow)) {
        m_info->setText(m_features->topLevelItemCount() ? tr("Pick a feature in the list.")
                                                         : tr("Select features on the map to see and edit their attributes."));
        m_loading = false;
        return;
    }
    void *raw = it->data(0, kLayerRole).value<void *>();
    std::shared_ptr<VectorLayer> layer;
    for (const MapLayerPtr &l : m_doc->layers())
        if (l.get() == raw)
            layer = std::static_pointer_cast<VectorLayer>(l);
    if (!layer) {
        m_loading = false;
        return;
    }
    m_layer = layer;
    QString err;
    auto src = AttributeSource::open(layer->source, layer->subLayer, &err);
    if (!src) {
        m_info->setText(err);
        m_loading = false;
        return;
    }
    const auto &flds = src->fields();
    // Values of one feature: stored values with unsaved (undoable) edits over them.
    auto valuesOf = [&](qint64 fid) {
        QVariantList v = fid >= 0 ? src->row(fid) : QVariantList();
        const int idx = layer->indexOfFid(fid);
        const QVariantMap p = idx >= 0 ? layer->pendingAttributes(idx) : QVariantMap();
        while (v.size() < flds.size())
            v << QVariant();
        for (int r = 0; r < flds.size(); ++r) {
            if (p.contains(flds[r].name))
                v[r] = p.value(flds[r].name);
            if (const QVariant c = idx >= 0 ? layer->computedValue(idx, flds[r].name) : QVariant(); c.isValid())
                v[r] = c; // ObjectID / Shape_Length / Shape_Area, computed like Pro
        }
        return v;
    };
    QVariantList values;
    QSet<int> varies; // multi mode: fields whose values differ between the features
    QVariantMap pending;
    if (layerRow) {
        for (int i : layer->selectedIndexes())
            m_multi << layer->fid(i);
        for (int k = 0; k < m_multi.size(); ++k) {
            const QVariantList v = valuesOf(m_multi[k]);
            QVariantMap m;
            for (int r = 0; r < flds.size(); ++r)
                m.insert(flds[r].name, v.value(r));
            m_rowsByFid.insert(m_multi[k], m);
            if (k == 0) {
                values = v;
                continue;
            }
            for (int r = 0; r < flds.size(); ++r)
                if (!varies.contains(r) && (v.value(r).isNull() != values.value(r).isNull() ||
                                            v.value(r).toString() != values.value(r).toString()))
                    varies.insert(r);
        }
        for (int r : std::as_const(varies))
            values[r] = QVariant();
    } else {
        m_fid = it->data(0, kFidRole).toLongLong();
        values = valuesOf(m_fid);
        const int fi = layer->indexOfFid(m_fid);
        pending = fi >= 0 ? layer->pendingAttributes(fi) : QVariantMap();
    }
    const SubtypeInfo st = readSubtypes(layer->catalogSource(), layer->catalogLayer());
    const auto &fields = src->fields();
    QVariant subtypeCode;
    if (st.isValid())
        for (int r = 0; r < fields.size(); ++r)
            if (fields[r].name.compare(st.field, Qt::CaseInsensitive) == 0)
                subtypeCode = values.value(r);
    m_fields->setRowCount(fields.size());
    static const QStringList readOnly{"objectid", "shape_length", "shape_area", "globalid", "created_user", "created_date",
                                      "last_edited_user", "last_edited_date", "cartova_rev", "created_by", "created_at",
                                      "modified_by", "modified_at", "gid"};
    for (int r = 0; r < fields.size(); ++r) {
        const FieldInfo &f = fields[r];
        const QVariant val = values.value(r);
        m_original.insert(f.name, val);
        auto *name = new QTableWidgetItem(f.displayName());
        name->setFlags(Qt::ItemIsEnabled);
        name->setToolTip(QStringLiteral("%1 · %2%3").arg(f.name, f.typeName, f.domain.isEmpty() ? QString() : QStringLiteral(" · ") + f.domain));
        m_fields->setItem(r, 0, name);
        const bool locked = readOnly.contains(f.name.toLower());
        // Drop-down for the subtype field and coded-value domains (descriptions shown, codes stored).
        QVector<QPair<QString, QString>> codes;
        if (st.isValid() && f.name.compare(st.field, Qt::CaseInsensitive) == 0) {
            for (auto c = st.names.cbegin(); c != st.names.cend(); ++c)
                codes.append({QString::number(c.key()), c.value()});
        } else if (const QString dn = effectiveDomain(st, subtypeCode, f); !dn.isEmpty()) {
            const DomainInfo d = src->domain(dn); // subtype-specific domain when the subtype assigns one
            if (d.type.contains(QLatin1String("Coded"), Qt::CaseInsensitive))
                codes = d.codes;
        }
        if (!codes.isEmpty() && !locked) {
            auto *combo = new QComboBox(m_fields);
            combo->addItem(tr("<Null>"), QVariant());
            int cur = 0;
            for (const auto &c : std::as_const(codes)) {
                combo->addItem(c.second, c.first);
                if (!val.isNull() && val.toString() == c.first)
                    cur = combo->count() - 1;
            }
            combo->setCurrentIndex(varies.contains(r) ? -1 : cur);
            if (varies.contains(r))
                combo->setPlaceholderText(tr("<different values>"));
            combo->setProperty("field", f.name);
            m_fields->setCellWidget(r, 1, combo);
            auto *holder = new QTableWidgetItem;
            holder->setData(kFieldRole, f.name);
            holder->setData(kCodesRole, true);
            m_fields->setItem(r, 1, holder);
            connect(combo, &QComboBox::currentIndexChanged, this, [this] {
                m_apply->setEnabled(true);
                if (m_autoApply->isChecked())
                    apply();
            });
            continue;
        }
        QString shown = val.isNull() ? QString() : val.toString();
        for (const auto &c : std::as_const(codes))
            if (c.first == shown)
                shown = c.second;
        auto *value = new QTableWidgetItem(val.isNull() ? QString() : shown);
        value->setData(kFieldRole, f.name);
        if (varies.contains(r)) {
            value->setToolTip(tr("Different values in the selected features; type a value to set it on all of them."));
            value->setForeground(Theme::tokens().textMuted);
            value->setData(Qt::UserRole + 9, true); // "varies" marker
        } else if (val.isNull()) {
            value->setToolTip(tr("<Null>"));
        }
        if (locked)
            value->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        m_fields->setItem(r, 1, value);
    }
    m_fields->resizeColumnToContents(0);
    if (layerRow) {
        m_info->setText(tr("%1 · %2 selected features: a value you set goes to all of them (fields left blank with "
                           "different values are not changed)").arg(layer->name).arg(m_multi.size()));
        m_fields->resizeColumnToContents(0);
        m_loading = false;
        return;
    }
    m_info->setText(m_fid < 0 ? tr("%1 · new feature (not saved yet)").arg(layer->name)
                              : pending.isEmpty() ? tr("%1 · ObjectID %2").arg(layer->name).arg(m_fid)
                                                  : tr("%1 · ObjectID %2 · unsaved changes (Save to write, Ctrl+Z to undo)")
                                                        .arg(layer->name).arg(m_fid));
    m_loading = false;
}

void AttributesPane::apply()
{
    auto layer = m_layer.lock();
    if (!layer || (m_fid < 0 && m_multi.isEmpty()))
        return;
    QVariantMap changed;
    for (int r = 0; r < m_fields->rowCount(); ++r) {
        QTableWidgetItem *it = m_fields->item(r, 1);
        if (!it)
            continue;
        const QString field = it->data(kFieldRole).toString();
        QVariant now;
        if (auto *combo = qobject_cast<QComboBox *>(m_fields->cellWidget(r, 1))) {
            if (combo->currentIndex() < 0)
                continue; // multi mode: "different values" left as they are
            now = combo->currentData();
        } else if (it->flags() & Qt::ItemIsEditable) {
            if (it->data(Qt::UserRole + 9).toBool() && it->text().isEmpty())
                continue; // multi mode: blank "different values" cell = unchanged
            now = it->text().isEmpty() ? QVariant() : QVariant(it->text());
        } else {
            continue;
        }
        const QVariant was = m_original.value(field);
        if ((now.isNull() && was.isNull()) || (!now.isNull() && !was.isNull() && now.toString() == was.toString()))
            continue;
        changed.insert(field, now);
    }
    if (changed.isEmpty()) {
        m_apply->setEnabled(false);
        return;
    }
    // Validate before accepting (type, length, NULL, coded / range domains) — CR2 §7.
    QString err;
    if (!m_multi.isEmpty()) {
        // Every selected feature, each validated with its own subtype.
        auto src = AttributeSource::open(layer->source, layer->subLayer, &err);
        if (!src)
            return;
        const SubtypeInfo st = readSubtypes(layer->catalogSource(), layer->catalogLayer());
        QHash<qint64, QVariantMap> edits;
        QStringList problems;
        for (qint64 fid : std::as_const(m_multi)) {
            for (const QString &p : validateRow(*src, st, m_rowsByFid.value(fid), changed))
                if (problems.size() < 20)
                    problems << tr("ObjectID %1: %2").arg(fid).arg(p);
            edits.insert(fid, changed);
        }
        if (!problems.isEmpty()) {
            m_info->setText(QStringLiteral("⚠ ") + problems.first());
            QMessageBox::warning(this, tr("Invalid value"), problems.join(QLatin1Char('\n')));
            return;
        }
        m_apply->setEnabled(false);
        Q_EMIT applyManyRequested(layer, edits);
        return;
    }
    if (auto src = AttributeSource::open(layer->source, layer->subLayer, &err)) {
        const QStringList problems =
            validateRow(*src, readSubtypes(layer->catalogSource(), layer->catalogLayer()), m_original, changed);
        if (!problems.isEmpty()) {
            m_info->setText(QStringLiteral("⚠ ") + problems.join(QStringLiteral("\n⚠ ")));
            QMessageBox::warning(this, tr("Invalid value"), problems.join(QLatin1Char('\n')));
            return; // nothing accepted; the user corrects the value
        }
    }
    m_apply->setEnabled(false);
    Q_EMIT applyRequested(layer, m_fid, changed);
}

} // namespace cartova
