#pragma once

#include "device/BcHostSession.h"
#include "protocol/BaichuanRecording.h"
#include "protocol/BcRpc.h"

#include <QByteArray>
#include <QString>

#include <functional>
#include <memory>
#include <optional>

namespace rl {

// A search handle the device opened (record files: wire 14 -> close 16;
// alarm videos: 272 -> 274; event log: 516 -> 518), closed exactly once on
// every path. The device never frees one by itself: leaked wire-14 handles
// on an RLN8-410 outlived their sessions and app restarts until a reboot
// (memory nvr-search-handle-leak), so a handle belongs to the device, not
// to the connection that opened it.
//
// close() sends the close on the search's own carrier. On the shared
// session (BcLease) the armed close is also known to the session, which
// sends it before its logout should it be stopped first (BcHostSession::
// armClose). If the session dropped under the search, the close goes on its
// next login (bc::LoginGuard and the session's refusal latch still apply;
// a declared deviation, see close()). The destructor closes an armed handle
// that wasn't closed.
class BcSearchHandle
{
public:
    BcSearchHandle(BcRpc &rpc, quint32 closeCmd, int channel);
    ~BcSearchHandle();
    BcSearchHandle(const BcSearchHandle &) = delete;
    BcSearchHandle &operator=(const BcSearchHandle &) = delete;

    // The open gave a handle; `closeBody` is the close request's body (sent
    // as it is). Arming again replaces it. On a shared
    // session the first arm takes the close the session armed from the
    // open's reply (BcLease::takeArmedClose), the same close.
    void arm(const QByteArray &closeBody);
    bool armed() const { return m_armed; }
    // The session's id of this close (BcHostSession::armClose); 0 off a
    // shared session or before arm().
    quint64 closeId() const { return m_closeId; }
    // Sends the close if armed (once); its reply's status, 0 when none.
    quint16 close();

private:
    QByteArray closeExt() const;
    BcRpc &m_rpc;
    BcLease *const m_lease; // the shared session's lease, or null
    quint64 m_closeId = 0;  // the session's armed close (BcHostSession::armClose)
    const quint32 m_closeCmd;
    const int m_channel;
    QByteArray m_body;
    bool m_armed = false;
};

// The device's carrier for a job: the host's shared control
// session when its slot can be had now (reserved until the job ends), else,
// or when the shared session couldn't be used before anything went out, a
// session of its own.
struct BcCarrier {
    std::shared_ptr<BcHostSession> session;
    bool reserved = false;
    std::unique_ptr<BcLease> lease;
    std::unique_ptr<BaichuanControl> own;
    BcRpc *rpc = nullptr;
    bool search = true; // a search: nothing is sent twice
    bool open(const BaichuanControl::Params &p)
    {
        if (session && session->reserveSlot()) {
            reserved = true;
            lease = std::make_unique<BcLease>(session);
            lease->setIdempotent(!search);
            lease->setLoginBound(search);
            rpc = lease.get();
            if (lease->open())
                return true;
            if (!lease->unusedFailure())
                return false;
        }
        own = std::make_unique<BaichuanControl>(p);
        rpc = own.get();
        return own->open();
    }
    // The pushed cmd-145 channel list: the session's, read once per login
    // (BcHostSession::channelList); a session of its own waits for it.
    QByteArray channelList(int waitMs)
    {
        return own ? own->waitForPush(145, waitMs) : lease->channelList(waitMs);
    }
    BcCarrier() = default;
    BcCarrier(const BcCarrier &) = delete;
    BcCarrier &operator=(const BcCarrier &) = delete;
    ~BcCarrier()
    {
        if (own)
            own->close();
        lease.reset();
        if (reserved)
            session->releaseReservation();
    }
};


// For a search open sent on a lease: the close of the handle its reply
// names, armed by the session as the reply is read, or sent when the open
// timed out and its reply comes later (BcHostSession::LateReply).
// `closeBody` builds the close body from the open's reply; empty: no handle
// (the caller then arms nothing either).
BcHostSession::LateReply lateSearchClose(quint32 closeCmd, int channel, int subChannel,
                                         std::function<QByteArray(const QByteArray &openReply)> closeBody);

// lateSearchClose for an event-log open (516): 518 with the handle its
// reply names (bcfeatures::buildEventLogClose), when it is a 200 (the
// callers close only those).
BcHostSession::LateReply eventLogLateClose();

// A record-file search over wire 14 (open) / 15 (pages) / 16 (close). Every
// 14 that gave a handle is closed with 16, whatever happens to the pages. On
// a lease, a 14 that timed out and is answered later is closed by the session
// (lateSearchClose), and nothing is sent twice.
struct RecordSearchRun {
    bcrecording::SearchResult parsed; // ok with the segments of every page
    quint16 status = 0;               // the last request's status
    bool handle = false;              // the open gave a handle
    quint16 closeStatus = 0;          // 16's status (0: none)
    bool noReply = false;             // the open got no reply (timeout or the session lost)
};
RecordSearchRun runRecordSearch(BcRpc &rpc, int searchChannel, int channel, const QByteArray &uid,
                                const QByteArray &openRequest, const QString &host = QString());

// The open's record the pages and the close are built from: none unless the
// reply is a 200 whose FileInfoList holds exactly one record.
std::optional<bcrecording::FileInfoRecord> recordOpenRecord(quint16 status, const QByteArray &openXml);
// What a wire-15 reply means for the search: it failed (not a 200, or no
// FileInfoList that decodes), it was the last page, or there is more: 40
// records, the last with no <bFinished> or 0.
enum class RecordPage { Failed, Last, More };
RecordPage recordPage(quint16 status, const QByteArray &listXml);
// recordPage(200, listXml) == More.
bool recordPageContinues(const QByteArray &listXml);
// The page and close body (15/16) for the open's record.
QByteArray recordCloseBody(const bcrecording::FileInfoRecord &rec, const QByteArray &uid);

} // namespace rl
