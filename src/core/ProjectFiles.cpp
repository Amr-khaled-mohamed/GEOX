#include "core/ProjectFiles.h"

#include "gdb/GdbManager.h"

#include <QDir>
#include <QFileInfo>
#include <QObject>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>

namespace cartova::projects {

namespace {
QString tr(const char *s) { return QObject::tr(s); }
constexpr int kMaxRecent = 20;
} // namespace

QString defaultLocation()
{
    return QDir::cleanPath(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) +
                           QStringLiteral("/GEOX/Projects"));
}

bool validName(const QString &name)
{
    // Also used as the geodatabase name: letter first, letters / digits / underscore.
    return QRegularExpression(QStringLiteral("^[A-Za-z][A-Za-z0-9_]{0,79}$")).match(name).hasMatch();
}

QString nextFreeName(const QString &location)
{
    const QDir dir(location);
    for (int n = 0;; ++n) {
        const QString name = n == 0 ? QStringLiteral("MyProject") : QStringLiteral("MyProject%1").arg(n);
        if (!dir.exists(name) && !dir.exists(name + QStringLiteral(".geox")) && !dir.exists(name + QStringLiteral(".cartova")) && !dir.exists(name + QStringLiteral(".gdb")))
            return name;
    }
}

Created create(const QString &name, const QString &location, bool newFolder)
{
    Created c;
    if (!validName(name)) {
        c.error = tr("The project name must start with a letter and use only letters, digits and _ (it also names "
                     "the project geodatabase).");
        return c;
    }
    if (location.trimmed().isEmpty()) {
        c.error = tr("Choose a location for the project.");
        return c;
    }
    c.folder = QDir::cleanPath(newFolder ? QDir(location).filePath(name) : location);
    if (newFolder && QFileInfo::exists(c.folder) && !QDir(c.folder).isEmpty()) {
        c.error = tr("The folder %1 already exists and is not empty. Choose another name.").arg(QDir::toNativeSeparators(c.folder));
        return c;
    }
    c.projectFile = QDir(c.folder).filePath(name + QStringLiteral(".geox"));
    c.gdb = QDir(c.folder).filePath(name + QStringLiteral(".gdb"));
    if (QFileInfo::exists(c.projectFile) || QFileInfo::exists(c.gdb)) {
        c.error = tr("A project or geodatabase named %1 already exists in %2.").arg(name, QDir::toNativeSeparators(c.folder));
        return c;
    }
    if (!QDir().mkpath(c.folder)) {
        c.error = tr("Cannot create the folder %1.").arg(QDir::toNativeSeparators(c.folder));
        return c;
    }
    if (const QString e = gdb::createFileGdb(c.gdb); !e.isEmpty()) {
        c.error = tr("Cannot create the project geodatabase: %1").arg(e);
        return c;
    }
    return c;
}

QString ensureDefaultGdb(const QString &projectFile, QString *error)
{
    const QFileInfo fi(projectFile);
    QString base = fi.completeBaseName();
    base.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9_]")), QStringLiteral("_"));
    if (base.isEmpty() || !base.at(0).isLetter())
        base.prepend(QLatin1Char('P'));
    const QString gdbPath = fi.absoluteDir().filePath(base + QStringLiteral(".gdb"));
    if (QFileInfo::exists(gdbPath))
        return gdbPath; // reuse the geodatabase already next to the project
    if (const QString e = gdb::createFileGdb(gdbPath); !e.isEmpty()) {
        if (error)
            *error = e;
        return {};
    }
    return gdbPath;
}

QStringList recent()
{
    QStringList out;
    for (const QString &p : QSettings().value(QStringLiteral("projects/recent")).toStringList())
        if (QFileInfo::exists(p) && !out.contains(p, Qt::CaseInsensitive))
            out << p;
    return out;
}

void addRecent(const QString &projectFile)
{
    const QString p = QDir::cleanPath(QFileInfo(projectFile).absoluteFilePath());
    QStringList list = QSettings().value(QStringLiteral("projects/recent")).toStringList();
    list.removeIf([&](const QString &s) { return s.compare(p, Qt::CaseInsensitive) == 0; });
    list.prepend(p);
    while (list.size() > kMaxRecent)
        list.removeLast();
    QSettings().setValue(QStringLiteral("projects/recent"), list);
}

void removeRecent(const QString &projectFile)
{
    QStringList list = QSettings().value(QStringLiteral("projects/recent")).toStringList();
    list.removeIf([&](const QString &s) { return s.compare(projectFile, Qt::CaseInsensitive) == 0; });
    QSettings().setValue(QStringLiteral("projects/recent"), list);
}

} // namespace cartova::projects
