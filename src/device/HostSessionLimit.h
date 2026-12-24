#pragma once

#include <QHash>
#include <QMutex>
#include <QWaitCondition>

#include <functional>

namespace rl {

// At most `limit` device sessions per host at once, from reads and writes
// together. An NVR refuses the hello past a few sessions; before writes had
// their own pool, reads and writes shared one 4-thread pool, so 4 was the
// most one host ever saw from them.
//
// One slot is kept for the host's write queue: reads hold at most limit - 1,
// so a burst of reads can never hold a write back, and a write never waits
// behind reads asked for after it. (A host runs one write at a time.)
//
// A host's shared control session (BcHostSession) holds one Shared slot
// while it is open: it is one of the host's sessions too. While it does,
// reads hold at most limit - 2, so the write slot stays free and the host
// never has more than `limit` sessions from all three. The session never
// waits for its slot (tryAcquire only): reads that use it wait in
// HostReadQueue until it holds one.
//
// acquire() blocks the calling worker until the host has a free slot. Call
// it only from worker threads, never the GUI thread. Reads that must not tie
// up a pool thread while they wait go through HostReadQueue instead, which
// uses tryAcquire() and starts them only once a slot is theirs. A read slot holder never
// waits for another slot, so a write that also takes a read slot on a second
// host cannot deadlock.
class HostSessionLimit
{
public:
    enum class Kind { Read, Write, Shared };

    explicit HostSessionLimit(int limit) : m_limit(limit) {}
    HostSessionLimit(const HostSessionLimit &) = delete;
    HostSessionLimit &operator=(const HostSessionLimit &) = delete;

    void acquire(qint64 hostId, Kind kind)
    {
        QMutexLocker lock(&m_mutex);
        Used &u = m_used[hostId];
        while (!freeFor(u, kind))
            m_freed.wait(&m_mutex);
        take(u, kind);
    }
    // Takes a slot only if one is free now.
    bool tryAcquire(qint64 hostId, Kind kind)
    {
        QMutexLocker lock(&m_mutex);
        Used &u = m_used[hostId];
        if (!freeFor(u, kind))
            return false;
        take(u, kind);
        return true;
    }
    void release(qint64 hostId, Kind kind)
    {
        std::function<void(qint64)> hook;
        {
            QMutexLocker lock(&m_mutex);
            Used &u = m_used[hostId];
            if (kind == Kind::Read)
                --u.reads;
            else if (kind == Kind::Write)
                --u.writes;
            else
                --u.shared;
            if (u.reads <= 0 && u.writes <= 0 && u.shared <= 0)
                m_used.remove(hostId);
            m_freed.wakeAll();
            hook = m_onRelease;
        }
        // Outside the lock: the hook may take a slot again.
        if (hook)
            hook(hostId);
    }
    // Called (on the releasing thread) each time a slot of a host frees up.
    // Set once, before any slot is used.
    void setReleaseHook(std::function<void(qint64)> hook)
    {
        QMutexLocker lock(&m_mutex);
        m_onRelease = std::move(hook);
    }
    // Sessions the host holds now (for tests).
    int used(qint64 hostId) const
    {
        QMutexLocker lock(&m_mutex);
        const Used u = m_used.value(hostId);
        return u.reads + u.writes + u.shared;
    }

    // Holds one slot for its lifetime.
    class Slot
    {
    public:
        Slot(HostSessionLimit *limit, qint64 hostId, Kind kind = Kind::Read)
            : m_limit(limit), m_host(hostId), m_kind(kind)
        {
            if (m_limit)
                m_limit->acquire(m_host, m_kind);
        }
        ~Slot()
        {
            if (m_limit)
                m_limit->release(m_host, m_kind);
        }
        Slot(const Slot &) = delete;
        Slot &operator=(const Slot &) = delete;

    private:
        HostSessionLimit *m_limit;
        qint64 m_host;
        Kind m_kind;
    };

private:
    struct Used {
        int reads = 0;
        int writes = 0;
        int shared = 0;
    };
    // Reads: limit - 1 less the shared session's slot; one write; one
    // shared session, while reads leave it room.
    bool freeFor(const Used &u, Kind kind) const
    {
        const int readCap = qMax(1, m_limit - 1);
        switch (kind) {
        case Kind::Read: return u.reads < qMax(1, readCap - u.shared);
        case Kind::Write: return u.writes < 1;
        case Kind::Shared: return u.shared < 1 && u.reads < readCap;
        }
        return false;
    }
    static void take(Used &u, Kind kind)
    {
        if (kind == Kind::Read)
            ++u.reads;
        else if (kind == Kind::Write)
            ++u.writes;
        else
            ++u.shared;
    }
    const int m_limit;
    mutable QMutex m_mutex;
    QWaitCondition m_freed;
    QHash<qint64, Used> m_used;
    std::function<void(qint64)> m_onRelease;
};

} // namespace rl
