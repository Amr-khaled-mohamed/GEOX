#pragma once

// GEOX plugin SDK, version 1: the interface a C++ plugin (a DLL) implements, and the host API it gets.
//
// A plugin is a folder in %APPDATA%\GEOX\GEOX\plugins\<id> with a plugin.json manifest (see
// docs/PLUGINS.md). Plugins without C++ add commands that run a script (Python, PowerShell, a batch
// file or any program) and need nothing from this header. A C++ plugin names its DLL in the manifest
// ("native") and is built with the same compiler (MSVC 2022, x64) and Qt version (6.8) as GEOX.
//
// Keep this header stable: change it only by adding to the end of Host, and raise the IID's version
// when an existing function changes.

#include <QList>
#include <QRectF>
#include <QString>
#include <QtPlugin>

#include <functional>

class QWidget;

namespace geox {

class Host {
public:
    virtual ~Host() = default;

    struct LayerInfo {
        QString name;        // as shown in Contents
        QString source;      // dataset path or connection string (never with a password)
        QString layer;       // layer inside the dataset (feature class, table...)
        QString crs;         // the layer's coordinate system ("EPSG:4326" or WKT)
        QList<qint64> selectedFids;
        bool readOnly = false; // in a read-only database: do not write to it
    };

    virtual QString geoxVersion() const = 0;
    virtual QString pluginFolder() const = 0;   // this plugin's folder
    virtual QWidget *mainWindow() const = 0;    // parent for the plugin's dialogs

    // A button in this plugin's group on the Plugins tab. `icon`: an .svg / .png file, or empty.
    virtual void addCommand(const QString &id, const QString &label, const QString &tooltip, const QString &icon,
                            std::function<void()> run) = 0;
    // A dockable pane (GEOX owns `widget` from now on).
    virtual void addPane(const QString &title, QWidget *widget) = 0;

    virtual QList<LayerInfo> layers() const = 0;  // the map's vector layers, top first
    virtual int currentLayer() const = 0;        // index in layers() of the layer chosen in Contents, or -1
    virtual QString mapCrs() const = 0;
    virtual QRectF mapExtent() const = 0;        // visible extent, in mapCrs()
    // Adds a dataset to the map (a file, or `layer` inside it). False when it cannot be opened.
    virtual bool addLayer(const QString &source, const QString &layer = {}) = 0;
    virtual void message(const QString &text) = 0; // status bar and the plugin log
};

class Plugin {
public:
    virtual ~Plugin() = default;
    virtual void initialize(Host *host) = 0; // add commands and panes here
    virtual void unload() {}                 // GEOX is closing
};

} // namespace geox

#define GEOX_PLUGIN_IID "org.geox.Plugin/1"
Q_DECLARE_INTERFACE(geox::Plugin, GEOX_PLUGIN_IID)
