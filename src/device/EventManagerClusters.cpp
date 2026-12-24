// Cross-camera clusters on the Events page: the cluster rows' target
// description and the cluster player's playlist. The device side is
// DeviceManagerEventLog.cpp (followEventLogCluster, fetchEventLogDetail).
#include "EventManager.h"
#include "DeviceManager.h"
#include "protocol/BaichuanFeatures.h"

#include <QDateTime>
#include <QDir>
#include <QStandardPaths>

namespace rl {

// Keeps the queue to the viewable items; we keep the newest asks (as the
// covers do).
static constexpr int kMaxDetailQueue = 24;

static QString detailDir()
{
    // <cacheDirs>/eventLogDetails, deleted when the list unmounts.
    return QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/eventLogDetails");
}

static qint64 logTime(const QString &s)
{
    const QDateTime t = QDateTime::fromString(s, QStringLiteral("yyyy-MM-dd HH:mm:ss"));
    return t.isValid() ? t.toSecsSinceEpoch() : 0;
}

// A page's "clusters": the tracks it changed (finished + all their events so
// far).
void EventManager::applyClusterPage(qint64 hostId, LogHost &h, const QVariantMap &page)
{
    const QVariantMap changed = page.value(QStringLiteral("clusters")).toMap();
    for (auto it = changed.cbegin(); it != changed.cend(); ++it) {
        const QVariantMap c = it.value().toMap();
        LogHost::Cluster &mine = h.clusters[it.key()];
        mine.finished = c.value(QStringLiteral("finished")).toBool();
        mine.events = c.value(QStringLiteral("events")).toList();
    }
    if (page.value(QStringLiteral("clustersFinished")).toBool())
        for (LogHost::Cluster &c : h.clusters)
            c.finished = true; // the search finished -> every cluster
    const QString done = page.value(QStringLiteral("clusterDone")).toString();
    if (!done.isEmpty())
        emit clusterUpdated(hostId, done, clusterItems(hostId, h.clusters.value(done).events));
}

// The channel of the device with the event's uid, else the event's channel.
int EventManager::resolveChannel(qint64 hostId, const QVariantMap &ev) const
{
    const QString uid = ev.value(QStringLiteral("uid")).toString();
    if (!uid.isEmpty())
        for (const QVariant &rv : m_devices->rowsOfHost(hostId)) {
            const QVariantMap ci = m_devices->cameraInfo(rv.toInt());
            if (ci.value(QStringLiteral("uid")).toString() == uid)
                return ci.value(QStringLiteral("channel")).toInt();
        }
    return ev.value(QStringLiteral("channel")).toInt();
}

// each info = the event + channel (by uid) + offset -1, in the cluster's
// order. Ours also carries the device row, the clip's times and the camera's
// name for the player.
QVariantList EventManager::clusterItems(qint64 hostId, const QVariantList &events) const
{
    QVariantList items;
    for (const QVariant &v : events) {
        QVariantMap ev = v.toMap();
        const int channel = resolveChannel(hostId, ev);
        const int row = m_devices->rowOfHostChannel(hostId, channel);
        const qint64 start = logTime(ev.value(QStringLiteral("start")).toString());
        if (row < 0 || start <= 0)
            continue; // no such camera here: nothing to play
        ev.insert(QStringLiteral("channel"), channel);
        ev.insert(QStringLiteral("offset"), -1);
        items << QVariantMap{{QStringLiteral("row"), row},
                             {QStringLiteral("channel"), channel},
                             {QStringLiteral("event"), ev},
                             {QStringLiteral("start"), start},
                             {QStringLiteral("end"), qMax(start, logTime(ev.value(QStringLiteral("end")).toString()))},
                             {QStringLiteral("camera"), cameraName(hostId, channel)}};
    }
    return items;
}

QVariantMap EventManager::clusterPlayback(int viewRow)
{
    if (viewRow < 0 || viewRow >= m_view.size() || !m_view.at(viewRow).log)
        return {};
    const ViewItem &v = m_view.at(viewRow);
    auto it = m_logHosts.find(v.host);
    if (it == m_logHosts.end() || v.idx >= it->rows.size())
        return {};
    const LogRow &r = it->rows.at(v.idx);
    const QVariantMap ti = r.event.value(QStringLiteral("trackInfo")).toMap();
    const QString trackId = ti.value(QStringLiteral("trackId")).toString();
    if (trackId.isEmpty())
        return {};
    // isSingleTrackEvent -> [the event].
    const bool single = ti.value(QStringLiteral("isSingleTrackEvent")).toBool();
    const LogHost::Cluster c = it->clusters.value(trackId);
    bool following = !c.finished && !single;
    if (following && !m_devices->followEventLogCluster(m_devices->rowOfHost(v.host), trackId))
        following = false; // The search is closed: play what is known
    return {{QStringLiteral("hostId"), v.host},
            {QStringLiteral("trackId"), trackId},
            {QStringLiteral("following"), following},
            {QStringLiteral("items"), clusterItems(v.host, single || c.events.isEmpty()
                                                               ? QVariantList{r.event} : c.events)}};
}

// ---- the cluster rows' description ----

static QString detailKey(qint64 host, const QString &detailId, const QString &targetId)
{
    return QString::number(host) + QLatin1Char('|') + detailId + QLatin1Char('|') + targetId;
}

void EventManager::requestDetail(int viewRow)
{
    if (viewRow < 0 || viewRow >= m_view.size() || !m_view.at(viewRow).log)
        return;
    const ViewItem &v = m_view.at(viewRow);
    const auto it = m_logHosts.constFind(v.host);
    if (it == m_logHosts.constEnd() || v.idx >= it->rows.size())
        return;
    const QVariantMap &ev = it->rows.at(v.idx).event;
    // the viewable items with isClusterEvent && !isSingletonClusterEvent.
    if (!bcfeatures::isClusterEvent(ev) || bcfeatures::isSingletonClusterEvent(ev))
        return;
    const QString detailId = ev.value(QStringLiteral("detailId")).toString();
    const QString targetId = ev.value(QStringLiteral("trackInfo")).toMap().value(QStringLiteral("targetId")).toString();
    const QString key = detailKey(v.host, detailId, targetId);
    // Only a stored detail is skipped; a failed one is asked again the next
    // time its row shows.
    if (m_details.contains(key) || m_detailQueue.contains(key) || m_detailInFlight == key)
        return;
    m_detailQueue.prepend(key);
    m_detailRows.insert(key, m_devices->rowOfHost(v.host));
    while (m_detailQueue.size() > kMaxDetailQueue)
        m_detailRows.remove(m_detailQueue.takeLast());
    pumpDetails();
}

// One at a time (a queue of concurrency 1).
void EventManager::pumpDetails()
{
    if (m_detailBusy || m_detailQueue.isEmpty() || !m_active)
        return;
    const QString key = m_detailQueue.takeFirst();
    const int row = m_detailRows.take(key);
    const QStringList parts = key.split(QLatin1Char('|'));
    if (row < 0 || parts.size() != 3) {
        pumpDetails();
        return;
    }
    m_detailBusy = true;
    m_detailInFlight = key;
    m_devices->fetchEventLogDetail(row, parts.at(1), parts.at(2), detailDir());
}

void EventManager::onDetailLoaded(qint64 hostId, const QString &detailId, const QString &targetId,
                                  const QVariantMap &d)
{
    m_detailBusy = false;
    m_detailInFlight.clear();
    // The row asks again when it shows again. A success is stored under
    // trackInfo.targetId || the used structInfo's targetId, and the row reads
    // it under trackInfo.targetId ?? '': a row without a targetId keeps
    // loading.
    if (d.value(QStringLiteral("ok")).toBool()) {
        const QString storedTarget = targetId.isEmpty() ? d.value(QStringLiteral("targetId")).toString() : targetId;
        Detail &det = m_details[detailKey(hostId, detailId, storedTarget)];
        det.loaded = true;
        det.imagePath = d.value(QStringLiteral("imagePath")).toString();
        det.tags.clear();
        for (const QVariant &t : d.value(QStringLiteral("featureTags")).toList())
            if (const QString s = featureTagText(t.toMap()); !s.isEmpty())
                det.tags << s;
        for (int i = 0; i < m_view.size(); ++i) {
            const ViewItem &v = m_view.at(i);
            if (!v.log || v.host != hostId)
                continue;
            const LogRow &r = m_logHosts.value(v.host).rows.value(v.idx);
            if (r.event.value(QStringLiteral("detailId")).toString() == detailId
                && r.event.value(QStringLiteral("trackInfo")).toMap().value(QStringLiteral("targetId")).toString()
                       == storedTarget)
                emit dataChanged(index(i), index(i), {DetailImageRole, DetailTagsRole, DetailLoadedRole});
        }
    }
    pumpDetails();
}

void EventManager::clearDetails()
{
    m_detailQueue.clear();
    m_detailRows.clear();
    m_details.clear();
    QDir(detailDir()).removeRecursively();
}

// A value outside a map shows as it is.
QString EventManager::featureTagText(const QVariantMap &tag)
{
    const auto pick = [](const QString &v, const QHash<QString, QString> &map) {
        return map.value(v, v);
    };
    const QString type = tag.value(QStringLiteral("type")).toString();
    if (type == QLatin1String("age"))
        return pick(tag.value(QStringLiteral("age")).toString(),
                    {{QStringLiteral("teenager"), tr("child")},
                     {QStringLiteral("middleAged"), tr("adult")},
                     {QStringLiteral("senior"), tr("senior")}});
    if (type == QLatin1String("hair"))
        return pick(tag.value(QStringLiteral("hair")).toString(),
                    {{QStringLiteral("hairShort"), tr("short-hair")}, {QStringLiteral("hairLong"), tr("long-hair")}});
    if (type == QLatin1String("accessory"))
        return pick(tag.value(QStringLiteral("accessoryType")).toString(),
                    {{QStringLiteral("hat"), tr("hat")},
                     {QStringLiteral("glasses"), tr("glasses")},
                     {QStringLiteral("handbag"), tr("handbag")},
                     {QStringLiteral("onBodyBag"), tr("strapped bag")}});
    if (type != QLatin1String("cloth"))
        return {};
    // The combo text when both are known values, else the two texts run
    // together (one of them empty).
    const QString color = tag.value(QStringLiteral("color")).toString();
    const QString sleeve = tag.value(QStringLiteral("sleeve")).toString();
    const QHash<QString, QString> colors{
        {QStringLiteral("black"), tr("black")},   {QStringLiteral("blue"), tr("blue")},
        {QStringLiteral("brown"), tr("brown")},   {QStringLiteral("green"), tr("green")},
        {QStringLiteral("grey"), tr("gray")},     {QStringLiteral("orange"), tr("orange")},
        {QStringLiteral("pink"), tr("pink")},     {QStringLiteral("purple"), tr("purple")},
        {QStringLiteral("red"), tr("red")},       {QStringLiteral("white"), tr("white")},
        {QStringLiteral("yellow"), tr("yellow")}};
    const QHash<QString, QString> sleeves{{QStringLiteral("sleeveShort"), tr("short-sleeve")},
                                          {QStringLiteral("sleeveLong"), tr("long-sleeve")}};
    const QString c = color.isEmpty() ? QString() : pick(color, colors);
    const QString s = sleeve.isEmpty() ? QString() : pick(sleeve, sleeves);
    if (color.isEmpty() || sleeve.isEmpty() || !colors.contains(color) || !sleeves.contains(sleeve))
        return c + s;
    // "<color> short-sleeve" / "<color> long-sleeve".
    return sleeve == QLatin1String("sleeveShort") ? tr("%1 short-sleeve").arg(colors.value(color))
                                                  : tr("%1 long-sleeve").arg(colors.value(color));
}

} // namespace rl
