#pragma once

#include "device/HostSessionLimit.h"
#include "device/PendingJobs.h"

#include <QHash>
#include <QMutex>
#include <QString>
#include <QThreadPool>

#include <deque>
#include <functional>

namespace rl {

// Device reads, one waiting line per host.
// A read goes to the thread pool only once its host has a free read slot
// (HostSessionLimit), so no pool thread ever sits waiting for a slot. A host
// that is slow or offline can hold at most its own read slots' worth of
// threads; the other hosts' reads keep running on the rest.
// A read over the host's shared control session (BcHostSession) opens no
// session of its own: it takes no read slot, at most kConnectionlessPerHost
// run at once per host, and it starts only once its `gate` says yes: the
// session's slot of the host's budget is held (BcHostSession::reserveSlot,
// non-blocking). Until then it waits here, not on a pool thread, and the next
// slot released on the host tries again. So no pool thread ever waits for a
// session slot that a job still queued for the pool would free.
// Reads asked for by a settings page carry the page's scope (its camera and
// section). When a read with a new scope comes in, the reads of every other
// scope that haven't started yet are dropped: the page they were for has
// moved on. Reads without a scope are never dropped.
class HostReadQueue
{
public:
    // `jobs` tracks the reads, `pool` runs them, `limit` bounds the sessions
    // per host. All must outlive this queue. Installs `limit`'s release hook.
    HostReadQueue(PendingJobs *jobs, QThreadPool *pool, HostSessionLimit *limit)
        : m_jobs(jobs), m_pool(pool), m_limit(limit)
    {
        m_limit->setReleaseHook([this](qint64 hostId) { pump(hostId); });
    }
    ~HostReadQueue() { m_limit->setReleaseHook({}); }
    HostReadQueue(const HostReadQueue &) = delete;
    HostReadQueue &operator=(const HostReadQueue &) = delete;

    static constexpr int kConnectionlessPerHost = 3;

    // Queues `job` behind the host's earlier reads. Any thread. With a
    // `gate`, the job takes no read slot and starts once gate() is true
    // (called under the queue's lock; it must not block or call back in);
    // `ungate` runs once the job has ended (even when quitting), to give
    // back what the gate took.
    void enqueue(qint64 hostId, std::function<void()> job, const QString &scope = QString(),
                 std::function<bool()> gate = {}, std::function<void()> ungate = {})
    {
        {
            QMutexLocker lock(&m_mutex);
            if (!scope.isEmpty() && scope != m_scope) {
                m_scope = scope;
                for (auto it = m_hosts.begin(); it != m_hosts.end(); ++it) {
                    auto &q = it.value();
                    for (auto j = q.begin(); j != q.end();) {
                        if (!j->scope.isEmpty() && j->scope != scope) {
                            j = q.erase(j);
                            ++m_dropped;
                        } else {
                            ++j;
                        }
                    }
                }
            }
            m_hosts[hostId].push_back({std::move(job), scope, std::move(gate), std::move(ungate)});
        }
        pump(hostId);
    }

    // Reads waiting (not started) for the host, and dropped so far (tests).
    int waiting(qint64 hostId) const
    {
        QMutexLocker lock(&m_mutex);
        const auto it = m_hosts.constFind(hostId);
        return it == m_hosts.cend() ? 0 : int(it->size());
    }
    int dropped() const
    {
        QMutexLocker lock(&m_mutex);
        return m_dropped;
    }

private:
    struct Job {
        std::function<void()> fn;
        QString scope;
        std::function<bool()> gate; // set: connectionless
        std::function<void()> ungate;
    };

    // Starts the host's next reads while it has free read slots.
    void pump(qint64 hostId)
    {
        for (;;) {
            Job job;
            {
                QMutexLocker lock(&m_mutex);
                auto it = m_hosts.find(hostId);
                if (it == m_hosts.end())
                    return;
                if (it->empty()) {
                    m_hosts.erase(it);
                    return;
                }
                if (it->front().gate) {
                    int &running = m_connectionless[hostId];
                    if (running >= kConnectionlessPerHost)
                        return; // the next one to finish pumps again
                    if (!it->front().gate())
                        return; // the next release on the host pumps again
                    ++running;
                } else if (!m_limit->tryAcquire(hostId, HostSessionLimit::Kind::Read)) {
                    return; // the next release pumps again
                }
                job = std::move(it->front());
                it->pop_front();
            }
            // runAlways: the slot must be given back even when quitting.
            if (job.gate) {
                m_jobs->runAlways(m_pool, [this, hostId, fn = std::move(job.fn), ungate = std::move(job.ungate)] {
                    if (!m_jobs->quitting())
                        fn();
                    if (ungate)
                        ungate();
                    {
                        QMutexLocker lock(&m_mutex);
                        if (--m_connectionless[hostId] <= 0)
                            m_connectionless.remove(hostId);
                    }
                    pump(hostId);
                });
                continue;
            }
            m_jobs->runAlways(m_pool, [this, hostId, fn = std::move(job.fn)] {
                if (!m_jobs->quitting())
                    fn();
                m_limit->release(hostId, HostSessionLimit::Kind::Read);
            });
        }
    }

    PendingJobs *m_jobs;
    QThreadPool *m_pool;
    HostSessionLimit *m_limit;
    mutable QMutex m_mutex;
    QHash<qint64, std::deque<Job>> m_hosts;
    QHash<qint64, int> m_connectionless; // connectionless reads running, per host
    QString m_scope;
    int m_dropped = 0;
};

} // namespace rl
