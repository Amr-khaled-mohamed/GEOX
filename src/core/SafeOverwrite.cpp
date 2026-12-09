#include "core/SafeOverwrite.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QObject>

namespace cartova::safety {

bool keepCopyBeforeOverwrite(const QString &path, QString *backupPath, QString *error)
{
    const QFileInfo fi(path);
    if (!fi.exists() || fi.isDir())
        return true;
    QDir dir(fi.absolutePath());
    if (!dir.mkpath(QStringLiteral("GEOX_overwrite_backups"))) {
        if (error)
            *error = QObject::tr("Cannot create the backup folder in %1.").arg(QDir::toNativeSeparators(fi.absolutePath()));
        return false;
    }
    const QDir bak(dir.filePath(QStringLiteral("GEOX_overwrite_backups")));
    const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss"));
    QString first;
    for (const QString &name : dir.entryList({fi.completeBaseName() + QStringLiteral(".*")}, QDir::Files)) {
        const QFileInfo f(dir.filePath(name));
        if (f.completeBaseName().compare(fi.completeBaseName(), Qt::CaseInsensitive) != 0)
            continue;
        QString to = bak.filePath(QStringLiteral("%1_%2.%3").arg(f.completeBaseName(), stamp, f.suffix()));
        for (int n = 2; QFileInfo::exists(to); ++n)
            to = bak.filePath(QStringLiteral("%1_%2_%3.%4").arg(f.completeBaseName(), stamp).arg(n).arg(f.suffix()));
        if (!QFile::copy(f.absoluteFilePath(), to)) {
            if (error)
                *error = QObject::tr("Cannot keep a copy of %1.").arg(QDir::toNativeSeparators(f.absoluteFilePath()));
            return false;
        }
        if (f.suffix().compare(fi.suffix(), Qt::CaseInsensitive) == 0)
            first = to;
    }
    if (backupPath)
        *backupPath = first;
    return true;
}

} // namespace cartova::safety
