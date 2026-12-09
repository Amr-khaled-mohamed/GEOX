#pragma once

#include "db/PgConnection.h"

#include <QDialog>
#include <functional>

class QCheckBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;

namespace cartova {

// Backup & Restore (CR2 §4): one dialog for the four jobs. Each job runs off the UI thread and
// streams its log; the log is also written next to the backup. Restores always create something
// new (a new .gdb folder / a new database) and are verified against the backup's manifest.
class BackupDialog : public QDialog {
    Q_OBJECT
public:
    enum class Mode { GdbBackup, GdbRestore, DbBackup, DbRestore };
    // GdbBackup: `path` = the .gdb to back up. GdbRestore: `path` = a folder to look in / a backup.
    BackupDialog(Mode mode, const QString &path, QWidget *parent = nullptr);
    // DbBackup / DbRestore on a saved database connection.
    BackupDialog(Mode mode, const PgConnectionInfo &info, QWidget *parent = nullptr);

private:
    void build();
    void refreshPreview();
    void run();
    void append(const QString &line);
    QLineEdit *addPathRow(const QString &label, const QString &value, bool folder, bool save, const QString &filter);

    Mode m_mode;
    QString m_path;
    PgConnectionInfo m_info;
    QFormLayout *m_form = nullptr;
    QLineEdit *m_source = nullptr; // backup to restore
    QLineEdit *m_target = nullptr; // backup file / .gdb / folder
    QLineEdit *m_name = nullptr;   // new .gdb name / new database name
    QCheckBox *m_option = nullptr; // test restore / no owner
    QPlainTextEdit *m_preview = nullptr;
    QPlainTextEdit *m_log = nullptr;
    QLabel *m_status = nullptr;
    QPushButton *m_run = nullptr;
    bool m_running = false;
};

} // namespace cartova
