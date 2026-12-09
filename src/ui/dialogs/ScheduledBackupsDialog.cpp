#include "ui/dialogs/ScheduledBackupsDialog.h"

#include "ui/dialogs/DatabaseDialogs.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTimeEdit>
#include <QToolButton>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

namespace cartova {

namespace {
QString defaultFolder()
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).filePath(QStringLiteral("GEOX Backups"));
}
} // namespace

ScheduledBackupsDialog::ScheduledBackupsDialog(BackupScheduler *scheduler, QWidget *parent)
    : QDialog(parent), m_scheduler(scheduler)
{
    setWindowTitle(tr("Scheduled Backups"));
    resize(1040, 540);
    auto *v = new QVBoxLayout(this);
    auto *intro = new QLabel(tr("GEOX backs up these geodatabases on their schedule: a File Geodatabase is copied and "
                                "verified, a GeoPackage or other file is copied and checked, a database connection "
                                "(an SDE enterprise geodatabase, PostgreSQL) is saved complete with pg_dump, so "
                                "Restore Database can restore it. Backups only read the source. Each backup is a new "
                                "time-stamped item; only this job's oldest ones are removed."), this);
    intro->setWordWrap(true);
    v->addWidget(intro);

    auto *h = new QHBoxLayout;
    v->addLayout(h, 1);
    auto *left = new QVBoxLayout;
    h->addLayout(left, 4);
    m_list = new QTreeWidget(this);
    m_list->setHeaderLabels({tr("Backup"), tr("Schedule"), tr("Last backup"), tr("Next")});
    m_list->setRootIsDecorated(false);
    m_list->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    left->addWidget(m_list, 1);
    auto *row = new QHBoxLayout;
    auto *add = new QPushButton(tr("New Backup"), this);
    m_remove = new QPushButton(tr("Delete"), this);
    m_runNow = new QPushButton(tr("Back Up Now"), this);
    m_openFolder = new QPushButton(tr("Open Folder"), this);
    row->addWidget(add);
    row->addWidget(m_remove);
    row->addStretch(1);
    row->addWidget(m_runNow);
    row->addWidget(m_openFolder);
    left->addLayout(row);

    m_form = new QWidget(this);
    h->addWidget(m_form, 2);
    auto *f = new QFormLayout(m_form);
    m_name = new QLineEdit(m_form);
    f->addRow(tr("Name:"), m_name);
    m_kind = new QComboBox(m_form);
    m_kind->addItem(tr("File Geodatabase (.gdb)"), int(BackupScheduler::Kind::FileGdb));
    m_kind->addItem(tr("GeoPackage / Shapefile / other file"), int(BackupScheduler::Kind::File));
    m_kind->addItem(tr("Database connection (SDE / PostgreSQL)"), int(BackupScheduler::Kind::Database));
    f->addRow(tr("Geodatabase:"), m_kind);
    m_sourceStack = new QStackedWidget(m_form);
    {
        auto *w = new QWidget(m_sourceStack);
        auto *l = new QHBoxLayout(w);
        l->setContentsMargins(0, 0, 0, 0);
        m_path = new QLineEdit(w);
        auto *b = new QToolButton(w);
        b->setText(QStringLiteral("..."));
        l->addWidget(m_path, 1);
        l->addWidget(b);
        connect(b, &QToolButton::clicked, this, [this] {
            QString p;
            if (BackupScheduler::Kind(m_kind->currentData().toInt()) == BackupScheduler::Kind::FileGdb)
                p = QFileDialog::getExistingDirectory(this, tr("File Geodatabase"), m_path->text());
            else
                p = QFileDialog::getOpenFileName(this, tr("Dataset"), m_path->text(),
                                                 tr("GIS data (*.gpkg *.sqlite *.shp *.geojson *.kml *.db);;All files (*)"));
            if (!p.isEmpty()) {
                m_path->setText(QDir::toNativeSeparators(p));
                if (m_name->text().isEmpty())
                    m_name->setText(QFileInfo(p).completeBaseName());
                storeJob();
            }
        });
        m_sourceStack->addWidget(w);
        m_connection = new QComboBox(m_sourceStack);
        for (const PgConnectionInfo &c : dbconnections::load())
            m_connection->addItem(QStringLiteral("%1  (%2 @ %3)").arg(c.name, c.database, c.host), c.name);
        m_sourceStack->addWidget(m_connection);
    }
    m_sourceStack->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    m_sourceStack->setFixedHeight(std::max(m_path->sizeHint().height(), m_connection->sizeHint().height()) + 2);
    f->addRow(tr("Source:"), m_sourceStack);
    {
        auto *w = new QWidget(m_form);
        auto *l = new QHBoxLayout(w);
        l->setContentsMargins(0, 0, 0, 0);
        m_folder = new QLineEdit(w);
        auto *b = new QToolButton(w);
        b->setText(QStringLiteral("..."));
        l->addWidget(m_folder, 1);
        l->addWidget(b);
        connect(b, &QToolButton::clicked, this, [this] {
            const QString p = QFileDialog::getExistingDirectory(this, tr("Backup folder"), m_folder->text());
            if (!p.isEmpty()) {
                m_folder->setText(QDir::toNativeSeparators(p));
                storeJob();
            }
        });
        f->addRow(tr("Backup folder:"), w);
    }
    m_every = new QComboBox(m_form);
    m_every->addItem(tr("Every N minutes"), int(BackupScheduler::Every::Minutes));
    m_every->addItem(tr("Every N hours"), int(BackupScheduler::Every::Hours));
    m_every->addItem(tr("Every day"), int(BackupScheduler::Every::Daily));
    m_every->addItem(tr("Every week"), int(BackupScheduler::Every::Weekly));
    f->addRow(tr("Schedule:"), m_every);
    m_interval = new QSpinBox(m_form);
    m_interval->setRange(1, 10000);
    f->addRow(tr("N:"), m_interval);
    m_at = new QTimeEdit(m_form);
    m_at->setDisplayFormat(QStringLiteral("HH:mm"));
    f->addRow(tr("At:"), m_at);
    m_weekday = new QComboBox(m_form);
    for (int d = 1; d <= 7; ++d)
        m_weekday->addItem(QLocale().dayName(d), d);
    f->addRow(tr("Day:"), m_weekday);
    m_keep = new QSpinBox(m_form);
    m_keep->setRange(0, 1000);
    m_keep->setSpecialValueText(tr("All"));
    f->addRow(tr("Keep the last:"), m_keep);
    m_enabled = new QCheckBox(tr("On"), m_form);
    f->addRow(tr("Scheduled:"), m_enabled);
    m_status = new QLabel(m_form);
    m_status->setWordWrap(true);
    m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    f->addRow(m_status);

    m_windowsTask = new QCheckBox(tr("Also back up while GEOX is closed (Windows Task Scheduler checks every 15 minutes "
                                     "while you are signed in to Windows)"), this);
    m_windowsTask->setChecked(BackupScheduler::windowsTaskExists());
    v->addWidget(m_windowsTask);
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Close, this);
    v->addWidget(bb);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);

    connect(m_windowsTask, &QCheckBox::toggled, this, [this](bool on) {
        if (const QString e = BackupScheduler::setWindowsTask(on); !e.isEmpty()) {
            QMessageBox::warning(this, windowTitle(), tr("The Windows task could not be changed:\n%1").arg(e));
            const QSignalBlocker b(m_windowsTask);
            m_windowsTask->setChecked(!on);
        }
    });
    connect(add, &QPushButton::clicked, this, &ScheduledBackupsDialog::addJob);
    connect(m_remove, &QPushButton::clicked, this, &ScheduledBackupsDialog::removeJob);
    connect(m_runNow, &QPushButton::clicked, this, [this] {
        const int r = currentRow();
        if (r < 0)
            return;
        storeJob();
        if (!m_scheduler->runNow(m_jobs[r].id))
            QMessageBox::information(this, windowTitle(), tr("Another backup is running; try again when it has finished."));
        updateStatus();
    });
    connect(m_openFolder, &QPushButton::clicked, this, [this] {
        const int r = currentRow();
        if (r >= 0) {
            QDir().mkpath(m_jobs[r].folder);
            QDesktopServices::openUrl(QUrl::fromLocalFile(m_jobs[r].folder));
        }
    });
    connect(m_list, &QTreeWidget::currentItemChanged, this, [this] { showJob(currentRow()); });
    for (QLineEdit *e : {m_name, m_path, m_folder})
        connect(e, &QLineEdit::editingFinished, this, &ScheduledBackupsDialog::storeJob);
    for (QComboBox *c : {m_kind, m_connection, m_every, m_weekday})
        connect(c, &QComboBox::currentIndexChanged, this, &ScheduledBackupsDialog::storeJob);
    for (QSpinBox *s : {m_interval, m_keep})
        connect(s, &QSpinBox::valueChanged, this, &ScheduledBackupsDialog::storeJob);
    connect(m_at, &QTimeEdit::timeChanged, this, &ScheduledBackupsDialog::storeJob);
    connect(m_enabled, &QCheckBox::toggled, this, &ScheduledBackupsDialog::storeJob);
    connect(m_scheduler, &BackupScheduler::jobsChanged, this, [this] {
        if (m_loading)
            return;
        // Keep what is shown; take the run results (last backup) from the scheduler.
        const QVector<BackupScheduler::Job> fresh = m_scheduler->jobs();
        for (BackupScheduler::Job &j : m_jobs)
            for (const BackupScheduler::Job &x : fresh)
                if (x.id == j.id) {
                    j.lastRun = x.lastRun;
                    j.lastOk = x.lastOk;
                    j.lastMessage = x.lastMessage;
                    j.lastItem = x.lastItem;
                }
        updateStatus();
    });
    connect(m_scheduler, &BackupScheduler::jobStarted, this, [this] { updateStatus(); });

    m_jobs = m_scheduler->jobs();
    rebuildList();
    if (!m_jobs.isEmpty())
        m_list->setCurrentItem(m_list->topLevelItem(0));
    showJob(currentRow());
}

int ScheduledBackupsDialog::currentRow() const
{
    QTreeWidgetItem *it = m_list->currentItem();
    return it ? m_list->indexOfTopLevelItem(it) : -1;
}

void ScheduledBackupsDialog::rebuildList()
{
    const int keep = currentRow();
    m_loading = true;
    m_list->clear();
    for (const BackupScheduler::Job &j : std::as_const(m_jobs))
        new QTreeWidgetItem(m_list, {j.name});
    m_loading = false;
    if (keep >= 0 && keep < m_list->topLevelItemCount())
        m_list->setCurrentItem(m_list->topLevelItem(keep));
    updateStatus();
}

void ScheduledBackupsDialog::updateStatus()
{
    const QString running = m_scheduler->runningJob();
    for (int i = 0; i < m_jobs.size() && i < m_list->topLevelItemCount(); ++i) {
        const BackupScheduler::Job &j = m_jobs[i];
        QTreeWidgetItem *it = m_list->topLevelItem(i);
        it->setText(0, j.name);
        it->setText(1, j.enabled ? BackupScheduler::describe(j) : tr("Off"));
        it->setText(2, j.id == running ? tr("Backing up...")
                       : j.lastRun.isValid()
                           ? QStringLiteral("%1 %2").arg(j.lastOk ? QStringLiteral("✔") : QStringLiteral("✖"),
                                                         QLocale().toString(j.lastRun, QLocale::ShortFormat))
                           : tr("Never"));
        it->setText(3, j.enabled ? QLocale().toString(BackupScheduler::nextRun(j), QLocale::ShortFormat) : QString());
    }
    const int r = currentRow();
    m_form->setEnabled(r >= 0);
    m_remove->setEnabled(r >= 0);
    m_runNow->setEnabled(r >= 0 && running.isEmpty());
    m_openFolder->setEnabled(r >= 0);
    if (r < 0) {
        m_status->setText(m_jobs.isEmpty() ? tr("No scheduled backups yet: click New Backup.") : QString());
        return;
    }
    const BackupScheduler::Job &j = m_jobs[r];
    QString s;
    if (j.id == running)
        s = tr("Backing up now...");
    else if (j.lastRun.isValid())
        s = tr("Last backup: %1 — %2\n%3\n%4")
                .arg(QLocale().toString(j.lastRun, QLocale::ShortFormat), j.lastOk ? tr("verified") : tr("FAILED"), j.lastMessage,
                     QDir::toNativeSeparators(j.lastItem));
    else
        s = tr("No backup yet.");
    if (j.enabled)
        s += QLatin1Char('\n') + tr("Next backup: %1").arg(QLocale().toString(BackupScheduler::nextRun(j), QLocale::ShortFormat));
    m_status->setText(s);
}

void ScheduledBackupsDialog::showJob(int row)
{
    m_loading = true;
    if (row >= 0 && row < m_jobs.size()) {
        const BackupScheduler::Job &j = m_jobs[row];
        m_name->setText(j.name);
        m_kind->setCurrentIndex(m_kind->findData(int(j.kind)));
        m_sourceStack->setCurrentIndex(j.kind == BackupScheduler::Kind::Database ? 1 : 0);
        if (j.kind == BackupScheduler::Kind::Database) {
            int i = m_connection->findData(j.source);
            if (i < 0 && !j.source.isEmpty()) {
                m_connection->addItem(tr("%1 (missing)").arg(j.source), j.source);
                i = m_connection->count() - 1;
            }
            m_connection->setCurrentIndex(i);
            m_path->clear();
        } else {
            m_path->setText(QDir::toNativeSeparators(j.source));
        }
        m_folder->setText(QDir::toNativeSeparators(j.folder));
        m_every->setCurrentIndex(m_every->findData(int(j.every)));
        m_interval->setValue(j.interval);
        m_at->setTime(j.at);
        m_weekday->setCurrentIndex(m_weekday->findData(j.weekday));
        m_keep->setValue(j.keep);
        m_enabled->setChecked(j.enabled);
    }
    const auto every = BackupScheduler::Every(m_every->currentData().toInt());
    auto *f = static_cast<QFormLayout *>(m_form->layout());
    f->setRowVisible(m_interval, every == BackupScheduler::Every::Minutes || every == BackupScheduler::Every::Hours);
    f->setRowVisible(m_at, every == BackupScheduler::Every::Daily || every == BackupScheduler::Every::Weekly);
    f->setRowVisible(m_weekday, every == BackupScheduler::Every::Weekly);
    m_loading = false;
    updateStatus();
}

void ScheduledBackupsDialog::storeJob()
{
    if (m_loading)
        return;
    const int r = currentRow();
    if (r < 0 || r >= m_jobs.size())
        return;
    BackupScheduler::Job &j = m_jobs[r];
    const auto kind = BackupScheduler::Kind(m_kind->currentData().toInt());
    const bool kindChanged = kind != j.kind;
    j.name = m_name->text().trimmed().isEmpty() ? tr("Backup") : m_name->text().trimmed();
    j.kind = kind;
    if (kind == BackupScheduler::Kind::Database)
        j.source = kindChanged ? m_connection->currentData().toString() : m_connection->currentData().toString();
    else
        j.source = QDir::fromNativeSeparators(m_path->text().trimmed());
    j.folder = QDir::fromNativeSeparators(m_folder->text().trimmed());
    const auto every = BackupScheduler::Every(m_every->currentData().toInt());
    if (every != j.every && (every == BackupScheduler::Every::Minutes) && m_interval->value() < 15) {
        const QSignalBlocker b(m_interval);
        m_interval->setValue(60); // a sensible start for "every N minutes"
    }
    j.every = every;
    j.interval = m_interval->value();
    j.at = m_at->time();
    j.weekday = m_weekday->currentData().toInt();
    j.keep = m_keep->value();
    j.enabled = m_enabled->isChecked();
    m_loading = true;
    m_scheduler->setJobs(m_jobs);
    m_jobs = m_scheduler->jobs(); // ids / creation times
    m_loading = false;
    if (kindChanged)
        showJob(r);
    else {
        auto *f = static_cast<QFormLayout *>(m_form->layout());
        f->setRowVisible(m_interval, every == BackupScheduler::Every::Minutes || every == BackupScheduler::Every::Hours);
        f->setRowVisible(m_at, every == BackupScheduler::Every::Daily || every == BackupScheduler::Every::Weekly);
        f->setRowVisible(m_weekday, every == BackupScheduler::Every::Weekly);
        updateStatus();
    }
}

void ScheduledBackupsDialog::addJob()
{
    BackupScheduler::Job j;
    j.name = tr("Backup %1").arg(m_jobs.size() + 1);
    j.folder = defaultFolder();
    j.created = QDateTime::currentDateTime();
    m_jobs << j;
    m_scheduler->setJobs(m_jobs);
    m_jobs = m_scheduler->jobs();
    rebuildList();
    m_list->setCurrentItem(m_list->topLevelItem(m_list->topLevelItemCount() - 1));
    m_name->setFocus();
    m_name->selectAll();
}

void ScheduledBackupsDialog::addJobFor(BackupScheduler::Kind kind, const QString &source)
{
    addJob();
    BackupScheduler::Job &j = m_jobs.last();
    j.kind = kind;
    j.source = kind == BackupScheduler::Kind::Database ? source : QDir::fromNativeSeparators(source);
    j.name = kind == BackupScheduler::Kind::Database ? source : QFileInfo(j.source).completeBaseName();
    if (kind != BackupScheduler::Kind::Database)
        j.folder = QDir(QFileInfo(j.source).absolutePath()).filePath(QStringLiteral("Backups"));
    m_scheduler->setJobs(m_jobs);
    m_jobs = m_scheduler->jobs();
    rebuildList();
    m_list->setCurrentItem(m_list->topLevelItem(m_list->topLevelItemCount() - 1));
    showJob(currentRow());
}

void ScheduledBackupsDialog::removeJob()
{
    const int r = currentRow();
    if (r < 0)
        return;
    if (QMessageBox::question(this, windowTitle(),
                              tr("Delete the scheduled backup \"%1\"?\nThe backups already made stay in %2.")
                                  .arg(m_jobs[r].name, QDir::toNativeSeparators(m_jobs[r].folder))) != QMessageBox::Yes)
        return;
    m_jobs.removeAt(r);
    m_scheduler->setJobs(m_jobs);
    m_jobs = m_scheduler->jobs();
    rebuildList();
    showJob(currentRow());
}

} // namespace cartova
