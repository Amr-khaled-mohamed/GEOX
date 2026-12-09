#pragma once

#include <QList>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <memory>

typedef struct pg_conn PGconn;

namespace cartova {

// Saved connection definition (Catalog ▸ Connections). The password is NOT stored here.
struct PgConnectionInfo {
    QString name;        // display name, also the credential target
    QString host = QStringLiteral("localhost");
    int port = 5432;
    QString database = QStringLiteral("cartova");
    QString user;
    QString sslMode = QStringLiteral("prefer"); // disable/allow/prefer/require/verify-ca/verify-full
    QString connectionString(const QString &password) const;
    // GDAL "PG:" source for a table (password supplied via PGPASSWORD-free conninfo).
    QString gdalSource(const QString &password, const QString &schema, const QString &table) const;
};

struct PgTableInfo {
    QString schema, table, geometryColumn, geometryType;
    int srid = 0;
};

// Thin libpq wrapper (spec §19): parameterised queries only, statement timeout, clear errors.
class PgConnection {
public:
    ~PgConnection();
    static std::unique_ptr<PgConnection> open(const PgConnectionInfo &info, const QString &password, QString *error);
    // From a libpq conninfo string ("host=... dbname=... password=...").
    static std::unique_ptr<PgConnection> openConninfo(const QByteArray &conninfo, QString *error);

    bool exec(const QString &sql, QString *error = nullptr);
    // Rows as lists of strings (NULL -> invalid QVariant). Parameters are bound ($1, $2, ...).
    QList<QVariantList> query(const QString &sql, const QStringList &params = {}, QString *error = nullptr);
    QString scalar(const QString &sql, const QStringList &params = {}, QString *error = nullptr);

    QString serverVersion();          // "18.0"
    QString postgisVersion();         // empty if the extension is not installed in this database
    QList<PgTableInfo> spatialTables();
    PGconn *raw() const { return m_conn; }

private:
    PgConnection() = default;
    PGconn *m_conn = nullptr;
};

} // namespace cartova
