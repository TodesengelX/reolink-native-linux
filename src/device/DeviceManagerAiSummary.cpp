// DeviceManager: Smart Security Summary requests (codecs and wire notes in
// protocol/BaichuanFeaturesAiSummary.cpp; pages in ui/qml/pages/aisummary/).
// A failed request fails the load.
// Its details are fetched one by one.
#include "DeviceManager.h"
#include "core/Log.h"
#include "device/BcSearch.h"
#include "protocol/BaichuanControl.h"
#include "protocol/BaichuanFeatures.h"

#include <QtConcurrent/QtConcurrent>

#include <QDir>
#include <QStandardPaths>

namespace rl {

namespace {
// The channel slotList the summary lists are built from: the pushed cmd-145
// list, else the channels we know of.
QVariantList summarySlots(BcCarrier &carrier, const QVariantMap &req)
{
    QHash<int, int> lenses;
    QVariantList known = req.value(QStringLiteral("known")).toList();
    for (const QVariant &k : std::as_const(known))
        lenses.insert(k.toMap().value(QStringLiteral("channel")).toInt(),
                      k.toMap().value(QStringLiteral("lensCount")).toInt());
    QVariantList out;
    const QVector<BaichuanControl::ChannelSlot> chans =
        BaichuanControl::parseChannelInfoList(carrier.channelList(4000));
    for (const auto &sl : chans)
        out << QVariantMap{{QStringLiteral("channel"), sl.channel},
                           {QStringLiteral("uid"), sl.uid},
                           {QStringLiteral("state"), sl.state},
                           // Our per-channel lens count stands in for it.
                           {QStringLiteral("subChannels"), lenses.value(sl.channel, 1)}};
    if (!out.isEmpty())
        return out;
    for (const QVariant &k : std::as_const(known)) {
        const QVariantMap m = k.toMap();
        out << QVariantMap{{QStringLiteral("channel"), m.value(QStringLiteral("channel"))},
                           {QStringLiteral("uid"), m.value(QStringLiteral("uid"))},
                           {QStringLiteral("state"), QStringLiteral("connect")},
                           {QStringLiteral("subChannels"), m.value(QStringLiteral("lensCount"))}};
    }
    return out;
}

bool isArrayIndexKey(const QString &k)
{
    // JS orders "array index" keys (canonical uint32 < 2^32 - 1) first.
    if (k.isEmpty() || (k.size() > 1 && k.at(0) == QLatin1Char('0')))
        return false;
    bool ok = false;
    const qulonglong v = k.toULongLong(&ok);
    return ok && v < 4294967295ull && QString::number(v) == k;
}
} // namespace

QString DeviceManager::aiSummaryCacheDir(qint64 hostId) const
{
    // <cache>/eventLogDetails; one per device here.
    return QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/eventLogDetails/")
           + QString::number(hostId);
}

void DeviceManager::clearAiSummaryCache(qint64 hostId)
{
    QDir(aiSummaryCacheDir(hostId)).removeRecursively();
}

bool DeviceManager::channelAbilityAllows(const QString &channelAbility, int slotCount, int channel) const
{
    return bcfeatures::channelAbilityAllows(channelAbility, slotCount, channel);
}

QVariantMap DeviceManager::withSummaryChannels(int row, QVariantMap req) const
{
    if (req.contains(QStringLiteral("known")) || row < 0 || row >= m_entries.size())
        return req;
    const qint64 hostId = m_entries.at(row).rec.id;
    QVariantList known;
    for (const Entry &e : m_entries)
        if (e.rec.id == hostId)
            known << QVariantMap{{QStringLiteral("channel"), e.channel},
                                 {QStringLiteral("uid"), e.uid},
                                 {QStringLiteral("lensCount"), qMax(1, e.caps.lensCount)}};
    req.insert(QStringLiteral("known"), known);
    return req;
}

QVariantList DeviceManager::summaryClipLabels(const QString &clipInfo) const
{
    return bcfeatures::summaryClipLabels(clipInfo);
}

void DeviceManager::fetchAiSummaryDetail(int row, const QString &detailId, const QString &targetId)
{
    if (row < 0 || row >= m_entries.size())
        return;
    fetchEventLogDetail(row, detailId, targetId, aiSummaryCacheDir(m_entries.at(row).rec.id), true);
}

void DeviceManager::fetchAiSummaryReport(int row, const QVariantMap &request)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const QVariantMap req = withSummaryChannels(row, request);
    const Entry &e = m_entries.at(row);
    const qint64 hostId = e.rec.id;
    QVariantMap base{{QStringLiteral("seq"), req.value(QStringLiteral("seq"))},
                     {QStringLiteral("period"), req.value(QStringLiteral("period"))},
                     {QStringLiteral("start"), req.value(QStringLiteral("start"))},
                     {QStringLiteral("ok"), false}};
    if (e.rec.kind == QLatin1String("stream") || !e.primed) {
        emit aiSummaryReportLoaded(hostId, base);
        return;
    }
    BaichuanControl::Params p;
    p.host = e.rec.addr;
    p.username = e.rec.username;
    p.password = e.password;
    // On the shared control session (its slot reserved for the job); with
    // none, on a session of its own (BcCarrier) as a plain read.
    const std::shared_ptr<BcHostSession> session = controlSessionFor(row);
    auto job = [this, p, hostId, req, base, session] {
        QVariantMap out = base;
        BcCarrier carrier;
        carrier.session = session;
        carrier.search = false;
        const QDateTime start =
            QDateTime::fromString(req.value(QStringLiteral("start")).toString(), QStringLiteral("yyyy-MM-dd HH:mm:ss"));
        if (start.isValid() && carrier.open(p)) {
            BcRpc &bc = *carrier.rpc;
            const QVariantList slotList = summarySlots(carrier, req);
            const QVariantList devices = bcfeatures::summaryDeviceList(slotList, req.value(QStringLiteral("nvr")).toBool());
            const quint64 chnbits = bcfeatures::summaryChannelBits(slotList);
            const bool week = req.value(QStringLiteral("period")).toString() == QLatin1String("week");
            // 6048e5 / 864e5 ms; the bounds in device-local "YYYY-MM-DD
            // HH:mm:ss".
            const qint64 spanMs = week ? 604800000ll : 86400000ll;
            const bool asks = req.value(QStringLiteral("ability")).toStringList().contains(QStringLiteral("alarmTypes"));
            const QString fmt = QStringLiteral("yyyy-MM-dd HH:mm:ss");
            bool ok = true;
            const auto query = [&](const QDateTime &from, const QDateTime &to) {
                QVariantList list;
                if (!asks || !ok)
                    return list;
                const QVariantMap f{{QStringLiteral("queryParam"), QStringLiteral("alarmTypes")},
                                    {QStringLiteral("chnbits"), chnbits},
                                    {QStringLiteral("start"), from.toString(fmt)},
                                    {QStringLiteral("end"), to.toString(fmt)},
                                    {QStringLiteral("devices"), devices}};
                quint16 status = 0;
                const QVariantMap r =
                    bcfeatures::parseSummaryReportQuery(bc.transact(758, -1, bcfeatures::buildSummaryReportQuery(f), &status));
                if (status != 200 || r.isEmpty()) {
                    qCWarning(lcProto) << p.host << "summary report status" << status;
                    ok = false;
                    return list;
                }
                return bcfeatures::mergeSummaryAlarmTypes(r.value(QStringLiteral("alarmTypes")).toList());
            };
            const QVariantList previous = query(start.addMSecs(-spanMs), start.addMSecs(-1));
            const QVariantList current = query(start, start.addMSecs(spanMs - 1));
            out.insert(QStringLiteral("ok"), ok);
            out.insert(QStringLiteral("previous"), previous);
            out.insert(QStringLiteral("current"), current);
        }
        QMetaObject::invokeMethod(
            this, [this, hostId, out] { emit aiSummaryReportLoaded(hostId, out); }, Qt::QueuedConnection);
    };
    if (session)
        runSharedRead(hostId, session, std::move(job));
    else
        runRead(hostId, std::move(job));
}

void DeviceManager::fetchAiSummaryPeople(int row, const QVariantMap &request)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const QVariantMap req = withSummaryChannels(row, request);
    const Entry &e = m_entries.at(row);
    const qint64 hostId = e.rec.id;
    QVariantMap base{{QStringLiteral("seq"), req.value(QStringLiteral("seq"))},
                     {QStringLiteral("day"), req.value(QStringLiteral("day"))},
                     {QStringLiteral("ok"), false}};
    if (e.rec.kind == QLatin1String("stream") || !e.primed) {
        emit aiSummaryPeopleLoaded(hostId, base);
        return;
    }
    BaichuanControl::Params p;
    p.host = e.rec.addr;
    p.username = e.rec.username;
    p.password = e.password;
    // On the shared control session when its slot can be had (BcCarrier),
    // like the event-log search.
    const std::shared_ptr<BcHostSession> session = controlSessionFor(row);
    m_pending.run(&m_eventLogPool, [this, p, hostId, req, base, session] {
        QVariantMap out = base;
        BcCarrier carrier;
        carrier.session = session;
        const QString day = req.value(QStringLiteral("day")).toString();
        if (QDate::fromString(day, Qt::ISODate).isValid() && carrier.open(p)) {
            BcRpc &bc = *carrier.rpc;
            const QVariantList slotList = summarySlots(carrier, req);
            const QVariantMap f{
                {QStringLiteral("start"), day + QStringLiteral(" 00:00:00")},
                {QStringLiteral("end"), day + QStringLiteral(" 23:59:59")},
                {QStringLiteral("desc"), false},
                {QStringLiteral("notSearchVideo"), true},
                {QStringLiteral("logTypeBits"), 0},
                {QStringLiteral("alarmTypes"), QVariantList{QStringLiteral("people")}},
                {QStringLiteral("mode"), 4},
                {QStringLiteral("onlySearchCluster"), true},
                {QStringLiteral("needReCluster"), true},
                {QStringLiteral("chnBit"), bcfeatures::summaryChannelBits(slotList)},
                {QStringLiteral("devices"), bcfeatures::summaryDeviceList(slotList, req.value(QStringLiteral("nvr")).toBool())}};
            quint16 status = 0;
            // A 516 answered after its timeout: the session closes its handle.
            if (carrier.lease)
                carrier.lease->setLateReply(eventLogLateClose());
            const QVariantMap opened =
                bcfeatures::parseEventLogOpen(bc.transact(516, -1, bcfeatures::buildEventLogOpen(f), &status));
            if (carrier.lease)
                carrier.lease->setLateReply({});
            if (status == 200 && !opened.isEmpty()) {
                const qint64 handle = opened.value(QStringLiteral("handle")).toLongLong();
                BcSearchHandle closer(bc, 518, -1);
                closer.arm(bcfeatures::buildEventLogClose(handle));
                const int max = qMax(1, int(opened.value(QStringLiteral("maxEventCount")).toLongLong()));
                bcfeatures::EventLogClusters clusters;
                QStringList order;
                bool ok = true;
                for (;;) {
                    status = 0;
                    const QVariantMap page = bcfeatures::parseEventLogPage(
                        bc.transact(517, -1, bcfeatures::buildEventLogNext(handle, max), &status));
                    if (status != 200 || page.value(QStringLiteral("decodeError")).toBool()) {
                        qCWarning(lcProto) << p.host << "summary people page status" << status;
                        ok = false;
                        break;
                    }
                    const QVariantList events = page.value(QStringLiteral("events")).toList();
                    for (const QVariant &v : events)
                        for (const QVariant &t : v.toMap().value(QStringLiteral("trackList")).toList()) {
                            const QString id = t.toMap().value(QStringLiteral("trackId")).toString();
                            if (!order.contains(id))
                                order << id;
                        }
                    clusters.merge(events);
                    if (page.value(QStringLiteral("finished")).toBool())
                        break;
                }
                // It isn't known whether the device frees a finished 516
                // handle by itself, and a leaked wire-14 search handle on the
                // RLN8-410 never expired (only a reboot cleared it).
                closer.close();
                if (ok) {
                    clusters.finishAll();
                    QStringList idx, rest;
                    for (const QString &id : std::as_const(order))
                        (isArrayIndexKey(id) ? idx : rest) << id;
                    std::sort(idx.begin(), idx.end(),
                              [](const QString &a, const QString &b) { return a.toULongLong() < b.toULongLong(); });
                    QVariantList summary;
                    for (const QString &id : idx + rest) {
                        const QVariantList group = clusters.byTrack.value(id).events;
                        if (group.isEmpty())
                            continue;
                        summary << QVariantMap{
                            {QStringLiteral("clusterId"), id},
                            {QStringLiteral("detailId"), group.constFirst().toMap().value(QStringLiteral("detailId"))},
                            {QStringLiteral("eventLogGroup"), group}};
                    }
                    out.insert(QStringLiteral("ok"), true);
                    out.insert(QStringLiteral("summary"), summary);
                }
            } else {
                qCWarning(lcProto) << p.host << "summary people open status" << status;
            }
        }
        QMetaObject::invokeMethod(
            this, [this, hostId, out] { emit aiSummaryPeopleLoaded(hostId, out); }, Qt::QueuedConnection);
    });
}

} // namespace rl
