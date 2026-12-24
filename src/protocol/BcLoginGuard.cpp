#include "BcLoginGuard.h"

#include "core/Log.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QHash>
#include <QThread>

namespace rl::bc {

namespace {
std::mutex g_registryMutex;
QHash<QString, std::shared_ptr<LoginGuard>> g_registry;
std::mutex g_hookMutex;
std::function<void(const LoginGuard::Blocked &)> g_hook;

QByteArray hashOf(const QString &password)
{
    return QCryptographicHash::hash(password.toUtf8(), QCryptographicHash::Sha256);
}
} // namespace

LoginGuard::LoginGuard(QString host, QString username)
    : m_host(std::move(host)), m_username(std::move(username))
{
}

QString LoginGuard::normalHost(const QString &host)
{
    QString h = host.trimmed().toLower();
    if (h.size() >= 2 && h.startsWith(QLatin1Char('[')) && h.endsWith(QLatin1Char(']')))
        h = h.mid(1, h.size() - 2);
    return h;
}

std::shared_ptr<LoginGuard> LoginGuard::of(const QString &host, const QString &username)
{
    const QString h = normalHost(host);
    const QString key = h + QLatin1Char('\n') + username;
    std::lock_guard lock(g_registryMutex);
    std::shared_ptr<LoginGuard> &guard = g_registry[key];
    if (!guard)
        guard.reset(new LoginGuard(h, username));
    return guard;
}

void LoginGuard::setBlockedHook(std::function<void(const Blocked &)> hook)
{
    std::lock_guard lock(g_hookMutex);
    g_hook = std::move(hook);
}

void LoginGuard::setPassword(const QString &password)
{
    std::lock_guard lock(m_mutex);
    m_passwordHash = password.isEmpty() ? QByteArray() : hashOf(password);
    m_awaitingPassword = false;
}

void LoginGuard::awaitPassword()
{
    {
        std::lock_guard lock(m_mutex);
        m_awaitingPassword = true;
    }
    m_cv.notify_all();
}

LoginRefusal LoginGuard::blocked()
{
    std::lock_guard lock(m_mutex);
    return m_blocked;
}

bool LoginGuard::setBlockedLocked(LoginRefusal why)
{
    if (why == LoginRefusal::None || m_blocked == why || m_blocked == LoginRefusal::Locked)
        return false;
    m_blocked = why;
    return true;
}

void LoginGuard::block(LoginRefusal why)
{
    {
        std::lock_guard lock(m_mutex);
        setBlockedLocked(why);
    }
    m_cv.notify_all();
}

void LoginGuard::reset()
{
    {
        std::lock_guard lock(m_mutex);
        m_blocked = LoginRefusal::None;
        m_refusals = 0;
        m_notBefore = {};
        ++m_generation;
    }
    m_cv.notify_all();
}

quint64 LoginGuard::generation()
{
    std::lock_guard lock(m_mutex);
    return m_generation;
}

bool LoginGuard::report(LoginRefusal result, bool answered, quint64 gen, const QString &password)
{
    if (!answered)
        return false;
    bool newlyBlocked = false;
    LoginRefusal why = LoginRefusal::None;
    {
        std::lock_guard lock(m_mutex);
        if (gen != m_generation)
            return false; // from before a validated login
        if (!m_passwordHash.isEmpty() && hashOf(password) != m_passwordHash)
            return false; // an old password's answer
        if (result == LoginRefusal::None) {
            m_refusals = 0;
            ++m_okSeq;
        } else if (result == LoginRefusal::Other) {
            // Counted whatever is open: the cap is on logins.
            m_notBefore = Clock::now() + std::chrono::milliseconds(kRefusalRetryMs);
            if (++m_refusals >= kRefusalAttempts)
                newlyBlocked = setBlockedLocked(LoginRefusal::Other);
        } else {
            newlyBlocked = setBlockedLocked(result);
        }
        why = m_blocked;
    }
    m_cv.notify_all();
    if (newlyBlocked) {
        std::function<void(const Blocked &)> hook;
        {
            std::lock_guard lock(g_hookMutex);
            hook = g_hook;
        }
        if (hook)
            hook({m_host, m_username, password, why});
    }
    return true;
}

LoginGuard::Pass LoginGuard::enter(const std::atomic<bool> &abort, LoginRefusal *why, int maxWaitMs,
                                   bool emptyPassword)
{
    *why = LoginRefusal::None;
    // The GUI thread must never sit in a login wait (up to maxWaitMs).
    const QCoreApplication *app = QCoreApplication::instance();
    const bool guiThread = app && QThread::currentThread() == app->thread();
    const auto deadline = Clock::now() + std::chrono::milliseconds(qMax(0, maxWaitMs));
    std::unique_lock lock(m_mutex);
    const quint64 okSeen = m_okSeq;
    const quint64 releaseSeen = m_releaseSeq;
    for (;;) {
        if (abort.load())
            return Pass::Ended;
        if (m_blocked != LoginRefusal::None) {
            *why = m_blocked;
            return Pass::Ended;
        }
        if (m_awaitingPassword || (emptyPassword && !m_passwordHash.isEmpty()))
            return Pass::Released;
        if (m_okSeq != okSeen)
            return Pass::Go;
        if (m_releaseSeq != releaseSeen)
            return Pass::Released;
        const auto now = Clock::now();
        if (!m_busy && now >= m_notBefore) {
            m_busy = true;
            return Pass::Owner;
        }
        if (guiThread) {
            static std::once_flag warned;
            std::call_once(warned, [] {
                qCWarning(lcProto) << "a login on the GUI thread would wait for its turn; not sent";
            });
            return Pass::Released;
        }
        if (now >= deadline)
            return Pass::Released;
        // Short waits, so an abort (a stopped pane) is seen soon.
        auto until = std::min(now + std::chrono::milliseconds(300), deadline);
        if (!m_busy && m_notBefore < until)
            until = m_notBefore;
        m_cv.wait_until(lock, until);
    }
}

void LoginGuard::leave(bool owner, bool answered)
{
    {
        std::lock_guard lock(m_mutex);
        if (owner)
            m_busy = false;
        if (owner && !answered)
            ++m_releaseSeq; // the device didn't answer: nobody queues behind it
    }
    m_cv.notify_all();
}

LoginTurn::LoginTurn(const QString &host, const QString &username, const QString &password,
                     const std::atomic<bool> &abort, int maxWaitMs)
    : m_guard(LoginGuard::of(host, username)), m_password(password)
{
    m_pass = m_guard->enter(abort, &m_why, maxWaitMs, password.isEmpty());
    m_generation = m_guard->generation();
    if (!mayLogIn())
        m_done = true; // nothing to report, no turn to give back
}

bool LoginTurn::answer(LoginRefusal result)
{
    m_answered = true;
    return m_guard->report(result, true, m_generation, m_password);
}

void LoginTurn::finish()
{
    if (m_done)
        return;
    m_done = true;
    m_guard->leave(m_pass == LoginGuard::Pass::Owner, m_answered);
}

const std::atomic<bool> &LoginTurn::noAbort()
{
    static const std::atomic<bool> never{false};
    return never;
}

} // namespace rl::bc
