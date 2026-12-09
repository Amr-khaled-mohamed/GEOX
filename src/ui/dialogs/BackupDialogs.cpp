#include "ui/dialogs/BackupDialogs.h"

#include "db/Credentials.h"
#include "db/Enterprise.h"
#include "db/PgBackup.h"
#include "gdb/GdbManager.h"

#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QStandardPaths>
#include <QThread>
#include <QToolButton>
#include <QVBoxLayout>

namespace cartova {

namespace {
QString stamp() { return QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss")); }
QString defaultBackupFolder()
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).filePath(QStringLiteral("GEOX Backups"));
}
} // namespace

BackupDialog::BackupDialog(Mode mode, const QString &path, QWidget *parent) : QDialog(parent), m_mode(mode), m_path(path)
{
    build();
}

BackupDialog::BackupDialog(Mode mode, const PgConnectionInfo &info, QWidget *parent)
    : QDialog(parent), m_mode(mode), m_info(info)
{
    build();
}

QLineEdit *BackupDialog::addPathRow(const QString &label, const QString &value, bool folder, bool save, const QString &filter)
{
    auto *row = new QWidget(this);
    auto *h = new QHBoxLayout(row);
    h->setContentsMargins(0, 0, 0, 0);
    auto *edit = new QLineEdit(QDir::toNativeSeparators(value), row);
    auto *browse = new QToolButton(row);
    browse->setText(QStringLiteral("..."));
    h->addWidget(edit, 1);
    h->addWidget(browse);
    m_form->addRow(label, row);
    connect(browse, &QToolButton::clicked, this, [this, edit, folder, save, filter] {
        const QString start = edit->text();
        QString p = folder ? QFileDialog::getExistingDirectory(this, QString(), start)
                    : save ? QFileDialog::getSaveFileName(this, QString(), start, filter)
                           : QFileDialog::getOpenFileName(this, QString(), start, filter);
        if (!p.isEmpty()) {
            edit->setText(QDir::toNativeSeparators(p));
            refreshPreview();
        }
    });
    connect(edit, &QLineEdit::editingFinished, this, &BackupDialog::refreshPreview);
    return edit;
}

void BackupDialog::build()
{
    resize(720, 560);
    auto *v = new QVBoxLayout(this);
    m_form = new QFormLayout;
    v->addLayout(m_form);
    auto *intro = new QLabel(this);
    intro->setWordWrap(true);
    intro->setObjectName("PaneHint");
    switch (m_mode) {
    case Mode::GdbBackup: {
        const QFileInfo fi(m_path);
        setWindowTitle(tr("Backup Geodatabase — %1").arg(fi.fileName()));
        intro->setText(tr("Copies the whole File Geodatabase (feature datasets, classes, tables, domains, subtypes, "
                          "attribute rules, relationship classes) and verifies the copy item by item. A manifest and "
                          "a log are written next to the backup."));
        m_form->addRow(tr("Geodatabase:"), new QLabel(QDir::toNativeSeparators(m_path), this));
        m_target = addPathRow(tr("Backup folder:"), fi.dir().filePath(QStringLiteral("Backups")), true, false, {});
        m_name = new QLineEdit(fi.completeBaseName() + QStringLiteral("_") + stamp() + QStringLiteral(".gdb"), this);
        m_form->addRow(tr("Backup name:"), m_name);
        break;
    }
    case Mode::GdbRestore: {
        setWindowTitle(tr("Restore Geodatabase"));
        intro->setText(tr("Restores a geodatabase backup to a NEW location; existing geodatabases are never "
                          "overwritten. The result is checked against the backup's manifest."));
        const bool isGdb = m_path.endsWith(QLatin1String(".gdb"), Qt::CaseInsensitive);
        m_source = addPathRow(tr("Backup (.gdb):"), isGdb ? m_path : QString(), true, false, {});
        m_target = addPathRow(tr("Restore into folder:"), isGdb ? QFileInfo(m_path).absolutePath() : m_path, true, false, {});
        m_name = new QLineEdit(this);
        m_form->addRow(tr("New geodatabase name:"), m_name);
        break;
    }
    case Mode::DbBackup: {
        setWindowTitle(tr("Backup Database — %1").arg(m_info.database));
        intro->setText(tr("Backs up the whole database with PostgreSQL's pg_dump (custom format). For an Esri "
                          "enterprise geodatabase this includes the sde system tables that hold domains, subtypes, "
                          "attribute rules and relationship classes. Row counts of every table are recorded and checked."));
        m_form->addRow(tr("Database:"), new QLabel(QStringLiteral("%1 @ %2:%3").arg(m_info.database, m_info.host).arg(m_info.port), this));
        m_target = addPathRow(tr("Backup file:"),
                              QDir(defaultBackupFolder()).filePath(QStringLiteral("%1_%2.backup").arg(m_info.database, stamp())),
                              false, true, tr("PostgreSQL backup (*.backup *.dump)"));
        m_option = new QCheckBox(tr("Verify by test restore (restores into a temporary database, compares every "
                                    "row count, then drops it; needs the CREATEDB privilege)"), this);
        const bool protectedDb = enterprise::isReadOnlyDatabase(m_info.database);
        m_option->setChecked(!protectedDb);
        m_option->setEnabled(!protectedDb);
        if (protectedDb)
            m_option->setToolTip(tr("%1 is protected: nothing is created on its server.").arg(m_info.database));
        m_form->addRow(m_option);
        break;
    }
    case Mode::DbRestore: {
        setWindowTitle(tr("Restore Database — %1").arg(m_info.host));
        intro->setText(tr("Restores a pg_dump backup into a NEW database on this server (an existing database is "
                          "never overwritten). For an Esri enterprise geodatabase, the sde login role and the data "
                          "owners must exist on the server first, and keep ownership (leave the option off)."));
        m_source = addPathRow(tr("Backup file:"), defaultBackupFolder(), false, false,
                              tr("PostgreSQL backup (*.backup *.dump);;All files (*)"));
        m_name = new QLineEdit(this);
        m_form->addRow(tr("New database name:"), m_name);
        m_option = new QCheckBox(tr("Do not restore ownership and privileges (--no-owner): everything is owned by "
                                    "the connected user"), this);
        m_form->addRow(m_option);
        break;
    }
    }
    v->insertWidget(0, intro);
    if (m_mode == Mode::GdbRestore || m_mode == Mode::DbRestore) {
        v->addWidget(new QLabel(tr("Preview of the backup:"), this));
        m_preview = new QPlainTextEdit(this);
        m_preview->setReadOnly(true);
        m_preview->setMaximumHeight(160);
        v->addWidget(m_preview);
    }
    v->addWidget(new QLabel(tr("Log:"), this));
    m_log = new QPlainTextEdit(this);
    m_log->setReadOnly(true);
    m_log->setLineWrapMode(QPlainTextEdit::NoWrap);
    v->addWidget(m_log, 1);
    m_status = new QLabel(this);
    v->addWidget(m_status);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    m_run = buttons->addButton(m_mode == Mode::GdbBackup || m_mode == Mode::DbBackup ? tr("Back Up") : tr("Restore"),
                               QDialogButtonBox::AcceptRole);
    m_run->setDefault(true);
    v->addWidget(buttons);
    connect(m_run, &QPushButton::clicked, this, &BackupDialog::run);
    connect(buttons, &QDialogButtonBox::rejected, this, [this] {
        if (!m_running)
            reject();
    });
    refreshPreview();
}

void BackupDialog::refreshPreview()
{
    if (!m_preview || !m_source)
        return;
    const QString src = QDir::fromNativeSeparators(m_source->text().trimmed());
    QString err;
    QStringList lines;
    if (m_mode == Mode::GdbRestore) {
        if (src.endsWith(QLatin1String(".gdb"), Qt::CaseInsensitive) && QFileInfo(src).isDir()) {
            lines = gdb::previewBackup(src, &err);
            if (m_name->text().isEmpty())
                m_name->setText(QFileInfo(src).completeBaseName() + QStringLiteral("_restored.gdb"));
        } else {
            lines << tr("Choose a backup .gdb folder.");
        }
    } else if (QFileInfo(src).isFile()) {
        lines = pgbackup::preview(src, &err);
        if (m_name->text().isEmpty()) {
            QString db;
            pgbackup::readManifest(src + QStringLiteral(".manifest.json"), &db);
            m_name->setText((db.isEmpty() ? QStringLiteral("restored") : db) + QStringLiteral("_restored"));
        }
    } else {
        lines << tr("Choose a backup file.");
    }
    if (!err.isEmpty())
        lines << err;
    m_preview->setPlainText(lines.join(QLatin1Char('\n')));
}

void BackupDialog::append(const QString &line)
{
    m_log->appendPlainText(line);
}

void BackupDialog::run()
{
    if (m_running)
        return;
    m_log->clear();
    const QString target = m_target ? QDir::fromNativeSeparators(m_target->text().trimmed()) : QString();
    const QString source = m_source ? QDir::fromNativeSeparators(m_source->text().trimmed()) : QString();
    const QString name = m_name ? m_name->text().trimmed() : QString();
    const bool option = m_option && m_option->isChecked();
    QString password;
    if (m_mode == Mode::DbBackup || m_mode == Mode::DbRestore) {
        QString user;
        credentials::load(m_info.name, &user, &password); // stays in memory; given to the child process only
    }
    std::function<QPair<bool, QStringList>(const pgbackup::Progress &)> job;
    switch (m_mode) {
    case Mode::GdbBackup:
        if (target.isEmpty() || name.isEmpty())
            return;
        QDir().mkpath(target);
        job = [path = m_path, target, name](const pgbackup::Progress &) {
            QStringList log;
            QString n = name;
            if (!n.endsWith(QLatin1String(".gdb"), Qt::CaseInsensitive))
                n += QStringLiteral(".gdb");
            const bool ok = gdb::backupTo(path, QDir(target).filePath(n), &log);
            return qMakePair(ok, log);
        };
        break;
    case Mode::GdbRestore:
        if (source.isEmpty() || target.isEmpty() || name.isEmpty())
            return;
        job = [source, target, name](const pgbackup::Progress &) {
            QStringList log;
            QString n = name;
            if (!n.endsWith(QLatin1String(".gdb"), Qt::CaseInsensitive))
                n += QStringLiteral(".gdb");
            const bool ok = gdb::restoreTo(source, QDir(target).filePath(n), &log);
            return qMakePair(ok, log);
        };
        break;
    case Mode::DbBackup:
        if (target.isEmpty())
            return;
        job = [info = m_info, target, option, password](const pgbackup::Progress &p) {
            const pgbackup::Result r = pgbackup::backup(info, password, target, option, p);
            return qMakePair(r.ok, r.log);
        };
        break;
    case Mode::DbRestore:
        if (source.isEmpty() || name.isEmpty())
            return;
        job = [info = m_info, source, name, option, password](const pgbackup::Progress &p) {
            const pgbackup::Result r = pgbackup::restore(info, password, source, name, option, p);
            return qMakePair(r.ok, r.log);
        };
        break;
    }
    m_running = true;
    m_run->setEnabled(false);
    m_status->setText(tr("Working... (the log updates as it goes)"));
    QPointer<BackupDialog> self(this);
    QThread *t = QThread::create([self, job] {
        const auto progress = [self](const QString &line) {
            QMetaObject::invokeMethod(qApp, [self, line] {
                if (self)
                    self->append(line);
            });
        };
        const auto result = job(progress);
        QMetaObject::invokeMethod(qApp, [self, result] {
            if (!self)
                return;
            self->m_log->clear();
            for (const QString &l : result.second)
                self->append(l);
            self->m_status->setText(result.first ? tr("✔ Completed and verified.") : tr("✖ Not verified; see the log."));
            self->m_running = false;
            self->m_run->setEnabled(true);
        });
    });
    connect(t, &QThread::finished, t, &QObject::deleteLater);
    t->start();
}

} // namespace cartova
