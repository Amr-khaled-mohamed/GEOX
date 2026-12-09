#include "core/CommandRegistry.h"

#include "ui/Theme.h"

#include <QAction>

namespace cartova {

CommandRegistry::CommandRegistry(QObject *parent) : QObject(parent) {}

QAction *CommandRegistry::add(const CommandSpec &spec)
{
    Q_ASSERT_X(!m_specs.contains(spec.id), "CommandRegistry::add", "duplicate command id");

    auto *action = new QAction(spec.text, this);
    action->setObjectName(spec.id);
    if (!spec.icon.isEmpty())
        action->setIcon(Theme::icon(spec.icon));
    if (!spec.shortcut.isEmpty()) {
        action->setShortcut(spec.shortcut);
        action->setShortcutContext(Qt::ApplicationShortcut);
    }
    if (spec.isChecked)
        action->setCheckable(true);

    if (spec.run) {
        auto run = spec.run;
        const QString id = spec.id;
        connect(action, &QAction::triggered, this, [this, run, id]() {
            if (m_beforeRun)
                m_beforeRun(id);
            run();
            refreshStates();
        });
    } else {
        action->setEnabled(false);
    }

    applyTooltip(action, spec);
    m_specs.insert(spec.id, spec);
    m_actions.insert(spec.id, action);
    m_order.append(spec.id);
    return action;
}

QAction *CommandRegistry::action(const QString &id) const
{
    QAction *a = m_actions.value(id, nullptr);
    Q_ASSERT_X(a, "CommandRegistry::action", qPrintable(QStringLiteral("unknown command: ") + id));
    return a;
}

const CommandSpec *CommandRegistry::spec(const QString &id) const
{
    auto it = m_specs.constFind(id);
    return it == m_specs.constEnd() ? nullptr : &it.value();
}

bool CommandRegistry::isImplemented(const QString &id) const
{
    const CommandSpec *s = spec(id);
    return s && s->run;
}

bool CommandRegistry::trigger(const QString &id)
{
    QAction *a = m_actions.value(id, nullptr);
    if (!a || !a->isEnabled())
        return false;
    a->trigger();
    return true;
}

void CommandRegistry::refreshStates()
{
    for (const QString &id : std::as_const(m_order)) {
        const CommandSpec &s = m_specs[id];
        QAction *a = m_actions[id];
        if (!s.run)
            continue;
        a->setEnabled(s.isEnabled ? s.isEnabled() : true);
        if (s.isChecked)
            a->setChecked(s.isChecked());
    }
}

void CommandRegistry::refreshIcons()
{
    for (const QString &id : std::as_const(m_order)) {
        const CommandSpec &s = m_specs[id];
        if (!s.icon.isEmpty())
            m_actions[id]->setIcon(Theme::icon(s.icon));
    }
}

void CommandRegistry::applyTooltip(QAction *action, const CommandSpec &spec) const
{
    QString tip = QStringLiteral("<b>%1</b>").arg(spec.text.toHtmlEscaped());
    if (!spec.shortcut.isEmpty())
        tip += QStringLiteral(" (%1)").arg(spec.shortcut.toString(QKeySequence::NativeText));
    if (!spec.tooltip.isEmpty())
        tip += QStringLiteral("<br>") + spec.tooltip.toHtmlEscaped();
    if (!spec.run) {
        tip += QStringLiteral("<br><i>%1</i>")
                   .arg(tr("Not available yet — planned for %1.")
                            .arg(spec.plannedPhase.isEmpty() ? tr("a later phase") : spec.plannedPhase));
    }
    action->setToolTip(tip);
    action->setStatusTip(spec.tooltip);
}

} // namespace cartova
