#pragma once

#include <QFuture>
#include <QList>
#include <QMutex>
#include <QThreadPool>
#include <QtConcurrent/QtConcurrentRun>

#include <atomic>
#include <memory>
#include <utility>

namespace rl {

// The worker jobs an object starts, so its destructor can wait for them.
// A 10 s poll alone added thousands a day. Finished futures are dropped once
// the list grows past a small bound.
// At teardown setQuitting() makes every job that has not started yet return
// at once, so exit waits only for the jobs already running. Jobs that must
// run even then (ones that only release resources) use runAlways().
class PendingJobs
{
public:
    PendingJobs() = default;
    PendingJobs(const PendingJobs &) = delete;
    PendingJobs &operator=(const PendingJobs &) = delete;

    // Runs `fn` on `pool` unless quitting by the time it starts.
    template <typename Fn>
    void run(QThreadPool *pool, Fn &&fn)
    {
        add(QtConcurrent::run(pool, [quit = m_quitting, fn = std::forward<Fn>(fn)]() mutable {
            if (!quit->load())
                fn();
        }));
    }
    template <typename Fn>
    void run(Fn &&fn)
    {
        run(QThreadPool::globalInstance(), std::forward<Fn>(fn));
    }

    // Runs `fn` on `pool` even when quitting.
    template <typename Fn>
    void runAlways(QThreadPool *pool, Fn &&fn)
    {
        add(QtConcurrent::run(pool, [fn = std::forward<Fn>(fn)]() mutable { fn(); }));
    }
    template <typename Fn>
    void runAlways(Fn &&fn)
    {
        runAlways(QThreadPool::globalInstance(), std::forward<Fn>(fn));
    }

    // Tracks a future started elsewhere.
    void addFuture(const QFuture<void> &f) { add(f); }

    // From now on, jobs that have not started return without running.
    void setQuitting() { m_quitting->store(true); }
    bool quitting() const { return m_quitting->load(); }
    // Shared with jobs that loop, so they can stop between steps.
    std::shared_ptr<const std::atomic<bool>> quitFlag() const { return m_quitting; }

    // Waits for every tracked job, including ones added while waiting.
    void waitForFinished()
    {
        for (;;) {
            QList<QFuture<void>> batch;
            {
                QMutexLocker lock(&m_mutex);
                batch.swap(m_futures);
            }
            if (batch.isEmpty())
                return;
            for (QFuture<void> &f : batch)
                f.waitForFinished();
        }
    }

    // Tracked futures, finished or not (for tests).
    qsizetype size() const
    {
        QMutexLocker lock(&m_mutex);
        return m_futures.size();
    }

    // Finished futures are dropped once this many are tracked.
    static constexpr qsizetype kPruneAt = 64;

private:
    void add(const QFuture<void> &f)
    {
        QMutexLocker lock(&m_mutex);
        if (m_futures.size() >= kPruneAt)
            m_futures.removeIf([](const QFuture<void> &x) { return x.isFinished(); });
        m_futures.append(f);
    }

    mutable QMutex m_mutex;
    QList<QFuture<void>> m_futures;
    std::shared_ptr<std::atomic<bool>> m_quitting = std::make_shared<std::atomic<bool>>(false);
};

} // namespace rl
