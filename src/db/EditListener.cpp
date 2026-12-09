#include "db/EditListener.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QSocketNotifier>

#include <libpq-fe.h>

namespace cartova {

EditListener::EditListener(QObject *parent) : QObject(parent) {}

EditListener::~EditListener() { stop(); }

bool EditListener::start(const PgConnectionInfo &info, const QString &password, QString *error)
{
    stop();
    m_conn = PgConnection::open(info, password, error);
    if (!m_conn)
        return false;
    // The listener connection must never time out while idle.
    m_conn->exec(QStringLiteral("SET statement_timeout = 0"));
    if (!m_conn->exec(QStringLiteral("LISTEN cartova_edits"), error)) {
        m_conn.reset();
        return false;
    }
    m_info = info;
    PQsetnonblocking(m_conn->raw(), 1);
    m_notifier = new QSocketNotifier(qintptr(PQsocket(m_conn->raw())), QSocketNotifier::Read, this);
    connect(m_notifier, &QSocketNotifier::activated, this, &EditListener::readNotifications);
    return true;
}

void EditListener::stop()
{
    delete m_notifier;
    m_notifier = nullptr;
    m_conn.reset();
}

void EditListener::readNotifications()
{
    PGconn *c = m_conn ? m_conn->raw() : nullptr;
    if (!c)
        return;
    if (!PQconsumeInput(c) || PQstatus(c) != CONNECTION_OK) {
        const QString err = QString::fromUtf8(PQerrorMessage(c)).trimmed();
        stop();
        Q_EMIT connectionLost(err);
        return;
    }
    while (PGnotify *n = PQnotifies(c)) {
        const QJsonObject o = QJsonDocument::fromJson(QByteArray(n->extra)).object();
        PQfreemem(n);
        Q_EMIT edited(o.value("schema").toString(), o.value("table").toString(), o.value("gid").toString(),
                      o.value("op").toString(), o.value("user").toString());
    }
}

} // namespace cartova
