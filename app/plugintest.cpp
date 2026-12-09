// --plugin-test <folder> <log>: plugins and add-ins (0.20.0) without the UI: manifests, install from ZIP,
// enable / disable, uninstall to _removed, placeholders, running commands, and loading the example C++
// plugin. Uses its own plugins folder and puts the user's settings back. Exit code = number of failures.

#include "plugins/PluginApi.h"
#include "plugins/PluginManager.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QWidget>
#include <QPluginLoader>
#include <QProcess>
#include <QSettings>
#include <QStringList>

#include <cpl_vsi.h>

namespace cartova {

namespace {
void writeFile(const QString &path, const QByteArray &data)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    f.open(QIODevice::WriteOnly);
    f.write(data);
}

// A ZIP with the given files (name -> content), written through GDAL's /vsizip/.
bool writeZip(const QString &zip, const QList<QPair<QString, QByteArray>> &files)
{
    QFile::remove(zip);
    for (const auto &[name, data] : files) {
        const QByteArray path = "/vsizip/" + QDir::fromNativeSeparators(zip).toUtf8() + '/' + name.toUtf8();
        VSILFILE *f = VSIFOpenL(path.constData(), "wb");
        if (!f)
            return false;
        VSIFWriteL(data.constData(), 1, size_t(data.size()), f);
        VSIFCloseL(f);
    }
    return QFile::exists(zip);
}

class TestHost : public geox::Host {
public:
    QStringList commands;
    QStringList panes;
    QString folder;
    QString geoxVersion() const override { return QCoreApplication::applicationVersion(); }
    QString pluginFolder() const override { return folder; }
    QWidget *mainWindow() const override { return nullptr; }
    void addCommand(const QString &id, const QString &, const QString &, const QString &, std::function<void()>) override { commands << id; }
    void addPane(const QString &title, QWidget *w) override
    {
        panes << title;
        delete w; // no window in the test
    }
    QList<LayerInfo> layers() const override { return {}; }
    int currentLayer() const override { return -1; }
    QString mapCrs() const override { return QStringLiteral("EPSG:4326"); }
    QRectF mapExtent() const override { return {}; }
    bool addLayer(const QString &, const QString &) override { return false; }
    void message(const QString &) override {}
};
} // namespace

int runPluginTest(const QString &dir, const QString &logPath)
{
    QStringList lines;
    int fails = 0;
    auto check = [&](bool ok, const QString &what) {
        lines << (ok ? QStringLiteral("PASS  ") : QStringLiteral("FAIL  ")) + what;
        fails += ok ? 0 : 1;
    };
    const QVariant oldEnabled = QSettings().value(QStringLiteral("plugins/enabled"));
    const QString root = QDir(dir).filePath(QStringLiteral("plugins"));
    QDir(dir).removeRecursively();
    QDir().mkpath(root);
    PluginManager::setRootForTests(root);
    QSettings().remove(QStringLiteral("plugins/enabled"));

    const QByteArray manifest = R"({
      "id": "test.echo", "name": "Echo", "version": "1.0", "author": "Test",
      "commands": [
        {"id": "echo", "label": "Echo", "run": "cmd", "script": "echo.cmd",
         "args": ["{layer.name}", "{param:distance}", "{unknown}"]},
        {"id": "fail", "label": "Fail", "run": "cmd", "script": "fail.cmd"}
      ]})";
    const QString zip = QDir(dir).filePath(QStringLiteral("echo.zip"));
    check(writeZip(zip, {{QStringLiteral("echo/plugin.json"), manifest},
                         {QStringLiteral("echo/echo.cmd"), "@echo GEOX-ARGS %*\r\n"},
                         {QStringLiteral("echo/fail.cmd"), "@echo failing\r\n@exit /b 3\r\n"}}),
          QStringLiteral("a test plugin ZIP is written"));

    // Install from ZIP: the plugin lands in root/<id>, disabled.
    QString id;
    QString err = PluginManager::installZip(zip, false, &id);
    check(err.isEmpty() && id == QLatin1String("test.echo") && QFile::exists(QDir(root).filePath(QStringLiteral("test.echo/plugin.json"))),
          QStringLiteral("install from ZIP (plugin.json in a top folder) %1").arg(err));
    check(!PluginManager::isEnabled(id), QStringLiteral("a new plugin starts disabled"));
    const QVector<PluginInfo> found = PluginManager().scan();
    check(found.size() == 1 && found[0].commands.size() == 2 && found[0].error.isEmpty(),
          QStringLiteral("scan finds the plugin and its 2 commands (%1)").arg(found.size()));

    // Installing the same id again: refused, or the old copy moved to _removed when replacing.
    err = PluginManager::installZip(zip, false, &id);
    check(!err.isEmpty(), QStringLiteral("the same plugin is not installed twice without asking: %1").arg(err));
    PluginManager::setEnabled(QStringLiteral("test.echo"), true);
    err = PluginManager::installZip(zip, true, &id);
    const QStringList removed = QDir(QDir(root).filePath(QStringLiteral("_removed"))).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    check(err.isEmpty() && removed.size() == 1 && !PluginManager::isEnabled(id),
          QStringLiteral("replace moves the old copy to _removed and the new one starts disabled (%1)").arg(removed.join(QLatin1Char(','))));

    // Bad manifests are reported, not loaded.
    writeFile(QDir(root).filePath(QStringLiteral("bad1/plugin.json")), R"({"name": "No id", "commands": []})");
    writeFile(QDir(root).filePath(QStringLiteral("bad2/plugin.json")),
              R"({"id": "bad2", "commands": [{"id": "x", "run": "python", "script": "../../outside.py"}]})");
    writeFile(QDir(root).filePath(QStringLiteral("bad3/plugin.json")), R"({"id": "bad3", "minGeoxVersion": "99.0", "native": "x.dll"})");
    int bad = 0;
    for (const PluginInfo &p : PluginManager().scan())
        if (!p.error.isEmpty())
            ++bad;
    check(bad == 3, QStringLiteral("manifests without an id, with a script outside the folder, or for a newer GEOX are refused (%1)").arg(bad));

    // Placeholders.
    const QHash<QString, QString> vars{{QStringLiteral("layer.name"), QStringLiteral("Roads")}, {QStringLiteral("param:distance"), QStringLiteral("5")}};
    check(PluginManager::expand(QStringLiteral("{layer.name} {param:distance} {unknown}"), vars) == QLatin1String("Roads 5 {unknown}"),
          QStringLiteral("placeholders are filled; unknown ones stay"));

    // Running commands.
    const PluginInfo echo = PluginManager::readManifest(QDir(root).filePath(QStringLiteral("test.echo")));
    PluginManager::RunResult r = PluginManager::run(echo, echo.commands[0], vars, 60000);
    check(r.ok && r.output.contains(QLatin1String("GEOX-ARGS Roads 5 {unknown}")),
          QStringLiteral("a command runs with its arguments (%1)").arg(r.output.trimmed().left(80)));
    r = PluginManager::run(echo, echo.commands[1], vars, 60000);
    check(!r.ok && r.exitCode == 3 && r.output.contains(QLatin1String("failing")),
          QStringLiteral("a failing command reports its exit code (%1)").arg(r.exitCode));
    PluginInfo missing = echo;
    missing.commands[0].runner = QStringLiteral("exe");
    missing.commands[0].script = QStringLiteral("no_such_program.exe");
    r = PluginManager::run(missing, missing.commands[0], vars, 60000);
    check(!r.ok && !r.output.isEmpty(), QStringLiteral("a missing program is reported, not hung"));

    // Python example (skipped when no Python is installed).
    {
        QProcess py;
        py.start(PluginManager::python(), {QStringLiteral("--version")});
        const bool havePython = py.waitForFinished(15000) && py.exitCode() == 0;
        const QString ex = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("plugin-examples/selection-to-csv"));
        if (havePython && QFile::exists(ex + QStringLiteral("/plugin.json"))) {
            const PluginInfo csv = PluginManager::readManifest(ex);
            const QString out = QDir(dir).filePath(QStringLiteral("sel.csv"));
            QHash<QString, QString> v{{QStringLiteral("layer.name"), QStringLiteral("Roads")},
                                      {QStringLiteral("layer.source"), QStringLiteral("C:/data/roads.gpkg")},
                                      {QStringLiteral("layer.selection"), QStringLiteral("4,9,12")},
                                      {QStringLiteral("param:out"), out},
                                      {QStringLiteral("param:header"), QStringLiteral("true")}};
            r = PluginManager::run(csv, csv.commands[0], v, 60000);
            QFile f(out);
            const QString text = f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
            check(csv.error.isEmpty() && r.ok && text.count(QLatin1Char('\n')) == 4 && text.contains(QLatin1String("Roads,C:/data/roads.gpkg,12")),
                  QStringLiteral("Python example writes the selection to CSV (%1)").arg(r.output.trimmed().left(80)));
        } else
            lines << QStringLiteral("SKIP  Python example (no Python found: %1)").arg(PluginManager::python());
    }

    // The example C++ plugin (built with GEOX).
    {
        const QString dll = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("plugin-examples/hello-cpp/geox_hello_plugin.dll"));
        if (QFile::exists(dll)) {
            QPluginLoader loader(dll);
            auto *plugin = loader.load() ? qobject_cast<geox::Plugin *>(loader.instance()) : nullptr;
            TestHost host;
            if (plugin)
                plugin->initialize(&host);
            check(plugin && host.commands.contains(QLatin1String("layers")) && host.panes.contains(QLatin1String("Hello")),
                  QStringLiteral("the example C++ plugin loads and adds its command and pane %1").arg(loader.errorString()));
            check(PluginManager::readManifest(QFileInfo(dll).absolutePath()).error.isEmpty(),
                  QStringLiteral("the C++ example's manifest is valid"));
        } else
            check(false, QStringLiteral("the example C++ plugin was built (%1)").arg(dll));
    }

    // Uninstall: moved to _removed, nothing deleted, disabled.
    PluginManager::setEnabled(QStringLiteral("test.echo"), true);
    QString moved;
    err = PluginManager::uninstall(QStringLiteral("test.echo"), &moved);
    check(err.isEmpty() && !QFile::exists(QDir(root).filePath(QStringLiteral("test.echo"))) && QFile::exists(moved + QStringLiteral("/plugin.json")) &&
              !PluginManager::isEnabled(QStringLiteral("test.echo")),
          QStringLiteral("uninstall moves the plugin to _removed and disables it %1").arg(err));

    check(PluginManager::versionAtLeast(QStringLiteral("0.20.0"), QStringLiteral("0.19.10")) &&
              !PluginManager::versionAtLeast(QStringLiteral("0.20.0"), QStringLiteral("0.20.1")),
          QStringLiteral("version comparison"));

    // Put the user's settings back.
    if (oldEnabled.isValid())
        QSettings().setValue(QStringLiteral("plugins/enabled"), oldEnabled);
    else
        QSettings().remove(QStringLiteral("plugins/enabled"));
    PluginManager::setRootForTests({});

    QFile out(logPath);
    if (out.open(QIODevice::WriteOnly | QIODevice::Text))
        out.write((lines.join(QLatin1Char('\n')) + QStringLiteral("\n%1 FAILURE(S)\n").arg(fails)).toUtf8());
    return fails;
}

} // namespace cartova
