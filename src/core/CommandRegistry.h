#pragma once

#include <QHash>
#include <QKeySequence>
#include <QObject>
#include <QString>
#include <QStringList>
#include <functional>

class QAction;

namespace cartova {

// One entry in the central command registry (spec 2.1.1).
// Every ribbon button, menu item, shortcut and command-search hit is a Command.
// A command with no handler is registered as "planned": it is shown disabled
// with the phase in which it is scheduled, never as a fake working button.
struct CommandSpec {
    QString id;            // e.g. "map.zoom_in"
    QString text;          // label shown on buttons
    QString icon;          // icon name in :/icons (without .svg)
    QString tooltip;       // longer description
    QKeySequence shortcut; // default shortcut (may be empty)
    std::function<void()> run;          // nullptr => planned / not implemented
    std::function<bool()> isEnabled;    // optional context predicate
    std::function<bool()> isChecked;    // optional; makes the action checkable
    QString plannedPhase;  // e.g. "Phase 5" when run == nullptr
};

class CommandRegistry : public QObject {
    Q_OBJECT
public:
    explicit CommandRegistry(QObject *parent = nullptr);

    QAction *add(const CommandSpec &spec);
    QAction *action(const QString &id) const;
    const CommandSpec *spec(const QString &id) const;
    QStringList ids() const { return m_order; }

    bool isImplemented(const QString &id) const;
    bool trigger(const QString &id);

    // Re-evaluate enabled/checked predicates (call after any context change).
    void refreshStates();
    // Re-create icons (after a theme change).
    void refreshIcons();
    // Called with the command id just before any command runs (Pro-style automatic editing).
    void setBeforeRun(std::function<void(const QString &)> hook) { m_beforeRun = std::move(hook); }

private:
    void applyTooltip(QAction *action, const CommandSpec &spec) const;

    QHash<QString, CommandSpec> m_specs;
    QHash<QString, QAction *> m_actions;
    QStringList m_order;
    std::function<void(const QString &)> m_beforeRun;
};

} // namespace cartova
