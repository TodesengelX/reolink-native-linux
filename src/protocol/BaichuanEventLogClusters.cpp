// Cross-camera event clusters.
// A device with Cross-Camera Events on (wire 795 <enable>, gate
// <replayVersion> bit 14, BaichuanFeaturesLens.cpp) is searched with
// <mode>4</mode> (BaichuanFeaturesEventLog.cpp). Each event of a track then
// carries <trackList><item><trackId/><targetId/><startFlag/>..; the events of
// a search are filed under their trackId, one row per cluster. The search
// finished -> every cluster finished. With onlySearchCluster the
// list pulls pages until it holds 20 rows or the search finishes, leaving out
// rows whose trackInfo.isSingleTrackEvent (DeviceManagerEventLog.cpp).
#include "BaichuanFeatures.h"
#include "BaichuanFeaturesInternal.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

namespace rl::bcfeatures {
using namespace detail;

// For each event with a trackList, for each track item: a new trackId opens
// {finished: startFlag, events: []}, a known one takes finished = startFlag;
// a copy of the event with trackInfo {trackId, targetId, isSingleTrackEvent:
// some item of this trackId has startFlag} joins it. The copy is listed when
// the track is new and either not started here, or started here and no copy
// of this event was listed yet for a started track. Events without a
// trackList are listed as they are.
QVariantList EventLogClusters::merge(const QVariantList &events)
{
    QVariantList out;
    for (const QVariant &v : events) {
        const QVariantMap ev = v.toMap();
        const QVariantList tracks = ev.value(QStringLiteral("trackList")).toList();
        if (tracks.isEmpty()) {
            out << ev;
            continue;
        }
        bool listedStart = false;
        for (const QVariant &tv : tracks) {
            const QVariantMap t = tv.toMap();
            const QString id = t.value(QStringLiteral("trackId")).toString();
            const bool started = t.value(QStringLiteral("startFlag")).toBool();
            const bool fresh = !byTrack.contains(id);
            Cluster &c = byTrack[id];
            c.finished = started;
            bool single = false;
            for (const QVariant &ov : tracks) {
                const QVariantMap o = ov.toMap();
                if (o.value(QStringLiteral("trackId")).toString() == id && o.value(QStringLiteral("startFlag")).toBool())
                    single = true;
            }
            QVariantMap copy = ev;
            copy.insert(QStringLiteral("trackInfo"),
                        QVariantMap{{QStringLiteral("trackId"), id},
                                    {QStringLiteral("targetId"), t.value(QStringLiteral("targetId"))},
                                    {QStringLiteral("isSingleTrackEvent"), single}});
            c.events << copy;
            if (fresh && started && !listedStart) {
                listedStart = true;
                out << copy;
            } else if (fresh && !started) {
                out << copy;
            }
        }
    }
    return out;
}

void EventLogClusters::finishAll()
{
    for (Cluster &c : byTrack)
        c.finished = true;
}

// isClusterEvent: a non-empty trackList.
bool isClusterEvent(const QVariantMap &event)
{
    return !event.value(QStringLiteral("trackList")).toList().isEmpty();
}

bool isSingletonClusterEvent(const QVariantMap &event)
{
    const QVariantList tracks = event.value(QStringLiteral("trackList")).toList();
    if (tracks.isEmpty())
        return false;
    for (const QVariant &t : tracks)
        if (!t.toMap().value(QStringLiteral("startFlag")).toBool())
            return false;
    return true;
}

// False without both events or with maxClusterSpan <= 0, else |start(first) -
// start(last)| / 1000 > maxClusterSpan (local times).
bool clusterSpanExceeded(const QString &firstStart, const QString &lastStart, qint64 maxSpan)
{
    if (maxSpan <= 0 || firstStart.isEmpty() || lastStart.isEmpty())
        return false;
    const QString fmt = QStringLiteral("yyyy-MM-dd HH:mm:ss");
    const QDateTime a = QDateTime::fromString(firstStart, fmt), b = QDateTime::fromString(lastStart, fmt);
    if (!a.isValid() || !b.isValid())
        return false;
    return qAbs(a.secsTo(b)) > maxSpan;
}

QByteArray buildEventLogDetail(const QString &detailId)
{
    return wrap("<EventLogDetail version=\"1.1\">" + el("detailId", detailId.left(32)) + "</EventLogDetail>");
}

// detailId (32), eventLogDesc, samples, structInfoList <structInfo> (max)
// 16 {targetId (32), clipInfo (511), imageName (128)}. clipInfo stays the
// base64 text.
QVariantMap parseEventLogDetail(const QByteArray &xml)
{
    Node body;
    if (!parseTree(xml, u"body", &body))
        return {};
    const Node *n = &body;
    if (!n->child(u"structInfoList") && !n->child(u"detailId"))
        for (const Node &c : body.children)
            if (c.child(u"structInfoList") || c.child(u"detailId")) {
                n = &c;
                break;
            }
    QVariantList list;
    if (const Node *l = n->child(u"structInfoList"))
        for (const Node &si : l->children) {
            if (si.name.compare(u"structInfo", Qt::CaseInsensitive) != 0)
                continue;
            if (list.size() >= 16)
                break;
            list << QVariantMap{{QStringLiteral("targetId"), si.str(u"targetId").left(32)},
                                {QStringLiteral("clipInfo"), si.str(u"clipInfo").left(511)},
                                {QStringLiteral("imageName"), si.str(u"imageName").left(128)}};
        }
    return {{QStringLiteral("detailId"), n->str(u"detailId").left(32)},
            {QStringLiteral("descStr"), n->str(u"eventLogDesc").left(4096)},
            {QStringLiteral("structInfoList"), list}};
}

// a string clipInfo is JSON.parse (an error leaves no tags); Only
// clipInfo.person counts, in this order: age, hair, cloth {color, sleeve}
// when either is set, accessories.type. Age teenager / middleAged / senior;
// hair hairShort / hairLong; colour black blue brown green grey orange pink
// purple red white yellow; sleeve sleeveShort / sleeveLong; accessory hat /
// glasses / handbag / onBodyBag.
QVariantList clipInfoFeatureTags(const QString &clipInfo)
{
    QVariantList tags;
    const QByteArray raw = QByteArray::fromBase64(clipInfo.trimmed().toLatin1());
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(raw, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject())
        return tags;
    const QJsonObject person = doc.object().value(QStringLiteral("person")).toObject();
    if (person.isEmpty())
        return tags;
    const auto text = [](const QJsonValue &v) { return v.isString() ? v.toString() : QString(); };
    if (const QString age = text(person.value(QStringLiteral("age"))); !age.isEmpty())
        tags << QVariantMap{{QStringLiteral("type"), QStringLiteral("age")}, {QStringLiteral("age"), age}};
    if (const QString hair = text(person.value(QStringLiteral("hair"))); !hair.isEmpty())
        tags << QVariantMap{{QStringLiteral("type"), QStringLiteral("hair")}, {QStringLiteral("hair"), hair}};
    const QJsonObject cloth = person.value(QStringLiteral("cloth")).toObject();
    const QString color = text(cloth.value(QStringLiteral("color"))), sleeve = text(cloth.value(QStringLiteral("sleeve")));
    if (!color.isEmpty() || !sleeve.isEmpty())
        tags << QVariantMap{{QStringLiteral("type"), QStringLiteral("cloth")},
                            {QStringLiteral("color"), color},
                            {QStringLiteral("sleeve"), sleeve}};
    if (const QString acc = text(person.value(QStringLiteral("accessories")).toObject().value(QStringLiteral("type")));
        !acc.isEmpty())
        tags << QVariantMap{{QStringLiteral("type"), QStringLiteral("accessory")},
                            {QStringLiteral("accessoryType"), acc}};
    return tags;
}

// The last part of a / or \ separated path, else the whole name.
QString exportImageFileName(const QString &imageName)
{
    const QStringList parts = imageName.split(QRegularExpression(QStringLiteral("[\\\\/]")), Qt::SkipEmptyParts);
    return parts.isEmpty() ? imageName : parts.constLast();
}

} // namespace rl::bcfeatures
