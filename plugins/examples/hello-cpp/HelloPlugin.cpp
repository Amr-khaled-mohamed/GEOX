// Example C++ plugin for GEOX (SDK version 1). Built with the same compiler and Qt as GEOX:
// the CMake option GEOX_BUILD_EXAMPLE_PLUGINS builds it next to GEOX.exe in plugin-examples/hello-cpp.
#include "plugins/PluginApi.h"

#include <QLabel>
#include <QMessageBox>
#include <QObject>
#include <QStringList>

class HelloPlugin : public QObject, public geox::Plugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID GEOX_PLUGIN_IID)
    Q_INTERFACES(geox::Plugin)
public:
    void initialize(geox::Host *host) override
    {
        m_host = host;
        host->addCommand(QStringLiteral("layers"), QStringLiteral("List Layers"), QStringLiteral("Shows the map's layers"), {},
                         [this] {
                             QStringList names;
                             for (const geox::Host::LayerInfo &l : m_host->layers())
                                 names << QStringLiteral("%1 (%2 selected)").arg(l.name).arg(l.selectedFids.size());
                             QMessageBox::information(m_host->mainWindow(), QStringLiteral("Hello"),
                                                      names.isEmpty() ? QStringLiteral("The map has no vector layers.")
                                                                      : names.join(QLatin1Char('\n')));
                         });
        host->addPane(QStringLiteral("Hello"), new QLabel(QStringLiteral("Hello from a GEOX C++ plugin.")));
    }

private:
    geox::Host *m_host = nullptr;
};

#include "HelloPlugin.moc"
