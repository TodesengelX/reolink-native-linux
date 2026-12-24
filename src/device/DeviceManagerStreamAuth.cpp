// A stream login the device refused, remembered per host (see
// DeviceManager::reportStreamAuthRejected).
#include "DeviceManager.h"

#include "core/Log.h"
#include "media/StreamRetry.h"
#include "protocol/BaichuanControl.h"
#include "protocol/ReolinkHttpClient.h"
#include "protocol/BcLoginGuard.h"

#include <QSet>
#include <QUrl>
#include <QUrlQuery>

namespace rl {

void DeviceManager::reportStreamAuthRejected(int row, int kind)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    if (e.rec.kind == QLatin1String("stream"))
        return; // a plain URL has no device login to protect
    if (!streamretry::hostWideAuth(kind))
        return; // an RTSP/HTTP 403 stops only its own stream
    // Only what the account's guard counted: the login's answer blocked it
    // there first (streams, RTSP/FLV opens with credentials). A player whose
    // answer came from before a validated login, or for an old password,
    // finds the account unblocked and holds nothing.
    const bc::LoginRefusal why = loginGuards(e.rec).first()->blocked();
    if (why == bc::LoginRefusal::None)
        return;
    setHostStreamAuth(e.rec.id, why == bc::LoginRefusal::Locked   ? streamretry::AuthLocked
                              : why == bc::LoginRefusal::Denied   ? streamretry::AuthDenied
                              : why == bc::LoginRefusal::Other    ? streamretry::AuthRefused
                                                                  : streamretry::AuthPassword);
}

void DeviceManager::setHostStreamAuth(qint64 hostId, int kind)
{
    const int row = rowForHostId(hostId);
    if (row < 0 || !streamretry::hostWideAuth(kind))
        return;
    const int old = m_streamAuthRejected.value(hostId, streamretry::AuthNone);
    // Locked is the strongest: nothing replaces it but a clear.
    if (old == kind || old == streamretry::AuthLocked)
        return;
    m_streamAuthRejected.insert(hostId, kind);
    // Nor may any settings read or write, PTZ, talk, cover or HTTP session
    // of the account (bc::LoginGuard).
    const bc::LoginRefusal why = kind == streamretry::AuthLocked   ? bc::LoginRefusal::Locked
                               : kind == streamretry::AuthDenied   ? bc::LoginRefusal::Denied
                               : kind == streamretry::AuthRefused  ? bc::LoginRefusal::Other
                                                                   : bc::LoginRefusal::Password;
    for (const auto &guard : loginGuards(m_entries.at(row).rec))
        guard->block(why);
    qCWarning(lcCore).noquote() << logLabel(row) << "login:" << streamAuthStatus(kind)
                                << "- no more logins to this device until one validates "
                                   "(Reconnect, Update credentials)";
    for (int i = 0; i < m_entries.size(); ++i)
        if (m_entries.at(i).rec.id == hostId)
            emit dataChanged(index(i), index(i));
    // Covers queued for this host would each log in again.
    dropHostCovers(hostId);
}

void DeviceManager::resetStreamLogin(int row)
{
    if (row < 0 || row >= m_entries.size() || m_entries.at(row).rec.kind != QLatin1String("stream"))
        return;
    for (const bool main : {true, false}) {
        const QUrl u(liveUrl(row, main));
        QString user = u.userName();
        if (user.isEmpty())
            user = QUrlQuery(u).queryItemValue(QStringLiteral("user"), QUrl::FullyDecoded);
        if (!u.host().isEmpty() && !user.isEmpty())
            bc::LoginGuard::of(u.host(), user)->reset();
    }
}

int DeviceManager::streamAuthState(int row) const
{
    if (row < 0 || row >= m_entries.size())
        return 0;
    const Entry &e = m_entries.at(row);
    if (const int auth = streamAuthStateOfHost(e.rec.id))
        return auth;
    // The device validation itself was refused (no stream ever opened):
    // the pane shows the same "Login rejected" state, not "Stopped".
    switch (e.problem) {
    case Problem::Auth: return streamretry::AuthPassword;
    case Problem::Locked: return streamretry::AuthLocked;
    case Problem::Denied: return streamretry::AuthDenied;
    default: return streamretry::AuthNone;
    }
}

int DeviceManager::streamAuthStateOfHost(qint64 hostId) const
{
    return m_streamAuthRejected.value(hostId, streamretry::AuthNone);
}

QString DeviceManager::streamAuthStatus(int kind)
{
    switch (kind) {
    case streamretry::AuthLocked: return tr("Login locked: too many failed attempts");
    case streamretry::AuthDenied: return tr("Login denied by the device");
    case streamretry::AuthRefused: return tr("The device keeps refusing the login");
    default: return tr("Incorrect username or password");
    }
}

QString DeviceManager::streamAuthProblem(int kind)
{
    switch (kind) {
    case streamretry::AuthLocked: return QStringLiteral("locked");
    case streamretry::AuthDenied: return QStringLiteral("denied");
    case streamretry::AuthRefused: return QStringLiteral("refused");
    default: return QStringLiteral("auth");
    }
}

void DeviceManager::clearStreamAuthRejected(qint64 hostId)
{
    if (const int row = rowForHostId(hostId); row >= 0)
        for (const auto &guard : loginGuards(m_entries.at(row).rec))
            guard->reset();
    if (!m_streamAuthRejected.remove(hostId))
        return;
    for (int i = 0; i < m_entries.size(); ++i)
        if (m_entries.at(i).rec.id == hostId)
            emit dataChanged(index(i), index(i));
}

void DeviceManager::refreshPlaybackToken(int row)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    const std::shared_ptr<ReolinkHttpClient> client = e.client;
    if (!client || streamAuthStateOfHost(e.rec.id)) {
        emit playbackTokenRefreshed(row, false);
        return;
    }
    const QString stale = client->token();
    m_pending.run([this, client, stale, ref = rowRef(row)] {
        client->dropToken(stale);
        // One login at most; a wrong password blocks the account there.
        const bool ok = client->ensureLogin();
        postToRow(ref, [this, ok](int r) { emit playbackTokenRefreshed(r, ok); });
    });
}

QList<std::shared_ptr<bc::LoginGuard>> DeviceManager::loginGuards(const HostRecord &rec)
{
    return {bc::LoginGuard::of(rec.addr, rec.username)};
}

// A login (any path: stream, settings, PTZ, talk, cover, validation, HTTP)
// was answered in a way that blocks the account. Only for the login the host
// still has: one made with an old password says nothing about the new one.
void DeviceManager::onLoginBlocked(const QString &host, const QString &username,
                                   const QString &password, int refusal)
{
    const auto why = static_cast<bc::LoginRefusal>(refusal);
    const int kind = why == bc::LoginRefusal::Locked   ? streamretry::AuthLocked
                   : why == bc::LoginRefusal::Denied   ? streamretry::AuthDenied
                   : why == bc::LoginRefusal::Other    ? streamretry::AuthRefused
                   : why == bc::LoginRefusal::Password ? streamretry::AuthPassword
                                                       : streamretry::AuthNone;
    QSet<qint64> done;
    for (const Entry &e : std::as_const(m_entries)) {
        // The guard's host is normalised (lowercase, no brackets): compare
        // the same way, or "NVR.local" would never match "nvr.local".
        if (done.contains(e.rec.id) || e.rec.kind == QLatin1String("stream")
            || !bc::LoginGuard::sameHost(e.rec.addr, host) || e.rec.username != username)
            continue;
        done.insert(e.rec.id);
        if (e.password == password)
            setHostStreamAuth(e.rec.id, kind);
    }
}

} // namespace rl
