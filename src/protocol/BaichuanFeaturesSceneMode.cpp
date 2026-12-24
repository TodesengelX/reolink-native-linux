// Scene Mode on a standalone or Home Hub camera: the scenes, the current
// scene, the device button switch and the V2 schedule.
// - 601/602 sceneModeCfg: see parseSceneMode / buildSceneModeCfg.
// - 603 scene id list: no body; reads up to 8 <id> children (a ninth fails
//   the read).
// - 604 scene by id / 847 default scene by id: body <sceneCfg
//   version="1.1"><id/></sceneCfg>.
// - 605 set scene: see buildScene.
// - 836/837 schedule V2: see parseSceneScheduleV2. The V1 schedule (688/689,
//   <sceneSchedule> 7 days x 48 half-hour scene ids) only feeds's phone-local
//   shortcut chips; it is read but its slots aren't used.

#include "BaichuanFeaturesInternal.h"

namespace rl::bcfeatures {

using namespace detail;

namespace {

const char *const kWeekNames[7] = {"sunday", "monday", "tuesday", "wednesday", "thursday", "friday", "saturday"};

// Task entry i = the <switch> of the element whose <chn> is i, else 0; one
// entry per element.
QVariantList taskWords(const Node &n, QStringView tag)
{
    QList<QPair<int, int>> items;
    for (const Node &c : n.children)
        if (c.name.compare(tag, Qt::CaseInsensitive) == 0)
            items.append({int(c.num(u"chn", -1)), int(c.num(u"switch"))});
    // Past 64 entries the read fails.
    if (items.size() > 64)
        return {QVariant()};
    QVariantList out;
    for (int i = 0; i < items.size(); ++i) {
        int v = 0;
        for (const auto &e : items)
            if (e.first == i) {
                v = e.second;
                break;
            }
        out.append(v);
    }
    return out;
}

// Into a fixed buffer, then cuts to the buffer at a UTF-8 character boundary
// (name 50, description 128 bytes with the terminator).
QString utf8Cut(const QString &s, int maxBytes)
{
    QByteArray b = s.toUtf8();
    if (b.size() <= maxBytes)
        return s;
    int n = maxBytes;
    while (n > 0 && (quint8(b.at(n)) & 0xC0) == 0x80)
        --n;
    return QString::fromUtf8(b.left(n));
}

} // namespace

QVariantMap parseSceneIdList(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"body", &n))
        return {};
    // The ids sit on the reply's one element (param).
    const Node *root = n.children.isEmpty() ? nullptr : &n.children.first();
    if (!root)
        return {};
    QVariantList ids;
    for (const Node &c : root->children)
        if (c.name.compare(u"id", Qt::CaseInsensitive) == 0) {
            if (ids.size() == 8)
                return {};
            ids.append(c.text.trimmed().toInt());
        }
    return {{QStringLiteral("sceneId"), ids}};
}

QByteArray querySceneId(int, const QVariantMap &args)
{
    return wrap("<sceneCfg version=\"1.1\">" + el("id", args.value(QStringLiteral("sceneId")).toLongLong())
                + "</sceneCfg>");
}

// Valid, sceneId, modeDelay (<delay>), iconId, iconColor, name, description,
// ipcTask, iotTask.
QVariantMap parseScene(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"sceneCfg", &n))
        return {};
    const QVariantList ipc = taskWords(n, u"ipc"), iot = taskWords(n, u"iot");
    if ((ipc.size() == 1 && !ipc.first().isValid()) || (iot.size() == 1 && !iot.first().isValid()))
        return {};
    return {{QStringLiteral("valid"), n.num(u"valid") != 0},
            {QStringLiteral("sceneId"), int(n.num(u"id"))},
            {QStringLiteral("id"), int(n.num(u"id"))},
            {QStringLiteral("modeDelay"), int(n.num(u"delay"))},
            {QStringLiteral("iconId"), int(n.num(u"iconId"))},
            {QStringLiteral("iconColor"), n.str(u"iconColor")},
            {QStringLiteral("name"), n.str(u"name")},
            {QStringLiteral("description"), n.str(u"description")},
            {QStringLiteral("ipcTask"), ipc},
            {QStringLiteral("iotTask"), iot}};
}

// 605: <sceneCfg version="1.1"> valid, id, delay, iconId, iconColor, name,
// description, then one <ipc><chn>i</chn><switch>v</switch></ipc> per ipcTask
// entry and the same <iot> per iotTask entry. Every field is written.
QByteArray buildScene(int, const QVariantMap &v)
{
    QByteArray x = "<sceneCfg version=\"1.1\">";
    x += el("valid", v.value(QStringLiteral("valid")).toBool() ? 1 : 0);
    x += el("id", v.value(QStringLiteral("sceneId")).toLongLong());
    x += el("delay", v.value(QStringLiteral("modeDelay")).toLongLong());
    x += el("iconId", v.value(QStringLiteral("iconId")).toLongLong());
    x += el("iconColor", v.value(QStringLiteral("iconColor")).toString());
    x += el("name", utf8Cut(v.value(QStringLiteral("name")).toString(), 49));
    x += el("description", utf8Cut(v.value(QStringLiteral("description")).toString(), 127));
    for (const char *tag : {"ipc", "iot"}) {
        const QVariantList words = v.value(QString::fromLatin1(tag) + QStringLiteral("Task")).toList();
        for (int i = 0; i < words.size() && i < 64; ++i)
            x += QByteArray("<") + tag + ">" + el("chn", i) + el("switch", words.at(i).toLongLong()) + "</" + tag + ">";
    }
    return wrap(x + "</sceneCfg>");
}

// 602: <sceneModeCfg version="1.1"> enable, curSceneId, then keyEnable and
// enterPrivateMode unless -1. The responder omits only -1 and sends any other
// value as Bool(v != 0); the request turns true into 1.
QByteArray buildSceneModeCfg(int, const QVariantMap &v)
{
    QByteArray x = "<sceneModeCfg version=\"1.1\">" + el("enable", v.value(QStringLiteral("enable")).toBool() ? 1 : 0)
                   + el("curSceneId", v.value(QStringLiteral("curSceneId")).toLongLong());
    for (const char *k : {"keyEnable", "enterPrivateMode"}) {
        const QVariant val = v.value(QString::fromLatin1(k));
        if (val.isValid() && val.toInt() != -1)
            x += el(k, val.toInt() != 0 ? 1 : 0);
    }
    return wrap(x + "</sceneModeCfg>");
}

// Reads the V2 schedule when range.supportSceneScheduleV2: the host
// <sceneModeCfg> bit 2.
bool sceneScheduleV2Supported(const QHash<QString, int> *a)
{
    return a && (a->value(QStringLiteral("sceneModeCfg")) & 4);
}

// 836 reply: <sceneScheduleV2> with <maxEntry>, <minInterval> and up to 48
// <entry> (index, weekMask, startMinute, endMinute, sceneId). JSON shape:
// sceneSchedule.entry[] {index, week[], startMinute, endMinute, sceneId} and
// range {maxEntry, minInterval}.
QVariantMap parseSceneScheduleV2(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"sceneScheduleV2", &n))
        return {};
    QVariantList entries;
    for (const Node &c : n.children) {
        if (c.name.compare(u"entry", Qt::CaseInsensitive) != 0)
            continue;
        // A 49th entry fails the read.
        if (entries.size() >= 48)
            return {};
        const int mask = int(c.num(u"weekMask"));
        QStringList week;
        for (int d = 0; d < 7; ++d)
            if (mask & (1 << d))
                week << QString::fromLatin1(kWeekNames[d]);
        entries.append(QVariantMap{{QStringLiteral("index"), int(c.num(u"index"))},
                                   {QStringLiteral("week"), week},
                                   {QStringLiteral("startMinute"), int(c.num(u"startMinute"))},
                                   {QStringLiteral("endMinute"), int(c.num(u"endMinute"))},
                                   {QStringLiteral("sceneId"), int(c.num(u"sceneId"))}});
    }
    // The reader zeroes its struct first and the responder always writes
    // both, so a missing tag is 0.
    const QVariantMap range{{QStringLiteral("maxEntry"), int(n.num(u"maxEntry"))},
                            {QStringLiteral("minInterval"), int(n.num(u"minInterval"))}};
    return {{QStringLiteral("entry"), entries}, {QStringLiteral("limits"), range}};
}

// 837: <sceneScheduleV2 version="1.1"> one <entry> per item: weekMask,
// startMinute, endMinute, sceneId (no index).
QByteArray buildSceneScheduleV2(int, const QVariantMap &v)
{
    QByteArray x = "<sceneScheduleV2 version=\"1.1\">";
    const QVariantList entries = v.value(QStringLiteral("entry")).toList();
    for (int i = 0; i < entries.size() && i < 48; ++i) {
        const QVariantMap e = entries.at(i).toMap();
        int mask = 0;
        for (const QVariant &d : e.value(QStringLiteral("week")).toList())
            for (int k = 0; k < 7; ++k)
                if (d.toString() == QLatin1String(kWeekNames[k]))
                    mask |= 1 << k;
        x += "<entry>" + el("weekMask", mask) + el("startMinute", e.value(QStringLiteral("startMinute")).toLongLong())
             + el("endMinute", e.value(QStringLiteral("endMinute")).toLongLong())
             + el("sceneId", e.value(QStringLiteral("sceneId")).toLongLong()) + "</entry>";
    }
    return wrap(x + "</sceneScheduleV2>");
}

QVariantMap parseSceneScheduleV1(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"sceneSchedule", &n))
        return {};
    return {{QStringLiteral("days"), int(n.children.size())}};
}

} // namespace rl::bcfeatures
