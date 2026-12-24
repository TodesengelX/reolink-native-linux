#pragma once

#include <QMutex>
#include <QMutexLocker>

#include <optional>
#include <utility>

namespace rl {

// A one-place mailbox between a decode thread and the GUI thread that keeps
// only the newest item. The decode thread put()s every frame; the GUI thread
// take()s whatever is newest when its queued call runs. A frame that is
// overwritten before the GUI got to it is dropped (and counted), so a stalled
// GUI holds one frame per stream instead of a queue of them.
//
// put() returns true when the caller has to post a call that will take():
// at most one such call is outstanding at a time.
template <typename T>
class LatestFrameSlot
{
public:
    bool put(T item)
    {
        std::optional<T> old; // released after the lock, not under it
        QMutexLocker lock(&m_mutex);
        if (m_pending) {
            ++m_dropped;
            old = std::exchange(m_pending, std::move(item));
        } else {
            m_pending = std::move(item);
        }
        if (m_posted)
            return false;
        m_posted = true;
        return true;
    }

    // The newest item, if any; the next put() posts again.
    std::optional<T> take()
    {
        QMutexLocker lock(&m_mutex);
        m_posted = false;
        return std::exchange(m_pending, std::nullopt);
    }

    // Items overwritten before they were taken, since the slot was made.
    quint64 dropped() const
    {
        QMutexLocker lock(&m_mutex);
        return m_dropped;
    }

private:
    mutable QMutex m_mutex;
    std::optional<T> m_pending;
    bool m_posted = false;
    quint64 m_dropped = 0;
};

} // namespace rl
