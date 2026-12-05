#pragma once

#include "protocol/BaichuanControl.h"

#include <QByteArray>
#include <QElapsedTimer>
#include <QSet>

#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

namespace rl {

// One device's native (Baichuan, TCP 9000) PTZ session, kept open between
// commands: logging in for every press of a direction button would add a
// login's round trips to each move. The session lives on its own thread,
// because its socket must stay on the thread that made it; jobs run there in
// the order posted, and the session closes after a short idle spell.
//
// Native PTZ is tried first; callers fall back to HTTP when call() fails.
// A rejected login stops native attempts for good (each one counts toward
// the device's lockout); an unreachable port 9000 pauses them for a minute;
// a command the device ignores or refuses as unsupported isn't sent again.
class NativePtzLink
{
public:
    struct Reply {
        bool sent = false;  // the device answered
        quint16 status = 0; // its status; 200 = done
        QByteArray body;    // decrypted reply
        bool ok() const { return sent && status == 200; }
    };

    explicit NativePtzLink(BaichuanControl::Params params);
    ~NativePtzLink(); // finishes the running job, drops the rest

    const BaichuanControl::Params &params() const { return m_params; }

    // Run job on the session thread, after the jobs before it.
    void post(std::function<void(NativePtzLink &)> job);

    // From inside a job only: send one command and wait for the answer,
    // logging in first if needed and once more if the session had dropped.
    Reply call(quint32 cmdId, int channel, const QByteArray &body = {});

private:
    void run();
    bool ensureOpen();

    const BaichuanControl::Params m_params;
    std::unique_ptr<BaichuanControl> m_bc; // session thread only
    bool m_authFailed = false;             // session thread only
    // Commands this device doesn't take natively: unanswered, or 405. A
    // firmware that stays silent would otherwise cost a reply timeout on
    // every press before HTTP took over. Session thread only.
    QSet<quint32> m_unsupported;
    QElapsedTimer m_unreachable;           // session thread only; valid = paused since
    QElapsedTimer m_idle;                  // session thread only

    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::deque<std::function<void(NativePtzLink &)>> m_jobs;
    bool m_stop = false;
    std::thread m_thread;
};

} // namespace rl
