#pragma once

#include <atomic>
#include <utility>

#include "ReolinkApi.h"

#include <QHash>
#include <QList>
#include <QDateTime>
#include <QMutex>
#include <QString>

namespace rl {
namespace bc {
class LoginTurn;
}

// TLS settings for talking to a Reolink device over HTTPS (takes a CURL*):
// accept its self-signed certificate, and allow the 1024-bit DH/RSA keys that
// older firmware (e.g. RLC-410) still uses, which distro OpenSSL defaults reject.
void configureDeviceTls(void *curl);

// Blocking HTTP-CGI transport for one Reolink host (camera or NVR).
// Owns the login token lifecycle: logs in on demand, refreshes before the
// lease expires, retries once on "please login first". Call from a worker
// thread (DeviceManager wraps calls in QtConcurrent) — never the GUI thread.
//
// Thread-safe, and deliberately SERIAL: one api.cgi request in flight per
// device at a time. The NVR's web server degrades under concurrent commands
// (404/502 bursts — the same behavior reolink_aio works around by putting
// every request behind one per-device lock), and a multi-pane playback page
// fires several Search calls at once. Queueing them here costs a little
// latency; racing them costs whole requests. Bulk clip downloads are exempt —
// they run for minutes and would starve every command behind them.
class ReolinkHttpClient
{
public:
    ReolinkHttpClient(QString host, int port, bool https, QString username, QString password);
    ~ReolinkHttpClient();

    // Why the last exchange failed. Callers need the distinction because the
    // right reaction differs: Transport (device off/wrong address) is safe to
    // retry; Auth/Locked must NOT be auto-retried — every rejected login burns
    // the firmware's 10-attempt counter toward locking the account out.
    // Refused: the login was refused for another reason than a wrong
    // password (retried a few times only, bc::LoginGuard).
    enum class FailKind { None, Transport, Auth, Locked, Protocol, Refused };
    FailKind lastFailKind();
    // The port a device asked for when it answered a plain HTTP login with a
    // redirect to HTTPS on the same host; 0 if it didn't.
    int httpsRedirectPort();

    // Sends a batch of commands (api::command(...)), handling login transparently.
    // Each batch is a detailed-log line; `quietWhenOk` leaves out a routine
    // batch (the 10 s detection poll) unless it fails.
    api::BatchResult call(const Json &commands, bool quietWhenOk = false);

    // Convenience for a single command; returns the lone CommandResult.
    api::CommandResult callOne(const QString &cmd, Json param = Json::object(), int action = 0);

    // Fetch a JPEG snapshot of a channel (cmd=Snap, binary GET). Returns empty on
    // failure with *error set.
    QByteArray fetchSnapshot(int channel, QString *error = nullptr);

    // Stream an authenticated GET straight to a file (e.g. a recording clip via
    // cmd=Download). Streams to disk rather than buffering, so it handles the large
    // clips the endpoint produces. Returns false with *error set on failure (and
    // removes any partial file). timeoutSec allows a long cap (0 = default).
    bool downloadToFile(const QString &url, const QString &destPath, long timeoutSec = 0,
                        QString *error = nullptr);

    bool ensureLogin(QString *error = nullptr);
    // While the account's logins are blocked (bc::LoginGuard), a client that
    // needs a new token fails without logging in. A validation's own client
    // ignores that (it is the one login that may find the password works).
    void setIgnoreLoginBlock(bool on) { m_ignoreBlock = on; }
    // Drop this token (a stream was refused with it) so the next call logs
    // in again; another thread's newer token survives.
    void dropToken(const QString &token);
    void logout();

    QString host() const { return m_host; }
    // Current session token (may be empty if not logged in / expired). Thread-safe.
    QString token();

private:
    struct HttpResponse {
        bool ok = false;
        long status = 0;
        QByteArray body;
        QString error;
        QByteArray contentType;
        QString redirectUrl; // the Location of a 3xx answer, never followed
    };
    // totalTimeoutSec == 0 uses the default; pass a smaller value for best-effort
    // calls (e.g. Logout) that must not pin a thread on a dead device.
    HttpResponse post(const QString &url, const QByteArray &body, long totalTimeoutSec = 0);
    // totalTimeoutSec == 0 uses the default; large clip downloads from a slow NVR
    // need a generous value.
    HttpResponse get(const QString &url, long totalTimeoutSec = 0);
    bool loginNow(QString *error, bc::LoginTurn *turn); // m_loginMutex held, m_mutex not
    bool loginUsableLocked(QString *error) const;
    bool tokenValidLocked() const;

    QString m_host;
    int m_port;
    bool m_https;
    QString m_username;
    QString m_password;

    // Lock order: m_requestMutex (outer, held across a whole HTTP exchange),
    // then m_loginMutex (held across a login, its turn wait included), then
    // m_mutex (inner, brief: never held while waiting or sending). Never the
    // reverse.
    void setFailKind(FailKind kind);

    QMutex m_requestMutex; // serializes api.cgi requests to this device
    QMutex m_loginMutex;   // one login at a time from this client
    QMutex m_mutex;        // guards token state
    QString m_token;
    QDateTime m_tokenExpiry;
    FailKind m_failKind = FailKind::None;
    int m_httpsRedirectPort = 0;
    // A login rejected as Auth/Locked: this client logs in no more (each try
    // burns a lockout attempt). A validation makes a new client.
    bool m_loginLatched = false;
    std::atomic<bool> m_ignoreBlock{false};
    QString m_latchedError;
    // The last login failure logged: an offline device is retried every poll,
    // and logging each attempt would bury everything else in the log.
    QString m_loggedLoginError;
};

// The camera UIDs of a recorder by channel, asked for over HTTP: for a Home Hub
// used over port 9000 that didn't send its camera list. The login must be known
// to work (it just did on port 9000), so a refusal here doesn't block it. Tries
// the web ports { port, https } in turn until one answers.
QHash<int, QString> fetchChannelUids(const QString &host, const QString &username, const QString &password,
                                     const QList<std::pair<int, bool>> &webPorts);

} // namespace rl
