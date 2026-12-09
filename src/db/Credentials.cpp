#include "db/Credentials.h"

#include <windows.h>
#include <wincred.h>

namespace cartova::credentials {

namespace {
std::wstring targetName(const QString &target) { return (QStringLiteral("GEOX/") + target).toStdWString(); }
// Passwords saved before the rename to GEOX (read once, then moved to GEOX/).
std::wstring legacyName(const QString &target) { return (QStringLiteral("Cartova/") + target).toStdWString(); }
} // namespace

bool save(const QString &target, const QString &user, const QString &password)
{
    const std::wstring name = targetName(target), u = user.toStdWString();
    const QByteArray blob = password.toUtf8();
    CREDENTIALW c{};
    c.Type = CRED_TYPE_GENERIC;
    c.TargetName = const_cast<LPWSTR>(name.c_str());
    c.UserName = const_cast<LPWSTR>(u.c_str());
    c.CredentialBlobSize = static_cast<DWORD>(blob.size());
    c.CredentialBlob = reinterpret_cast<LPBYTE>(const_cast<char *>(blob.constData()));
    c.Persist = CRED_PERSIST_LOCAL_MACHINE;
    return CredWriteW(&c, 0) == TRUE;
}

bool load(const QString &target, QString *user, QString *password)
{
    PCREDENTIALW c = nullptr;
    if (!CredReadW(targetName(target).c_str(), CRED_TYPE_GENERIC, 0, &c)) {
        if (!CredReadW(legacyName(target).c_str(), CRED_TYPE_GENERIC, 0, &c))
            return false;
        const QString u = QString::fromWCharArray(c->UserName ? c->UserName : L"");
        const QString p = QString::fromUtf8(reinterpret_cast<const char *>(c->CredentialBlob), int(c->CredentialBlobSize));
        CredFree(c);
        if (save(target, u, p))
            CredDeleteW(legacyName(target).c_str(), CRED_TYPE_GENERIC, 0);
        if (user)
            *user = u;
        if (password)
            *password = p;
        return true;
    }
    if (user)
        *user = QString::fromWCharArray(c->UserName ? c->UserName : L"");
    if (password)
        *password = QString::fromUtf8(reinterpret_cast<const char *>(c->CredentialBlob), int(c->CredentialBlobSize));
    CredFree(c);
    return true;
}

bool remove(const QString &target)
{
    CredDeleteW(legacyName(target).c_str(), CRED_TYPE_GENERIC, 0);
    return CredDeleteW(targetName(target).c_str(), CRED_TYPE_GENERIC, 0) == TRUE;
}

} // namespace cartova::credentials
