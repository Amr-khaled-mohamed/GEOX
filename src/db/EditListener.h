#pragma once

#include "db/PgConnection.h"

#include <QObject>

#include <memory>

class QSocketNotifier;

namespace cartova {

// Live multi-user refresh (ADR-0004 E4): a dedicated connection that LISTENs on the
// `cartova_edits` channel filled by the cartova.track_edits() trigger. Every committed insert,
// update or delete by any user arrives here within milliseconds, without polling.
class EditListener : public QObject {
    Q_OBJECT
public:
    explicit EditListener(QObject *parent = nullptr);
    ~EditListener() override;

    // `key` identifies the connection (host/port/database) so layers can be matched.
    bool start(const PgConnectionInfo &info, const QString &password, QString *error);
    void stop();
    bool isListening() const { return m_conn != nullptr; }
    PgConnectionInfo info() const { return m_info; }

Q_SIGNALS:
    void edited(const QString &schema, const QString &table, const QString &gid, const QString &op,
                const QString &user);
    void connectionLost(const QString &error);

private:
    void readNotifications();
    std::unique_ptr<PgConnection> m_conn;
    QSocketNotifier *m_notifier = nullptr;
    PgConnectionInfo m_info;
};

} // namespace cartova
