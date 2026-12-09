#pragma once

#include "plugins/PluginManager.h"

#include <QDialog>
#include <QHash>
#include <QPair>

class QLabel;
class QTableWidget;

namespace cartova {

// Plugins ▸ Plugin Manager: installed plugins, enable / disable, install from ZIP, uninstall, Python program.
class PluginManagerDialog : public QDialog {
    Q_OBJECT
public:
    explicit PluginManagerDialog(QWidget *parent = nullptr);

Q_SIGNALS:
    void enabledChanged(const QString &id, bool enabled);

private:
    void reload();
    void installZip();
    void uninstallSelected();
    void choosePython();
    QString selectedId() const;

    PluginManager m_manager;
    QVector<PluginInfo> m_plugins;
    QTableWidget *m_table = nullptr;
    QLabel *m_details = nullptr;
    QLabel *m_python = nullptr;
    bool m_filling = false;
};

// The parameters of a plugin command, filled in by the user. `layers`: (display name, layer key) of the
// map's layers for "layer" parameters. Adds {param:name} values to `vars`; false when cancelled.
bool askPluginParams(QWidget *parent, const PluginInfo &plugin, const PluginCommand &cmd,
                     const QList<QPair<QString, QString>> &layers, QHash<QString, QString> *vars);

} // namespace cartova
