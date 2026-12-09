#include "ui/dialogs/DataDesignDialog.h"

#include "data/AttributeSource.h"

#include <QDialogButtonBox>
#include <QHeaderView>
#include <QLabel>
#include <QListWidget>
#include <QSplitter>
#include <QTabWidget>
#include <QTableWidget>
#include <QVBoxLayout>

namespace cartova {

namespace {
QTableWidget *makeTable(const QStringList &headers, QWidget *parent)
{
    auto *t = new QTableWidget(0, headers.size(), parent);
    t->setHorizontalHeaderLabels(headers);
    t->setEditTriggers(QAbstractItemView::NoEditTriggers);
    t->setSelectionBehavior(QAbstractItemView::SelectRows);
    t->verticalHeader()->hide();
    t->horizontalHeader()->setStretchLastSection(true);
    t->setAlternatingRowColors(true);
    return t;
}
void addRow(QTableWidget *t, const QStringList &cells)
{
    const int r = t->rowCount();
    t->insertRow(r);
    for (int c = 0; c < cells.size(); ++c)
        t->setItem(r, c, new QTableWidgetItem(cells[c]));
}
} // namespace

DataDesignDialog::DataDesignDialog(const QString &source, const QString &layerName, const QString &title, Page page,
                                   QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("Data Design — %1").arg(title));
    resize(820, 520);
    auto *v = new QVBoxLayout(this);
    auto *note = new QLabel(tr("Read-only view of the source schema. Fields, domains and subtypes are created and "
                               "edited on the PostGIS working copy (editing phases)."),
                            this);
    note->setWordWrap(true);
    v->addWidget(note);

    QString err;
    auto src = AttributeSource::open(source, layerName, &err);
    if (!src) {
        v->addWidget(new QLabel(err, this));
        return;
    }

    auto *tabs = new QTabWidget(this);
    v->addWidget(tabs, 1);

    // Fields
    auto *fields = makeTable({tr("Field Name"), tr("Alias"), tr("Data Type"), tr("Length"), tr("Precision"),
                              tr("Allow NULL"), tr("Domain")},
                             tabs);
    for (const FieldInfo &f : src->fields())
        addRow(fields, {f.name, f.alias, f.typeName, f.width ? QString::number(f.width) : QString(),
                        f.precision ? QString::number(f.precision) : QString(), f.nullable ? tr("Yes") : tr("No"),
                        f.domain});
    fields->resizeColumnsToContents();
    tabs->addTab(fields, tr("Fields"));

    // Domains: list on the left, coded values / range on the right
    auto *domainsPage = new QSplitter(tabs);
    auto *list = new QListWidget(domainsPage);
    auto *detail = new QWidget(domainsPage);
    auto *dv = new QVBoxLayout(detail);
    dv->setContentsMargins(6, 0, 0, 0);
    auto *info = new QLabel(detail);
    info->setWordWrap(true);
    dv->addWidget(info);
    auto *codes = makeTable({tr("Code"), tr("Description")}, detail);
    dv->addWidget(codes, 1);
    domainsPage->setStretchFactor(1, 2);
    const QStringList domainNames = src->domainNames();
    for (const QString &n : domainNames)
        list->addItem(n);
    auto *srcPtr = src.get();
    connect(list, &QListWidget::currentTextChanged, this, [srcPtr, info, codes, src](const QString &name) {
        const DomainInfo d = srcPtr->domain(name);
        QString text = QStringLiteral("<b>%1</b><br>").arg(d.name.toHtmlEscaped());
        if (!d.description.isEmpty())
            text += d.description.toHtmlEscaped() + QStringLiteral("<br>");
        text += QObject::tr("Type: %1 · Field type: %2").arg(d.type, d.fieldType);
        if (!d.minValue.isEmpty() || !d.maxValue.isEmpty())
            text += QObject::tr("<br>Range: %1 – %2").arg(d.minValue, d.maxValue);
        info->setText(text);
        codes->setRowCount(0);
        for (const auto &c : d.codes)
            addRow(codes, {c.first, c.second});
        codes->resizeColumnToContents(0);
    });
    if (domainNames.isEmpty())
        info->setText(tr("This dataset has no attribute domains."));
    else
        list->setCurrentRow(0);
    tabs->addTab(domainsPage, tr("Domains (%1)").arg(domainNames.size()));

    // Subtypes
    auto *subPage = new QWidget(tabs);
    auto *sv = new QVBoxLayout(subPage);
    if (src->subtypeField().isEmpty()) {
        auto *l = new QLabel(tr("No subtype information is exposed for this layer by the data source driver. "
                                "Subtypes of File Geodatabase feature classes are imported into the PostGIS "
                                "working copy by the Import Wizard (Phase 4)."),
                             subPage);
        l->setWordWrap(true);
        sv->addWidget(l);
    } else {
        sv->addWidget(new QLabel(tr("Subtype field: <b>%1</b>").arg(src->subtypeField()), subPage));
    }
    sv->addStretch();
    tabs->addTab(subPage, tr("Subtypes"));

    tabs->setCurrentIndex(page == Page::Fields ? 0 : page == Page::Domains ? 1 : 2);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    v->addWidget(buttons);
}

} // namespace cartova
