#include "ui/dialogs/SelectByAttributesDialog.h"

#include "data/AttributeSource.h"
#include "data/VectorLayer.h"
#include "map/MapDocument.h"
#include "ui/Theme.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QVBoxLayout>

namespace cartova {

namespace {
std::shared_ptr<VectorLayer> vectorAt(MapDocument *doc, int i)
{
    return std::dynamic_pointer_cast<VectorLayer>(doc->at(i));
}
} // namespace

SelectByAttributesDialog::SelectByAttributesDialog(MapDocument *doc, int layerIndex, QWidget *parent)
    : QDialog(parent), m_doc(doc)
{
    setWindowTitle(tr("Select By Attributes"));
    resize(640, 520);
    auto *v = new QVBoxLayout(this);

    auto *form = new QFormLayout;
    m_layer = new QComboBox(this);
    for (int i = 0; i < doc->count(); ++i)
        if (auto vl = vectorAt(doc, i))
            m_layer->addItem(Theme::icon("layers"), vl->name, i);
    form->addRow(tr("Input Rows"), m_layer);
    m_mode = new QComboBox(this);
    m_mode->addItem(tr("New selection"), int(VectorLayer::SelectionMode::New));
    m_mode->addItem(tr("Add to current selection"), int(VectorLayer::SelectionMode::Add));
    m_mode->addItem(tr("Remove from current selection"), int(VectorLayer::SelectionMode::Remove));
    m_mode->addItem(tr("Select subset from current selection"), int(VectorLayer::SelectionMode::Intersect));
    form->addRow(tr("Selection Type"), m_mode);
    v->addLayout(form);

    auto *grid = new QGridLayout;
    grid->addWidget(new QLabel(tr("Fields (double-click to insert)"), this), 0, 0);
    grid->addWidget(new QLabel(tr("Values (double-click to insert)"), this), 0, 1);
    m_fields = new QListWidget(this);
    m_values = new QListWidget(this);
    grid->addWidget(m_fields, 1, 0);
    grid->addWidget(m_values, 1, 1);
    v->addLayout(grid, 1);

    auto *ops = new QHBoxLayout;
    for (const char *op : {"=", "<>", ">", ">=", "<", "<=", "LIKE", "IN", "IS NULL", "IS NOT NULL", "AND", "OR",
                           "NOT", "(", ")", "%"}) {
        auto *b = new QPushButton(QString::fromLatin1(op), this);
        b->setAutoDefault(false);
        b->setMaximumWidth(78);
        connect(b, &QPushButton::clicked, this, [this, op] { insertText(QStringLiteral(" %1 ").arg(QLatin1String(op))); });
        ops->addWidget(b);
    }
    v->addLayout(ops);

    v->addWidget(new QLabel(tr("WHERE clause (OGR SQL)"), this));
    m_where = new QPlainTextEdit(this);
    m_where->setPlaceholderText(QStringLiteral("\"ROAD_CLASS\" = 'Primary' AND \"LANES\" >= 2"));
    m_where->setMaximumHeight(90);
    v->addWidget(m_where);

    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    v->addWidget(m_status);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Apply | QDialogButtonBox::Cancel, this);
    auto *verify = buttons->addButton(tr("Verify"), QDialogButtonBox::ActionRole);
    auto *clear = buttons->addButton(tr("Clear"), QDialogButtonBox::ResetRole);
    v->addWidget(buttons);

    connect(m_layer, &QComboBox::currentIndexChanged, this, &SelectByAttributesDialog::layerChanged);
    connect(m_fields, &QListWidget::currentRowChanged, this, &SelectByAttributesDialog::fieldChanged);
    connect(m_fields, &QListWidget::itemDoubleClicked, this,
            [this](QListWidgetItem *it) { insertText(QStringLiteral("\"%1\"").arg(it->data(Qt::UserRole).toString())); });
    connect(m_values, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *it) {
        insertText(it->data(Qt::UserRole + 1).toBool() ? it->data(Qt::UserRole).toString()
                                                       : QStringLiteral("'%1'").arg(it->data(Qt::UserRole).toString().replace('\'', "''")));
    });
    connect(verify, &QPushButton::clicked, this, [this] {
        auto vl = vectorAt(m_doc, m_layer->currentData().toInt());
        QString err;
        auto src = vl ? AttributeSource::open(vl->source, vl->subLayer, &err) : nullptr;
        if (!src) {
            m_status->setText(err);
            return;
        }
        const QVector<qint64> fids = src->query(m_where->toPlainText(), &err);
        m_status->setText(err.isEmpty() ? tr("✔ The expression is valid: %L1 record(s) match.").arg(fids.size())
                                        : QStringLiteral("✖ ") + err);
    });
    connect(clear, &QPushButton::clicked, m_where, &QPlainTextEdit::clear);
    connect(buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked, this, [this] { apply(false); });
    connect(buttons, &QDialogButtonBox::accepted, this, [this] { apply(true); });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    const int pick = m_layer->findData(layerIndex);
    m_layer->setCurrentIndex(pick >= 0 ? pick : 0);
    layerChanged();
}

void SelectByAttributesDialog::layerChanged()
{
    m_fields->clear();
    m_values->clear();
    auto vl = vectorAt(m_doc, m_layer->currentData().toInt());
    if (!vl)
        return;
    QString err;
    auto src = AttributeSource::open(vl->source, vl->subLayer, &err);
    if (!src) {
        m_status->setText(err);
        return;
    }
    for (const FieldInfo &f : src->fields()) {
        auto *it = new QListWidgetItem(QStringLiteral("%1   (%2)").arg(f.displayName(), f.typeName), m_fields);
        it->setData(Qt::UserRole, f.name);
        it->setData(Qt::UserRole + 1, f.numeric);
    }
}

void SelectByAttributesDialog::fieldChanged()
{
    m_values->clear();
    QListWidgetItem *fi = m_fields->currentItem();
    auto vl = vectorAt(m_doc, m_layer->currentData().toInt());
    if (!fi || !vl)
        return;
    QString err;
    auto src = AttributeSource::open(vl->source, vl->subLayer, &err);
    if (!src)
        return;
    const QString field = fi->data(Qt::UserRole).toString();
    const bool numeric = fi->data(Qt::UserRole + 1).toBool();
    QString domain;
    for (const FieldInfo &f : src->fields())
        if (f.name == field)
            domain = f.domain;
    for (const QString &val : src->distinctValues(field)) {
        const QString shown = domain.isEmpty() ? val : QStringLiteral("%1 — %2").arg(val, src->describe(domain, val));
        auto *it = new QListWidgetItem(shown, m_values);
        it->setData(Qt::UserRole, val);
        it->setData(Qt::UserRole + 1, numeric);
    }
}

void SelectByAttributesDialog::insertText(const QString &text)
{
    m_where->insertPlainText(text);
    m_where->setFocus();
}

bool SelectByAttributesDialog::apply(bool close)
{
    auto vl = vectorAt(m_doc, m_layer->currentData().toInt());
    if (!vl)
        return false;
    QString err;
    auto src = AttributeSource::open(vl->source, vl->subLayer, &err);
    if (!src) {
        m_status->setText(err);
        return false;
    }
    const QVector<qint64> fids = src->query(m_where->toPlainText(), &err);
    if (!err.isEmpty()) {
        m_status->setText(QStringLiteral("✖ ") + err);
        return false;
    }
    QVector<int> idx;
    idx.reserve(fids.size());
    for (qint64 f : fids) {
        const int i = vl->indexOfFid(f);
        if (i >= 0)
            idx.append(i);
    }
    vl->select(idx, static_cast<VectorLayer::SelectionMode>(m_mode->currentData().toInt()));
    m_doc->notifySelectionChanged(vl.get());
    m_status->setText(tr("%L1 feature(s) selected in %2.").arg(vl->selectedCount()).arg(vl->name));
    if (close)
        accept();
    return true;
}

} // namespace cartova
