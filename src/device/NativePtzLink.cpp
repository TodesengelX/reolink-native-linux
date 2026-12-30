#include "NativePtzLink.h"

#include "core/Log.h"
#include "protocol/BaichuanAlarmReport.h"
#include "protocol/BcLoginStatus.h"

#include <utility>

namespace rl {

namespace {
constexpr int kIdleCloseMs = 20000;      // close a session unused this long
constexpr int kUnreachablePauseMs = 60000; // after a failed connect, use HTTP this long
constexpr int kPushPollMs = 150;        // while listening: how often pushes are read between jobs
} // namespace

NativePtzLink::NativePtzLink(BaichuanControl::Params params) : m_params(std::move(params))
{
    m_thread = std::thread([this] { run(); });
}

NativePtzLink::~NativePtzLink()
{
    {
        std::lock_guard lock(m_mutex);
        m_stop = true;
        m_jobs.clear();
    }
    m_cv.notify_all();
    if (m_thread.joinable())
        m_thread.join();
}

void NativePtzLink::post(std::function<void(NativePtzLink &)> job)
{
    {
        std::lock_guard lock(m_mutex);
        if (m_stop)
            return;
        m_jobs.push_back(std::move(job));
    }
    m_cv.notify_one();
}

void NativePtzLink::setPushHandler(BaichuanControl::PushHandler handler)
{
    m_pushHandler = std::move(handler);
}

void NativePtzLink::setLoginHandler(std::function<void(const BaichuanControl &)> handler)
{
    m_loginHandler = std::move(handler);
}

void NativePtzLink::setSessionHandler(std::function<void(SessionEvent, int)> handler)
{
    m_sessionHandler = std::move(handler);
}

void NativePtzLink::closeSession(SessionEvent why)
{
    if (!m_bc)
        return;
    m_bc->close();
    m_bc.reset();
    if (m_sessionHandler)
        m_sessionHandler(why, 0);
}

void NativePtzLink::onPush(quint32 cmdId, quint16 status, const QByteArray &xml)
{
    // The device's heartbeat: answered with an empty 234 frame.
    if (cmdId == bcalarm::kCmdHeartbeat) {
        if (m_bc)
            m_bc->sendBare(bcalarm::kCmdHeartbeat);
        return;
    }
    // The answer to this session's start-alarm-report request.
    if (cmdId == bcalarm::kCmdStartAlarmReport) {
        qCInfo(lcProto) << m_params.host << "alarm report start: status" << status;
        if (m_sessionHandler)
            m_sessionHandler(SessionEvent::Subscribed, status);
        return;
    }
    if (m_pushHandler)
        m_pushHandler(cmdId, status, xml);
}

void NativePtzLink::setListening(bool on)
{
    {
        std::lock_guard lock(m_mutex);
        if (m_listening == on)
            return;
        m_listening = on;
    }
    m_cv.notify_one();
}

void NativePtzLink::reconnect()
{
    {
        std::lock_guard lock(m_mutex);
        m_reconnect = true;
    }
    m_cv.notify_one();
}

void NativePtzLink::run()
{
    std::unique_lock lock(m_mutex);
    for (;;) {
        m_cv.wait_for(lock, std::chrono::milliseconds(m_listening ? kPushPollMs : kIdleCloseMs),
                      [this] { return m_stop || !m_jobs.empty() || m_reconnect; });
        if (m_stop)
            break;
        if (m_reconnect) {
            m_reconnect = false;
            lock.unlock();
            closeSession(SessionEvent::Closed);
            lock.lock();
        }
        if (m_jobs.empty()) {
            if (m_listening) {
                // Between jobs: read what the device pushed. A dropped session
                // is opened again (a fresh login brings the current marker).
                lock.unlock();
                if (ensureOpen() && !m_bc->pollPushes(0))
                    closeSession(SessionEvent::Lost);
                m_idle.start();
                lock.lock();
                continue;
            }
            if (m_bc && m_idle.isValid() && m_idle.elapsed() >= kIdleCloseMs) {
                lock.unlock();
                closeSession(SessionEvent::Closed);
                qCDebug(lcProto) << m_params.host << "native PTZ session closed (idle)";
                lock.lock();
            }
            continue;
        }
        auto job = std::move(m_jobs.front());
        m_jobs.pop_front();
        lock.unlock();
        job(*this);
        m_idle.start();
        lock.lock();
    }
    lock.unlock();
    closeSession(SessionEvent::Closed);
}

bool NativePtzLink::ensureOpen()
{
    if (m_bc && m_bc->isOpen())
        return true;
    {
        std::lock_guard lock(m_mutex);
        if (m_clearLatch) {
            m_clearLatch = false;
            m_authFailed = false;
            m_refusedPause.invalidate();
        }
    }
    if (m_authFailed)
        return false;
    if (m_unreachable.isValid() && m_unreachable.elapsed() < kUnreachablePauseMs)
        return false;
    if (m_refusedPause.isValid() && m_refusedPause.elapsed() < bc::kRefusalRetryMs)
        return false;
    m_bc = std::make_unique<BaichuanControl>(m_params);
    // Before open(): the login burst carries state pushes.
    m_bc->setPushHandler([this](quint32 cmdId, quint16 status, const QByteArray &xml) {
        onPush(cmdId, status, xml);
    });
    if (m_bc->open()) {
        m_unreachable.invalidate();
        m_unreachableLogged = false;
        m_refusedPause.invalidate();
        qCDebug(lcProto) << m_params.host << "native PTZ session open";
        if (m_loginHandler)
            m_loginHandler(*m_bc);
        // Alarm reports on, once per session (no body, no extension). The answer
        // comes in with the pushes (onPush), so a device that never answers
        // costs a PTZ press nothing.
        const bool subscribe = m_bc->channelNum() > 0;
        if (m_sessionHandler)
            m_sessionHandler(SessionEvent::Opened, subscribe ? 0 : -1);
        if (subscribe)
            m_bc->sendOnly(bcalarm::kCmdStartAlarmReport, -1);
        return true;
    }
    const auto failure = m_bc->lastFailure();
    const bool blocked = m_bc->openBlocked();
    m_bc.reset();
    using Kind = BaichuanControl::FailureKind;
    if (failure == Kind::Auth || failure == Kind::Locked || failure == Kind::Denied) {
        // Never retry a refused login: it counts toward the device's lockout.
        m_authFailed = true;
        qCWarning(lcProto) << m_params.host
                           << "native PTZ login refused; using HTTP for PTZ until a login validates";
    } else if (failure == Kind::Refused && blocked) {
        // The account's refusals reached kRefusalAttempts (counted with every
        // other login to it, bc::LoginGuard): stop.
        m_authFailed = true;
        qCWarning(lcProto) << m_params.host
                           << "native PTZ login refused too often; using HTTP for PTZ until a login validates";
    } else if (failure == Kind::Refused) {
        m_refusedPause.start(); // the next try at least kRefusalRetryMs later
        qCInfo(lcProto) << m_params.host << "native PTZ login refused; trying again in"
                        << bc::kRefusalRetryMs / 1000 << "s";
    } else {
        m_unreachable.start();
        // Also a device that takes the connection and then says nothing or
        // hangs up (Protocol): it is just as gone (#99).
        if (m_sessionHandler && (failure == Kind::Transport || failure == Kind::Protocol))
            m_sessionHandler(SessionEvent::Unreachable, 0);
        // A listening session tries again every minute: say it once.
        if (!std::exchange(m_unreachableLogged, true))
            qCInfo(lcProto) << m_params.host
                            << "native PTZ unavailable (port" << m_params.port
                            << "); using HTTP for a minute";
        else
            qCDebug(lcProto) << m_params.host << "native PTZ still unavailable (port" << m_params.port << ")";
    }
    return false;
}

void NativePtzLink::clearLoginLatch()
{
    {
        std::lock_guard lock(m_mutex);
        m_clearLatch = true;
    }
    m_cv.notify_one();
}

void NativePtzLink::setSubChannel(int channel, int subChannel)
{
    if (subChannel < 0)
        m_subChannel.remove(channel);
    else
        m_subChannel.insert(channel, subChannel);
}

NativePtzLink::Reply NativePtzLink::call(quint32 cmdId, int channel, const QByteArray &body, int lens,
                                         int timeoutMs)
{
    Reply reply;
    if (m_unsupported.contains(cmdId))
        return reply;
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (!ensureOpen())
            return reply;
        quint16 status = 0;
        const int usualTimeout = m_bc->replyTimeout();
        if (timeoutMs > 0)
            m_bc->setReplyTimeout(timeoutMs);
        const int subChannel = lens == kSelectedLens ? m_subChannel.value(channel, -1) : lens;
        if (subChannel >= 0) {
            const QByteArray ext =
                "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<Extension version=\"1.1\">\n<channelId>"
                + QByteArray::number(channel) + "</channelId>\n<subChannel>"
                + QByteArray::number(subChannel) + "</subChannel>\n</Extension>\n";
            reply.body = m_bc->transactExt(cmdId, channel, body, ext, &status);
        } else {
            reply.body = m_bc->transact(cmdId, channel, body, &status);
        }
        if (timeoutMs > 0) {
            m_bc->setReplyTimeout(usualTimeout);
            if (status == 0)
                return reply; // not resent: it may still be running
        }
        if (status != 0) {
            reply.sent = true;
            reply.status = status;
            if (status == 405) {
                m_unsupported.insert(cmdId);
                qCInfo(lcProto) << m_params.host << "native PTZ: cmd" << cmdId
                                << "not supported; using HTTP for it";
            }
            return reply;
        }
        // No answer: the device may have closed an idle session. Log in again once.
        closeSession(SessionEvent::Lost);
    }
    // Unanswered on a fresh session too: the device ignores this command.
    if (!m_authFailed && !m_unreachable.isValid() && !m_refusedPause.isValid()) {
        m_unsupported.insert(cmdId);
        qCInfo(lcProto) << m_params.host << "native PTZ: no answer to cmd" << cmdId
                        << "; using HTTP for it";
    }
    return reply;
}

} // namespace rl
