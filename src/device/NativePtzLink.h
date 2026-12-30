#pragma once

#include "protocol/BaichuanControl.h"

#include <QByteArray>
#include <QElapsedTimer>
#include <QHash>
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
// A rejected login (password, locked, 406) stops native attempts until a
// login validates (clearLoginLatch; each one counts toward the device's
// lockout); other refusals are tried again 3 s apart until the account has
// seen 3 in all (bc::LoginGuard, shared with every login path), then stop the
// same way; an unreachable port 9000 pauses them for a minute;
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
    // `lens` >= 0 addresses that lens of a dual-lens camera for this one
    // command, whatever setSubChannel chose (pinpoint aims a given lens).
    // `timeoutMs` > 0 waits that long for a command the device answers only
    // when it's done (the PTZ self test): one try, and silence doesn't mark
    // the command unsupported.
    static constexpr int kSelectedLens = -2;
    Reply call(quint32 cmdId, int channel, const QByteArray &body = {}, int lens = kSelectedLens,
               int timeoutMs = 0);

    // From inside a job only: the lens later calls on `channel` address (a
    // dual-lens camera behind an NVR); -1 = none. PTZ goes to the lens of the
    // selected view this way (cmds 18, 19, 295, 331, 445...).
    void setSubChannel(int channel, int subChannel);

    // Pushes the session receives (BaichuanControl::setPushHandler), handed
    // over on the session thread. Set it before the first post().
    void setPushHandler(BaichuanControl::PushHandler handler);
    // Called on the session thread after each successful login, with the
    // open session (its login DeviceInfo). Set it before the first post().
    void setLoginHandler(std::function<void(const BaichuanControl &)> handler);

    // What happened to the session, for the alarm listener. Called on the
    // session thread. Set it before the first post().
    // - Opened: a login worked. The start-alarm-report request (wire 192)
    //   goes right after it; `subscribe` is 0, or -1 when it isn't sent
    //   (the login reports no channels).
    // - Subscribed: the device answered that request; `subscribe` is its
    //   status (200 = alarm reports on). No answer, no event.
    // - Lost: the open session dropped (read failed, or a command went
    //   unanswered and the session was closed to log in again).
    // - Closed: the session was closed on purpose (idle, reconnect, stop).
    // - Unreachable: connecting to port 9000 failed, or got no answer.
    enum class SessionEvent { Opened, Subscribed, Lost, Closed, Unreachable };
    void setSessionHandler(std::function<void(SessionEvent, int subscribe)> handler);

    // While on, the session stays open and reads pushes between jobs, so a
    // camera in pinpoint mode gets the cmd-723 "PTZ lens is aimed here"
    // marker as it moves; off, it closes after the usual idle spell. Any thread.
    void setListening(bool on);
    // Log in again at the next chance, open session or not: the RLN8-410
    // sends the current 723 marker only right after login (seen 12-11), so a
    // view that has none yet asks for a fresh session. Any thread.
    void reconnect();
    // A login to the device validated again (DeviceManager::loginAccepted):
    // native attempts stopped by a refused login may start again. Any thread.
    void clearLoginLatch();

private:
    void run();
    bool ensureOpen();
    void closeSession(SessionEvent why);
    void onPush(quint32 cmdId, quint16 status, const QByteArray &xml);

    const BaichuanControl::Params m_params;
    std::unique_ptr<BaichuanControl> m_bc; // session thread only
    bool m_authFailed = false;             // session thread only
    QElapsedTimer m_refusedPause;          // session thread only; valid = since the last refusal
    // Commands this device doesn't take natively: unanswered, or 405. A
    // firmware that stays silent would otherwise cost a reply timeout on
    // every press before HTTP took over. Session thread only.
    QSet<quint32> m_unsupported;
    QHash<int, int> m_subChannel;          // session thread only
    QElapsedTimer m_unreachable;           // session thread only; valid = paused since
    bool m_unreachableLogged = false;      // session thread only
    QElapsedTimer m_idle;                  // session thread only

    BaichuanControl::PushHandler m_pushHandler; // set before the thread runs jobs
    std::function<void(const BaichuanControl &)> m_loginHandler; // likewise
    std::function<void(SessionEvent, int)> m_sessionHandler;     // likewise

    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::deque<std::function<void(NativePtzLink &)>> m_jobs;
    bool m_stop = false;
    bool m_listening = false;  // guarded by m_mutex
    bool m_reconnect = false;  // guarded by m_mutex
    bool m_clearLatch = false; // guarded by m_mutex
    std::thread m_thread;
};

} // namespace rl
