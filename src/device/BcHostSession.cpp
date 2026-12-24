#include "BcHostSession.h"

#include "core/Log.h"
#include "protocol/BaichuanAlarmReport.h"
#include "protocol/BaichuanPtz.h"

#include <algorithm>
#include <set>
#include <utility>

namespace rl {

namespace {
constexpr int kIdlePollMs = 25;     // open, nothing in flight: how often pushes are read
constexpr int kBusyReadMs = 20;     // something in flight: the longest a socket read waits
constexpr size_t kAbandonedKept = 64;
constexpr size_t kEndedStreamsKept = 64;
constexpr int kStreamWaitMs = 200;  // how often a stream's caller looks at its cancel flag
} // namespace

BcHostSession::BcHostSession(BaichuanControl::Params params) : BcHostSession(std::move(params), Options{}) {}

BcHostSession::BcHostSession(BaichuanControl::Params params, Options options)
    : m_params(std::move(params)), m_opt(options)
{
    m_thread = std::thread([this] { run(); });
}

BcHostSession::~BcHostSession()
{
    stop();
}

void BcHostSession::requestStop(int logoutWaitMs)
{
    {
        std::lock_guard lock(m_mutex);
        if (!m_stop && !m_flushDone)
            m_flushing = true; // closes are still taken until they've been sent
        if (!m_stop)
            m_stopAt.start();
        m_stop = true;
        if (logoutWaitMs >= 0)
            m_stopLogoutWaitMs = logoutWaitMs;
    }
    m_cv.notify_all();
}

int BcHostSession::stopRemainingMs() const
{
    std::lock_guard lock(m_mutex);
    if (!m_stop)
        return -1;
    const int cap = m_stopLogoutWaitMs >= 0 ? m_stopLogoutWaitMs : m_opt.logoutWaitMs;
    return std::max(0, cap - int(m_stopAt.elapsed()));
}

int BcHostSession::capped(int budgetMs, const QElapsedTimer &since) const
{
    int left = std::max(0, budgetMs - int(since.elapsed()));
    const int stopLeft = stopRemainingMs();
    if (stopLeft >= 0)
        left = std::min(left, stopLeft);
    return left;
}

void BcHostSession::stop()
{
    requestStop();
    if (m_thread.joinable())
        m_thread.join();
}

void BcHostSession::clearLoginLatch()
{
    {
        std::lock_guard lock(m_mutex);
        m_clearLatch = true;
    }
    m_cv.notify_all();
}

BcDeviceInfo BcHostSession::deviceInfo() const
{
    std::lock_guard lock(m_mutex);
    return m_info;
}

bool BcHostSession::isOpen() const
{
    std::lock_guard lock(m_mutex);
    return m_open;
}

int BcHostSession::loginCount() const
{
    std::lock_guard lock(m_mutex);
    return m_logins;
}

int BcHostSession::followUpsSent() const
{
    std::lock_guard lock(m_mutex);
    return m_followUps;
}

quint64 BcHostSession::armClose(const FollowUp &close, quint64 id)
{
    std::lock_guard lock(m_mutex);
    return armLocked(close, id);
}

quint64 BcHostSession::armLocked(const FollowUp &close, quint64 id)
{
    if (id) {
        const auto sent = m_sentCloses.find(id);
        if (sent != m_sentCloses.end() && sent->second.cmd == close.cmd && sent->second.channel == close.channel
            && sent->second.ext == close.ext && sent->second.body == close.body)
            return id; // this handle's close went out already: never twice
    }
    if (m_flushDone) {
        // The stop sent its closes and logs out: nothing more goes out. A
        // handle a reply named is armed by the session itself when the
        // reply comes (onMessage), before the stop's flush ends; what a
        // caller arms then is that close (sent, above), never a new one.
        qCWarning(lcProto) << m_params.host << "search close" << close.cmd << "armed after the stop sent its closes";
        if (id)
            m_closes.erase(id);
        return 0;
    }
    if (id == 0)
        id = ++m_nextCloseId;
    m_closes[id] = close;
    return id;
}

void BcHostSession::markCloseSent(const Job &job)
{
    const auto it = m_closes.find(job.closeId);
    if (it == m_closes.end())
        return;
    // Armed again with another handle while this one went out: that one
    // still has to go.
    if (it->second.cmd != job.requestCmd || it->second.channel != job.channel || it->second.ext != job.ext
        || it->second.body != job.body)
        return;
    m_sentCloses[job.closeId] = it->second;
    m_closes.erase(it);
    while (m_sentCloses.size() > kSentClosesKept)
        m_sentCloses.erase(m_sentCloses.begin()); // the oldest ids
}

void BcHostSession::unsentClose(Job job, bool stopping)
{
    if (job.done && !stopping) {
        m_waiting.push_front(std::move(job)); // the caller's: on the next login
        return;
    }
    if (job.done) {
        Reply r;
        r.open.failure = BcRpc::FailureKind::Transport;
        finish(job, r);
        return;
    }
    if (job.closeId)
        return; // armed still: the next flush sends it
    // A late reply's follow-up: armed, so the next flush sends it.
    FollowUp f;
    f.cmd = job.requestCmd;
    f.channel = job.channel;
    f.ext = job.ext;
    f.body = job.body;
    std::lock_guard lock(m_mutex);
    armLocked(f, 0);
}

void BcHostSession::disarmClose(quint64 id)
{
    std::lock_guard lock(m_mutex);
    m_closes.erase(id);
}

int BcHostSession::armedCloses() const
{
    std::lock_guard lock(m_mutex);
    return int(m_closes.size());
}

bool BcHostSession::isSearchClose(quint32 cmd)
{
    return cmd == 16 || cmd == 274 || cmd == 518;
}

bool BcHostSession::isSearchCommand(quint32 cmd)
{
    return isSearchClose(cmd) || cmd == 14 || cmd == 15 || cmd == 272 || cmd == 273 || cmd == 516
           || cmd == 517;
}

BcHostSession::OpenResult BcHostSession::open()
{
    Job job;
    job.openOnly = true;
    job.done = std::make_shared<std::promise<Reply>>();
    auto future = job.done->get_future();
    {
        std::lock_guard lock(m_mutex);
        if (m_stop) {
            OpenResult r;
            r.failure = BcRpc::FailureKind::Transport;
            return r;
        }
        if (m_open) {
            // Logged in: a dropped session is noticed by the next request,
            // which logs in again itself.
            OpenResult r;
            r.ok = true;
            r.login = m_logins;
            return r;
        }
        m_queue.push_back(std::move(job));
    }
    m_cv.notify_all();
    return future.get().open;
}

bool BcHostSession::reserveSlot()
{
    std::lock_guard lock(m_mutex);
    if (!m_stop && m_opt.limit && !m_holdsSlot) {
        // Under m_mutex, so the session thread's own take can't race it.
        if (!m_opt.limit->tryAcquire(m_opt.hostId, HostSessionLimit::Kind::Shared))
            return false;
        m_holdsSlot = true;
    }
    ++m_holders;
    return true;
}

void BcHostSession::releaseReservation()
{
    {
        std::lock_guard lock(m_mutex);
        if (m_holders > 0)
            --m_holders;
        m_slotCheck = true;
    }
    m_cv.notify_all();
}

int BcHostSession::reservations() const
{
    std::lock_guard lock(m_mutex);
    return m_holders;
}

BcHostSession::Reply BcHostSession::request(quint32 requestCmd, quint32 responseCmd, int channel,
                                            const QByteArray &ext, const QByteArray &body,
                                            int timeoutMs, bool idempotent, LateReply late, quint64 closeId,
                                            int requireLogin)
{
    Job job;
    job.requestCmd = requestCmd;
    job.responseCmd = responseCmd;
    job.channel = channel;
    job.ext = ext;
    job.body = body;
    job.timeoutMs = timeoutMs;
    job.idempotent = idempotent;
    job.late = std::move(late);
    job.closeId = closeId;
    job.requireLogin = requireLogin;
    job.queuedAt.start();
    job.done = std::make_shared<std::promise<Reply>>();
    auto future = job.done->get_future();
    {
        std::lock_guard lock(m_mutex);
        if (closeId && m_closes.find(closeId) == m_closes.end()) {
            // The session sent this close already (before a logout). Its
            // handle is done with: the record of it goes.
            m_sentCloses.erase(closeId);
            Reply r;
            r.open.ok = true;
            r.closedBySession = true;
            return r;
        }
        // While a stopping session sends its closes, a close still goes.
        if (m_stop && !(closeId && m_flushing)) {
            Reply r;
            r.open.failure = BcRpc::FailureKind::Transport;
            return r;
        }
        m_queue.push_back(std::move(job));
    }
    m_cv.notify_all();
    return future.get();
}

BcHostSession::StreamResult BcHostSession::requestStream(
    quint32 cmd, int channel, const QByteArray &ext, const QByteArray &body, int idleMs, bool idempotent,
    const std::function<bool(const BcRpc::StreamReply &)> &onReply, const std::atomic<bool> *cancel)
{
    StreamResult out;
    const auto stream = std::make_shared<Stream>();
    Job job;
    job.requestCmd = cmd;
    job.responseCmd = cmd;
    job.channel = channel;
    job.ext = ext;
    job.body = body;
    job.timeoutMs = idleMs;
    job.idempotent = idempotent;
    job.stream = stream;
    job.queuedAt.start();
    {
        std::lock_guard lock(m_mutex);
        if (m_stop) {
            out.reply.open.failure = BcRpc::FailureKind::Transport;
            return out;
        }
        m_queue.push_back(std::move(job));
    }
    m_cv.notify_all();
    std::unique_lock lock(stream->mutex);
    for (;;) {
        if (cancel && cancel->load()) {
            out.completed = true;
            break;
        }
        // What came is used up before the end counts.
        if (!stream->replies.empty()) {
            const BcRpc::StreamReply r = std::move(stream->replies.front());
            stream->replies.pop_front();
            out.reply.open.ok = true;
            out.reply.sent = true;
            out.reply.status = r.status;
            lock.unlock();
            const bool more = onReply(r);
            lock.lock();
            if (!more) {
                out.completed = true;
                break;
            }
            continue;
        }
        if (stream->ended) {
            out.reply = stream->end;
            break;
        }
        stream->cv.wait_for(lock, std::chrono::milliseconds(kStreamWaitMs));
    }
    lock.unlock();
    stream->done = true; // the session thread lets go of it (reapStreams)
    return out;
}

void BcHostSession::endStreamNumber(quint32 messId)
{
    m_endedStreams.push_back(messId);
    if (m_endedStreams.size() > kEndedStreamsKept)
        m_endedStreams.pop_front();
}

void BcHostSession::reapStreams()
{
    for (auto it = m_inFlight.begin(); it != m_inFlight.end();) {
        if (it->stream && it->stream->done) {
            endStreamNumber(it->messId);
            it = m_inFlight.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = m_waiting.begin(); it != m_waiting.end();)
        it = it->stream && it->stream->done ? m_waiting.erase(it) : std::next(it);
}

void BcHostSession::run()
{
    std::unique_lock lock(m_mutex);
    for (;;) {
        if (m_inFlight.empty() && m_waiting.empty())
            m_cv.wait_for(lock, std::chrono::milliseconds(m_bc ? kIdlePollMs : 1000),
                          [this] {
                              return m_stop || !m_queue.empty() || m_clearLatch || m_slotCheck
                                     || (m_reconnect && m_bc);
                          });
        m_slotCheck = false;
        if (m_stop)
            break;
        if (std::exchange(m_clearLatch, false)) {
            m_latched = BcRpc::FailureKind::None;
            m_backoff.invalidate();
            m_backoffMs = 0;
        }
        while (!m_queue.empty()) {
            m_waiting.push_back(std::move(m_queue.front()));
            m_queue.pop_front();
        }
        reapStreams();
        // invalidate(true): log out between requests; the next one logs in.
        const bool reconnect = m_reconnect && m_bc && m_inFlight.empty();
        if (reconnect)
            m_reconnect = false;
        lock.unlock();
        if (reconnect) {
            qCDebug(lcProto) << m_params.host << "control session: logging in again (abilities may have changed)";
            // Closing from here: new leases wait for the next login.
            {
                std::lock_guard l(m_mutex);
                m_open = false;
            }
            // The open search handles are closed on this login first; their
            // searches then fail on the new one (requireLogin). A stop asked
            // for meanwhile cuts both waits to what is left of its own.
            flushCloses(m_opt.logoutWaitMs, false);
            const int stopLeft = stopRemainingMs();
            closeSession(true, stopLeft >= 0 ? stopLeft : -1);
            // The flush's closes still unanswered went out on the old login:
            // done with (sent, no answer), never sent again, and nothing of
            // that login holds the new one's in-flight slots or commands.
            for (Job &j : m_inFlight) {
                Reply r;
                r.open.ok = true;
                r.sent = true;
                r.timedOut = true;
                finish(j, r);
            }
            m_inFlight.clear();
            lock.lock();
            if (m_stop)
                continue; // no new login for what waits: it fails at the stop
            lock.unlock();
        }

        if (!m_waiting.empty() && !(m_bc && m_bc->isOpen())) {
            if (m_bc)
                dropped();
            OpenResult result;
            if (!ensureOpen(&result)) {
                // Everything waiting gets the open's answer: one login
                // attempt per demand, however many requests wait on it.
                Reply reply;
                reply.open = result;
                while (!m_waiting.empty()) {
                    finish(m_waiting.front(), reply);
                    m_waiting.pop_front();
                }
            }
        }
        if (m_bc) {
            sendDue();
            if (m_bc)
                readIncoming(m_inFlight.empty() ? 0 : kBusyReadMs);
            if (m_bc)
                expireTimeouts();
            if (m_bc && m_waiting.empty() && m_inFlight.empty() && m_idle.isValid()
                && m_idle.elapsed() >= m_opt.idleCloseMs) {
                // Not while a caller holds a reservation (it is about to
                // use the session). One that comes during the logout keeps
                // the slot, and its request logs in again after it.
                bool close = false;
                {
                    std::lock_guard l(m_mutex);
                    if (m_holders == 0 && m_queue.empty()) {
                        m_open = false;
                        close = true;
                    }
                }
                if (close) {
                    qCDebug(lcProto) << m_params.host << "control session closed (idle)";
                    // A close still armed (one whose own close() couldn't
                    // send it) goes on this login first, as before any
                    // logout (armClose).
                    flushCloses(m_opt.logoutWaitMs, false);
                    closeSession(true);
                }
            }
        }
        if (!m_bc && m_waiting.empty())
            releaseUnusedSlot();
        lock.lock();
    }
    while (!m_queue.empty()) {
        m_waiting.push_back(std::move(m_queue.front()));
        m_queue.pop_front();
    }
    lock.unlock();
    // The search handles still open go first, on this login; the closes and
    // the logout share the stop's wait.
    flushCloses(std::max(0, stopRemainingMs()), true);
    {
        std::lock_guard lock(m_mutex);
        m_flushing = false;
        m_flushDone = true;
        // Closes asked for after the last pass: nothing more goes out.
        while (!m_queue.empty()) {
            m_waiting.push_back(std::move(m_queue.front()));
            m_queue.pop_front();
        }
    }
    Reply ended;
    ended.open.failure = BcRpc::FailureKind::Transport;
    failAll(ended);
    if (m_bc)
        closeSession(true, std::max(0, stopRemainingMs()));
    releaseSlot(); // stopped: whatever callers still hold
}

bool BcHostSession::ensureOpen(OpenResult *result)
{
    using Kind = BcRpc::FailureKind;
    *result = {};
    if (m_latched != Kind::None) {
        // Refused before: no login until one validates (clearLoginLatch).
        result->failure = m_latched;
        result->blocked = true;
        return false;
    }
    if (m_backoff.isValid() && m_backoff.elapsed() < m_backoffMs) {
        result->failure = Kind::Transport;
        return false;
    }
    // One of the host's sessions: its slot, never waited for (callers
    // reserve it first, reserveSlot()). None free: a transport failure, so
    // the reader sees Retry.
    if (m_opt.limit) {
        std::lock_guard lock(m_mutex);
        if (!m_holdsSlot) {
            if (!m_opt.limit->tryAcquire(m_opt.hostId, HostSessionLimit::Kind::Shared)) {
                qCDebug(lcProto) << m_params.host << "control session: no session slot free";
                result->failure = Kind::Transport;
                return false;
            }
            m_holdsSlot = true;
        }
    }
    BaichuanControl::Params p = m_params;
    // The session may be held a while: notice a device that vanished.
    p.tcpKeepAlive = true;
    auto bc = std::make_unique<BaichuanControl>(p);
    const bool ok = bc->open();
    result->loginSent = bc->loginSent();
    if (ok) {
        m_bc = std::move(bc);
        m_backoff.invalidate();
        m_backoffMs = 0;
        m_idle.start();
        BcDeviceInfo info;
        info.type = m_bc->deviceType();
        info.userVer = m_bc->userVer();
        info.sdCard = m_bc->sdCard();
        info.diskNum = m_bc->diskNum();
        info.ioInputPorts = m_bc->ioInputPorts();
        info.binoType = m_bc->binoType();
        info.os = m_bc->operatingSystem();
        info.authType = m_bc->authType();
        info.authMode = m_bc->authMode();
        info.supportBatteryDevice = m_bc->supportBatteryDevice();
        info.sleepMode = m_bc->sleepMode();
        info.channelNum = m_bc->channelNum();
        info.rfNumber = m_bc->rfNumber();
        int logins = 0;
        {
            std::lock_guard lock(m_mutex);
            m_info = info;
            m_open = true;
            m_reconnect = false;
            logins = ++m_logins;
        }
        {
            // A new login: what the last one said is forgotten.
            std::lock_guard lock(m_cacheMutex);
            ++m_cacheGen;
            ++m_loginGen;
            m_channelList.clear();
            m_channelTable = ChannelTable{};
        }
        m_cacheCv.notify_all();
        qCDebug(lcProto) << m_params.host << "control session: login" << logins;
        result->ok = true;
        result->login = logins;
        return true;
    }
    result->failure = bc->lastFailure();
    result->blocked = bc->openBlocked();
    result->connectFailed = result->failure == Kind::Transport && !result->loginSent && !result->blocked;
    if (result->failure == Kind::Auth || result->failure == Kind::Locked || result->failure == Kind::Denied
        || (result->failure == Kind::Refused && result->blocked)) {
        // Never log in again after a final refusal: each one counts towards
        // the device's lockout (as NativePtzLink).
        m_latched = result->failure;
        qCWarning(lcProto) << m_params.host
                           << "control session: login refused; no more logins until one validates";
    } else if (result->failure == Kind::Transport || result->failure == Kind::Protocol) {
        m_backoffMs = m_backoffMs ? std::min(m_backoffMs * 2, m_opt.backoffMaxMs) : m_opt.backoffStartMs;
        m_backoff.start();
    }
    // Other refusals: bc::LoginGuard spaces and counts the next tries.
    return false;
}

void BcHostSession::closeSession(bool logout, int logoutWaitMs)
{
    if (!m_bc)
        return;
    {
        // Closed from here on: open() no longer answers "open" while the
        // logout runs.
        std::lock_guard lock(m_mutex);
        m_open = false;
    }
    if (logout && m_bc->isOpen())
        m_bc->logout(logoutWaitMs >= 0 ? logoutWaitMs : m_opt.logoutWaitMs);
    m_bc->close();
    m_bc.reset();
    m_abandoned.clear();
    m_endedStreams.clear();
    // The slot stays: the run loop gives it back once no request and no
    // reservation needs it (releaseUnusedSlot), stop() at the end.
}

void BcHostSession::releaseSlot()
{
    bool held = false;
    {
        std::lock_guard lock(m_mutex);
        held = std::exchange(m_holdsSlot, false);
    }
    // Outside m_mutex: the release hook may call reserveSlot().
    if (held && m_opt.limit)
        m_opt.limit->release(m_opt.hostId, HostSessionLimit::Kind::Shared);
}

void BcHostSession::releaseUnusedSlot()
{
    bool held = false;
    {
        std::lock_guard lock(m_mutex);
        if (m_holdsSlot && m_holders == 0 && m_queue.empty())
            held = std::exchange(m_holdsSlot, false);
    }
    if (held && m_opt.limit)
        m_opt.limit->release(m_opt.hostId, HostSessionLimit::Kind::Shared);
}

void BcHostSession::dropped()
{
    // In flight when the session went: reads go again on a fresh session
    // (once), the rest fail as lost.
    qCInfo(lcProto) << m_params.host << "control session dropped";
    std::vector<Job> inFlight;
    inFlight.swap(m_inFlight);
    closeSession(false);
    for (auto it = inFlight.rbegin(); it != inFlight.rend(); ++it) {
        if (it->idempotent && it->tries < 2) {
            it->queuedAt.start();
            m_waiting.push_front(std::move(*it));
        } else {
            Reply r;
            r.open.ok = true;
            r.sent = true;
            r.sessionLost = true;
            finish(*it, r);
        }
    }
}

void BcHostSession::sendDue()
{
    for (auto it = m_waiting.begin(); it != m_waiting.end() && m_bc;) {
        if (it->openOnly) {
            Reply r;
            r.open.ok = true;
            r.open.login = loginCount();
            finish(*it, r);
            it = m_waiting.erase(it);
            continue;
        }
        if (int(m_inFlight.size()) >= m_opt.maxInFlight)
            break;
        const quint32 cmd = it->requestCmd;
        if (m_opt.serialiseSameCommand
            && std::any_of(m_inFlight.cbegin(), m_inFlight.cend(),
                           [cmd](const Job &j) { return j.requestCmd == cmd; })) {
            ++it;
            continue;
        }
        if (it->requireLogin > 0 && it->requireLogin != loginCount()) {
            // A search's request on a login other than its own: its handle
            // isn't this login's to use.
            Reply r;
            r.open.ok = true;
            r.sessionLost = true;
            finish(*it, r);
            it = m_waiting.erase(it);
            continue;
        }
        if (it->closeId) {
            bool armed = false;
            {
                std::lock_guard lock(m_mutex);
                armed = m_closes.count(it->closeId) != 0;
            }
            if (!armed) {
                // Sent already, before a logout (stop / reconnect): never
                // again, and never on another login.
                Reply r;
                r.open.ok = true;
                r.closedBySession = true;
                finish(*it, r);
                it = m_waiting.erase(it);
                continue;
            }
        }
        Job job = std::move(*it);
        it = m_waiting.erase(it);
        if (!m_bc->isOpen()) {
            // Gone before anything went out: it waits for the next login.
            m_waiting.push_front(std::move(job));
            dropped();
            return;
        }
        job.messId = m_bc->newMessageId();
        ++job.tries;
        if (!m_bc->sendMessage(job.requestCmd, job.channel, job.messId, job.ext, job.body, true)) {
            if (isSearchClose(job.requestCmd)) {
                // Not known to have reached the device whole (sendMessage:
                // the socket closed during the write; a part of a close
                // does nothing): still armed, it waits for the next login
                // (a caller's) or the next flush (the session's own).
                --job.tries;
                unsentClose(std::move(job), false);
                dropped();
                return;
            }
            // Treated as sent, so a read may go once more and a write
            // fails as lost (dropped()).
            job.sentAt.start();
            m_inFlight.push_back(std::move(job));
            dropped();
            return;
        }
        job.sentAt.start();
        {
            std::lock_guard lock(m_mutex);
            if (!job.done && !job.stream)
                ++m_followUps; // a follow-up: nobody waits for its answer
            if (job.closeId)
                markCloseSent(job); // gone out: stop() needn't send it
        }
        m_inFlight.push_back(std::move(job));
        m_idle.start();
    }
}

void BcHostSession::readIncoming(int waitMs)
{
    if (!m_bc->readMessages(waitMs, [this](const BaichuanControl::Incoming &m) { onMessage(m); }))
        dropped();
}

void BcHostSession::onMessage(const BaichuanControl::Incoming &m)
{
    // A reply finds its request by message number (and command).
    for (auto it = m_inFlight.begin(); it != m_inFlight.end(); ++it) {
        if (it->messId != m.messId || it->responseCmd != m.cmdId)
            continue;
        if (it->stream) {
            // One of a run: its caller says when it has them all.
            it->idempotent = false; // some of it arrived: never from the start again
            it->sentAt.start();
            m_idle.start();
            {
                std::lock_guard lock(it->stream->mutex);
                it->stream->replies.push_back(m_bc->streamReply(m));
            }
            it->stream->cv.notify_all();
            return;
        }
        Job job = std::move(*it);
        m_inFlight.erase(it);
        Reply r;
        r.open.ok = true;
        r.sent = true;
        r.status = m.status;
        r.xml = m_bc->replyXml(m);
        qCDebug(lcProto) << m_params.host << "Baichuan: cmd" << job.requestCmd << "channel" << job.channel
                         << "status" << m.status << "bytes" << m.body.size();
        if (job.late) {
            // A handle this reply names is the session's to close from now
            // on, as soon as the reply is read: a stop or reconnect that
            // comes before its caller arms it still closes it (the caller
            // takes this close, Reply::armedClose).
            const FollowUp f = job.late(m.status, r.xml);
            if (f.cmd != 0) {
                std::lock_guard lock(m_mutex);
                r.armedClose = armLocked(f, 0);
            }
        }
        finish(job, r);
        m_idle.start();
        return;
    }
    // The rest of a stream its caller ended.
    if (m.messId != 0
        && std::find(m_endedStreams.cbegin(), m_endedStreams.cend(), m.messId) != m_endedStreams.cend())
        return;
    // The late reply of a request that timed out: nobody waits for it, but
    // a search it opened is closed (its LateReply's follow-up).
    if (m.messId != 0) {
        const auto ab = std::find_if(m_abandoned.begin(), m_abandoned.end(),
                                     [&](const Abandoned &a) { return a.messId == m.messId; });
        if (ab != m_abandoned.end()) {
            if (ab->late && ab->responseCmd == m.cmdId) {
                const FollowUp f = ab->late(m.status, m_bc->replyXml(m));
                if (f.cmd != 0) {
                    qCDebug(lcProto) << m_params.host << "Baichuan: late reply to a timed-out request; sending cmd"
                                     << f.cmd;
                    Job job;
                    job.requestCmd = f.cmd;
                    job.responseCmd = f.cmd;
                    job.channel = f.channel;
                    job.ext = f.ext;
                    job.body = f.body;
                    job.queuedAt.start();
                    m_waiting.push_front(std::move(job));
                }
            }
            m_abandoned.erase(ab);
            return;
        }
    }
    // The device's heartbeat: answered with a bare 234 header
    // (NativePtzLink).
    if (m.cmdId == bcalarm::kCmdHeartbeat) {
        m_bc->sendBare(bcalarm::kCmdHeartbeat);
        return;
    }
    const QByteArray xml = m_bc->pushXml(m);
    if (m.cmdId == bcalarm::kCmdCameraState)
        onChannelList(xml);
    emit pushed(m.cmdId, m.status, xml);
}

BcHostSession::ChannelTable::Update BcHostSession::ChannelTable::apply(const QByteArray &xml)
{
    const bcalarm::ChannelInfoReport report = bcalarm::parseChannelInfoReport(xml);
    if (!report.ok || report.type != 0)
        return Update::Ignored; // dropped, or not the cameras' table
    // The copy stops at the first missing channel (bcalarm::sdkChannelRows).
    const QVector<bcalarm::ChannelInfoRow> rows = bcalarm::sdkChannelRows(report);
    const bool existed = std::exchange(exists, true);
    for (int i = 0; i < rows.size(); ++i) {
        Slot &slot = entries[size_t(i)];
        slot.changed = slot.state != rows.at(i).state;
        slot.state = rows.at(i).state;
        slot.abilityChanged = rows.at(i).abilityChanged;
    }
    if (!existed)
        return Update::Stored;
    for (const Slot &slot : entries) {
        const int v = slot.abilityChanged == -1 ? int(slot.changed) : slot.abilityChanged;
        if (v == 1)
            return Update::Refetch;
    }
    return Update::Stored;
}

void BcHostSession::onChannelList(const QByteArray &xml)
{
    {
        std::lock_guard lock(m_cacheMutex);
        const ChannelTable::Update u = m_channelTable.apply(xml);
        if (u == ChannelTable::Update::Ignored)
            return; // not the cameras' table
        if (u == ChannelTable::Update::Refetch)
            ++m_cacheGen;
        m_channelList = xml;
        m_channelListLogin = m_loginGen;
    }
    m_cacheCv.notify_all();
}

BcHostSession::CacheEntry BcHostSession::cached(const QString &key, quint32 cmd, const QByteArray &ext,
                                                int timeoutMs, bool parse)
{
    std::unique_lock lock(m_cacheMutex);
    CacheEntry &e = m_cache[key];
    if (e.valid && e.gen == m_cacheGen)
        return e;
    if (e.fetching) {
        // Another caller is asking: take its answer, whatever it is.
        const quint64 seq = e.seq;
        m_cacheCv.wait(lock, [&] { return m_cache[key].seq != seq; });
        return m_cache[key];
    }
    e.fetching = true;
    const quint64 gen = m_cacheGen;
    lock.unlock();
    CacheEntry fresh;
    fresh.reply = request(cmd, cmd, -1, ext, {}, timeoutMs, true);
    if (parse) {
        auto a = std::make_shared<Abilities>();
        a->status = fresh.reply.status;
        a->xml = fresh.reply.xml;
        a->items = bcptz::parseAbilityItems(a->xml);
        a->host = bcptz::parseAbilityHost(a->xml);
        fresh.abilities = std::move(a);
    }
    lock.lock();
    CacheEntry &slot = m_cache[key];
    slot.fetching = false;
    ++slot.seq;
    slot.reply = fresh.reply;
    slot.abilities = fresh.abilities;
    // Only a full answer is kept, and only if nothing changed meanwhile.
    slot.valid = fresh.reply.status == 200 && gen == m_cacheGen;
    slot.gen = gen;
    CacheEntry out = slot;
    lock.unlock();
    m_cacheCv.notify_all();
    return out;
}

std::shared_ptr<const BcHostSession::Abilities> BcHostSession::abilities(int timeoutMs)
{
    const CacheEntry e = cached(QStringLiteral("199"), bcptz::kCmdAbilities, {}, timeoutMs, true);
    return e.abilities ? e.abilities : std::make_shared<const Abilities>();
}

BcHostSession::Reply BcHostSession::userAbility(const QString &user, const QByteArray &ext, int timeoutMs)
{
    return cached(QStringLiteral("151:") + user, 151, ext, timeoutMs, false).reply;
}

QByteArray BcHostSession::channelList(int waitMs)
{
    std::unique_lock lock(m_cacheMutex);
    const quint64 login = m_loginGen;
    m_cacheCv.wait_for(lock, std::chrono::milliseconds(waitMs),
                       [&] { return m_channelListLogin == m_loginGen || m_loginGen != login; });
    // Nothing on this login: later callers don't wait again.
    if (m_channelListLogin != m_loginGen)
        m_channelListLogin = m_loginGen;
    return m_channelList;
}

void BcHostSession::invalidate(bool reconnect)
{
    {
        std::lock_guard lock(m_cacheMutex);
        ++m_cacheGen;
    }
    m_cacheCv.notify_all();
    if (!reconnect)
        return;
    {
        std::lock_guard lock(m_mutex);
        m_reconnect = true;
    }
    m_cv.notify_all();
}

void BcHostSession::expireTimeouts()
{
    // The other requests carry on. A dead connection shows as a socket error,
    // or through TCP keepalive. A request still waiting to go out (behind
    // others of its command, or the in-flight cap) gives up after its timeout
    // too, but not a stream: the one ahead of it is bounded by its own idle
    // timeout.
    for (auto it = m_waiting.begin(); it != m_waiting.end();) {
        if (it->openOnly || it->stream || isSearchCommand(it->requestCmd) || it->queuedAt.elapsed() < it->timeoutMs) {
            ++it;
            continue;
        }
        qCWarning(lcProto) << m_params.host << "Baichuan: cmd" << it->requestCmd << "channel" << it->channel
                           << "never went out (session busy)";
        Reply r;
        r.open.ok = true;
        r.timedOut = true;
        finish(*it, r);
        it = m_waiting.erase(it);
    }
    for (auto it = m_inFlight.begin(); it != m_inFlight.end();) {
        if (it->sentAt.elapsed() < it->timeoutMs) {
            ++it;
            continue;
        }
        qCWarning(lcProto) << m_params.host << "Baichuan: no reply to cmd" << it->requestCmd << "channel"
                           << it->channel;
        if (it->stream) {
            endStreamNumber(it->messId);
        } else {
            m_abandoned.push_back({it->messId, it->responseCmd, std::move(it->late)});
            if (m_abandoned.size() > kAbandonedKept)
                m_abandoned.pop_front();
        }
        Reply r;
        r.open.ok = true;
        r.sent = true;
        r.timedOut = true;
        finish(*it, r);
        it = m_inFlight.erase(it);
    }
}

void BcHostSession::finish(Job &job, Reply reply)
{
    if (const auto stream = std::exchange(job.stream, nullptr)) {
        {
            std::lock_guard lock(stream->mutex);
            stream->ended = true;
            stream->end = std::move(reply);
        }
        stream->cv.notify_all();
        return;
    }
    if (job.done)
        job.done->set_value(std::move(reply));
    job.done.reset();
}

void BcHostSession::flushCloses(int budgetMs, bool stopping)
{
    // See armClose. All closes go out at once, not one per command; the
    // loop runs until none is armed, waiting or unanswered, or the budget
    // is spent: a close armed again meanwhile (a page that named a new
    // handle), asked for by a search the stop woke, or a late reply's
    // follow-up goes out in the same window.
    if (!m_bc || !m_bc->isOpen())
        return;
    if (stopping) {
        // The other requests fail now, so their searches come to their
        // close while this connection is still open.
        Reply lost;
        lost.open.ok = true;
        lost.sent = true;
        lost.sessionLost = true;
        for (auto it = m_inFlight.begin(); it != m_inFlight.end();) {
            if (isSearchClose(it->requestCmd)) {
                ++it;
                continue;
            }
            // A search open's late reply still gets its close in this window.
            if (it->stream)
                endStreamNumber(it->messId);
            else
                m_abandoned.push_back({it->messId, it->responseCmd, std::move(it->late)});
            finish(*it, lost);
            it = m_inFlight.erase(it);
        }
        Reply unsent;
        unsent.open.failure = BcRpc::FailureKind::Transport;
        for (auto it = m_waiting.begin(); it != m_waiting.end();) {
            if (isSearchClose(it->requestCmd) && !it->openOnly) {
                ++it;
                continue;
            }
            finish(*it, unsent);
            it = m_waiting.erase(it);
        }
    }
    std::vector<quint32> pending;
    for (const Job &j : m_inFlight)
        if (isSearchClose(j.requestCmd))
            pending.push_back(j.messId);
    QElapsedTimer t;
    t.start();
    bool socketOk = true;
    for (;;) {
        std::deque<Job> send;
        {
            std::lock_guard lock(m_mutex);
            // Closes callers asked for meanwhile go in this pass (a stop
            // takes everything; the rest fails there).
            for (auto it = m_queue.begin(); it != m_queue.end();) {
                if (stopping || (isSearchClose(it->requestCmd) && !it->openOnly)) {
                    m_waiting.push_back(std::move(*it));
                    it = m_queue.erase(it);
                } else {
                    ++it;
                }
            }
            // A close goes from m_closes only once it went out (or its write
            // began): one never sent stays armed, for the next login (see
            // dropped()) or, stopping, for nothing.
            std::set<quint64> taken;
            for (auto it = m_waiting.begin(); it != m_waiting.end();) {
                if (isSearchClose(it->requestCmd) && !it->openOnly) {
                    if (it->closeId && m_closes.count(it->closeId) == 0) {
                        // Sent already: never twice.
                        Reply r;
                        r.open.ok = true;
                        r.closedBySession = true;
                        finish(*it, r);
                    } else {
                        if (it->closeId)
                            taken.insert(it->closeId);
                        send.push_back(std::move(*it));
                    }
                    it = m_waiting.erase(it);
                } else {
                    ++it;
                }
            }
            for (const auto &[id, close] : m_closes) {
                if (taken.count(id))
                    continue;
                Job job;
                job.requestCmd = close.cmd;
                job.responseCmd = close.cmd;
                job.channel = close.channel;
                job.ext = close.ext;
                job.body = close.body;
                job.closeId = id;
                send.push_back(std::move(job));
            }
        }
        std::deque<Job> unsent;
        for (Job &job : send) {
            if (socketOk) {
                job.messId = m_bc->newMessageId();
                ++job.tries;
                job.sentAt.start();
                socketOk = m_bc->sendMessage(job.requestCmd, job.channel, job.messId, job.ext, job.body, true);
                qCDebug(lcProto) << m_params.host << "control session closing: search close" << job.requestCmd
                                 << (socketOk ? "sent" : "not sent");
                if (socketOk) {
                    {
                        std::lock_guard lock(m_mutex);
                        if (job.closeId)
                            markCloseSent(job);
                        if (!job.done)
                            ++m_followUps;
                    }
                    pending.push_back(job.messId);
                    m_inFlight.push_back(std::move(job));
                    continue;
                }
                --job.tries;
            }
            // Not known to have gone out whole (see sendDue): still armed. A caller's close waits for the next login (a
            // reconnect's); stopping, it fails.
            if (job.done && !stopping) {
                unsent.push_back(std::move(job));
            } else if (job.done) {
                Reply r;
                r.open.failure = BcRpc::FailureKind::Transport;
                finish(job, r);
            } else {
                unsentClose(std::move(job), stopping);
            }
        }
        while (!unsent.empty()) {
            m_waiting.push_front(std::move(unsent.back()));
            unsent.pop_back();
        }
        const bool unanswered = std::any_of(m_inFlight.cbegin(), m_inFlight.cend(), [&](const Job &j) {
            return std::find(pending.cbegin(), pending.cend(), j.messId) != pending.cend();
        });
        bool more = false;
        {
            std::lock_guard lock(m_mutex);
            more = !m_closes.empty() || (stopping && !m_queue.empty())
                   || std::any_of(m_queue.cbegin(), m_queue.cend(),
                                  [](const Job &j) { return isSearchClose(j.requestCmd) && !j.openOnly; });
        }
        more = more || std::any_of(m_waiting.cbegin(), m_waiting.cend(), [](const Job &j) {
                   return isSearchClose(j.requestCmd) && !j.openOnly;
               });
        // A stop also waits for the search opens it failed, or that timed
        // out before it, still unanswered (a LateReply kept): the handle
        // their reply names is closed in the same window, within its cap.
        const bool openAnswerDue = stopping && std::any_of(m_abandoned.cbegin(), m_abandoned.cend(),
                                                           [](const Abandoned &a) { return bool(a.late); });
        if (!socketOk || !m_bc->isOpen() || capped(budgetMs, t) <= 0 || !(unanswered || more || openAnswerDue))
            break;
        if (!m_bc->readMessages(kBusyReadMs, [this](const BaichuanControl::Incoming &m) { onMessage(m); }))
            break;
    }
}

void BcHostSession::failAll(const Reply &reply)
{
    for (Job &j : m_inFlight) {
        Reply r = reply;
        r.sent = true;
        r.sessionLost = true;
        finish(j, r);
    }
    m_inFlight.clear();
    for (Job &j : m_waiting)
        finish(j, reply);
    m_waiting.clear();
}

// ---------------------------------------------------------------------------

BcLease::BcLease(std::shared_ptr<BcHostSession> session, int subChannel, int replyTimeoutMs)
    : m_session(std::move(session)), m_subChannel(subChannel), m_replyTimeoutMs(replyTimeoutMs)
{
}

bool BcLease::open()
{
    m_lost = false;
    m_timedOut = false;
    m_anySent = false;
    m_openResult = m_session ? m_session->open() : BcHostSession::OpenResult{};
    if (!m_session)
        m_openResult.failure = FailureKind::Transport;
    if (m_openResult.ok)
        m_info = m_session->deviceInfo();
    return m_openResult.ok;
}

void BcLease::noteReply(const BcHostSession::Reply &r)
{
    if (r.sent)
        m_anySent = true;
    if (r.sessionLost || (!r.open.ok && !r.sent)) {
        // Gone, and not back for this request: like a dropped session of
        // its own, later requests on this lease send nothing.
        m_lost = true;
        if (!r.open.ok) {
            m_openResult.failure = r.open.failure;
            m_openResult.loginSent = m_openResult.loginSent || r.open.loginSent;
            m_openResult.blocked = m_openResult.blocked || r.open.blocked;
            m_openResult.connectFailed = r.open.connectFailed;
        }
    } else if (r.timedOut) {
        m_timedOut = true;
    }
}

bool BcLease::transactStream(quint32 cmdId, int channel, const QByteArray &bodyXml,
                             const std::function<bool(const StreamReply &)> &onReply, int idleTimeoutMs,
                             const std::atomic<bool> *cancel)
{
    if (!isOpen())
        return false;
    const BcHostSession::StreamResult r = m_session->requestStream(
        cmdId, channel, channel < 0 ? QByteArray() : bc::channelExtension(channel, m_subChannel), bodyXml,
        idleTimeoutMs, m_idempotent, onReply, cancel);
    if (r.completed)
        m_anySent = m_anySent || r.reply.sent;
    else
        noteReply(r.reply);
    return r.completed;
}

QByteArray BcLease::exchange(quint32 requestCmd, quint32 responseCmd, int channel, const QByteArray &bodyXml,
                             const QByteArray &ext, quint16 *statusOut)
{
    m_armedClose = 0;
    if (!isOpen())
        return {};
    const BcHostSession::Reply r =
        m_session->request(requestCmd, responseCmd, channel, ext, bodyXml, m_replyTimeoutMs, m_idempotent, m_late, 0,
                           m_loginBound ? m_openResult.login : 0);
    m_armedClose = r.armedClose;
    noteReply(r);
    if (m_lost)
        return {};
    if (r.status != 0 && statusOut)
        *statusOut = r.status;
    return r.xml;
}

} // namespace rl
