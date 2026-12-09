#include "plugins/PluginManager.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>

#include <cpl_string.h>
#include <cpl_vsi.h>

#include <algorithm>

namespace cartova {

namespace {
QString tr(const char *s) { return QCoreApplication::translate("PluginManager", s); }
QString &rootOverride()
{
    static QString r;
    return r;
}
const QRegularExpression &idPattern()
{
    static const QRegularExpression re(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$"));
    return re;
}
QString stamp() { return QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss")); }

// Moves `folder` into root()/_removed/<name>_<time>[_n].
QString moveToRemoved(const QString &folder, const QString &name, QString *movedTo)
{
    QDir removed(PluginManager::root());
    removed.mkpath(QStringLiteral("_removed"));
    removed.cd(QStringLiteral("_removed"));
    QString target = removed.filePath(name + QLatin1Char('_') + stamp());
    for (int n = 2; QFileInfo::exists(target); ++n)
        target = removed.filePath(QStringLiteral("%1_%2_%3").arg(name, stamp()).arg(n));
    if (!QDir().rename(folder, target))
        return tr("Cannot move %1 (is a file of it open?).").arg(QDir::toNativeSeparators(folder));
    if (movedTo)
        *movedTo = target;
    return {};
}
} // namespace

QString PluginManager::root()
{
    if (!rootOverride().isEmpty())
        return rootOverride();
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/plugins");
}

void PluginManager::setRootForTests(const QString &folder) { rootOverride() = folder; }

PluginInfo PluginManager::readManifest(const QString &folder)
{
    PluginInfo p;
    p.folder = QDir(folder).absolutePath();
    QFile f(QDir(folder).filePath(QStringLiteral("plugin.json")));
    if (!f.open(QIODevice::ReadOnly)) {
        p.error = tr("No plugin.json in %1.").arg(QDir::toNativeSeparators(folder));
        return p;
    }
    QJsonParseError pe;
    const QJsonObject o = QJsonDocument::fromJson(f.readAll(), &pe).object();
    if (pe.error != QJsonParseError::NoError) {
        p.error = tr("plugin.json is not valid JSON: %1").arg(pe.errorString());
        return p;
    }
    p.id = o.value(QStringLiteral("id")).toString().trimmed();
    p.name = o.value(QStringLiteral("name")).toString(p.id).trimmed();
    p.version = o.value(QStringLiteral("version")).toString();
    p.author = o.value(QStringLiteral("author")).toString();
    p.description = o.value(QStringLiteral("description")).toString();
    p.homepage = o.value(QStringLiteral("homepage")).toString();
    p.minGeox = o.value(QStringLiteral("minGeoxVersion")).toString();
    p.native = o.value(QStringLiteral("native")).toString();
    if (!idPattern().match(p.id).hasMatch()) {
        p.error = tr("plugin.json needs an \"id\" of letters, digits, '.', '_' or '-'.");
        return p;
    }
    if (!p.native.isEmpty() && (p.native.contains(QLatin1String("..")) || QFileInfo(p.native).isAbsolute())) {
        p.error = tr("\"native\" must be a file inside the plugin folder.");
        return p;
    }
    for (const QJsonValue &v : o.value(QStringLiteral("commands")).toArray()) {
        const QJsonObject c = v.toObject();
        PluginCommand cmd;
        cmd.id = c.value(QStringLiteral("id")).toString();
        cmd.label = c.value(QStringLiteral("label")).toString(cmd.id);
        cmd.tooltip = c.value(QStringLiteral("tooltip")).toString();
        cmd.icon = c.value(QStringLiteral("icon")).toString();
        cmd.runner = c.value(QStringLiteral("run")).toString(QStringLiteral("python")).toLower();
        cmd.script = c.value(QStringLiteral("script")).toString();
        for (const QJsonValue &a : c.value(QStringLiteral("args")).toArray())
            cmd.args << a.toString();
        cmd.addOutput = c.value(QStringLiteral("addOutput")).toString();
        cmd.needsLayer = c.value(QStringLiteral("needsLayer")).toBool(false);
        for (const QJsonValue &pv : c.value(QStringLiteral("params")).toArray()) {
            const QJsonObject po = pv.toObject();
            PluginParam prm;
            prm.name = po.value(QStringLiteral("name")).toString();
            prm.label = po.value(QStringLiteral("label")).toString(prm.name);
            prm.type = po.value(QStringLiteral("type")).toString(QStringLiteral("text")).toLower();
            prm.defaultValue = po.value(QStringLiteral("default")).toVariant().toString();
            prm.filter = po.value(QStringLiteral("filter")).toString();
            for (const QJsonValue &ch : po.value(QStringLiteral("choices")).toArray())
                prm.choices << ch.toString();
            if (!prm.name.isEmpty())
                cmd.params << prm;
        }
        static const QStringList runners{QStringLiteral("python"), QStringLiteral("powershell"), QStringLiteral("cmd"),
                                          QStringLiteral("exe")};
        if (!idPattern().match(cmd.id).hasMatch() || !runners.contains(cmd.runner) || cmd.script.isEmpty() ||
            cmd.script.contains(QLatin1String(".."))) {
            p.error = tr("Command \"%1\": it needs an id, a script inside the plugin folder and \"run\": python, powershell, "
                         "cmd or exe.")
                          .arg(cmd.label);
            return p;
        }
        p.commands << cmd;
    }
    if (p.commands.isEmpty() && p.native.isEmpty())
        p.error = tr("The plugin has no commands and no \"native\" DLL.");
    else if (!p.minGeox.isEmpty() && !versionAtLeast(QCoreApplication::applicationVersion(), p.minGeox))
        p.error = tr("Needs GEOX %1 or newer.").arg(p.minGeox);
    p.enabled = isEnabled(p.id);
    return p;
}

QVector<PluginInfo> PluginManager::scan() const
{
    QVector<PluginInfo> out;
    const QDir dir(root());
    for (const QString &d : dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        if (d.startsWith(QLatin1Char('_'))) // _removed, _incoming
            continue;
        out << readManifest(dir.filePath(d));
    }
    std::sort(out.begin(), out.end(), [](const PluginInfo &a, const PluginInfo &b) { return a.name.compare(b.name, Qt::CaseInsensitive) < 0; });
    return out;
}

bool PluginManager::isEnabled(const QString &id)
{
    return QSettings().value(QStringLiteral("plugins/enabled")).toStringList().contains(id);
}

void PluginManager::setEnabled(const QString &id, bool on)
{
    QSettings st;
    QStringList ids = st.value(QStringLiteral("plugins/enabled")).toStringList();
    ids.removeAll(id);
    if (on)
        ids << id;
    st.setValue(QStringLiteral("plugins/enabled"), ids);
}

QString PluginManager::installZip(const QString &zipPath, bool replace, QString *installedId)
{
    if (!QFileInfo(zipPath).isFile())
        return tr("%1 is not a file.").arg(QDir::toNativeSeparators(zipPath));
    const QByteArray vsi = "/vsizip/" + QDir::fromNativeSeparators(QFileInfo(zipPath).absoluteFilePath()).toUtf8();
    char **list = VSIReadDirRecursive(vsi.constData());
    QStringList entries;
    for (char **e = list; e && *e; ++e)
        entries << QString::fromUtf8(*e).replace(QLatin1Char('\\'), QLatin1Char('/'));
    CSLDestroy(list);
    if (entries.isEmpty())
        return tr("%1 is not a ZIP file or it is empty.").arg(QFileInfo(zipPath).fileName());
    // plugin.json at the top, or in the only top folder.
    QString prefix;
    if (!entries.contains(QStringLiteral("plugin.json"))) {
        QStringList candidates;
        for (const QString &e : entries)
            if (e.count(QLatin1Char('/')) == 1 && e.endsWith(QLatin1String("/plugin.json")))
                candidates << e.left(e.indexOf(QLatin1Char('/')) + 1);
        if (candidates.size() != 1)
            return tr("The ZIP has no plugin.json at its top or in one top folder.");
        prefix = candidates.first();
    }
    QDir r(root());
    r.mkpath(QStringLiteral("_incoming"));
    const QString temp = r.filePath(QStringLiteral("_incoming/") + stamp());
    QDir(temp).removeRecursively();
    QDir().mkpath(temp);
    for (const QString &e : entries) {
        if (!e.startsWith(prefix) || e.contains(QLatin1String("..")))
            continue;
        const QString rel = e.mid(prefix.size());
        if (rel.isEmpty())
            continue;
        const QByteArray src = vsi + '/' + e.toUtf8();
        VSIStatBufL st;
        if (VSIStatL(src.constData(), &st) != 0)
            continue;
        const QString dst = QDir(temp).filePath(rel);
        if (VSI_ISDIR(st.st_mode)) {
            QDir().mkpath(dst);
            continue;
        }
        QDir().mkpath(QFileInfo(dst).absolutePath());
        VSILFILE *in = VSIFOpenL(src.constData(), "rb");
        QFile out(dst);
        if (!in || !out.open(QIODevice::WriteOnly)) {
            if (in)
                VSIFCloseL(in);
            QDir(temp).removeRecursively();
            return tr("Cannot copy %1 out of the ZIP.").arg(rel);
        }
        char buf[65536];
        size_t n;
        while ((n = VSIFReadL(buf, 1, sizeof buf, in)) > 0)
            out.write(buf, qint64(n));
        VSIFCloseL(in);
    }
    const PluginInfo p = readManifest(temp);
    if (!p.error.isEmpty() && p.id.isEmpty()) {
        QDir(temp).removeRecursively();
        return p.error;
    }
    const QString target = r.filePath(p.id);
    if (QFileInfo::exists(target)) {
        if (!replace) {
            QDir(temp).removeRecursively();
            return tr("A plugin with the id %1 is already installed.").arg(p.id);
        }
        if (const QString err = moveToRemoved(target, p.id, nullptr); !err.isEmpty()) {
            QDir(temp).removeRecursively();
            return err;
        }
    }
    if (!QDir().rename(temp, target)) {
        QDir(temp).removeRecursively();
        return tr("Cannot create %1.").arg(QDir::toNativeSeparators(target));
    }
    setEnabled(p.id, false); // a new or replaced plugin starts disabled
    if (installedId)
        *installedId = p.id;
    return {};
}

QString PluginManager::uninstall(const QString &id, QString *movedTo)
{
    if (!idPattern().match(id).hasMatch())
        return tr("Not a plugin id: %1").arg(id);
    const QString folder = QDir(root()).filePath(id);
    if (!QFileInfo(folder).isDir())
        return tr("The plugin %1 is not installed.").arg(id);
    setEnabled(id, false);
    return moveToRemoved(folder, id, movedTo);
}

QString PluginManager::expand(const QString &text, const QHash<QString, QString> &vars)
{
    static const QRegularExpression re(QStringLiteral("\\{([A-Za-z0-9_.:-]+)\\}"));
    QString out;
    int last = 0;
    for (auto it = re.globalMatch(text); it.hasNext();) {
        const QRegularExpressionMatch m = it.next();
        out += text.mid(last, m.capturedStart() - last);
        const auto v = vars.constFind(m.captured(1));
        out += v != vars.cend() ? *v : m.captured(0);
        last = m.capturedEnd();
    }
    return out + text.mid(last);
}

QStringList PluginManager::expandAll(const QStringList &texts, const QHash<QString, QString> &vars)
{
    QStringList out;
    for (const QString &t : texts)
        out << expand(t, vars);
    return out;
}

QString PluginManager::python()
{
    const QString p = QSettings().value(QStringLiteral("plugins/python")).toString().trimmed();
    return p.isEmpty() ? QStringLiteral("python") : p;
}

void PluginManager::setPython(const QString &program) { QSettings().setValue(QStringLiteral("plugins/python"), program.trimmed()); }

PluginManager::RunResult PluginManager::run(const PluginInfo &plugin, const PluginCommand &cmd, const QHash<QString, QString> &vars,
                                            int timeoutMs, const std::atomic_bool *cancel)
{
    RunResult r;
    const QString script = QDir(plugin.folder).filePath(cmd.script);
    const QStringList args = expandAll(cmd.args, vars);
    QString program;
    QStringList argv;
    if (cmd.runner == QLatin1String("python")) {
        program = python();
        argv << script << args;
    } else if (cmd.runner == QLatin1String("powershell")) {
        program = QStringLiteral("powershell.exe");
        argv << QStringLiteral("-NoProfile") << QStringLiteral("-ExecutionPolicy") << QStringLiteral("Bypass")
             << QStringLiteral("-File") << script << args;
    } else if (cmd.runner == QLatin1String("cmd")) {
        program = QStringLiteral("cmd.exe");
        argv << QStringLiteral("/c") << script << args;
    } else {
        program = script;
        argv = args;
    }
    r.program = program + QLatin1Char(' ') + argv.join(QLatin1Char(' '));
    QProcess p;
    p.setWorkingDirectory(plugin.folder);
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("GEOX_PLUGIN_FOLDER"), QDir::toNativeSeparators(plugin.folder));
    env.insert(QStringLiteral("GEOX_VERSION"), QCoreApplication::applicationVersion());
    env.insert(QStringLiteral("PYTHONIOENCODING"), QStringLiteral("utf-8"));
    p.setProcessEnvironment(env);
    p.setProcessChannelMode(QProcess::MergedChannels);
    p.start(program, argv);
    if (!p.waitForStarted(15000)) {
        r.output = tr("Cannot start %1: %2").arg(program, p.errorString());
        if (cmd.runner == QLatin1String("python"))
            r.output += QLatin1Char('\n') + tr("Choose the Python program in Plugins ▸ Plugin Manager ▸ Python.");
        return r;
    }
    QElapsedTimer t;
    t.start();
    while (!p.waitForFinished(200)) {
        r.output += QString::fromUtf8(p.readAll());
        if ((cancel && *cancel) || t.elapsed() > timeoutMs) {
            p.kill();
            p.waitForFinished(5000);
            r.output += QLatin1Char('\n') + (cancel && *cancel ? tr("Stopped.") : tr("Stopped: it ran longer than allowed."));
            return r;
        }
    }
    r.output += QString::fromUtf8(p.readAll());
    r.exitCode = p.exitCode();
    r.ok = p.exitStatus() == QProcess::NormalExit && r.exitCode == 0;
    return r;
}

bool PluginManager::versionAtLeast(const QString &have, const QString &need)
{
    const QStringList a = have.split(QLatin1Char('.')), b = need.split(QLatin1Char('.'));
    for (int i = 0; i < std::max(a.size(), b.size()); ++i) {
        const int x = a.value(i).toInt(), y = b.value(i).toInt();
        if (x != y)
            return x > y;
    }
    return true;
}

} // namespace cartova
