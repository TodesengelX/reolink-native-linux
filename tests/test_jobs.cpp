// PendingJobs (bounded job tracking, quitting) and HostWriteQueue (one write
// at a time per host, in order; hosts in parallel).
#include "device/HostReadQueue.h"
#include "device/HostSessionLimit.h"
#include "device/HostWriteQueue.h"
#include "device/PendingJobs.h"
#include "device/ReadFailure.h"

#include <QtTest>

#include <QElapsedTimer>
#include <QSemaphore>

#include <atomic>
#include <mutex>
#include <vector>

using namespace rl;

class TestJobs : public QObject
{
    Q_OBJECT

private slots:
    // A day of 10 s polls must not leave a day of futures behind.
    void finishedJobsArePruned()
    {
        QThreadPool pool;
        pool.setMaxThreadCount(4);
        PendingJobs jobs;
        std::atomic<int> ran{0};
        for (int i = 0; i < 20000; ++i) {
            jobs.run(&pool, [&ran] { ++ran; });
            if (i % 500 == 0)
                pool.waitForDone();
        }
        pool.waitForDone();
        jobs.run(&pool, [&ran] { ++ran; }); // an add prunes what finished
        QVERIFY2(jobs.size() <= PendingJobs::kPruneAt + 1, qPrintable(QString::number(jobs.size())));
        jobs.waitForFinished();
        QCOMPARE(ran.load(), 20001);
    }

    void waitsForRunningJobs()
    {
        QThreadPool pool;
        PendingJobs jobs;
        std::atomic<bool> done{false};
        jobs.run(&pool, [&done] {
            QThread::msleep(200);
            done = true;
        });
        jobs.waitForFinished();
        QVERIFY(done.load());
    }

    // Quitting: a job already running finishes, a queued one never runs;
    // runAlways jobs run regardless.
    void quittingSkipsQueuedJobs()
    {
        QThreadPool pool;
        pool.setMaxThreadCount(1);
        PendingJobs jobs;
        QSemaphore started, release;
        std::atomic<bool> firstDone{false}, queuedRan{false}, alwaysRan{false};
        jobs.run(&pool, [&] {
            started.release();
            release.acquire();
            firstDone = true;
        });
        jobs.run(&pool, [&] { queuedRan = true; });
        jobs.runAlways(&pool, [&] { alwaysRan = true; });
        QVERIFY(started.tryAcquire(1, 5000));
        jobs.setQuitting();
        release.release();
        jobs.waitForFinished();
        QVERIFY(firstDone.load());
        QVERIFY(!queuedRan.load());
        QVERIFY(alwaysRan.load());
    }

    // One host: never two writes at once, and in the order asked for.
    void sameHostRunsInOrderOneAtATime()
    {
        QThreadPool pool;
        pool.setMaxThreadCount(4);
        PendingJobs jobs;
        HostWriteQueue q(&jobs, &pool);
        std::mutex m;
        std::vector<int> order;
        std::atomic<int> inFlight{0}, maxInFlight{0};
        for (int i = 0; i < 50; ++i) {
            q.enqueue(7, [&, i] {
                const int now = ++inFlight;
                int seen = maxInFlight.load();
                while (now > seen && !maxInFlight.compare_exchange_weak(seen, now)) {
                }
                QThread::usleep(200);
                {
                    std::lock_guard<std::mutex> lock(m);
                    order.push_back(i);
                }
                --inFlight;
            });
        }
        jobs.waitForFinished();
        QCOMPARE(maxInFlight.load(), 1);
        QCOMPARE(int(order.size()), 50);
        for (int i = 0; i < 50; ++i)
            QCOMPARE(order[i], i);
        QCOMPARE(q.pending(7), 0);
    }

    // A write to one host that hangs doesn't hold up another host's writes.
    void otherHostsDontWait()
    {
        QThreadPool pool;
        pool.setMaxThreadCount(4);
        PendingJobs jobs;
        HostWriteQueue q(&jobs, &pool);
        QSemaphore release, bDone;
        q.enqueue(1, [&] { release.acquire(); }); // an unreachable camera
        q.enqueue(1, [] {});
        QElapsedTimer t;
        t.start();
        q.enqueue(2, [&] { bDone.release(); });
        QVERIFY(bDone.tryAcquire(1, 2000));
        QVERIFY(t.elapsed() < 2000);
        QCOMPARE(q.pending(1), 2); // the hung one and the one behind it
        release.release();
        jobs.waitForFinished();
        QCOMPARE(q.pending(1), 0);
    }

    // Quitting never drops a queued write: the destructor waits for them.
    void quittingKeepsQueuedWrites()
    {
        QThreadPool pool;
        PendingJobs jobs;
        HostWriteQueue q(&jobs, &pool);
        QSemaphore started, release;
        std::atomic<bool> secondRan{false};
        q.enqueue(3, [&] {
            started.release();
            release.acquire();
        });
        q.enqueue(3, [&] { secondRan = true; });
        QVERIFY(started.tryAcquire(1, 5000));
        QCOMPARE(HostWriteQueue::outstanding(), 2);
        jobs.setQuitting();
        release.release();
        jobs.waitForFinished();
        QVERIFY(secondRan.load());
        QCOMPARE(HostWriteQueue::outstanding(), 0);
    }

    // Reads and writes of one host share its session slots: never more than
    // the limit at once; another host is not held up.
    void sessionLimitPerHost()
    {
        QThreadPool reads, writes;
        reads.setMaxThreadCount(8);
        PendingJobs jobs;
        HostSessionLimit limit(4);
        HostWriteQueue q(&jobs, &writes, &limit);
        std::atomic<int> inFlight{0}, peak{0};
        auto session = [&] {
            const int now = ++inFlight;
            int seen = peak.load();
            while (now > seen && !peak.compare_exchange_weak(seen, now)) {
            }
            QThread::msleep(30);
            --inFlight;
        };
        for (int i = 0; i < 12; ++i) {
            jobs.run(&reads, [&] {
                HostSessionLimit::Slot slot(&limit, 9);
                session();
            });
            q.enqueue(9, session);
        }
        QSemaphore otherDone;
        q.enqueue(10, [&] { otherDone.release(); });
        QVERIFY(otherDone.tryAcquire(1, 2000));
        jobs.waitForFinished();
        QVERIFY2(peak.load() <= 4, qPrintable(QString::number(peak.load())));
        QCOMPARE(limit.used(9), 0);
    }

    // Continuous reads on a host can't hold a write back: it has its own slot.
    void writeStartsDespiteReadBurst()
    {
        QThreadPool reads, writes;
        reads.setMaxThreadCount(8);
        PendingJobs jobs;
        HostSessionLimit limit(4);
        HostWriteQueue q(&jobs, &writes, &limit);
        std::atomic<bool> stop{false};
        for (int i = 0; i < 8; ++i)
            jobs.run(&reads, [&] {
                while (!stop) {
                    HostSessionLimit::Slot slot(&limit, 5);
                    QThread::msleep(50);
                }
            });
        QThread::msleep(100); // the reads hold their slots
        QVERIFY(limit.used(5) <= 3);
        QElapsedTimer t;
        t.start();
        QSemaphore started;
        q.enqueue(5, [&] { started.release(); });
        QVERIFY(started.tryAcquire(1, 2000));
        const qint64 ms = t.elapsed();
        stop = true;
        jobs.waitForFinished();
        QVERIFY2(ms < 100, qPrintable(QString::number(ms)));
    }

    // A settings read gets a Retry only when the device couldn't be reached:
    // not when it answered (any status), ignored the GET on a live session,
    // or saw the credentials (lockout); never for an HTTP host's 9000.
    void readUnreachableCases()
    {
        using Kind = BaichuanControl::FailureKind;
        ReadAttempt a;
        a.baichuanHost = true;
        a.openFailure = Kind::Transport; // no connection
        QVERIFY(readUnreachable(a));
        a.openFailure = Kind::Protocol; // hello never answered (session limit)
        QVERIFY(readUnreachable(a));
        a.openFailure = Kind::Auth;
        a.loginSent = true;
        QVERIFY(!readUnreachable(a));
        a.openFailure = Kind::Locked;
        QVERIFY(!readUnreachable(a));
        a.openFailure = Kind::Transport; // no reply to the login
        QVERIFY(!readUnreachable(a));
        ReadAttempt http;
        http.openFailure = Kind::Transport; // an HTTP host, 9000 closed
        QVERIFY(!readUnreachable(http));

        ReadAttempt ok;
        ok.baichuanHost = true;
        ok.opened = true;
        QVERIFY(!readUnreachable(ok)); // nothing sent: nothing to miss
        ok.abilityAsked = true;
        QVERIFY(readUnreachable(ok)); // cmd 199 got no reply
        ok.abilityStatus = 200;
        QVERIFY(!readUnreachable(ok)); // the ability said "unsupported"
        ok.readSent = true;
        QVERIFY(!readUnreachable(ok)); // refused or ignored, session alive
        ok.sessionLost = true;
        QVERIFY(readUnreachable(ok)); // the session died under the GET
    }

    // A host whose reads hang holds only its own slots' threads: another
    // host's read starts at once, even with 30 reads queued on the first.
    void hungHostDoesNotDelayOtherHost()
    {
        QThreadPool pool;
        pool.setMaxThreadCount(4);
        PendingJobs jobs;
        HostSessionLimit limit(4);
        HostReadQueue reads(&jobs, &pool, &limit);
        QSemaphore hang;
        std::atomic<int> started{0};
        for (int i = 0; i < 30; ++i)
            reads.enqueue(1, [&] {
                ++started;
                hang.acquire();
            });
        QSemaphore otherDone;
        QElapsedTimer t;
        t.start();
        reads.enqueue(2, [&] { otherDone.release(); });
        QVERIFY(otherDone.tryAcquire(1, 2000));
        QVERIFY2(t.elapsed() < 500, qPrintable(QString::number(t.elapsed())));
        // The third may not have begun yet on a busy machine.
        QTRY_COMPARE(started.load(), 3);
        QCOMPARE(limit.used(1), 3);
        QCOMPARE(reads.waiting(1), 27);
        hang.release(30);
        jobs.waitForFinished();
        QCOMPARE(started.load(), 30);
        QCOMPARE(limit.used(1), 0);
        QCOMPARE(limit.used(2), 0);
    }

    // A page that moved on (new scope) drops its old reads that haven't
    // started; running ones finish, unscoped ones still run.
    void staleScopeReadsDropped()
    {
        QThreadPool pool;
        pool.setMaxThreadCount(8);
        PendingJobs jobs;
        HostSessionLimit limit(4);
        HostReadQueue reads(&jobs, &pool, &limit);
        QSemaphore hang;
        std::atomic<int> oldRan{0}, newRan{0}, plainRan{0};
        for (int i = 0; i < 3; ++i)
            reads.enqueue(7, [&] { ++oldRan; hang.acquire(); }, QStringLiteral("0|display"));
        QTRY_COMPARE(oldRan.load(), 3);
        for (int i = 0; i < 5; ++i)
            reads.enqueue(7, [&] { ++oldRan; }, QStringLiteral("0|display"));
        reads.enqueue(7, [&] { ++plainRan; });
        QCOMPARE(reads.waiting(7), 6);
        reads.enqueue(7, [&] { ++newRan; }, QStringLiteral("1|display"));
        QCOMPARE(reads.dropped(), 5);
        QCOMPARE(reads.waiting(7), 2);
        hang.release(3);
        jobs.waitForFinished();
        QCOMPARE(oldRan.load(), 3);
        QCOMPARE(plainRan.load(), 1);
        QCOMPARE(newRan.load(), 1);
    }

    // Reads over the shared control session take no session slot (the
    // session holds its own) and run at most kConnectionlessPerHost at once.
    void connectionlessReadsTakeNoSlot()
    {
        QThreadPool pool;
        pool.setMaxThreadCount(8);
        PendingJobs jobs;
        HostSessionLimit limit(4);
        HostReadQueue reads(&jobs, &pool, &limit);
        QSemaphore hang;
        std::atomic<int> started{0};
        for (int i = 0; i < 5; ++i)
            reads.enqueue(3, [&] { ++started; hang.acquire(); }, QString(), [] { return true; });
        QTRY_COMPARE(started.load(), HostReadQueue::kConnectionlessPerHost);
        QCOMPARE(limit.used(3), 0);
        QVERIFY(limit.tryAcquire(3, HostSessionLimit::Kind::Shared));
        hang.release(5);
        jobs.waitForFinished();
        QCOMPARE(started.load(), 5);
        limit.release(3, HostSessionLimit::Kind::Shared);
        QCOMPARE(limit.used(3), 0);
    }

    // A gated read waits in the queue, not on a pool thread, until its gate
    // opens; the next slot released on its host tries again.
    void gatedReadWaitsInQueue()
    {
        QThreadPool pool;
        pool.setMaxThreadCount(2);
        PendingJobs jobs;
        HostSessionLimit limit(4);
        HostReadQueue reads(&jobs, &pool, &limit);
        std::atomic<bool> open{false};
        std::atomic<int> ran{0};
        reads.enqueue(5, [&] { ++ran; }, QString(), [&] { return open.load(); });
        reads.enqueue(5, [&] { ++ran; }); // behind it, in order
        QTest::qWait(100);
        QCOMPARE(ran.load(), 0);
        QCOMPARE(pool.activeThreadCount(), 0);
        QCOMPARE(reads.waiting(5), 2);
        open = true;
        QVERIFY(limit.tryAcquire(5, HostSessionLimit::Kind::Write));
        limit.release(5, HostSessionLimit::Kind::Write); // pumps
        QTRY_COMPARE(ran.load(), 2);
        jobs.waitForFinished();
    }
};

QTEST_GUILESS_MAIN(TestJobs)
#include "test_jobs.moc"
