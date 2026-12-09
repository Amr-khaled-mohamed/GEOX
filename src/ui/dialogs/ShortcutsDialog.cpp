#include "ui/dialogs/ShortcutsDialog.h"

#include "core/CommandRegistry.h"

#include <QDialogButtonBox>
#include <QHeaderView>
#include <QLineEdit>
#include <QSortFilterProxyModel>
#include <QStandardItemModel>
#include <QTableView>
#include <QVBoxLayout>

namespace cartova {

ShortcutsDialog::ShortcutsDialog(const CommandRegistry *registry, QWidget *parent) : QDialog(parent)
{
    setWindowTitle(tr("Keyboard Shortcuts"));
    resize(620, 520);

    auto *model = new QStandardItemModel(0, 4, this);
    model->setHorizontalHeaderLabels({tr("Command"), tr("Shortcut"), tr("Status"), tr("Id")});
    for (const QString &id : registry->ids()) {
        const CommandSpec *s = registry->spec(id);
        QList<QStandardItem *> row{
            new QStandardItem(s->text),
            new QStandardItem(s->shortcut.toString(QKeySequence::NativeText)),
            new QStandardItem(s->run ? tr("Available") : tr("Planned (%1)").arg(s->plannedPhase)),
            new QStandardItem(id)};
        model->appendRow(row);
    }
    // Context shortcuts handled by the map canvas itself (only when the map has focus).
    const QList<QPair<QString, QString>> mapKeys{
        {tr("Pan (map focused)"), tr("Arrow keys / drag")},
        {tr("Zoom in / out (map focused)"), tr("= / -  or mouse wheel")},
        {tr("Previous / next extent (map focused)"), tr(", / .")},
    };
    for (const auto &k : mapKeys)
        model->appendRow({new QStandardItem(k.first), new QStandardItem(k.second),
                          new QStandardItem(tr("Available")), new QStandardItem(QStringLiteral("map.canvas"))});

    auto *proxy = new QSortFilterProxyModel(this);
    proxy->setSourceModel(model);
    proxy->setFilterCaseSensitivity(Qt::CaseInsensitive);
    proxy->setFilterKeyColumn(-1);

    auto *filter = new QLineEdit(this);
    filter->setPlaceholderText(tr("Filter commands"));
    filter->setClearButtonEnabled(true);
    connect(filter, &QLineEdit::textChanged, proxy, &QSortFilterProxyModel::setFilterFixedString);

    auto *table = new QTableView(this);
    table->setModel(proxy);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSortingEnabled(true);
    table->verticalHeader()->hide();
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    table->setColumnHidden(3, true);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto *v = new QVBoxLayout(this);
    v->addWidget(filter);
    v->addWidget(table, 1);
    v->addWidget(buttons);
}

} // namespace cartova
