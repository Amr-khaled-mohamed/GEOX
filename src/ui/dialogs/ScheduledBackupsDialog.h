#pragma once

#include "db/BackupScheduler.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QStackedWidget;
class QTimeEdit;
class QTreeWidget;

namespace cartova {

// Project ▸ Backups: scheduled backups of geodatabases (File GDB, GeoPackage / files, enterprise
// databases such as SDE). A list of jobs on the left, the selected job on the right; changes are
// saved as they are made.
class ScheduledBackupsDialog : public QDialog {
    Q_OBJECT
public:
    ScheduledBackupsDialog(BackupScheduler *scheduler, QWidget *parent = nullptr);
    // Starts a new job for this source (Catalog ▸ Schedule Backup...).
    void addJobFor(BackupScheduler::Kind kind, const QString &source);

private:
    void rebuildList();
    void showJob(int row);
    void storeJob();
    void addJob();
    void removeJob();
    void updateStatus();
    int currentRow() const;

    BackupScheduler *m_scheduler;
    QVector<BackupScheduler::Job> m_jobs;
    bool m_loading = false;
    QTreeWidget *m_list = nullptr;
    QWidget *m_form = nullptr;
    QLineEdit *m_name = nullptr;
    QComboBox *m_kind = nullptr;
    QStackedWidget *m_sourceStack = nullptr;
    QLineEdit *m_path = nullptr;
    QComboBox *m_connection = nullptr;
    QLineEdit *m_folder = nullptr;
    QComboBox *m_every = nullptr;
    QSpinBox *m_interval = nullptr;
    QTimeEdit *m_at = nullptr;
    QComboBox *m_weekday = nullptr;
    QSpinBox *m_keep = nullptr;
    QCheckBox *m_enabled = nullptr;
    QLabel *m_status = nullptr;
    QPushButton *m_runNow = nullptr;
    QPushButton *m_remove = nullptr;
    QPushButton *m_openFolder = nullptr;
    QCheckBox *m_windowsTask = nullptr;
};

} // namespace cartova
