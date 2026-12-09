#include "db/Enterprise.h"

#include <QUrl>

#include <QObject>
#include <QRegularExpression>
#include <QSettings>
#include <QHash>
#include <QSet>

namespace cartova::enterprise {

namespace {
bool safeIdent(const QString &s) { return QRegularExpression(QStringLiteral("^[A-Za-z_][A-Za-z0-9_]{0,62}$")).match(s).hasMatch(); }
QString lit(QString s) { return QLatin1Char('\'') + s.replace(QLatin1Char('\''), QStringLiteral("''")) + QLatin1Char('\''); }

// Generic edit-tracking trigger: revision, editor tracking, audit and live notification.
const char *kTrackEdits = R"SQL(
CREATE OR REPLACE FUNCTION cartova.track_edits() RETURNS trigger LANGUAGE plpgsql AS $$
DECLARE
  gid_val text;
BEGIN
  IF TG_OP = 'INSERT' THEN
    NEW.cartova_rev := 1;
    NEW.created_by := session_user; NEW.created_at := now();
    NEW.modified_by := session_user; NEW.modified_at := now();
  ELSIF TG_OP = 'UPDATE' THEN
    NEW.cartova_rev := COALESCE(OLD.cartova_rev, 0) + 1;
    NEW.created_by := OLD.created_by; NEW.created_at := OLD.created_at;
    NEW.modified_by := session_user; NEW.modified_at := now();
  END IF;
  gid_val := CASE WHEN TG_OP = 'DELETE' THEN to_jsonb(OLD) ->> TG_ARGV[0] ELSE to_jsonb(NEW) ->> TG_ARGV[0] END;
  INSERT INTO cartova.audit(table_schema, table_name, gid, op, old_row, new_row, username)
  VALUES (TG_TABLE_SCHEMA, TG_TABLE_NAME, gid_val, TG_OP,
          CASE WHEN TG_OP <> 'INSERT' THEN to_jsonb(OLD) - 'geom' END,
          CASE WHEN TG_OP <> 'DELETE' THEN to_jsonb(NEW) - 'geom' END, session_user);
  PERFORM pg_notify('cartova_edits', json_build_object('schema', TG_TABLE_SCHEMA, 'table', TG_TABLE_NAME,
                    'gid', gid_val, 'op', TG_OP, 'user', session_user)::text);
  RETURN CASE WHEN TG_OP = 'DELETE' THEN OLD ELSE NEW END;
END $$;
)SQL";
} // namespace

SetupResult create(const PgConnectionInfo &admin, const QString &adminPassword, const QString &dbName,
                   const QString &testUser, const QString &testPassword)
{
    SetupResult r;
    if (!safeIdent(dbName) || (!testUser.isEmpty() && !safeIdent(testUser))) {
        r.log << QObject::tr("Invalid database or user name.");
        return r;
    }
    QString err;
    // 1. Database (connect to the maintenance database first)
    PgConnectionInfo maint = admin;
    maint.database = QStringLiteral("postgres");
    auto m = PgConnection::open(maint, adminPassword, &err);
    if (!m) {
        r.log << QObject::tr("Cannot connect as %1: %2").arg(admin.user, err);
        return r;
    }
    r.log << QObject::tr("Connected to PostgreSQL %1").arg(m->serverVersion());
    if (m->scalar(QStringLiteral("SELECT 1 FROM pg_database WHERE datname = $1"), {dbName}).isEmpty()) {
        if (!m->exec(QStringLiteral("CREATE DATABASE %1 ENCODING 'UTF8'").arg(dbName), &err)) {
            r.log << QObject::tr("Cannot create database: %1").arg(err);
            return r;
        }
        r.log << QObject::tr("Created database %1").arg(dbName);
    }
    // 2. Roles (cluster-wide)
    for (const char *role : {"cartova_admin", "cartova_editor", "cartova_viewer"})
        if (m->scalar(QStringLiteral("SELECT 1 FROM pg_roles WHERE rolname = $1"), {QString::fromLatin1(role)}).isEmpty())
            m->exec(QStringLiteral("CREATE ROLE %1 NOLOGIN").arg(QLatin1String(role)), &err);
    m->exec(QStringLiteral("GRANT cartova_viewer TO cartova_editor"));
    m->exec(QStringLiteral("GRANT cartova_editor TO cartova_admin"));
    if (!testUser.isEmpty()) {
        const bool exists = !m->scalar(QStringLiteral("SELECT 1 FROM pg_roles WHERE rolname = $1"), {testUser}).isEmpty();
        m->exec(QStringLiteral("%1 ROLE %2 LOGIN PASSWORD %3")
                    .arg(exists ? QStringLiteral("ALTER") : QStringLiteral("CREATE"), testUser, lit(testPassword)),
                &err);
        m->exec(QStringLiteral("GRANT cartova_admin TO %1").arg(testUser));
        r.log << QObject::tr("Login %1 ready (member of cartova_admin)").arg(testUser);
    }
    r.log << QObject::tr("Roles: cartova_admin, cartova_editor, cartova_viewer");

    // 3. Inside the database: PostGIS, schemas, audit, trigger, privileges
    PgConnectionInfo dbi = admin;
    dbi.database = dbName;
    auto c = PgConnection::open(dbi, adminPassword, &err);
    if (!c) {
        r.log << QObject::tr("Cannot open %1: %2").arg(dbName, err);
        return r;
    }
    const QStringList steps{
        QStringLiteral("CREATE EXTENSION IF NOT EXISTS postgis"),
        QStringLiteral("CREATE SCHEMA IF NOT EXISTS cartova"),
        QStringLiteral("CREATE SCHEMA IF NOT EXISTS data"),
        QStringLiteral("CREATE TABLE IF NOT EXISTS cartova.schema_migrations(version int PRIMARY KEY, applied_at timestamptz DEFAULT now())"),
        QStringLiteral("CREATE TABLE IF NOT EXISTS cartova.audit(id bigserial PRIMARY KEY, table_schema text, table_name text, "
                       "gid text, op text, old_row jsonb, new_row jsonb, username text, at timestamptz DEFAULT now())"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS audit_table_gid ON cartova.audit(table_schema, table_name, gid)"),
        QString::fromLatin1(kTrackEdits),
        QStringLiteral("GRANT USAGE ON SCHEMA cartova, data TO cartova_viewer"),
        QStringLiteral("GRANT CREATE ON SCHEMA data TO cartova_admin"),
        QStringLiteral("GRANT SELECT ON ALL TABLES IN SCHEMA data TO cartova_viewer"),
        QStringLiteral("GRANT INSERT, UPDATE, DELETE ON ALL TABLES IN SCHEMA data TO cartova_editor"),
        QStringLiteral("GRANT USAGE ON ALL SEQUENCES IN SCHEMA data TO cartova_editor"),
        QStringLiteral("ALTER DEFAULT PRIVILEGES IN SCHEMA data GRANT SELECT ON TABLES TO cartova_viewer"),
        QStringLiteral("ALTER DEFAULT PRIVILEGES IN SCHEMA data GRANT INSERT, UPDATE, DELETE ON TABLES TO cartova_editor"),
        QStringLiteral("ALTER DEFAULT PRIVILEGES IN SCHEMA data GRANT USAGE ON SEQUENCES TO cartova_editor"),
        QStringLiteral("GRANT SELECT ON cartova.audit TO cartova_viewer"),
        QStringLiteral("GRANT INSERT ON cartova.audit TO cartova_editor"),
        QStringLiteral("GRANT USAGE ON SEQUENCE cartova.audit_id_seq TO cartova_editor"),
        QStringLiteral("INSERT INTO cartova.schema_migrations(version) VALUES (1) ON CONFLICT DO NOTHING"),
    };
    for (const QString &s : steps) {
        if (!c->exec(s, &err)) {
            r.log << QObject::tr("Failed: %1\n  %2").arg(s.left(80), err);
            return r;
        }
    }
    r.log << QObject::tr("PostGIS %1, schemas cartova + data, audit and edit tracking ready").arg(c->postgisVersion());
    r.ok = true;
    return r;
}

bool isReadOnlyDatabase(const QString &database)
{
    QStringList ro = QSettings().value(QStringLiteral("db/readOnly")).toStringList();
    for (const QString &d : ro)
        if (d.compare(database.trimmed(), Qt::CaseInsensitive) == 0)
            return true;
    return false;
}

QString databaseOfSource(const QString &pgSource)
{
    // Key/value form: dbname=x, dbname = 'x', DBNAME="x" (spaces around '=' and either quote).
    static const QRegularExpression kv(QStringLiteral("\\bdbname\\s*=\\s*(?:'((?:[^'\\\\]|\\\\.)*)'|\"([^\"]*)\"|([^\\s'\"]+))"),
                                       QRegularExpression::CaseInsensitiveOption);
    if (const QRegularExpressionMatch m = kv.match(pgSource); m.hasMatch()) {
        QString db = !m.captured(1).isNull() ? m.captured(1) : !m.captured(2).isNull() ? m.captured(2) : m.captured(3);
        return db.replace(QStringLiteral("\\'"), QStringLiteral("'")).replace(QStringLiteral("\\\\"), QStringLiteral("\\"));
    }
    // URI form: PG:postgresql://user@host:port/dbname?options
    static const QRegularExpression uri(QStringLiteral("postgres(?:ql)?://[^/\\s]*/([^?\\s]+)"), QRegularExpression::CaseInsensitiveOption);
    if (const QRegularExpressionMatch m = uri.match(pgSource); m.hasMatch())
        return QUrl::fromPercentEncoding(m.captured(1).toUtf8());
    return {};
}

bool isReadOnlySource(const QString &source)
{
    if (isReadOnlyDatabase(databaseOfSource(source)))
        return true;
    QStringList ro = QSettings().value(QStringLiteral("db/readOnly")).toStringList();
    for (const QString &d : ro) {
        const QString name = d.trimmed();
        if (name.isEmpty())
            continue;
        // The name as a whole word anywhere in the source (dbname, URI, connection file name...).
        const QRegularExpression word(QStringLiteral("(^|[^A-Za-z0-9_])%1($|[^A-Za-z0-9_])").arg(QRegularExpression::escape(name)),
                                      QRegularExpression::CaseInsensitiveOption);
        if (word.match(source).hasMatch())
            return true;
    }
    return false;
}

QString geodatabaseKind(PgConnection &c)
{
    if (!c.scalar(QStringLiteral("SELECT to_regclass('sde.gdb_items')::text")).isEmpty())
        return QStringLiteral("esri");
    if (!c.scalar(QStringLiteral("SELECT to_regclass('cartova.audit')::text")).isEmpty())
        return QStringLiteral("cartova");
    return {};
}

QList<EsriItem> esriFeatureClasses(PgConnection &c)
{
    QList<EsriItem> out;
    // GDB_Items: feature classes, and the feature dataset each one belongs to (DatasetInFeatureDataset).
    const auto rows = c.query(QStringLiteral(
        "SELECT coalesce(ds.name, ''), fc.name, lower(coalesce(fc.physicalname, fc.name)) "
        "FROM sde.gdb_items fc JOIN sde.gdb_itemtypes ft ON ft.uuid = fc.type AND ft.name = 'Feature Class' "
        "LEFT JOIN sde.gdb_itemrelationships r ON r.destid = fc.uuid "
        "LEFT JOIN sde.gdb_itemrelationshiptypes rt ON rt.uuid = r.type AND rt.name = 'DatasetInFeatureDataset' "
        "LEFT JOIN sde.gdb_items ds ON ds.uuid = r.originid AND rt.uuid IS NOT NULL "
        "ORDER BY 1, 2"));
    QSet<QString> postgis;
    for (const QVariantList &r : c.query(QStringLiteral("SELECT f_table_schema || '.' || f_table_name FROM geometry_columns")))
        postgis << r.value(0).toString();
    QHash<QString, int> seen; // a feature class has one row per relationship: keep the dataset one
    for (const QVariantList &r : rows) {
        EsriItem it;
        it.dataset = r.value(0).toString();
        it.name = r.value(1).toString();
        // physicalname is "db.owner.table" (or "owner.table"): keep the last two parts.
        const QStringList parts = r.value(2).toString().split(QLatin1Char('.'));
        if (parts.size() < 2)
            continue;
        it.schema = parts.at(parts.size() - 2);
        it.table = parts.last();
        const QString key = it.schema + QLatin1Char('.') + it.table;
        it.postgisGeometry = postgis.contains(key);
        // Traditional versioned: the versioned view shows the DEFAULT version (what Pro displays).
        if (postgis.contains(key + QStringLiteral("_evw")))
            it.table += QStringLiteral("_evw");
        if (const int at = seen.value(key, -1); at >= 0) {
            if (out[at].dataset.isEmpty() && !it.dataset.isEmpty())
                out[at].dataset = it.dataset;
            continue;
        }
        seen.insert(key, out.size());
        out << it;
    }
    return out;
}

QString enableEditing(PgConnection &c, const QString &schema, const QString &table)
{
    if (!safeIdent(schema) || !safeIdent(table))
        return QObject::tr("Invalid table name.");
    if (isReadOnlyDatabase(c.scalar(QStringLiteral("SELECT current_database()"))))
        return QObject::tr("This database is read-only in GEOX (protected).");
    // Never alter an Esri geodatabase: versioning, archiving and ObjectIDs are managed by ArcGIS.
    if (geodatabaseKind(c) == QLatin1String("esri"))
        return QObject::tr("%1.%2 is in an Esri enterprise geodatabase; GEOX does not modify it. "
                           "Import it into a GEOX Enterprise database to edit it.").arg(schema, table);
    const QString t = QStringLiteral("%1.%2").arg(schema, table);
    // Primary key column (needed to identify features for concurrency and audit).
    const QString pk = c.scalar(QStringLiteral(
        "SELECT a.attname FROM pg_index i JOIN pg_attribute a ON a.attrelid = i.indrelid AND a.attnum = ANY(i.indkey) "
        "WHERE i.indrelid = $1::regclass AND i.indisprimary LIMIT 1"), {t});
    if (pk.isEmpty())
        return QObject::tr("%1 has no primary key; editing needs one (spec §3.2).").arg(t);
    QString err;
    const QStringList steps{
        QStringLiteral("ALTER TABLE %1 ADD COLUMN IF NOT EXISTS cartova_rev integer DEFAULT 1").arg(t),
        QStringLiteral("ALTER TABLE %1 ADD COLUMN IF NOT EXISTS created_by text").arg(t),
        QStringLiteral("ALTER TABLE %1 ADD COLUMN IF NOT EXISTS created_at timestamptz").arg(t),
        QStringLiteral("ALTER TABLE %1 ADD COLUMN IF NOT EXISTS modified_by text").arg(t),
        QStringLiteral("ALTER TABLE %1 ADD COLUMN IF NOT EXISTS modified_at timestamptz").arg(t),
        QStringLiteral("DROP TRIGGER IF EXISTS cartova_track ON %1").arg(t),
        QStringLiteral("CREATE TRIGGER cartova_track BEFORE INSERT OR UPDATE ON %1 FOR EACH ROW EXECUTE FUNCTION "
                       "cartova.track_edits(%2)").arg(t, lit(pk)),
        QStringLiteral("DROP TRIGGER IF EXISTS cartova_track_del ON %1").arg(t),
        QStringLiteral("CREATE TRIGGER cartova_track_del AFTER DELETE ON %1 FOR EACH ROW EXECUTE FUNCTION "
                       "cartova.track_edits(%2)").arg(t, lit(pk)),
    };
    for (const QString &s : steps)
        if (!c.exec(s, &err))
            return QObject::tr("Cannot enable editing on %1: %2").arg(t, err);
    // Share the table with the Cartova roles (default privileges only cover tables created by the
    // administrator who ran the setup, not tables imported by other logins).
    c.exec(QStringLiteral("GRANT SELECT ON %1 TO cartova_viewer").arg(t));
    c.exec(QStringLiteral("GRANT INSERT, UPDATE, DELETE ON %1 TO cartova_editor").arg(t));
    const QString seq = c.scalar(QStringLiteral("SELECT pg_get_serial_sequence($1, $2)"), {t, pk});
    if (!seq.isEmpty())
        c.exec(QStringLiteral("GRANT USAGE ON SEQUENCE %1 TO cartova_editor").arg(seq));
    return {};
}

} // namespace cartova::enterprise
