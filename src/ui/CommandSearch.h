#pragma once

#include <QLineEdit>

class QStandardItemModel;

namespace cartova {

class CommandRegistry;

// "Command Search" box (Alt+Q): finds any registered command by name, id or
// description and runs it. Planned (not yet implemented) commands are listed
// but marked, and cannot be run.
class CommandSearch : public QLineEdit {
    Q_OBJECT
public:
    CommandSearch(CommandRegistry *registry, QWidget *parent = nullptr);

    void rebuild();

private:
    void runFromText(const QString &text);

    CommandRegistry *m_registry;
    QStandardItemModel *m_model;
};

} // namespace cartova
