// DeviceManager: Event History searches (codecs and wire notes in
// protocol/BaichuanFeaturesEventLog.cpp).
// One 516 open, then one 517 on the same handle each time the list asks for
// more, 518 close when finished or when the search is dropped. Each host runs
// at most one search; a new fetch for that host waits until the old one has
// sent its 518.
// - ipc: [{uid: the device's uid (cmd 114), logicChnBitmap: multi-channel ? 3
//   : 1}].
// - hub: the chans whose state isn't "none", one entry per uid with
//   logicChnBitmap = 2 * bitmap + 1 for each further slot of that uid (a
//   uid-less slot gets its own {channel}). scope.channels (if any) keeps only
//   those channels (our camera filter). An authCode login (our login
//   <authMode> 2) whose wire-511 accessUser has a channelAbility keeps only
//   the channels it allows (scope.channelAbility,
//   bcfeatures::channelAbilityAllows), on an NVR / hub before the sort; the
//   page reports the kept channels ("allowedChannels") for the camera filter.
//   The authCode playback permission (wire 511) is in EventManager.
// Cross-camera mode (filter mode 4): every page goes through
// bcfeatures::EventLogClusters::merge; with onlySearchCluster one list page =
// 517s until 20 rows are kept or the search finishes, rows with
// trackInfo.isSingleTrackEvent left out.
#include "DeviceManager.h"
#include "DeviceImage.h"
#include "core/Log.h"
#include "device/BcHostSession.h"
#include "device/BcJobSession.h"
#include "device/BcSearch.h"
#include "protocol/BaichuanControl.h"
#include "protocol/BaichuanFeatures.h"

#include <QtConcurrent/QtConcurrent>

#include <QDir>
#include <QSet>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>

namespace rl {

struct DeviceManager::EventLogSession {
    std::mutex m;
    std::condition_variable cv;
    int wanted = 1;     // pages asked for and not yet sent
    QString follow;     // a cluster to page on for (followEventLogCluster)
    bool stop = false;
    bool done = false;  // its handle is closed (or never opened)
    void finish()
    {
        {
            std::lock_guard<std::mutex> lock(m);
            done = true;
        }
        cv.notify_all();
    }
};

namespace {
QVariantList resolveDevices(BcCarrier &carrier, const QVariantMap &scope, QVariantList *allowed = nullptr)
{
    QSet<int> only;
    for (const QVariant &c : scope.value(QStringLiteral("channels")).toList())
        only.insert(c.toInt());
    const QString kind = scope.value(QStringLiteral("kind")).toString();
    QVariantList out;
    if (kind == QLatin1String("ipc")) {
        const QByteArray x = carrier.rpc->get(114, -1);
        const int s = x.indexOf("<uid>"), t = x.indexOf("</uid>", s);
        const QString uid = s >= 0 && t > s ? QString::fromUtf8(x.mid(s + 5, t - s - 5).trimmed()) : QString();
        if (!uid.isEmpty())
            out << QVariantMap{{QStringLiteral("uid"), uid},
                               {QStringLiteral("logicChnBitmap"),
                                scope.value(QStringLiteral("multiChannel")).toBool() ? 3 : 1}};
        else
            out << QVariantMap{{QStringLiteral("channel"), 0}};
        return out;
    }
    QVector<BaichuanControl::ChannelSlot> chans =
        BaichuanControl::parseChannelInfoList(carrier.channelList(4000));
    if (chans.isEmpty()) {
        // No list pushed: the channels we know of.
        for (const QVariant &c : scope.value(QStringLiteral("known")).toList()) {
            BaichuanControl::ChannelSlot sl;
            sl.channel = c.toMap().value(QStringLiteral("channel")).toInt();
            sl.uid = c.toMap().value(QStringLiteral("uid")).toString();
            sl.state = QStringLiteral("connect");
            chans << sl;
        }
    }
    if (scope.contains(QStringLiteral("channelAbility"))) {
        const QString ability = scope.value(QStringLiteral("channelAbility")).toString();
        const int slotCount = int(chans.size());
        QVector<BaichuanControl::ChannelSlot> kept;
        for (const auto &sl : std::as_const(chans))
            if (bcfeatures::channelAbilityAllows(ability, slotCount, sl.channel))
                kept << sl;
        chans = kept;
        if (allowed)
            for (const auto &sl : std::as_const(chans))
                *allowed << sl.channel;
    }
    // sort by {none: 1, disconnect: 1, connect: 2}, connected first.
    const auto rank = [](const QString &st) { return st.compare(QLatin1String("connect"), Qt::CaseInsensitive) == 0 ? 2 : 1; };
    std::stable_sort(chans.begin(), chans.end(), [&](const auto &a, const auto &b) { return rank(a.state) > rank(b.state); });
    const bool hub = kind == QLatin1String("hub");
    QList<QVariantMap> list;
    for (const auto &sl : std::as_const(chans)) {
        if (!only.isEmpty() && !only.contains(sl.channel))
            continue;
        if (hub && sl.state.compare(QLatin1String("none"), Qt::CaseInsensitive) == 0)
            continue;
        if (!hub) {
            list << QVariantMap{{QStringLiteral("channel"), sl.channel}};
            continue;
        }
        if (sl.uid.isEmpty()) {
            list << QVariantMap{{QStringLiteral("channel"), sl.channel}};
            continue;
        }
        bool merged = false;
        for (QVariantMap &m : list)
            if (m.value(QStringLiteral("uid")).toString() == sl.uid) {
                m.insert(QStringLiteral("logicChnBitmap"), 2 * m.value(QStringLiteral("logicChnBitmap")).toLongLong() + 1);
                merged = true;
                break;
            }
        if (!merged)
            list << QVariantMap{{QStringLiteral("uid"), sl.uid}, {QStringLiteral("logicChnBitmap"), 1}};
    }
    for (const QVariantMap &m : std::as_const(list))
        out << m;
    return out;
}
} // namespace

void DeviceManager::cancelEventLogs(int row)
{
    const qint64 host = row >= 0 && row < m_entries.size() ? m_entries.at(row).rec.id : -1;
    for (auto it = m_eventLogSessions.begin(); it != m_eventLogSessions.end();) {
        if (host >= 0 && it.key() != host) {
            ++it;
            continue;
        }
        {
            std::lock_guard<std::mutex> lock(it.value()->m);
            it.value()->stop = true;
        }
        it.value()->cv.notify_all();
        it = m_eventLogSessions.erase(it);
    }
}

bool DeviceManager::moreEventLogs(int row)
{
    if (row < 0 || row >= m_entries.size())
        return false;
    const auto it = m_eventLogSessions.constFind(m_entries.at(row).rec.id);
    if (it == m_eventLogSessions.constEnd())
        return false;
    {
        std::lock_guard<std::mutex> lock(it.value()->m);
        if (it.value()->stop)
            return false;
        it.value()->wanted = qMax(it.value()->wanted, 1);
    }
    it.value()->cv.notify_all();
    return true;
}

void DeviceManager::fetchEventLogs(int row, const QVariantMap &filter)
{
    // The running search of this host (if any) closes before ours opens.
    std::shared_ptr<EventLogSession> prev =
        row >= 0 && row < m_entries.size() ? m_eventLogSessions.value(m_entries.at(row).rec.id) : nullptr;
    cancelEventLogs(row);
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    if (e.rec.kind == QLatin1String("stream") || !e.primed) {
        emit eventLogsLoaded(row, {{QStringLiteral("ok"), false}, {QStringLiteral("filter"), filter}});
        return;
    }
    BaichuanControl::Params p;
    p.host = e.rec.addr;
    p.username = e.rec.username;
    p.password = e.password;
    const qint64 hostId = e.rec.id;
    // The shared control session (one login for the page): the event-log
    // search runs on it like any other request. The search holds the
    // session's slot while it is open.
    const std::shared_ptr<BcHostSession> session = controlSessionFor(row);
    auto s = std::make_shared<EventLogSession>();
    m_eventLogSessions.insert(hostId, s);
    m_pending.run(&m_eventLogPool, [this, ref = rowRef(row), hostId, p, filter, s, prev, session] {
        if (prev) {
            std::unique_lock<std::mutex> lock(prev->m);
            prev->cv.wait_for(lock, std::chrono::seconds(20), [&] { return prev->done; });
        }
        const auto stopped = [s] {
            std::lock_guard<std::mutex> lock(s->m);
            return s->stop;
        };
        const auto send = [this, ref, s](QVariantMap out) {
            postToRow(ref, [this, s, out](int row) {
                bool stop;
                {
                    std::lock_guard<std::mutex> lock(s->m);
                    stop = s->stop;
                }
                if (!stop)
                    emit eventLogsLoaded(row, out);
            });
        };
        const auto drop = [this, hostId, s] { // the session ended on its own
            QMetaObject::invokeMethod(
                this,
                [this, hostId, s] {
                    if (m_eventLogSessions.value(hostId) == s)
                        m_eventLogSessions.remove(hostId);
                },
                Qt::QueuedConnection);
        };
        QVariantMap base{{QStringLiteral("filter"), filter}, {QStringLiteral("hostId"), hostId}};
        QVariantMap fail = base;
        fail.insert(QStringLiteral("ok"), false);
        if (stopped()) {
            s->finish();
            drop();
            return;
        }
        BcCarrier carrier;
        carrier.session = session;
        if (!carrier.open(p)) {
            send(fail);
            s->finish();
            drop();
            return;
        }
        BcRpc &bc = *carrier.rpc;
        QVariantMap f = filter;
        QVariantList allowed;
        const bool authFilter = filter.value(QStringLiteral("scope")).toMap().contains(QStringLiteral("channelAbility"));
        if (!f.contains(QStringLiteral("devices")))
            f.insert(QStringLiteral("devices"), resolveDevices(carrier, filter.value(QStringLiteral("scope")).toMap(), &allowed));
        if (authFilter) {
            base.insert(QStringLiteral("allowedChannels"), allowed);
            fail.insert(QStringLiteral("allowedChannels"), allowed);
        }
        quint16 status = 0;
        // A 516 answered after its timeout: the session closes its handle.
        if (carrier.lease)
            carrier.lease->setLateReply(eventLogLateClose());
        const QVariantMap opened =
            bcfeatures::parseEventLogOpen(bc.transact(516, -1, bcfeatures::buildEventLogOpen(f), &status));
        if (carrier.lease)
            carrier.lease->setLateReply({});
        if (status != 200 || opened.isEmpty()) {
            qCWarning(lcProto) << p.host << "event log open status" << status;
            fail.insert(QStringLiteral("openStatus"), status);
            send(fail);
            s->finish();
            drop();
            return;
        }
        const qint64 handle = opened.value(QStringLiteral("handle")).toLongLong();
        // 518 on every path (and on reset / unmount).
        BcSearchHandle closer(bc, 518, -1);
        closer.arm(bcfeatures::buildEventLogClose(handle));
        const int max = qMax(1, int(opened.value(QStringLiteral("maxEventCount")).toLongLong()));
        const bool cross = f.value(QStringLiteral("mode")).toInt() == 4;
        const bool onlyClusters = cross && f.value(QStringLiteral("onlySearchCluster")).toBool();
        bcfeatures::EventLogClusters clusters; // per search handle
        const qint64 maxSpan = opened.value(QStringLiteral("maxClusterSpan")).toLongLong();
        QSet<QString> touched; // tracks changed since the last page sent
        int total = 0;
        bool searchFinished = false;
        // One 517 (+ the cluster merge in cross-camera mode). Returns false
        // when the search was dropped meanwhile.
        const auto fetchOne = [&](bool &ok, QVariantList &merged) {
            status = 0;
            const QVariantMap page = bcfeatures::parseEventLogPage(
                bc.transact(517, -1, bcfeatures::buildEventLogNext(handle, max), &status));
            if (stopped())
                return false;
            ok = status == 200 && !page.value(QStringLiteral("decodeError")).toBool();
            searchFinished = !ok || page.value(QStringLiteral("finished")).toBool();
            const QVariantList got = page.value(QStringLiteral("events")).toList();
            total += got.size();
            if (!cross) {
                merged = got;
                return true;
            }
            for (const QVariant &v : got)
                for (const QVariant &t : v.toMap().value(QStringLiteral("trackList")).toList())
                    touched.insert(t.toMap().value(QStringLiteral("trackId")).toString());
            merged = clusters.merge(got);
            if (searchFinished)
                clusters.finishAll();
            return true;
        };
        const auto listRows = [&](const QVariantList &merged, QVariantList &rows) {
            for (const QVariant &v : merged)
                if (!onlyClusters
                    || !v.toMap().value(QStringLiteral("trackInfo")).toMap().value(
                        QStringLiteral("isSingleTrackEvent")).toBool())
                    rows << v;
        };
        const auto sendPage = [&](bool ok, const QVariantList &rows, const QString &clusterDone) {
            QVariantMap out = base;
            out.insert(QStringLiteral("ok"), ok);
            out.insert(QStringLiteral("events"), rows);
            out.insert(QStringLiteral("finished"), searchFinished);
            out.insert(QStringLiteral("openStatus"), 200);
            if (cross) {
                // The clusters this page changed (EventManager keeps them
                // for the player); all finished once the search is.
                QVariantMap changed;
                if (!clusterDone.isEmpty())
                    touched.insert(clusterDone);
                for (const QString &id : std::as_const(touched)) {
                    const auto c = clusters.byTrack.constFind(id);
                    if (c != clusters.byTrack.constEnd())
                        changed.insert(id, QVariantMap{{QStringLiteral("finished"), c->finished},
                                                       {QStringLiteral("events"), c->events}});
                }
                touched.clear();
                out.insert(QStringLiteral("clusters"), changed);
                out.insert(QStringLiteral("clustersFinished"), searchFinished);
                if (!clusterDone.isEmpty())
                    out.insert(QStringLiteral("clusterDone"), clusterDone);
            }
            send(out);
        };
        for (;;) {
            QString follow;
            {
                std::unique_lock<std::mutex> lock(s->m);
                s->cv.wait(lock, [&] { return s->stop || s->wanted > 0 || !s->follow.isEmpty(); });
                if (s->stop)
                    break;
                if (!s->follow.isEmpty())
                    follow = std::exchange(s->follow, QString());
                else
                    --s->wanted;
            }
            bool ok = true;
            if (!follow.isEmpty()) {
                // Pages until the cluster finishes, its first and the page's
                // last row span more than maxClusterSpan, or the search ends.
                // Their rows are not listed (which nothing reads): the list
                // goes on after them.
                bool aborted = false;
                while (!(clusters.byTrack.contains(follow) && clusters.byTrack.value(follow).finished)
                       && !searchFinished) {
                    QVariantList merged;
                    if (!fetchOne(ok, merged)) {
                        aborted = true;
                        break;
                    }
                    const auto c = clusters.byTrack.find(follow);
                    if (c != clusters.byTrack.end() && !merged.isEmpty() && !c->events.isEmpty()
                        && bcfeatures::clusterSpanExceeded(
                            c->events.constFirst().toMap().value(QStringLiteral("start")).toString(),
                            merged.constLast().toMap().value(QStringLiteral("start")).toString(), maxSpan))
                        c->finished = true; // "stop by maxClusterSpan"
                }
                if (aborted)
                    break;
                // The search ended without the track: an empty finished one.
                if (!clusters.byTrack.contains(follow))
                    clusters.byTrack.insert(follow, {true, {}});
                clusters.byTrack[follow].finished = true;
                sendPage(ok, {}, follow); // no rows: EventManager takes only the clusters
                if (searchFinished)
                    break;
                continue;
            }
            // One list page: one 517, or in cross-camera mode the merged rows
            // of as many 517s takes (see header).
            bool aborted = false;
            QVariantList rows;
            do {
                QVariantList merged;
                if (!fetchOne(ok, merged)) {
                    aborted = true;
                    break;
                }
                listRows(merged, rows);
            } while (onlyClusters && ok && !searchFinished && rows.size() < 20);
            if (aborted)
                break;
            sendPage(ok, rows, QString());
            if (searchFinished) {
                if (!ok)
                    qCWarning(lcProto) << p.host << "event log page status" << status;
                break;
            }
        }
        const quint16 closeStatus = closer.close();
        if (closeStatus != 200)
            qCWarning(lcProto) << p.host << "event log close status" << closeStatus;
        qCInfo(lcProto) << p.host << "event log search done, events" << total;
        s->finish();
        drop();
    });
}

QString DeviceManager::loginUserName(int row) const
{
    return row >= 0 && row < m_entries.size() ? m_entries.at(row).rec.username : QString();
}

bool DeviceManager::followEventLogCluster(int row, const QString &trackId)
{
    if (row < 0 || row >= m_entries.size() || trackId.isEmpty())
        return false;
    const auto it = m_eventLogSessions.constFind(m_entries.at(row).rec.id);
    if (it == m_eventLogSessions.constEnd())
        return false;
    {
        std::lock_guard<std::mutex> lock(it.value()->m);
        if (it.value()->stop || it.value()->done)
            return false;
        it.value()->follow = trackId;
    }
    it.value()->cv.notify_all();
    return true;
}

void DeviceManager::fetchEventLogDetail(int row, const QString &detailId, const QString &targetId, const QString &dir,
                                        bool summary)
{
    // Called one at a time.
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    const qint64 hostId = e.rec.id;
    if (e.rec.kind == QLatin1String("stream") || !e.primed) {
        if (summary)
            emit aiSummaryDetailLoaded(hostId, detailId, targetId, {{QStringLiteral("ok"), false}});
        else
            emit eventLogDetailLoaded(hostId, detailId, targetId, {{QStringLiteral("ok"), false}});
        return;
    }
    BaichuanControl::Params p;
    p.host = e.rec.addr;
    p.username = e.rec.username;
    p.password = e.password;
    runHostJob(row, false, p, [this, p, hostId, detailId, targetId, dir, summary](BcJobSession &bc) {
        QVariantMap out{{QStringLiteral("ok"), false}};
        if (bc.open()) {
            quint16 status = 0;
            const QVariantMap d =
                bcfeatures::parseEventLogDetail(bc.transact(759, -1, bcfeatures::buildEventLogDetail(detailId), &status));
            const QVariantList list = d.value(QStringLiteral("structInfoList")).toList();
            QVariantMap si;
            for (const QVariant &v : list)
                if (v.toMap().value(QStringLiteral("targetId")).toString() == targetId) {
                    si = v.toMap();
                    break;
                }
            if (si.isEmpty() && !list.isEmpty())
                si = list.constFirst().toMap(); // none marked: take the first
            if (status != 200)
                qCWarning(lcProto) << p.host << "event log detail status" << status;
            if (!si.isEmpty()) {
                const QString image = si.value(QStringLiteral("imageName")).toString();
                QDir().mkpath(dir);
                const QString path = dir + QLatin1Char('/') + bcfeatures::exportImageFileName(image);
                // An export failure throws before the state is set.
                if (!image.isEmpty() && downloadDeviceImage(bc, -1, image, path)) {
                    out.insert(QStringLiteral("ok"), true);
                    out.insert(QStringLiteral("targetId"), si.value(QStringLiteral("targetId")));
                    out.insert(QStringLiteral("imagePath"), path);
                    out.insert(QStringLiteral("featureTags"),
                               bcfeatures::clipInfoFeatureTags(si.value(QStringLiteral("clipInfo")).toString()));
                }
            }
            bc.close();
        }
        QMetaObject::invokeMethod(
            this,
            [this, hostId, detailId, targetId, out, summary] {
                if (summary)
                    emit aiSummaryDetailLoaded(hostId, detailId, targetId, out);
                else
                    emit eventLogDetailLoaded(hostId, detailId, targetId, out);
            },
            Qt::QueuedConnection);
    });
}

void DeviceManager::fetchEventTypes(int row)
{
    // Wire 745 for the host: the union of every item's alarmType.
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    if (e.rec.kind == QLatin1String("stream") || !e.primed) {
        emit eventTypesLoaded(row, false, {});
        return;
    }
    BaichuanControl::Params p;
    p.host = e.rec.addr;
    p.username = e.rec.username;
    p.password = e.password;
    // On the shared control session (its slot reserved for the job); with
    // none, on a session of its own (BcCarrier) as a plain read.
    const std::shared_ptr<BcHostSession> session = controlSessionFor(row);
    auto job = [this, ref = rowRef(row), p, session] {
        bool ok = false;
        QStringList types;
        BcCarrier carrier;
        carrier.session = session;
        carrier.search = false;
        if (carrier.open(p)) {
            quint16 status = 0;
            const QByteArray xml = carrier.rpc->transact(745, -1, {}, &status);
            ok = status == 200;
            if (ok)
                types = bcfeatures::parseEventTypeList(xml);
            else
                qCWarning(lcProto) << p.host << "event type list status" << status;
        }
        postToRow(ref, [this, ok, types](int row) { emit eventTypesLoaded(row, ok, types); });
    };
    if (session)
        runSharedRead(e.rec.id, session, std::move(job));
    else
        runRead(e.rec.id, std::move(job));
}

} // namespace rl
