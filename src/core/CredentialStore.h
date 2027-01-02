#pragma once

#include <QString>

namespace rl {

// Device credentials live in the OS keyring (Secret Service via libsecret),
// never in the database. Keyed by host id. Synchronous — call from worker
// threads for UI paths that can't block.
class CredentialStore
{
public:
    virtual ~CredentialStore() = default;
    // False when the keyring refused it (no Secret Service running, a locked
    // or missing default collection...); `error` gets the keyring's reason.
    virtual bool store(qint64 hostId, const QString &password, QString *error = nullptr);
    // ok is set to false when there is no saved password OR the keyring failed;
    // `unavailable` (optional) is true only for the latter, with `error` set.
    // `open` (optional): the keyring was unlocked before the search, so an
    // entry that isn't there really is missing.
    virtual QString lookup(qint64 hostId, bool *ok = nullptr, bool *unavailable = nullptr,
                           QString *error = nullptr, bool *open = nullptr);
    virtual bool remove(qint64 hostId);
    QString lastError() const { return m_lastError; }

private:
    QString m_lastError;
};

} // namespace rl
