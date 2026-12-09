#pragma once

#include <QDialog>

namespace cartova {

class CommandRegistry;

// Read-only list of all commands and their shortcuts (F12).
// Editing shortcuts / profiles comes with the Shortcut Manager (Phase 18).
class ShortcutsDialog : public QDialog {
    Q_OBJECT
public:
    ShortcutsDialog(const CommandRegistry *registry, QWidget *parent = nullptr);
};

} // namespace cartova
