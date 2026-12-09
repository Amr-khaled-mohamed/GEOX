#include "db/PgConnection.h"

#include <QObject>

#include <libpq-fe.h>

#include <vector>

namespace cartova {

namespace {
// conninfo values are single-quoted with \ and ' escaped (libpq rules).
QString q(const QString &v)
{
    QString s = v;
    s.replace(QLatin1Char('\\'), QStringLiteral("\\\\")).replace(QLatin1Char('\''), QStringLiteral("\\'"));
    return QLatin1Char('\'') + s + QLatin1Char('\'');
}
} // namespace

QString PgConnectionInfo::connectionString(const QString &password) const
{
    return QStringLiteral("host=%1 port=%2 dbname=%3 user=%4 password=%5 sslmode=%6 connect_timeout=8 "
                          "application_name='Cartova'")
        .arg(q(host))
        .arg(port)
        .arg(q(database), q(user), q(password), q(sslMode));
}

QString PgConnectionInfo::gdalSource(const QString &password, const QString &schema, const QString &table) const
{
    return QStringLiteral("PG:%1 tables=%2.%3").arg(connectionString(password), schema, table);
}

PgConnection::~PgConnection()
{
    if (m_conn)
        PQfinish(m_conn);
}

std::unique_ptr<PgConnection> PgConnection::open(const PgConnectionInfo &info, const QString &password, QString *error)
{
    return openConninfo(info.connectionString(password).toUtf8(), error);
}

std::unique_ptr<PgConnection> PgConnection::openConninfo(const QByteArray &conninfo, QString *error)
{
    std::unique_ptr<PgConnection> c(new PgConnection());
    c->m_conn = PQconnectdb(conninfo.constData());
    if (PQstatus(c->m_conn) != CONNECTION_OK) {
        if (error)
            *error = QString::fromUtf8(PQerrorMessage(c->m_conn)).trimmed();
        return nullptr;
    }
    PQsetClientEncoding(c->m_conn, "UTF8");
    c->exec(QStringLiteral("SET statement_timeout = '120s'"));
    return c;
}

bool PgConnection::exec(const QString &sql, QString *error)
{
    PGresult *r = PQexec(m_conn, sql.toUtf8().constData());
    const ExecStatusType st = PQresultStatus(r);
    const bool ok = st == PGRES_COMMAND_OK || st == PGRES_TUPLES_OK;
    if (!ok && error)
        *error = QString::fromUtf8(PQresultErrorMessage(r)).trimmed();
    PQclear(r);
    return ok;
}

QList<QVariantList> PgConnection::query(const QString &sql, const QStringList &params, QString *error)
{
    QList<QVariantList> rows;
    std::vector<QByteArray> store;
    std::vector<const char *> values;
    for (const QString &p : params) {
        store.push_back(p.toUtf8());
        values.push_back(store.back().constData());
    }
    PGresult *r = PQexecParams(m_conn, sql.toUtf8().constData(), int(values.size()), nullptr,
                               values.empty() ? nullptr : values.data(), nullptr, nullptr, 0);
    const ExecStatusType st = PQresultStatus(r);
    if (st != PGRES_TUPLES_OK && st != PGRES_COMMAND_OK) {
        if (error)
            *error = QString::fromUtf8(PQresultErrorMessage(r)).trimmed();
        PQclear(r);
        return rows;
    }
    for (int i = 0; i < PQntuples(r); ++i) {
        QVariantList row;
        for (int j = 0; j < PQnfields(r); ++j)
            row << (PQgetisnull(r, i, j) ? QVariant() : QVariant(QString::fromUtf8(PQgetvalue(r, i, j))));
        rows << row;
    }
    PQclear(r);
    return rows;
}

QString PgConnection::scalar(const QString &sql, const QStringList &params, QString *error)
{
    const auto rows = query(sql, params, error);
    return rows.isEmpty() || rows.first().isEmpty() ? QString() : rows.first().first().toString();
}

QString PgConnection::serverVersion() { return scalar(QStringLiteral("SHOW server_version")); }

QString PgConnection::postgisVersion()
{
    return scalar(QStringLiteral("SELECT extversion FROM pg_extension WHERE extname = 'postgis'"));
}

QList<PgTableInfo> PgConnection::spatialTables()
{
    QList<PgTableInfo> out;
    if (postgisVersion().isEmpty())
        return out;
    const auto rows = query(QStringLiteral("SELECT f_table_schema, f_table_name, f_geometry_column, type, srid "
                                           "FROM geometry_columns ORDER BY 1, 2"));
    for (const QVariantList &r : rows)
        out << PgTableInfo{r.value(0).toString(), r.value(1).toString(), r.value(2).toString(), r.value(3).toString(),
                           r.value(4).toInt()};
    return out;
}

} // namespace cartova
