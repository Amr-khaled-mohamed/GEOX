#pragma once

#include <QString>

namespace cartova::credentials {

// Passwords live in Windows Credential Manager (DPAPI-protected, per Windows user) — never in
// project files, settings or logs (spec §2.4, §3.2, §20.1). Target names: "GEOX/<connection>" (older "Cartova/" entries are moved on first read).
bool save(const QString &target, const QString &user, const QString &password);
bool load(const QString &target, QString *user, QString *password);
bool remove(const QString &target);

} // namespace cartova::credentials
