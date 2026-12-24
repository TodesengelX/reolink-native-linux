#pragma once

#include "protocol/BcLoginStatus.h"

#include <QByteArray>
#include <QString>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>

namespace rl::bc {

// The longest a login waits for its turn (another login's answer, or the gap
// after a refusal): longer than any login's own timeout (a native Baichuan
// login can take ~29 s, the HTTP API 15 s, an RTSP open 10 s), so it only cuts
// a wait that would never end. A wait
// cut short sends nothing (Pass::Released), and the caller's next try takes a
// fresh turn.
constexpr int kTurnWaitMs = 32000;

// Every login path takes its turn here and reports its answer (native
// streams, settings/PTZ/talk/cover sessions, the HTTP API client, RTSP/FLV
// opens with credentials; validation reports without a turn), so the rule
// holds for the account as a whole (bc::LoginRefusal)
//  - one login in flight at a time: the others wait for its answer, go once
//    it is accepted, and give up without sending once it is refused for good
//    (one failed login).
//  - a password, locked or 406 answer blocks logins at once.
//  - any other refusal blocks them on the kRefusalAttempts-th in a row,
//    whatever is open, and no two logins go less than kRefusalRetryMs apart
//    after one; sessions already open keep running (they need no login).
//  - a blocked account logs in no more until reset() (a validated login).
//  Answers for another password than the expected one (setPassword), or
//    from before the last reset(), are ignored: an old login can't block a
//    good one.
class LoginGuard
{
public:
    // `host` as any path spells it ("NVR.local", "[fe80::1]", " 10.0.0.2"):
    // the account is the same, so the key is normalHost(host).
    static std::shared_ptr<LoginGuard> of(const QString &host, const QString &username);
    // Lowercase, no IPv6 brackets, no surrounding blanks. Compare addresses
    // with it wherever a guard's host meets an entry's address.
    static QString normalHost(const QString &host);
    static bool sameHost(const QString &a, const QString &b) { return normalHost(a) == normalHost(b); }

    struct Blocked {
        QString host;
        QString username;
        QString password; // the login's own, so the listener can tell a stale one
        LoginRefusal why = LoginRefusal::None;
    };
    // Process-wide listener for accounts that become blocked through a
    // login's answer (not through block()). Called on the reporting thread.
    static void setBlockedHook(std::function<void(const Blocked &)> hook);

    // The password logins are expected with; empty = any. Ends awaitPassword().
    void setPassword(const QString &password);
    // The saved password isn't read yet (the keyring is slow or locked):
    // whoever wants to log in now holds an empty or old one. Turns are
    // Released, nothing is sent, until the validation calls setPassword().
    void awaitPassword();
    LoginRefusal blocked();
    void block(LoginRefusal why); // no hook; Locked is never replaced
    void reset();                 // unblock, forget refusals, new generation
    quint64 generation();

    // One login's answer. `gen`: generation() read before it was sent.
    // `answered` false: no answer at all (no connection, timeout). Returns
    // whether it counted (false: no answer, or a stale one to ignore).
    bool report(LoginRefusal result, bool answered, quint64 gen, const QString &password);

    // Turns (see LoginTurn).
    enum class Pass {
        Owner,    // log in, report, then leave(true, answered)
        Go,       // a login was just accepted: log in now, report, no leave
        Released, // the owner's login got no answer, the wait ran past
                  // maxWaitMs, or the GUI thread would have to wait: send
                  // nothing now, try again later with a fresh turn
        Ended,    // blocked: `why` says how (None = aborted)
    };
    // Waits for the turn (checking `abort` at least every 300 ms), at most
    // maxWaitMs. Never waits on the GUI thread (Released instead).
    // `emptyPassword`: the login has none. Released too when the account is
    // known to have one: its refusal would count on the device, and be
    // ignored here (report()), so one after the other would go out.
    Pass enter(const std::atomic<bool> &abort, LoginRefusal *why, int maxWaitMs = kTurnWaitMs,
               bool emptyPassword = false);
    void leave(bool owner, bool answered);

private:
    LoginGuard(QString host, QString username);
    bool setBlockedLocked(LoginRefusal why);

    using Clock = std::chrono::steady_clock;
    const QString m_host;
    const QString m_username;
    std::mutex m_mutex;
    std::condition_variable m_cv;
    QByteArray m_passwordHash;
    bool m_awaitingPassword = false;
    LoginRefusal m_blocked = LoginRefusal::None;
    quint64 m_generation = 1;
    int m_refusals = 0;
    Clock::time_point m_notBefore{};
    bool m_busy = false;
    quint64 m_okSeq = 0;
    quint64 m_releaseSeq = 0;
};

// One login's turn with its account's guard, from enter() to leave(),
// however the login ends. Construct it right before sending the login.
class LoginTurn
{
public:
    LoginTurn(const QString &host, const QString &username, const QString &password,
              const std::atomic<bool> &abort = noAbort(), int maxWaitMs = kTurnWaitMs);
    ~LoginTurn() { finish(); }
    LoginTurn(const LoginTurn &) = delete;
    LoginTurn &operator=(const LoginTurn &) = delete;

    LoginGuard::Pass pass() const { return m_pass; }
    LoginRefusal why() const { return m_why; } // for Ended
    bool mayLogIn() const { return m_pass == LoginGuard::Pass::Owner || m_pass == LoginGuard::Pass::Go; }
    LoginGuard &guard() { return *m_guard; }
    // The device answered the login: None = accepted. Returns whether it counted.
    bool answer(LoginRefusal result);
    // Done (also when the login got no answer).
    void finish();

    static const std::atomic<bool> &noAbort();

private:
    std::shared_ptr<LoginGuard> m_guard;
    QString m_password;
    LoginGuard::Pass m_pass;
    LoginRefusal m_why = LoginRefusal::None;
    quint64 m_generation = 0;
    bool m_answered = false;
    bool m_done = false;
};

} // namespace rl::bc
