#pragma once

#include "device/HostSessionLimit.h"
#include "protocol/BaichuanControl.h"
#include "protocol/BcRpc.h"

#include <QByteArray>
#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QString>

#include <array>
#include <condition_variable>
#include <deque>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace rl {

// What a login told about the device (its DeviceInfo).
struct BcDeviceInfo {
    QString type; // DeviceInfo <type>, lower case
    int userVer = 0;
    bool sdCard = false;
    int diskNum = 0;
    int ioInputPorts = 0;
    int binoType = 0;
    int os = 0;
    int authType = 0;
    int authMode = 0;
    int supportBatteryDevice = 0;
    int sleepMode = 0;
    int channelNum = 0;
    int rfNumber = 0;
};

// One device's shared Baichuan control session (TCP 9000): one connection and
// one login for the settings reads and writes of every page, instead of a
// connection, hello and login for each.
// How requests share the session
// - One connection per device with a session queue that keeps several
//   requests in flight: its worker moves each queued session one step at a
//   time, and replies find their session by the handle in the header word at
//   +12. Two sessions of the same command don't run at once when the
//   command's seed says so. Here: requests go out as they come and their
//   replies are matched by message number; a command waits while another
//   request of the same command is in flight (Options::serialiseSameCommand).
// - Logout (wire 2) before closing a logged-in device
//   (BaichuanControl::logout).
// A mains device's session is held for as long. Here the host's listening
// session (NativePtzLink) is the one held; this one closes, with a logout,
// after Options::idleCloseMs without requests (a declared deviation). While
// open it holds one slot of the host's session budget (HostSessionLimit,
// Options::limit), so the device sees no more sessions than before. It never
// waits for that slot: a caller reserves it first (reserveSlot(),
// non-blocking) and goes elsewhere or waits in a queue when it can't be had;
// a login that finds no slot fails at once as a transport failure. The slot
// is held while any caller holds a reservation, a request waits, or the login
// is open.
// - A request unanswered in time fails alone. A read in flight when the
//   socket drops goes once more on the next login; a write never does.
// Logins go through bc::LoginGuard like every other (BaichuanControl::open).
// A password, locked or 406 answer, or refusals that blocked the account,
// stop logins here until clearLoginLatch() (a login validated); requests fail
// at once meanwhile. A connection that can't be made is tried again on
// demand, no sooner than a backoff of 1 s doubling to 10 s.
// Requests block the calling thread (never the GUI thread) until their reply,
// their timeout (counted while waiting to be sent, and again once sent), or
// the session's end. The socket lives on the session's own thread.
class BcHostSession : public QObject
{
    Q_OBJECT
public:
    struct Options {
        int idleCloseMs = 30000;
        // The logout gets up to 6 s for its answer.
        int logoutWaitMs = 6000;
        bool serialiseSameCommand = true;
        // Requests in flight at once: the host's session budget
        // (HostSessionLimit's 4), which bounded the dedicated sessions.
        int maxInFlight = 4;
        // The host's session budget: an open session holds one Shared slot
        // of hostId (none when limit is null).
        HostSessionLimit *limit = nullptr;
        qint64 hostId = -1;
        int backoffStartMs = 1000;
        int backoffMaxMs = 10000;
    };

    explicit BcHostSession(BaichuanControl::Params params);
    BcHostSession(BaichuanControl::Params params, Options options);
    ~BcHostSession() override; // stop()

    const BaichuanControl::Params &params() const { return m_params; }
    // Held for a whole record-file search (wire 14 to 16). An RLN8-410 gives
    // every search of a login the handle 0, and opening a second one ends the
    // first: its pages and close then get 400 (seen 12-23 with the two lenses
    // of one camera).
    std::mutex &recordSearchMutex() { return m_recordSearch; }
    // The same for an alarm-video search (272 to 274): the second lens's open
    // ended the first one's pages, and the later events of the day were lost.
    std::mutex &alarmSearchMutex() { return m_alarmSearch; }

    struct OpenResult {
        bool ok = false;
        BcRpc::FailureKind failure = BcRpc::FailureKind::None;
        bool loginSent = false; // this request's login attempt sent the credentials
        bool blocked = false;   // no login now: refused before (latched)
        // This request's own attempt couldn't connect (or got no hello):
        // another connection now would only wait as long again.
        bool connectFailed = false;
        int login = 0;          // the login it found or made (loginCount())
    };
    struct Reply {
        OpenResult open;          // the session's state when the request was due
        bool sent = false;        // the request went out
        quint16 status = 0;       // its reply's status; 0 = no reply
        QByteArray xml;           // the decrypted reply
        bool sessionLost = false; // the session dropped before a reply came
        bool timedOut = false;    // sent, and no reply within its timeout
        bool closedBySession = false; // its armed close went out already (stop / reconnect)
        quint64 armedClose = 0;       // the close the session armed from this reply (see request)
    };

    // Logs in if the session isn't open. Any thread but the GUI thread.
    OpenResult open();
    // What to send when the late reply of a timed-out request comes in,
    // built from that reply on the session's thread: a search open whose
    // handle must still be closed (wire 14 -> 16, 272 -> 274, 516 -> 518;
    // memory nvr-search-handle-leak: an RLN8-410 never frees a handle left
    // open). cmd 0: nothing. It goes out once, nobody waits for its answer.
    struct FollowUp {
        quint32 cmd = 0;
        int channel = -1;
        QByteArray ext;
        QByteArray body;
    };
    using LateReply = std::function<FollowUp(quint16 status, const QByteArray &xml)>;

    // Takes the session's slot of the host's budget now if it doesn't hold
    // it, without waiting; true when held (or when there is nothing to wait
    // for: no budget, or the session is stopping and its requests fail at
    // once). Callers that run on a shared worker pool call it before they
    // queue on the session, so no worker ever waits for a slot that another
    // queued worker job would have to free. Each true is one reservation,
    // which the caller ends with releaseReservation() once its job is done:
    // until then the slot is never given back and the session never closes
    // for idleness (a reservation made during an idle close's logout keeps
    // the slot, and the next request logs in again). Any thread.
    bool reserveSlot();
    void releaseReservation();
    int reservations() const; // tests
    // One request: requestCmd with this Extension (empty: none) and body
    // (empty: header only) on `channel` (< 0: host), and its responseCmd
    // reply, waited for up to timeoutMs once sent. `idempotent`: a read,
    // sent once more on a fresh session if the session dropped before its
    // reply (never a write). `late`: see LateReply (kept until the session
    // logs out; a reply after that never comes on this login). `closeId`:
    // the armed close this request sends (armClose); if the session sent it
    // already, nothing goes out (Reply::closedBySession). `requireLogin`
    // (> 0): sent only on that login (OpenResult::login), else it fails as
    // lost: a search's handle belongs to the login that opened it.
    // A reply that `late` turns into a close is armed by the session as it
    // is read (armClose), under a new id given back in Reply::armedClose for
    // the caller to take (BcSearchHandle): a stop or reconnect before the
    // caller arms it still closes it.
    Reply request(quint32 requestCmd, quint32 responseCmd, int channel, const QByteArray &ext,
                  const QByteArray &body, int timeoutMs, bool idempotent, LateReply late = {},
                  quint64 closeId = 0, int requireLogin = 0);
    // One request whose reply is a run of messages (BcRpc::transactStream).
    // onReply runs on the calling thread, so slow work there (decoding a
    // picture) holds up no other request; other commands go on meanwhile,
    // the same command waits its turn. `idleMs` counts from the last
    // message (or from when it went out). Sent again after a dropped
    // connection only if `idempotent` and nothing had come yet. Once
    // onReply returns false or *cancel is set, what still comes is dropped.
    // completed: onReply (or cancel) ended it; else Reply says why not.
    struct StreamResult {
        bool completed = false;
        Reply reply;
    };
    StreamResult requestStream(quint32 cmd, int channel, const QByteArray &ext, const QByteArray &body,
                               int idleMs, bool idempotent,
                               const std::function<bool(const BcRpc::StreamReply &)> &onReply,
                               const std::atomic<bool> *cancel = nullptr);
    // Follow-ups sent so far (tests).
    int followUpsSent() const;

    // The search handles open on the device (BcSearchHandle), each with the
    // close that releases it. Before the session logs out (stop(): a
    // refused or changed login included, the open login still carries the
    // close; or invalidate(true)'s new login) it sends every armed close and
    // every close waiting to go out on the open connection, and waits for
    // their answers within the logout's wait; it never logs in for them. A
    // stop also fails the session's other requests at once, so running
    // searches come to their close. A close request (request closeId)
    // disarms its close when it goes out; one already sent by the session
    // sends nothing. armClose with id 0 returns a new id; with an id,
    // replaces that close (re-armed if the session sent it meanwhile, unless
    // it sent this very close: then nothing changes and close() answers
    // closedBySession); 0, nothing armed, for a new close once a stop has
    // sent its closes. Any thread.
    quint64 armClose(const FollowUp &close, quint64 id = 0);
    void disarmClose(quint64 id);
    int armedCloses() const; // tests

    // Search requests (record 14/15/16, alarm video 272/273/274, event log
    // 516/517/518): their timeout counts from when they go out, never while
    // they wait behind another request of their command, so a close is never
    // dropped unsent and a queued open doesn't fail without having been sent.
    static bool isSearchCommand(quint32 cmd);
    static bool isSearchClose(quint32 cmd);

    // The last login's DeviceInfo, and whether a login is open now.
    BcDeviceInfo deviceInfo() const;
    bool isOpen() const;
    // Logins this session has made (tests, the debug log).
    int loginCount() const;

    // What the device said once per login, kept until the next login or
    // invalidate(); concurrent callers share one request.
    // - Its cmd-199 abilities (Support), parsed: every channel's <item>
    //   leaves and the host's. They are read once per login and again when a
    //   cmd-145 report says so (ChannelTable); so does this cache.
    struct Abilities {
        quint16 status = 0; // 0: no reply
        QByteArray xml;
        QHash<int, QHash<QString, int>> items; // bcptz::parseAbilityItems
        QHash<QString, int> host;              // bcptz::parseAbilityHost
    };
    std::shared_ptr<const Abilities> abilities(int timeoutMs = 12000);
    // A user's cmd-151 AbilityInfo (`ext` names the user), raw.
    Reply userAbility(const QString &user, const QByteArray &ext, int timeoutMs = 12000);
    // The last cmd-145 camera channel list (ChannelInfo table) pushed on this login (an NVR / hub
    // pushes it right after login and refuses it on request), waiting up
    // to waitMs for the first; empty when none came (the wait is spent
    // once per login).
    QByteArray channelList(int waitMs);
    // Forget the abilities after a write that may change them; `reconnect`
    // also logs out once idle, so the next request logs in afresh (a fresh
    // DeviceInfo and channel list). Any thread.
    void invalidate(bool reconnect = false);

    // A login validated again: logins stopped by a refusal may start again.
    void clearLoginLatch();
    // Ends the session: pending requests fail, an open login logs out.
    // Requests after it fail at once. Not from the session's own thread.
    void stop();
    // stop() without waiting for the thread. logoutWaitMs >= 0 caps the
    // wait for the logout's answer (app quit: the hosts log out together
    // within the quit watchdog).
    void requestStop(int logoutWaitMs = -1);

signals:
    // Messages the device sent that answer no request (alarm, camera state,
    // ...), decrypted, from the session's thread. The heartbeat (234) is
    // answered here and not passed on.
    void pushed(quint32 cmdId, quint16 status, const QByteArray &xml);

private:
    // What a stream's caller and the session thread share.
    struct Stream {
        std::mutex mutex;
        std::condition_variable cv;
        std::deque<BcRpc::StreamReply> replies; // not taken by the caller yet
        bool ended = false;                     // the session gave it up: `end` says why
        Reply end;
        std::atomic<bool> done{false};          // the caller wants no more
    };
    struct Job {
        bool openOnly = false;
        QElapsedTimer queuedAt; // since asked for (or put back after a drop)
        quint32 requestCmd = 0;
        quint32 responseCmd = 0;
        int channel = -1;
        QByteArray ext;
        QByteArray body;
        int timeoutMs = 12000;
        bool idempotent = false;
        int tries = 0;
        quint32 messId = 0;
        QElapsedTimer sentAt;
        LateReply late;
        quint64 closeId = 0; // an armed close this request sends
        int requireLogin = 0; // > 0: only on this login
        std::shared_ptr<std::promise<Reply>> done; // null: a follow-up, nobody waits
        std::shared_ptr<Stream> stream; // set: requestStream (`done` is null)
    };
    // A request that timed out: its late reply is dropped, or answered
    // with its follow-up.
    struct Abandoned {
        quint32 messId = 0;
        quint32 responseCmd = 0;
        LateReply late;
    };

    void run();
    bool ensureOpen(OpenResult *result); // session thread
    void closeSession(bool logout, int logoutWaitMs = -1); // session thread; keeps the slot
    void releaseSlot();                  // session thread: at the end
    void releaseUnusedSlot();            // session thread: no request, no reservation
    void dropped();                      // session thread
    void sendDue();                      // session thread
    void reapStreams();                  // session thread: streams their callers ended
    void endStreamNumber(quint32 messId); // session thread: drop its later messages
    void readIncoming(int waitMs);       // session thread
    void expireTimeouts();               // session thread
    void finish(Job &job, Reply reply);  // session thread
    void failAll(const Reply &reply);    // session thread
    // Session thread: sends the armed and waiting search closes on the open
    // connection before a logout (see armClose); `stopping` also fails the
    // other requests, takes closes asked for meanwhile, and waits for the
    // late answers of search opens (LateReply) to close their handles.
    void flushCloses(int budgetMs, bool stopping);
    // -1 while no stop was asked for; else what is left of the stop's
    // logout wait (its cap, or Options::logoutWaitMs), counted from the
    // request: a stop that comes during a reconnect's flush or logout ends
    // within it. Any thread.
    int stopRemainingMs() const;
    // A budget, cut to stopRemainingMs() once a stop came in.
    int capped(int budgetMs, const QElapsedTimer &since) const;
    void onMessage(const BaichuanControl::Incoming &m); // session thread
    void onChannelList(const QByteArray &xml);           // session thread
public:
    // The camera channel table and its 145 -> 199 rule (exposed for tests).
    // Keeps one table per type, allocated once, 64 slots. Each cmd-145
    // report.
    // - is filed by its ChannelInfoList's LAST element (ChannelInfo 0,
    //   anything else -1); only a ChannelInfo (0) table is the cameras' one,
    //   so a list whose last element is anything else leaves it, and the
    //   abilities, alone (the IoT ability it asks for instead is read by
    //   nothing here).
    // - takes rows by channel number (x2s), each with <state> as disconnect 0
    //   / connect 1 / none 2 and <abilityChanged> (-1 when absent), and
    //   stores channels 0, 1... up to the first one missing. A stored slot
    //   records whether its state differs from the slot's last one (a slot
    //   never filled holds state 0)
    // - if the table existed before this report, asks for the abilities again
    //   when ANY of the 64 slots, listed now or not, has abilityChanged 1, or
    //   abilityChanged -1 and that changed flag set. A slot keeps both values
    //   while its channel is absent, so it keeps asking. A report with a row
    //   field that can't be read is dropped whole
    //   (bcalarm::parseChannelInfoReport). Here the table starts afresh at
    //   each login (the login asks for the abilities anyway).
    struct ChannelTable {
        struct Slot {
            int state = 0;
            int abilityChanged = 0;
            bool changed = false;
        };
        enum class Update { Ignored, Stored, Refetch };
        std::array<Slot, 64> entries{};
        bool exists = false;
        Update apply(const QByteArray &xml);
    };

private:
    // One request per key and cache generation, its answer shared.
    struct CacheEntry {
        bool valid = false;
        quint64 gen = 0;
        bool fetching = false;
        quint64 seq = 0;
        Reply reply;
        std::shared_ptr<const Abilities> abilities;
    };
    CacheEntry cached(const QString &key, quint32 cmd, const QByteArray &ext, int timeoutMs, bool parse);

    const BaichuanControl::Params m_params;
    const Options m_opt;
    std::mutex m_recordSearch;
    std::mutex m_alarmSearch;

    // Session thread only.
    std::unique_ptr<BaichuanControl> m_bc;
    std::deque<Job> m_waiting;
    std::vector<Job> m_inFlight;
    std::deque<Abandoned> m_abandoned; // timed-out requests
    std::deque<quint32> m_endedStreams; // message numbers whose later messages are dropped
    BcRpc::FailureKind m_latched = BcRpc::FailureKind::None;
    QElapsedTimer m_backoff; // valid: since the last failed connect
    int m_backoffMs = 0;
    QElapsedTimer m_idle;

    mutable std::mutex m_mutex;
    std::condition_variable m_cv;
    std::deque<Job> m_queue; // guarded by m_mutex
    bool m_stop = false;
    int m_stopLogoutWaitMs = -1; // guarded by m_mutex
    QElapsedTimer m_stopAt;      // guarded by m_mutex: since stop was asked for
    bool m_holdsSlot = false;    // the Shared slot of the session budget
    int m_holders = 0;           // reservations not yet released
    bool m_slotCheck = false;    // a reservation ended: wake the loop
    bool m_clearLatch = false;
    bool m_open = false;
    int m_logins = 0;
    int m_followUps = 0;
    std::map<quint64, FollowUp> m_closes; // armed search closes, by id
    // Closes that went out, by id (the last 256): arming one again with
    // the same close is a no-op, so a caller taking the close the session
    // armed and sent never closes it twice.
    std::map<quint64, FollowUp> m_sentCloses;
    static constexpr size_t kSentClosesKept = 256;
    void markCloseSent(const Job &job);                // m_mutex held: armed -> sent
    quint64 armLocked(const FollowUp &close, quint64 id); // m_mutex held: armClose
    // Session thread: a close whose write failed with nothing of it sent.
    void unsentClose(Job job, bool stopping);
    quint64 m_nextCloseId = 0;
    bool m_flushing = false;  // stop(): the closes are being sent (closes still taken)
    bool m_flushDone = false; // stop(): closes sent, logging out
    BcDeviceInfo m_info;
    bool m_reconnect = false; // guarded by m_mutex

    // The cache, guarded by m_cacheMutex.
    mutable std::mutex m_cacheMutex;
    std::condition_variable m_cacheCv;
    quint64 m_cacheGen = 1;  // bumped by each login and invalidate()
    quint64 m_loginGen = 0;  // bumped by each login
    std::map<QString, CacheEntry> m_cache;
    QByteArray m_channelList;
    quint64 m_channelListLogin = 0; // m_loginGen the list (or its wait) is from
    ChannelTable m_channelTable;

    std::thread m_thread;
};

// A caller's handle on a host's shared session, with the BaichuanControl
// helpers (BcRpc): migrating a read or write is replacing its
// BaichuanControl with a lease. Its own lens (subChannel) and reply timeout
// travel with each request. Use it on one thread.
class BcLease : public BcRpc
{
public:
    explicit BcLease(std::shared_ptr<BcHostSession> session, int subChannel = -1,
                     int replyTimeoutMs = 12000);

    // Logs the session in if needed; false when it can't be.
    bool open();
    bool loginSent() const { return m_openResult.loginSent; }
    bool openBlocked() const { return m_openResult.blocked; }
    // Nothing to close: the session outlives the lease.
    void close() {}

    // Open, and no request of this lease saw the session drop.
    bool isOpen() const override { return m_openResult.ok && !m_lost; }
    // A request of this lease went unanswered within its timeout (the
    // session itself carries on).
    bool timedOut() const { return m_timedOut; }
    bool connectFailed() const { return m_openResult.connectFailed; }
    // A request of this lease went out.
    bool anySent() const { return m_anySent; }
    // The session couldn't be had and nothing of this lease went out: no
    // request sent, no login sent, no refusal (a transport failure). A
    // caller may then use a session of its own without sending anything
    // twice or adding a login after a refusal.
    bool unusedFailure() const
    {
        return !isOpen() && !m_anySent && !m_openResult.loginSent && !m_openResult.blocked
               && m_openResult.failure == FailureKind::Transport;
    }
    FailureKind lastFailure() const override { return m_openResult.failure; }
    int subChannel() const override { return m_subChannel; }
    void setSubChannel(int subChannel) { m_subChannel = subChannel; }
    void setReplyTimeout(int ms) { m_replyTimeoutMs = ms; }
    int replyTimeout() const { return m_replyTimeoutMs; }
    // Reads are sent again on a fresh session after a drop; a lease that
    // writes turns this off.
    void setIdempotent(bool on) { m_idempotent = on; }
    // A search's lease: its requests go only on the login it opened on (a
    // handle belongs to that login); on another they fail as lost.
    void setLoginBound(bool on) { m_loginBound = on; }
    int login() const { return m_openResult.login; }
    // Each later request carries this LateReply (empty: none) until changed.
    void setLateReply(BcHostSession::LateReply late) { m_late = std::move(late); }
    // The close the session armed from the last reply (BcHostSession::
    // request), once; 0 when none.
    quint64 takeArmedClose() { return std::exchange(m_armedClose, 0); }

    // The login's DeviceInfo, as of open().
    const BcDeviceInfo &info() const { return m_info; }
    QString deviceType() const { return m_info.type; }
    int userVer() const { return m_info.userVer; }
    bool sdCard() const { return m_info.sdCard; }
    int diskNum() const { return m_info.diskNum; }
    int ioInputPorts() const { return m_info.ioInputPorts; }
    int binoType() const { return m_info.binoType; }
    int operatingSystem() const { return m_info.os; }
    int authType() const { return m_info.authType; }
    int authMode() const { return m_info.authMode; }
    int supportBatteryDevice() const { return m_info.supportBatteryDevice; }
    int sleepMode() const { return m_info.sleepMode; }
    int channelNum() const { return m_info.channelNum; }

    // The session's per-login cache (BcHostSession::abilities, ...).
    std::shared_ptr<const BcHostSession::Abilities> abilities() const
    {
        return m_session->abilities(m_replyTimeoutMs);
    }
    QByteArray userAbility(const QString &user, const QByteArray &ext) const
    {
        return m_session->userAbility(user, ext, m_replyTimeoutMs).xml;
    }
    QByteArray channelList(int waitMs) const { return m_session->channelList(waitMs); }

    bool transactStream(quint32 cmdId, int channel, const QByteArray &bodyXml,
                        const std::function<bool(const StreamReply &)> &onReply, int idleTimeoutMs = 15000,
                        const std::atomic<bool> *cancel = nullptr) override;

    BcHostSession *session() const { return m_session.get(); }
    const std::shared_ptr<BcHostSession> &sharedSession() const { return m_session; }

protected:
    QByteArray exchange(quint32 requestCmd, quint32 responseCmd, int channel, const QByteArray &bodyXml,
                        const QByteArray &ext, quint16 *statusOut) override;

private:
    friend class BcJobSession; // passes its exchange() on
    void noteReply(const BcHostSession::Reply &r); // what a reply says about the lease

    std::shared_ptr<BcHostSession> m_session;
    int m_subChannel;
    int m_replyTimeoutMs;
    bool m_idempotent = true;
    bool m_loginBound = false;
    BcHostSession::LateReply m_late;
    quint64 m_armedClose = 0;
    bool m_lost = false;
    bool m_timedOut = false;
    bool m_anySent = false;
    BcHostSession::OpenResult m_openResult;
    BcDeviceInfo m_info;
};

} // namespace rl
