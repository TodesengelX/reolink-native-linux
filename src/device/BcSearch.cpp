#include "BcSearch.h"

#include "core/Log.h"
#include "protocol/BaichuanFeatures.h"

#include <mutex>
#include <optional>

namespace rl {

BcSearchHandle::BcSearchHandle(BcRpc &rpc, quint32 closeCmd, int channel)
    : m_rpc(rpc), m_lease(dynamic_cast<BcLease *>(&rpc)), m_closeCmd(closeCmd), m_channel(channel)
{
}

BcSearchHandle::~BcSearchHandle()
{
    close();
}

QByteArray BcSearchHandle::closeExt() const
{
    // The bytes BcRpc::transact sends on this channel.
    return m_channel < 0 ? QByteArray() : bc::channelExtension(m_channel, m_rpc.subChannel());
}

void BcSearchHandle::arm(const QByteArray &closeBody)
{
    m_body = closeBody;
    m_armed = true;
    if (m_lease && m_lease->sharedSession()) {
        // Known to the session, which sends it should it stop first.
        BcHostSession::FollowUp f;
        f.cmd = m_closeCmd;
        f.channel = m_channel;
        f.ext = closeExt();
        f.body = m_body;
        if (m_closeId == 0)
            m_closeId = m_lease->takeArmedClose();
        m_closeId = m_lease->sharedSession()->armClose(f, m_closeId);
    }
}

quint16 BcSearchHandle::close()
{
    if (!m_armed)
        return 0;
    m_armed = false;
    quint16 status = 0;
    if (m_lease && m_lease->sharedSession()) {
        // Straight on the session, whatever this lease saw: if the session
        // dropped under the search, the close goes on its next login. The
        // close is sent even after the connection dropped: a handle left open
        // stays open until the NVR reboots. A stopped session sent it already
        // (BcHostSession::stop), and this request then sends nothing. Once
        // sent, the session disarms it; one it couldn't send (it is stopping,
        // or can't log in) stays armed, and the session sends it before its
        // logout, or sent it already (closedBySession).
        const auto &session = m_lease->sharedSession();
        const BcHostSession::Reply r = session->request(m_closeCmd, m_closeCmd, m_channel, closeExt(), m_body,
                                                        m_lease->replyTimeout(), false, {}, m_closeId);
        m_closeId = 0;
        status = r.status;
        if (!m_lease->isOpen())
            qCDebug(lcProto) << session->params().host << "search close" << m_closeCmd
                             << "after the session dropped: status" << status;
        return status;
    }
    m_rpc.transact(m_closeCmd, m_channel, m_body, &status);
    return status;
}

BcHostSession::LateReply lateSearchClose(quint32 closeCmd, int channel, int subChannel,
                                         std::function<QByteArray(const QByteArray &openReply)> closeBody)
{
    return [closeCmd, channel, subChannel, closeBody = std::move(closeBody)](quint16 status, const QByteArray &xml) {
        BcHostSession::FollowUp f;
        Q_UNUSED(status);
        const QByteArray body = closeBody(xml);
        if (body.isEmpty())
            return f;
        // The bytes BcRpc::transact would send on this channel.
        f.cmd = closeCmd;
        f.channel = channel;
        f.ext = channel < 0 ? QByteArray() : bc::channelExtension(channel, subChannel);
        f.body = body;
        return f;
    };
}

BcHostSession::LateReply eventLogLateClose()
{
    const auto body = [](const QByteArray &xml) {
        const QVariantMap o = bcfeatures::parseEventLogOpen(xml);
        return o.isEmpty() ? QByteArray() : bcfeatures::buildEventLogClose(o.value(QStringLiteral("handle")).toLongLong());
    };
    const BcHostSession::LateReply close = lateSearchClose(518, -1, -1, body);
    return [close](quint16 status, const QByteArray &xml) {
        return status == 200 ? close(status, xml) : BcHostSession::FollowUp{};
    };
}

namespace {

// The open's record whose handle a close names: the first, when it has a
// <handle>. Used only to free a handle: pages are asked for only after a
// reply that passes recordOpenRecord.
std::optional<bcrecording::FileInfoRecord> recordHandleToClose(const QByteArray &openXml)
{
    const bcrecording::FileInfoListReply r = bcrecording::readFileInfoList(openXml);
    if (!r.ok || r.records.isEmpty() || !r.records.first().hasHandle)
        return std::nullopt;
    return r.records.first();
}

} // namespace

std::optional<bcrecording::FileInfoRecord> recordOpenRecord(quint16 status, const QByteArray &openXml)
{
    // A 200 (else "rspCode error") whose first FileInfoList is exactly one
    // 800-byte record. Its channelId and handle go into every page and the
    // close; a record without <handle> names 0.
    if (status != 200)
        return std::nullopt;
    const bcrecording::FileInfoListReply r = bcrecording::readFileInfoList(openXml);
    if (!r.ok || r.records.size() != 1)
        return std::nullopt;
    return r.records.first();
}

RecordPage recordPage(quint16 status, const QByteArray &listXml)
{
    // Anything but a 200 fails, and so does a reply with no FileInfoList to
    // read. No record ends the search; another page only after 40 records
    // whose last has bFinished 0.
    if (status != 200)
        return RecordPage::Failed;
    const bcrecording::FileInfoListReply r = bcrecording::readFileInfoList(listXml);
    if (!r.ok)
        return RecordPage::Failed;
    return r.records.size() == 40 && r.records.last().finished == 0 ? RecordPage::More : RecordPage::Last;
}

bool recordPageContinues(const QByteArray &listXml)
{
    return recordPage(200, listXml) == RecordPage::More;
}

QByteArray recordCloseBody(const bcrecording::FileInfoRecord &rec, const QByteArray &uid)
{
    return bcrecording::recordSearchHandleXml(rec.channelId, uid, QByteArray::number(rec.handle));
}

RecordSearchRun runRecordSearch(BcRpc &rpc, int searchChannel, int channel, const QByteArray &uid,
                                const QByteArray &openRequest, const QString &host)
{
    Q_UNUSED(channel); // the pages name the open reply's channelId
    RecordSearchRun run;
    auto *lease = dynamic_cast<BcLease *>(&rpc);
    std::unique_lock<std::mutex> turn;
    if (lease) {
        // One search at a time on a login (BcHostSession::recordSearchMutex).
        if (lease->sharedSession())
            turn = std::unique_lock(lease->sharedSession()->recordSearchMutex());
        // Nothing of a search is sent twice, nor on another login than its
        // own; a 14 answered after its timeout is closed by the session.
        lease->setIdempotent(false);
        lease->setLoginBound(true);
        // Only a 200 is closed, as on time (a reply that isn't a 200
        // names no handle the device holds).
        const BcHostSession::LateReply close =
            lateSearchClose(16, searchChannel, lease->subChannel(), [uid](const QByteArray &openXml) {
                const auto rec = recordHandleToClose(openXml);
                return rec ? recordCloseBody(*rec, uid) : QByteArray();
            });
        lease->setLateReply([close](quint16 status, const QByteArray &xml) {
            return status == 200 ? close(status, xml) : BcHostSession::FollowUp{};
        });
    }
    const QByteArray openXml = rpc.transact(14, searchChannel, openRequest, &run.status);
    if (lease)
        lease->setLateReply({});
    run.noReply = run.status == 0;
    qCDebug(lcProto) << host << "Baichuan recording search open: cmd" << 14 << "status" << run.status << "bytes"
                     << openXml.size() << "uidPresent" << !uid.isEmpty();
    const auto openRec = recordOpenRecord(run.status, openXml);
    if (!openRec) {
        // No pages either way. A 200 whose list holds no record reads as a
        // day without recordings (as before), anything else as an error.
        const bcrecording::FileInfoListReply reply = bcrecording::readFileInfoList(openXml);
        run.parsed.ok = run.status == 200 && reply.ok && reply.records.isEmpty();
        if (!run.parsed.ok)
            run.parsed.error = QStringLiteral("Baichuan recording search open failed (status %1)").arg(run.status);
        // A handle the reply names is closed even here, since one left open
        // stays open until the NVR reboots.
        const auto stray = run.status == 200 ? recordHandleToClose(openXml) : std::nullopt;
        if (stray) {
            BcSearchHandle closer(rpc, 16, searchChannel);
            closer.arm(recordCloseBody(*stray, uid));
            run.closeStatus = closer.close();
            qCDebug(lcProto) << host << "Baichuan recording search: open reply not one record; closed its handle:"
                             << run.closeStatus;
        }
        return run;
    }
    run.handle = true;
    BcSearchHandle closer(rpc, 16, searchChannel);
    // Every page and the close are built from the open's record; a record a
    // page names is never used.
    const QByteArray handleXml = recordCloseBody(*openRec, uid);
    closer.arm(handleXml);
    bcrecording::SearchResult total;
    total.ok = true;
    // Pages are read for as long as the device says there is more (a 1
    // repeats step 1). Declared deviation: a guard of 1000 pages (40,000
    // files in a day) against a device that never ends; what came is kept.
    constexpr int kMaxPages = 1000;
    for (int page = 0;; ++page) {
        if (page == kMaxPages) {
            qCWarning(lcProto) << host << "Baichuan recording search: stopped after" << kMaxPages << "pages";
            break;
        }
        run.status = 0;
        const QByteArray listXml = rpc.transact(15, searchChannel, handleXml, &run.status);
        // Whether the search goes on is recordPage's decision alone. The
        // segments come from parseSearch; a reply TinyXml accepts but
        // QXmlStreamReader stops on (a trailing NUL, a Latin-1 byte) keeps
        // what was read before the stop.
        const RecordPage step = recordPage(run.status, listXml);
        if (step == RecordPage::Failed) {
            qCDebug(lcProto) << host << "Baichuan search page" << page << "failed: status" << run.status;
            total.ok = false;
            total.error = QStringLiteral("Baichuan recording search page failed (status %1)").arg(run.status);
            break;
        }
        const bcrecording::SearchResult parsed = bcrecording::parseSearch(listXml);
        qCDebug(lcProto) << host << "Baichuan search page" << page << "status" << run.status << "segments"
                         << parsed.segments.size() << (parsed.ok ? QString() : parsed.error);
        total.segments.append(parsed.segments);
        if (step != RecordPage::More)
            break;
    }
    // Release the device's search handle (the session's last step). Without
    // it the NVR runs out of handles and answers 14 with an empty body. The
    // close (16) goes out after a failed page too; we free the handle anyway.
    const quint16 lastStatus = run.status;
    run.closeStatus = closer.close();
    run.status = lastStatus;
    qCDebug(lcProto) << host << "Baichuan recording search close (16): status" << run.closeStatus;
    run.parsed = total;
    return run;
}

} // namespace rl
