#include "ui/CommandSearch.h"

#include "core/CommandRegistry.h"
#include "ui/Theme.h"

#include <QAbstractItemView>
#include <QAction>
#include <QCompleter>
#include <QStandardItemModel>

namespace cartova {

namespace {
constexpr int kIdRole = Qt::UserRole + 1;
}

CommandSearch::CommandSearch(CommandRegistry *registry, QWidget *parent)
    : QLineEdit(parent), m_registry(registry), m_model(new QStandardItemModel(this))
{
    setObjectName("CommandSearch");
    setPlaceholderText(tr("Command Search (Alt+Q)"));
    setClearButtonEnabled(true);
    addAction(Theme::icon("search"), QLineEdit::LeadingPosition);

    auto *completer = new QCompleter(m_model, this);
    completer->setCaseSensitivity(Qt::CaseInsensitive);
    completer->setFilterMode(Qt::MatchContains);
    completer->setCompletionRole(Qt::DisplayRole);
    completer->setMaxVisibleItems(12);
    setCompleter(completer);

    connect(completer, qOverload<const QModelIndex &>(&QCompleter::activated), this,
            [this](const QModelIndex &index) {
                const QString id = index.data(kIdRole).toString();
                clear();
                m_registry->trigger(id);
            });
    connect(this, &QLineEdit::returnPressed, this, [this]() { runFromText(text()); });

    rebuild();
}

void CommandSearch::rebuild()
{
    m_model->clear();
    for (const QString &id : m_registry->ids()) {
        const CommandSpec *s = m_registry->spec(id);
        QString label = s->text;
        if (!s->run)
            label += tr("  — planned");
        auto *item = new QStandardItem(label);
        item->setData(id, kIdRole);
        item->setToolTip(s->tooltip);
        if (!s->icon.isEmpty())
            item->setIcon(Theme::icon(s->icon));
        item->setEnabled(static_cast<bool>(s->run));
        m_model->appendRow(item);
    }
}

void CommandSearch::runFromText(const QString &text)
{
    const QString needle = text.trimmed();
    if (needle.isEmpty())
        return;
    for (const QString &id : m_registry->ids()) {
        const CommandSpec *s = m_registry->spec(id);
        if (s->run && s->text.compare(needle, Qt::CaseInsensitive) == 0) {
            clear();
            m_registry->trigger(id);
            return;
        }
    }
}

} // namespace cartova
