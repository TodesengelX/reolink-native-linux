#include "NativePtzLink.h"

#include "core/Log.h"

namespace rl {

namespace {
constexpr int kIdleCloseMs = 20000;      // close a session unused this long
constexpr int kUnreachablePauseMs = 60000; // after a failed connect, use HTTP this long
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

void NativePtzLink::run()
{
    std::unique_lock lock(m_mutex);
    for (;;) {
        m_cv.wait_for(lock, std::chrono::milliseconds(kIdleCloseMs),
                      [this] { return m_stop || !m_jobs.empty(); });
        if (m_stop)
            break;
        if (m_jobs.empty()) {
            if (m_bc && m_idle.isValid() && m_idle.elapsed() >= kIdleCloseMs) {
                lock.unlock();
                m_bc->close();
                m_bc.reset();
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
    if (m_bc)
        m_bc->close();
    m_bc.reset();
}

bool NativePtzLink::ensureOpen()
{
    if (m_bc && m_bc->isOpen())
        return true;
    if (m_authFailed)
        return false;
    if (m_unreachable.isValid() && m_unreachable.elapsed() < kUnreachablePauseMs)
        return false;
    m_bc = std::make_unique<BaichuanControl>(m_params);
    if (m_bc->open()) {
        m_unreachable.invalidate();
        qCDebug(lcProto) << m_params.host << "native PTZ session open";
        return true;
    }
    const auto failure = m_bc->lastFailure();
    m_bc.reset();
    if (failure == BaichuanControl::FailureKind::Auth
        || failure == BaichuanControl::FailureKind::Locked) {
        // Never retry a refused login: it counts toward the device's lockout.
        m_authFailed = true;
        qCWarning(lcProto) << m_params.host
                           << "native PTZ login refused; using HTTP for PTZ from now on";
    } else {
        m_unreachable.start();
        qCInfo(lcProto) << m_params.host
                        << "native PTZ unavailable (port" << m_params.port
                        << "); using HTTP for a minute";
    }
    return false;
}

NativePtzLink::Reply NativePtzLink::call(quint32 cmdId, int channel, const QByteArray &body)
{
    Reply reply;
    if (m_unsupported.contains(cmdId))
        return reply;
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (!ensureOpen())
            return reply;
        quint16 status = 0;
        reply.body = m_bc->transact(cmdId, channel, body, &status);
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
        m_bc->close();
        m_bc.reset();
    }
    // Unanswered on a fresh session too: the device ignores this command.
    if (!m_authFailed && !m_unreachable.isValid()) {
        m_unsupported.insert(cmdId);
        qCInfo(lcProto) << m_params.host << "native PTZ: no answer to cmd" << cmdId
                        << "; using HTTP for it";
    }
    return reply;
}

} // namespace rl
