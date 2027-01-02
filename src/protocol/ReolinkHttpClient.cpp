#include "ReolinkHttpClient.h"

#include "protocol/BcLoginGuard.h"

#include "core/Log.h"

#include <QElapsedTimer>
#include <QFile>
#include <QUrl>

#include <curl/curl.h>

#include <cstdio>
#include <cstring>
#include <mutex>

namespace rl {

namespace {

// Relogin this many seconds before the advertised lease expires. Firmware
// reports leaseTime dynamically (usually 3600s but not guaranteed).
constexpr int kLeaseMarginSec = 300;
constexpr int kDefaultLeaseSec = 3600; // when firmware omits/zeros leaseTime
constexpr int kLeaseFloorSec = 60;     // never let a session expire faster than this
constexpr long kConnectTimeoutSec = 5;
constexpr long kTotalTimeoutSec = 15;
constexpr long kLogoutTimeoutSec = 2; // best-effort; must not pin a pool thread
constexpr qsizetype kMaxResponseBytes = 8 * 1024 * 1024;

} // namespace

void configureDeviceTls(void *curl)
{
    // Reolink devices ship self-signed certificates; they are accepted.
    // TODO(security, DESIGN §10): trust-on-first-use certificate pinning.
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
    // Ubuntu/Debian build OpenSSL at SECLEVEL=2, which refuses the 1024-bit
    // DH params of older firmware, making such cameras unreachable over
    // HTTPS. Level 1 accepts them; the negotiation still picks the strongest
    // suite both ends support. "@SECLEVEL" is OpenSSL syntax: a libcurl on
    // another TLS backend (Debian's libcurl4-gnutls-dev, say) rejects the
    // whole list and every HTTPS connection fails, so set it only where it
    // means something.
    static const bool openssl = [] {
        const curl_version_info_data *v = curl_version_info(CURLVERSION_NOW);
        return v && v->ssl_version && std::strncmp(v->ssl_version, "OpenSSL/", 8) == 0;
    }();
    if (openssl)
        curl_easy_setopt(curl, CURLOPT_SSL_CIPHER_LIST, "DEFAULT:@SECLEVEL=1");
}

namespace {

void ensureCurlGlobalInit()
{
    static std::once_flag flag;
    std::call_once(flag, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
}

size_t writeToByteArray(char *ptr, size_t size, size_t nmemb, void *userdata)
{
    auto *out = static_cast<QByteArray *>(userdata);
    const qsizetype incoming = static_cast<qsizetype>(size * nmemb);
    if (out->size() + incoming > kMaxResponseBytes)
        return 0; // signals an error to libcurl, aborting the transfer
    out->append(ptr, incoming);
    return size * nmemb;
}

// "GetEnc ch 0": the command and, when its parameters name one, the channel
// (top level, or one object down as in {"Isp": {"channel": 0}}).
QString describeCommand(const Json &command)
{
    QString out = QString::fromStdString(jsonStr(command, "cmd"));
    const auto param = command.find("param");
    if (param == command.end() || !param->is_object())
        return out;
    auto channelOf = [](const Json &obj) -> int {
        const auto c = obj.find("channel");
        return c != obj.end() && c->is_number_integer() ? c->get<int>() : -1;
    };
    int channel = channelOf(*param);
    for (auto it = param->begin(); channel < 0 && it != param->end(); ++it)
        if (it->is_object())
            channel = channelOf(*it);
    if (channel >= 0)
        out += QStringLiteral(" ch %1").arg(channel);
    return out;
}

// One line per batch: each command and how it went, then time and size.
void logBatch(const QString &host, const Json &commands, const api::BatchResult &out,
              const QString &transportError, qint64 ms, qsizetype bytes, bool quietWhenOk)
{
    QStringList parts;
    bool allOk = transportError.isEmpty() && out.transportOk;
    int i = 0;
    for (const Json &command : commands) {
        QString part = describeCommand(command);
        if (i < out.results.size()) {
            const api::CommandResult &r = out.results.at(i);
            if (r.ok) {
                part += QStringLiteral(" ok");
            } else {
                allOk = false;
                part += QStringLiteral(" failed %1").arg(r.rspCode);
                if (!r.detail.isEmpty())
                    part += QStringLiteral(" (%1)").arg(r.detail);
            }
        }
        parts.append(part);
        ++i;
    }
    if (allOk && quietWhenOk)
        return;
    QString line = QStringLiteral("HTTP ") + parts.join(QStringLiteral("; "));
    if (!transportError.isEmpty())
        line += QStringLiteral(" — failed: ") + transportError;
    else if (!out.transportOk)
        line += QStringLiteral(" — unreadable reply");
    line += QStringLiteral(" — %1 ms, %2 bytes").arg(ms).arg(bytes);
    qCDebug(lcProto).noquote() << '"' + host + '"' << line;
}

} // namespace

ReolinkHttpClient::ReolinkHttpClient(QString host, int port, bool https, QString username,
                                     QString password)
    : m_host(std::move(host)), m_port(port), m_https(https), m_username(std::move(username)),
      m_password(std::move(password))
{
    ensureCurlGlobalInit();
    if (m_password.size() > 31) {
        // Observed firmware behavior (reolink_aio / fact-check.md): the device
        // truncates passwords to 31 chars at set-time. Match it on both the HTTP
        // and RTSP paths so authentication stays consistent.
        qCWarning(lcProto) << m_host
                           << "password exceeds 31 characters — truncating to match Reolink"
                           << "firmware behavior";
        m_password.truncate(31);
    }
}

ReolinkHttpClient::~ReolinkHttpClient()
{
    logout();
}

ReolinkHttpClient::HttpResponse ReolinkHttpClient::post(const QString &url, const QByteArray &body,
                                                        long totalTimeoutSec)
{
    HttpResponse resp;
    CURL *curl = curl_easy_init();
    if (!curl) {
        resp.error = QStringLiteral("curl_easy_init failed");
        return resp;
    }
    curl_slist *headers = curl_slist_append(nullptr, "Content-Type: application/json");
    const QByteArray urlUtf8 = url.toUtf8();

    curl_easy_setopt(curl, CURLOPT_URL, urlUtf8.constData());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.constData());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(body.size()));
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeToByteArray);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &resp.body);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, kConnectTimeoutSec);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, totalTimeoutSec > 0 ? totalTimeoutSec : kTotalTimeoutSec);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    configureDeviceTls(curl);

    const CURLcode rc = curl_easy_perform(curl);
    if (rc != CURLE_OK) {
        resp.error = QString::fromUtf8(curl_easy_strerror(rc));
    } else {
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &resp.status);
        resp.ok = resp.status >= 200 && resp.status < 300;
        if (!resp.ok)
            resp.error = QStringLiteral("HTTP %1").arg(resp.status);
        char *location = nullptr;
        if (curl_easy_getinfo(curl, CURLINFO_REDIRECT_URL, &location) == CURLE_OK && location)
            resp.redirectUrl = QString::fromUtf8(location);
    }
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    return resp;
}

ReolinkHttpClient::HttpResponse ReolinkHttpClient::get(const QString &url, long totalTimeoutSec)
{
    HttpResponse resp;
    CURL *curl = curl_easy_init();
    if (!curl) {
        resp.error = QStringLiteral("curl_easy_init failed");
        return resp;
    }
    const QByteArray urlUtf8 = url.toUtf8();
    curl_easy_setopt(curl, CURLOPT_URL, urlUtf8.constData());
    curl_easy_setopt(curl, CURLOPT_HTTPGET, 1L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeToByteArray);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &resp.body);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, kConnectTimeoutSec);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, totalTimeoutSec > 0 ? totalTimeoutSec : kTotalTimeoutSec);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    configureDeviceTls(curl);

    const CURLcode rc = curl_easy_perform(curl);
    if (rc != CURLE_OK) {
        resp.error = QString::fromUtf8(curl_easy_strerror(rc));
    } else {
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &resp.status);
        resp.ok = resp.status >= 200 && resp.status < 300;
        char *ct = nullptr;
        if (curl_easy_getinfo(curl, CURLINFO_CONTENT_TYPE, &ct) == CURLE_OK && ct)
            resp.contentType = QByteArray(ct);
        if (!resp.ok)
            resp.error = QStringLiteral("HTTP %1").arg(resp.status);
    }
    curl_easy_cleanup(curl);
    return resp;
}

bool ReolinkHttpClient::downloadToFile(const QString &url, const QString &destPath,
                                       long timeoutSec, QString *error)
{
    const QByteArray destUtf8 = destPath.toUtf8();
    FILE *fp = std::fopen(destUtf8.constData(), "wb");
    if (!fp) {
        if (error)
            *error = QStringLiteral("cannot open %1").arg(destPath);
        return false;
    }
    CURL *curl = curl_easy_init();
    if (!curl) {
        std::fclose(fp);
        QFile::remove(destPath);
        if (error)
            *error = QStringLiteral("curl_easy_init failed");
        return false;
    }
    const QByteArray urlUtf8 = url.toUtf8();
    curl_easy_setopt(curl, CURLOPT_URL, urlUtf8.constData());
    curl_easy_setopt(curl, CURLOPT_HTTPGET, 1L);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, fp); // default fwrite-to-FILE callback
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, kConnectTimeoutSec);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeoutSec > 0 ? timeoutSec : kTotalTimeoutSec);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    configureDeviceTls(curl);

    QElapsedTimer timer;
    timer.start();
    const CURLcode rc = curl_easy_perform(curl);
    long status = 0;
    curl_off_t bytes = 0;
    if (rc == CURLE_OK)
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    curl_easy_getinfo(curl, CURLINFO_SIZE_DOWNLOAD_T, &bytes);
    curl_easy_cleanup(curl);
    std::fclose(fp);
    qCDebug(lcProto).noquote() << '"' + m_host + '"' << "HTTP download ->" << destPath << "-"
                               << (rc != CURLE_OK ? QString::fromUtf8(curl_easy_strerror(rc))
                                                  : QStringLiteral("HTTP %1").arg(status))
                               << "-" << timer.elapsed() << "ms," << qint64(bytes) << "bytes";

    if (rc != CURLE_OK) {
        QFile::remove(destPath);
        if (error)
            *error = QString::fromUtf8(curl_easy_strerror(rc));
        return false;
    }
    if (status < 200 || status >= 300) {
        QFile::remove(destPath);
        if (error)
            *error = QStringLiteral("HTTP %1").arg(status);
        return false;
    }
    if (error)
        error->clear();
    return true;
}

QByteArray ReolinkHttpClient::fetchSnapshot(int channel, QString *error)
{
    // Snap rides the same fragile api.cgi endpoint as commands — same queue.
    QMutexLocker requestLock(&m_requestMutex);
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (!ensureLogin(error))
            return {};
        QString token;
        {
            QMutexLocker lock(&m_mutex);
            token = m_token;
        }
        QElapsedTimer timer;
        timer.start();
        const HttpResponse resp = get(api::snapUrl(m_host, m_port, m_https, channel, token));
        if (!resp.ok) {
            qCDebug(lcProto) << m_host << "HTTP Snap ch" << channel << "failed:" << resp.error;
            if (error)
                *error = resp.error;
            return {};
        }
        qCDebug(lcProto) << m_host << "HTTP Snap ch" << channel << "-" << timer.elapsed() << "ms,"
                         << resp.body.size() << "bytes" << resp.contentType;
        // A JSON body instead of an image means the token was rejected — the
        // device answers Snap with an error object. Relogin once and retry.
        if (resp.contentType.contains("image") || resp.body.startsWith("\xFF\xD8")) {
            if (error)
                error->clear();
            return resp.body;
        }
        if (attempt == 0) {
            QMutexLocker lock(&m_mutex);
            if (m_token == token) {
                m_token.clear();
                m_tokenExpiry = {};
            }
            continue;
        }
        if (error)
            *error = QStringLiteral("snapshot rejected");
        return {};
    }
    return {};
}

void ReolinkHttpClient::dropToken(const QString &token)
{
    QMutexLocker lock(&m_mutex);
    if (!token.isEmpty() && m_token == token) {
        m_token.clear();
        m_tokenExpiry = {};
    }
}

QString ReolinkHttpClient::token()
{
    QMutexLocker lock(&m_mutex);
    return tokenValidLocked() ? m_token : QString();
}

bool ReolinkHttpClient::tokenValidLocked() const
{
    return !m_token.isEmpty() && m_tokenExpiry > QDateTime::currentDateTimeUtc();
}

ReolinkHttpClient::FailKind ReolinkHttpClient::lastFailKind()
{
    QMutexLocker lock(&m_mutex);
    return m_failKind;
}

int ReolinkHttpClient::httpsRedirectPort()
{
    QMutexLocker lock(&m_mutex);
    return m_httpsRedirectPort;
}

void ReolinkHttpClient::setFailKind(FailKind kind)
{
    QMutexLocker lock(&m_mutex);
    m_failKind = kind;
}

bool ReolinkHttpClient::loginNow(QString *error, bc::LoginTurn *turn)
{
    // Called with m_loginMutex held, m_mutex NOT held: the request can take
    // up to kTotalTimeoutSec, and token() must not wait for it. State is
    // written under m_mutex afterwards.
    // The answer goes to the account's guard: through the turn when this
    // login took one, directly otherwise (a validation's own client).
    const auto guard = bc::LoginGuard::of(m_host, m_username);
    const quint64 generation = guard->generation();
    auto report = [&](bc::LoginRefusal result) {
        if (turn)
            turn->answer(result);
        else
            guard->report(result, true, generation, m_password);
    };
    const QString url = api::apiUrl(m_host, m_port, m_https, QStringLiteral("Login"));
    const Json body = api::loginBody(m_username, m_password);
    const HttpResponse resp = post(url, QByteArray::fromStdString(body.dump()));
    if (!resp.ok) {
        QMutexLocker lock(&m_mutex);
        m_failKind = FailKind::Transport;
        const QUrl redirect(resp.redirectUrl);
        m_httpsRedirectPort = !m_https && redirect.scheme() == QLatin1String("https")
                && redirect.host().compare(m_host, Qt::CaseInsensitive) == 0
            ? redirect.port(443) : 0;
        if (error)
            *error = resp.error;
        if (m_loggedLoginError != resp.error) {
            m_loggedLoginError = resp.error;
            qCWarning(lcProto) << m_host << "login transport error:" << resp.error
                               << "(repeats are not logged)";
        }
        return false;
    }
    const api::LoginResult login = api::parseLogin(resp.body);
    if (!login.ok) {
        QString msg = login.error;
        if (login.wrongPassword && login.remainingAttempts >= 0)
            msg += QStringLiteral(" (%1 attempts left before lockout)")
                       .arg(login.remainingAttempts);
        // Only a wrong password (rspCode -502) is a credentials problem;
        // remain_times 0 with it means the firmware has locked the account.
        // Any other refusal is retried a few times only (bc::LoginGuard).
        FailKind kind;
        if (login.error.contains(QLatin1String("response"), Qt::CaseInsensitive))
            kind = FailKind::Protocol;
        else if (login.wrongPassword && login.remainingAttempts == 0)
            kind = FailKind::Locked;
        else if (login.wrongPassword)
            kind = FailKind::Auth;
        else
            kind = FailKind::Refused;
        {
            QMutexLocker lock(&m_mutex);
            m_failKind = kind;
            if (kind == FailKind::Auth || kind == FailKind::Locked) {
                m_loginLatched = true; // see ensureLogin
                m_latchedError = msg;
            }
            if (m_loggedLoginError != msg) {
                m_loggedLoginError = msg;
                qCWarning(lcProto) << m_host << "login rejected:" << msg;
            }
        }
        if (kind != FailKind::Protocol)
            report(kind == FailKind::Locked ? bc::LoginRefusal::Locked
                   : kind == FailKind::Auth  ? bc::LoginRefusal::Password
                                             : bc::LoginRefusal::Other);
        if (error)
            *error = msg;
        return false;
    }
    report(bc::LoginRefusal::None);
    // Fall back to the documented 3600s when firmware omits/zeros the lease, then
    // subtract the refresh margin and floor it so a session never expires instantly
    // (which would otherwise trigger a login storm).
    const int reported = login.leaseTimeSec > 0 ? login.leaseTimeSec : kDefaultLeaseSec;
    const int lease = qMax(kLeaseFloorSec, reported - kLeaseMarginSec);
    QMutexLocker lock(&m_mutex);
    m_failKind = FailKind::None;
    m_token = login.token;
    m_tokenExpiry = QDateTime::currentDateTimeUtc().addSecs(lease);
    if (!m_loggedLoginError.isEmpty())
        qCInfo(lcProto) << m_host << "login works again";
    m_loggedLoginError.clear();
    qCDebug(lcProto) << m_host << "logged in, lease" << reported << "s";
    return true;
}

bool ReolinkHttpClient::loginUsableLocked(QString *error) const
{
    if (m_loginLatched && error)
        *error = m_latchedError;
    return !m_loginLatched;
}

bool ReolinkHttpClient::ensureLogin(QString *error)
{
    {
        QMutexLocker lock(&m_mutex);
        if (tokenValidLocked())
            return true;
        // The device rejected this login: don't send it again (polls and
        // settings would otherwise log in every 10 s towards a lockout).
        if (!loginUsableLocked(error))
            return false;
    }
    // One login at a time from this client. Neither this nor the turn below
    // is waited for under m_mutex: token() (the GUI thread's playback URLs)
    // only ever takes m_mutex briefly.
    QMutexLocker loginLock(&m_loginMutex);
    {
        QMutexLocker lock(&m_mutex);
        if (tokenValidLocked())
            return true; // logged in by the thread this one waited for
        if (!loginUsableLocked(error))
            return false;
    }
    if (m_ignoreBlock)
        return loginNow(error, nullptr); // a validation: no turn, never blocked
    // The account's turn, shared with its native logins (bc::LoginGuard).
    bc::LoginTurn turn(m_host, m_username, m_password);
    if (!turn.mayLogIn()) {
        const bc::LoginRefusal why = turn.why();
        QMutexLocker lock(&m_mutex);
        m_failKind = why == bc::LoginRefusal::Locked ? FailKind::Locked
                   : why == bc::LoginRefusal::Other  ? FailKind::Refused
                   : why == bc::LoginRefusal::None   ? FailKind::Transport // released
                                                     : FailKind::Auth;
        if (error)
            *error = why == bc::LoginRefusal::None
                         ? QStringLiteral("another login to the device got no answer; try again later")
                         : QStringLiteral("the device refused this login; not logging in again");
        return false;
    }
    return loginNow(error, &turn);
}

void ReolinkHttpClient::logout()
{
    QMutexLocker lock(&m_mutex);
    if (m_token.isEmpty())
        return;
    // Observed firmware quirk: Logout requires a valid token; without one it
    // fails harmlessly. Best-effort — devices also expire tokens server-side.
    const QString url =
        api::apiUrl(m_host, m_port, m_https, QStringLiteral("Logout"), m_token);
    const Json body = Json::array({api::command(QStringLiteral("Logout"))});
    // Short timeout: a dead device must not pin this (often a pool) thread for 15s.
    post(url, QByteArray::fromStdString(body.dump()), kLogoutTimeoutSec);
    m_token.clear();
    m_tokenExpiry = {};
}

api::BatchResult ReolinkHttpClient::call(const Json &commands, bool quietWhenOk)
{
    api::BatchResult out;
    if (!commands.is_array() || commands.empty()) {
        out.error = QStringLiteral("call() requires a non-empty command array");
        return out;
    }

    // One command exchange at a time per device — see the class comment.
    QMutexLocker requestLock(&m_requestMutex);

    for (int attempt = 0; attempt < 2; ++attempt) {
        QString loginError;
        if (!ensureLogin(&loginError)) {
            out.error = loginError;
            return out;
        }
        QString token;
        {
            QMutexLocker lock(&m_mutex);
            token = m_token;
        }
        const QString firstCmd = QString::fromStdString(jsonStr(commands.front(), "cmd"));
        const QString url = api::apiUrl(m_host, m_port, m_https, firstCmd, token);
        QElapsedTimer timer;
        timer.start();
        const HttpResponse resp = post(url, QByteArray::fromStdString(commands.dump()));
        if (!resp.ok) {
            setFailKind(FailKind::Transport);
            out.error = resp.error;
            logBatch(m_host, commands, out, resp.error, timer.elapsed(), resp.body.size(), quietWhenOk);
            return out;
        }
        out = api::parseBatch(resp.body);
        setFailKind(out.transportOk ? FailKind::None : FailKind::Protocol);
        logBatch(m_host, commands, out, QString(), timer.elapsed(), resp.body.size(), quietWhenOk);
        if (out.transportOk && out.needsRelogin() && attempt == 0) {
            qCDebug(lcProto) << m_host << "token no longer accepted; logging in again";
            // Token invalidated server-side (reboot, credential change) — relogin once.
            // Compare-and-clear: only drop the token WE used, so a token another
            // thread just refreshed survives.
            QMutexLocker lock(&m_mutex);
            if (m_token == token) {
                m_token.clear();
                m_tokenExpiry = {};
            }
            continue;
        }
        return out;
    }
    return out;
}

api::CommandResult ReolinkHttpClient::callOne(const QString &cmd, Json param, int action)
{
    const api::BatchResult batch = call(Json::array({api::command(cmd, std::move(param), action)}));
    if (!batch.transportOk || batch.results.isEmpty()) {
        api::CommandResult r;
        r.cmd = cmd;
        r.detail = batch.error.isEmpty() ? QStringLiteral("no response") : batch.error;
        return r;
    }
    return batch.results.first();
}

QHash<int, QString> fetchChannelUids(const QString &host, const QString &username, const QString &password,
                                     const QList<std::pair<int, bool>> &webPorts)
{
    QHash<int, QString> uids;
    for (const auto &[port, https] : webPorts) {
        ReolinkHttpClient client(host, port, https, username, password);
        const api::CommandResult r = client.callOne(QStringLiteral("GetChannelstatus"));
        if (r.ok) {
            for (const api::ChannelInfo &c : api::parseChannelStatus(r.value))
                if (!c.uid.isEmpty())
                    uids.insert(c.channel, c.uid);
            break;
        }
        const auto why = client.lastFailKind();
        if (why != ReolinkHttpClient::FailKind::None && why != ReolinkHttpClient::FailKind::Transport) {
            // Refused here only: port 9000 took the same login. One try.
            bc::LoginGuard::of(host, username)->reset();
            break;
        }
    }
    return uids;
}

} // namespace rl
