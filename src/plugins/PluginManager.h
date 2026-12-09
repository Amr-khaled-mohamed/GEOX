#pragma once

// Plugins and add-ins (0.20.0): installing, enabling and running them, without any UI.
//
// A plugin is a folder with a plugin.json manifest (docs/PLUGINS.md): its commands become buttons on the
// Plugins tab. A command runs a script or program (Python, PowerShell, cmd, any .exe) with arguments built
// from the map (current layer, selection, extent...) and from parameters the user fills in; its output can
// be added to the map. A plugin can also bring a C++ DLL (PluginApi.h). Plugins are installed disabled and
// run only after the user enables them: they run code with the user's rights.

#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>
#include <QVector>

#include <atomic>

namespace cartova {

struct PluginParam {
    QString name;          // used as {param:name}
    QString label;
    QString type = QStringLiteral("text"); // text, int, double, bool, choice, layer, file_open, file_save, folder
    QString defaultValue;
    QString filter;        // file dialogs: "GeoPackage (*.gpkg)"
    QStringList choices;   // choice
};

struct PluginCommand {
    QString id;
    QString label;
    QString tooltip;
    QString icon;          // file in the plugin folder (svg / png), or empty
    QString runner = QStringLiteral("python"); // python, powershell, cmd, exe
    QString script;        // file in the plugin folder (for exe: the program)
    QStringList args;      // with {placeholders}
    QList<PluginParam> params;
    QString addOutput;     // a path (with placeholders) added to the map after a successful run
    bool needsLayer = false; // refuse to run without a current layer
};

struct PluginInfo {
    QString id;
    QString name;
    QString version;
    QString author;
    QString description;
    QString homepage;
    QString minGeox;       // lowest GEOX version it supports
    QString native;        // C++ DLL in the folder, or empty
    QString folder;
    QList<PluginCommand> commands;
    bool enabled = false;
    QString error;         // why the manifest cannot be used (empty = fine)
};

class PluginManager {
public:
    // %APPDATA%\GEOX\GEOX\plugins (tests can point it elsewhere).
    static QString root();
    static void setRootForTests(const QString &folder);

    static PluginInfo readManifest(const QString &folder);
    QVector<PluginInfo> scan() const; // every plugin folder under root(), sorted by name

    static bool isEnabled(const QString &id);
    static void setEnabled(const QString &id, bool on);

    // Copies the plugin in `zipPath` (plugin.json at its top or in its only folder) into root(), disabled.
    // An installed plugin with the same id is moved to root()/_removed first when `replace`, else refused.
    static QString installZip(const QString &zipPath, bool replace, QString *installedId);
    // Moves the plugin's folder to root()/_removed/<id>_<time> (nothing is deleted) and disables it.
    static QString uninstall(const QString &id, QString *movedTo);

    // {name} placeholders; unknown names stay as they are.
    static QString expand(const QString &text, const QHash<QString, QString> &vars);
    static QStringList expandAll(const QStringList &texts, const QHash<QString, QString> &vars);

    // The Python program used by "python" commands: the setting plugins/python, else "python".
    static QString python();
    static void setPython(const QString &program);

    struct RunResult {
        bool ok = false;
        int exitCode = -1;
        QString output;   // stdout and stderr
        QString program;  // what was run, for the log
    };
    // Runs a command (blocking; call it off the UI thread). `cancel` kills the program.
    static RunResult run(const PluginInfo &plugin, const PluginCommand &cmd, const QHash<QString, QString> &vars,
                         int timeoutMs = 30 * 60 * 1000, const std::atomic_bool *cancel = nullptr);

    // "1.2.10" >= "1.2.9"
    static bool versionAtLeast(const QString &have, const QString &need);
};

} // namespace cartova
