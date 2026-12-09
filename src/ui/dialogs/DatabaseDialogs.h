#pragma once

#include "db/PgConnection.h"

#include <QDialog>

class QComboBox;
class QLineEdit;
class QPlainTextEdit;
class QSpinBox;
class QCheckBox;
class QLabel;
class QTreeWidget;
class QPushButton;

namespace cartova {

// Saved database connections (QSettings "db/connections"); passwords in Windows Credential Manager.
namespace dbconnections {
QList<PgConnectionInfo> load();
void save(const QList<PgConnectionInfo> &list);
// Opens a connection using the stored password, and exports it to this process (PGPASSWORD) so
// GDAL "PG:" sources work without the password ever being written into project files.
std::unique_ptr<PgConnection> connect(const PgConnectionInfo &info, QString *error);
QString sourcePrefix(const PgConnectionInfo &info); // "PG:host=... sslmode=..."
QString gdalSource(const PgConnectionInfo &info, const QString &schema, const QString &table);
// Imports every vector layer of `dataset` (GDB, Shapefile, GeoPackage...) into schema `data` and
// enables multi-user editing on each new table. The source is only read. Returns a log.
QStringList importDataset(const PgConnectionInfo &info, const QString &dataset, bool *ok);
} // namespace dbconnections

// Catalog ▸ New Database Connection — laid out like Pro's Database Connection dialog:
// Connection Properties (platform, instance, authentication, user/password, database, connection
// name, additional properties) and Geodatabase Connection Properties (filled after Validate).
// OK is enabled once the connection has been validated, as in Pro.
class DatabaseConnectionDialog : public QDialog {
    Q_OBJECT
public:
    explicit DatabaseConnectionDialog(QWidget *parent = nullptr);
    PgConnectionInfo info() const;

private:
    void invalidate();
    void updateName();
    void loadDatabases();
    void validate();
    bool saveConnection();
    QString password() const;
    QComboBox *m_platform, *m_auth, *m_db, *m_ssl;
    QLineEdit *m_host, *m_user, *m_password, *m_name;
    QSpinBox *m_port;
    QCheckBox *m_remember;
    QWidget *m_more;
    QLabel *m_gdbInfo;
    QPushButton *m_ok;
    bool m_nameEdited = false;
};

// Insert ▸ Add Database: pick a saved connection, browse its spatial tables, add the checked ones.
class DatabaseBrowserDialog : public QDialog {
    Q_OBJECT
public:
    explicit DatabaseBrowserDialog(QWidget *parent = nullptr);
    QStringList selectedSources() const; // GDAL "PG:" sources (no password inside)
    QString connectionName() const;

private:
    void reloadConnections();
    void refreshTables();
    void enableEditing();
    QComboBox *m_conn;
    QTreeWidget *m_tables;
    QLabel *m_status;
};

// Project ▸ Create Cartova Enterprise (administrator, once per server).
class EnterpriseSetupDialog : public QDialog {
    Q_OBJECT
public:
    explicit EnterpriseSetupDialog(QWidget *parent = nullptr);

private:
    void run();
    QLineEdit *m_host, *m_adminUser, *m_adminPassword, *m_db;
    QSpinBox *m_port;
    QPlainTextEdit *m_log;
};

} // namespace cartova
