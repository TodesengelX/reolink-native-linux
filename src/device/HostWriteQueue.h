#pragma once

#include "device/HostSessionLimit.h"
#include "device/PendingJobs.h"

#include <QHash>
#include <QMutex>
#include <QThreadPool>

#include <atomic>
#include <deque>
#include <functional>

namespace rl {

// Device writes, one queue per host.
// A device sees every state-changing request one at a time and in the order
// it was asked for. Different hosts write at the same time, so a write to an
// unreachable camera (connect and reply timeouts) no longer holds up writes
// to the others.
// Each write holds the host's write slot (HostSessionLimit), which reads
// can't take, so a burst of reads never holds a write back. No thread waits
// on the queue itself: each host has at most one drain job on the pool, which
// runs that host's writes back to back and ends when its queue is empty.
// Writes are never dropped, quitting included: the destructor waits for them
// and the quit watchdog logs how many were left if it has to cut them off.
class HostWriteQueue
{
public:
    // `jobs` tracks the drain jobs, `pool` runs them, `limit` (may be null)
    // bounds the sessions per host. All must outlive this queue's jobs.
    HostWriteQueue(PendingJobs *jobs, QThreadPool *pool, HostSessionLimit *limit = nullptr)
        : m_jobs(jobs), m_pool(pool), m_limit(limit)
    {
    }
    HostWriteQueue(const HostWriteQueue &) = delete;
    HostWriteQueue &operator=(const HostWriteQueue &) = delete;

    // Queues `job` behind the host's earlier writes. Any thread.
    void enqueue(qint64 hostId, std::function<void()> job)
    {
        bool startDrain = false;
        {
            QMutexLocker lock(&m_mutex);
            Host &h = m_hosts[hostId];
            h.jobs.push_back(std::move(job));
            if (!h.draining) {
                h.draining = true;
                startDrain = true;
            }
        }
        ++outstandingCounter();
        if (startDrain)
            m_jobs->runAlways(m_pool, [this, hostId] { drain(hostId); });
    }

    // Writes queued or running for the host (for tests).
    int pending(qint64 hostId) const
    {
        QMutexLocker lock(&m_mutex);
        const auto it = m_hosts.constFind(hostId);
        return it == m_hosts.cend() ? 0 : int(it->jobs.size()) + (it->running ? 1 : 0);
    }

    // Writes queued or running in every queue of the process: what a forced
    // exit would cut off.
    static int outstanding() { return outstandingCounter().load(); }

private:
    struct Host {
        std::deque<std::function<void()>> jobs;
        bool draining = false; // a drain job is queued or running
        bool running = false;  // a write is in progress
    };

    static std::atomic<int> &outstandingCounter()
    {
        static std::atomic<int> n{0};
        return n;
    }

    void drain(qint64 hostId)
    {
        for (;;) {
            std::function<void()> job;
            {
                QMutexLocker lock(&m_mutex);
                Host &h = m_hosts[hostId];
                h.running = false;
                if (h.jobs.empty()) {
                    m_hosts.remove(hostId);
                    return;
                }
                job = std::move(h.jobs.front());
                h.jobs.pop_front();
                h.running = true;
            }
            {
                HostSessionLimit::Slot slot(m_limit, hostId, HostSessionLimit::Kind::Write);
                job();
            }
            --outstandingCounter();
        }
    }

    PendingJobs *m_jobs;
    QThreadPool *m_pool;
    HostSessionLimit *m_limit;
    mutable QMutex m_mutex;
    QHash<qint64, Host> m_hosts;
};

} // namespace rl
