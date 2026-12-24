#include "BaichuanFeaturesInternal.h"

// The doorbell's Chime page: the Reolink Chime (wireless), the existing wired
// chime (chime type, the ring setting / verify guide) and the old doorbell's
// chime tips.
// Lambda writes <dingdongCtrl version="1.1"><opt> from the table (JSON ctrl
// index: exit, enter, reset, machineStateGet, machineStateSet, enterOneWay,
// exitOneWay, oneWaySucc); only machineStateSet adds <type> (machine,
// negativeWave, positiveWave), <bopen>, <bsave>1</bsave>, <time>. The reply:
// opt, type, bopen, bsave, time, result, id, typeRange <item>s matched
// against unknow / adptNotAC / none / machine / negativeWave / positiveWave /
// unsupportDetect (the JSON checkResultType names).
// Channel, maxPairNumber, pairedList / scanList of <dingdongDeviceInfo>
// (name, netState, deviceType "machine" -> 2 / "BatteryDB" -> 1, type
// "oneWay" -> 1 / "twoWay" -> 2).
// getParam, setParam (<id>, <volLevel>, <ledState>, <name>), ringWithMusic
// (<id>, <musicId>), addDevice / delDevice. The getParam reply: id, volLevel,
// volMin, volMax, ledState, name; ledState 0 = "off".
// <dingdongCfg version="1.1"> per paired chime a <deviceCfg><id/> with
// <alarminCfg><valid/><musicId/> <type/></alarminCfg> per alarm type (0x1a8
// per chime); the reply also has <version> and the chime's <type> oneWay /
// twoWay. The JSON names keep the wire's type strings (md, people, visitor
// ...).
// The query has <id>; the write <id>, <time>, <type>; the reply id, time,
// type, startTime, remainTime. JSON: enable = type != 0, duration = time;
// range.duration 1800 / 3600 / 7200 / 21600 / 43200.
// - 598 upgrade state: parseDingDongUpgradeState (BaichuanFeaturesExpansion).

namespace rl::bcfeatures {
using namespace detail;

namespace {
const char *const kCtrlOpts[] = {"exit", "enter", "reset", "machineStateGet",
                                 "machineStateSet", "enterOneWay", "exitOneWay", "oneWaySucc"};
const char *const kCtrlJson[] = {"exitPairingMode",         "enterPairingMode",       "reset",
                                 "getMachineDingDongState", "setMachineDingDongState", "enterOneWayPairingMode",
                                 "exitOneWayPairingMode",   "oneWaySucc"};
const char *const kSetTypes[] = {"none", "machine", "negativeWave", "positiveWave"};
const char *const kGetTypes[] = {"unknow", "adptNotAC", "none", "machine", "negativeWave", "positiveWave",
                                 "unsupportDetect"};

const Node *findAny(const Node &n, QStringView name)
{
    for (const Node &c : n.children) {
        if (c.name.compare(name, Qt::CaseInsensitive) == 0)
            return &c;
        if (const Node *d = findAny(c, name))
            return d;
    }
    return nullptr;
}

// These strings match case-insensitively.
QString getTypeName(const QString &s)
{
    for (const char *t : kGetTypes)
        if (s.compare(QLatin1String(t), Qt::CaseInsensitive) == 0)
            return QString::fromLatin1(t);
    return QStringLiteral("unknow");
}

QVariantMap chimeInfo(const Node &d)
{
    const QString dt = d.str(u"deviceType"), t = d.str(u"type");
    // Strcasestr on both strings.
    const QString deviceType = dt.contains(u"chine", Qt::CaseInsensitive)       ? QStringLiteral("machine")
                               : dt.contains(u"BatteryDB", Qt::CaseInsensitive) ? QStringLiteral("doorbellBat")
                                                                                : QString();
    const QString type = t.contains(u"oneWay", Qt::CaseInsensitive)   ? QStringLiteral("oneWay")
                         : t.contains(u"twoWay", Qt::CaseInsensitive) ? QStringLiteral("twoWay")
                                                                      : QString();
    return {{QStringLiteral("id"), d.num(u"id")},
            {QStringLiteral("name"), d.str(u"name")},
            {QStringLiteral("netState"), d.num(u"netState")},
            {QStringLiteral("deviceType"), deviceType},
            {QStringLiteral("type"), type}};
}

QVariantList chimeGroup(const Node &b, QStringView group)
{
    QVariantList out;
    const Node *g = findAny(b, group);
    if (!g)
        return out;
    for (const Node &d : g->children)
        if (d.name.compare(u"dingdongDeviceInfo", Qt::CaseInsensitive) == 0)
            out.append(chimeInfo(d));
    return out;
}
} // namespace

QVariantMap parseChimeList(const QByteArray &xml)
{
    Node b;
    if (!parseTree(xml, u"body", &b))
        return {};
    const Node *m = findAny(b, u"maxPairNumber");
    // When the reply has none.
    return {{QStringLiteral("maxPairedNum"), m ? m->text.trimmed().toInt() : 5},
            {QStringLiteral("dingDong"), chimeGroup(b, u"pairedList")},
            {QStringLiteral("scanned"), chimeGroup(b, u"scanList")}};
}

QVariantMap parseChimeOption(const QByteArray &xml)
{
    Node b;
    if (!parseTree(xml, u"body", &b))
        return {};
    const Node *o = findAny(b, u"dingdongDeviceOpt");
    if (!o)
        o = &b;
    if (!o->child(u"id") && !o->child(u"volLevel"))
        return {};
    return {{QStringLiteral("id"), o->num(u"id")},
            {QStringLiteral("volume"), o->num(u"volLevel")},
            {QStringLiteral("volumeMin"), o->num(u"volMin")},
            {QStringLiteral("volumeMax"), o->num(u"volMax")},
            {QStringLiteral("ledState"), o->num(u"ledState") == 0 ? QStringLiteral("off") : QStringLiteral("on")},
            {QStringLiteral("name"), o->str(u"name")}};
}

QByteArray buildChimeOptionQuery(qint64 id)
{
    return wrap("<dingdongDeviceOpt version=\"1.1\">" + el("id", id) + el("opt", QStringLiteral("getParam"))
                + "</dingdongDeviceOpt>");
}

QByteArray buildChimeOption(qint64 id, int volume, bool ledOn, const QString &name)
{
    return wrap("<dingdongDeviceOpt version=\"1.1\">" + el("opt", QStringLiteral("setParam")) + el("id", id)
                + el("volLevel", qint64(volume)) + el("ledState", qint64(ledOn ? 1 : 0)) + el("name", name)
                + "</dingdongDeviceOpt>");
}

QByteArray buildChimeRing(qint64 id, int musicId)
{
    return wrap("<dingdongDeviceOpt version=\"1.1\">" + el("opt", QStringLiteral("ringWithMusic")) + el("id", id)
                + el("musicId", qint64(musicId)) + "</dingdongDeviceOpt>");
}

QByteArray buildChimePair(bool pair, qint64 id)
{
    return wrap("<dingdongDeviceOpt version=\"1.1\">"
                + el("opt", pair ? QStringLiteral("addDevice") : QStringLiteral("delDevice")) + el("id", id)
                + "</dingdongDeviceOpt>");
}

QVariantMap parseChimeCfg(const QByteArray &xml)
{
    Node b;
    if (!parseTree(xml, u"body", &b))
        return {};
    const Node *root = findAny(b, u"dingdongCfg");
    if (!root)
        return {};
    QVariantList paired;
    for (const Node &d : root->children) {
        if (d.name.compare(u"deviceCfg", Qt::CaseInsensitive) != 0)
            continue;
        QVariantList alarm;
        for (const Node &a : d.children)
            if (a.name.compare(u"alarminCfg", Qt::CaseInsensitive) == 0)
                alarm.append(QVariantMap{{QStringLiteral("type"), a.str(u"type")},
                                         {QStringLiteral("enable"), a.num(u"valid") != 0},
                                         {QStringLiteral("musicId"), a.num(u"musicId")}});
        const QString t = d.str(u"type");
        paired.append(QVariantMap{
            {QStringLiteral("id"), d.num(u"id")},
            {QStringLiteral("type"), t.contains(u"oneWay", Qt::CaseInsensitive)   ? QStringLiteral("oneWay")
                                     : t.contains(u"twoWay", Qt::CaseInsensitive) ? QStringLiteral("twoWay")
                                                                                  : QString()},
            {QStringLiteral("version"), d.str(u"version")},
            {QStringLiteral("alarm"), alarm}});
    }
    return {{QStringLiteral("paired"), paired}};
}

QByteArray buildChimeCfg(const QVariantList &paired)
{
    QByteArray x = "<dingdongCfg version=\"1.1\">";
    for (const QVariant &pv : paired) {
        const QVariantMap p = pv.toMap();
        x += "<deviceCfg>" + el("id", p.value(QStringLiteral("id")).toLongLong());
        for (const QVariant &av : p.value(QStringLiteral("alarm")).toList()) {
            const QVariantMap a = av.toMap();
            x += "<alarminCfg>" + el("valid", qint64(a.value(QStringLiteral("enable")).toBool() ? 1 : 0))
                 + el("musicId", a.value(QStringLiteral("musicId")).toLongLong())
                 + el("type", a.value(QStringLiteral("type")).toString()) + "</alarminCfg>";
        }
        x += "</deviceCfg>";
    }
    return wrap(x + "</dingdongCfg>");
}

QByteArray buildChimeCtrl(const QString &ctrl, const QString &type, bool open, int time)
{
    int idx = -1;
    for (int i = 0; i < int(std::size(kCtrlJson)); ++i)
        if (ctrl == QLatin1String(kCtrlJson[i]))
            idx = i;
    if (idx < 0)
        return {};
    QByteArray x = "<dingdongCtrl version=\"1.1\">" + el("opt", QString::fromLatin1(kCtrlOpts[idx]));
    if (idx == 4) {
        QString t;
        for (const char *s : kSetTypes)
            if (type == QLatin1String(s))
                t = type;
        x += el("type", t) + el("bopen", qint64(open ? 1 : 0)) + el("bsave", qint64(1)) + el("time", qint64(time));
    }
    return wrap(x + "</dingdongCtrl>");
}

QVariantMap parseChimeCtrl(const QByteArray &xml)
{
    Node b;
    if (!parseTree(xml, u"body", &b))
        return {};
    const Node *c = findAny(b, u"dingdongCtrl");
    if (!c)
        c = &b;
    QStringList range;
    if (const Node *tr = c->child(u"typeRange"))
        for (const Node &i : tr->children)
            if (i.name.compare(u"item", Qt::CaseInsensitive) == 0)
                range.append(getTypeName(i.text.trimmed()));
    QString type;
    for (const char *s : kSetTypes)
        if (c->str(u"type").compare(QLatin1String(s), Qt::CaseInsensitive) == 0)
            type = QString::fromLatin1(s);
    return {{QStringLiteral("type"), type},
            {QStringLiteral("open"), c->num(u"bopen") != 0},
            {QStringLiteral("time"), c->num(u"time")},
            {QStringLiteral("checkResultType"), getTypeName(c->str(u"result"))},
            {QStringLiteral("id"), c->num(u"id")},
            {QStringLiteral("typeRange"), range}};
}

QByteArray buildChimeSilentQuery(qint64 id)
{
    return wrap("<dingdongSilentMode version=\"1.1\">" + el("id", id) + "</dingdongSilentMode>");
}

QByteArray buildChimeSilent(qint64 id, bool enable, int duration)
{
    return wrap("<dingdongSilentMode version=\"1.1\">" + el("id", id) + el("time", qint64(duration))
                + el("type", qint64(enable ? 1 : 0)) + "</dingdongSilentMode>");
}

QVariantMap parseChimeSilent(const QByteArray &xml)
{
    Node b;
    if (!parseTree(xml, u"body", &b))
        return {};
    const Node *s = findAny(b, u"dingdongSilentMode");
    if (!s)
        return {};
    return {{QStringLiteral("id"), s->num(u"id")},
            {QStringLiteral("enable"), s->num(u"type") != 0},
            {QStringLiteral("duration"), s->num(u"time")},
            {QStringLiteral("startTime"), s->num(u"startTime")},
            {QStringLiteral("remainTime"), s->num(u"remainTime")}};
}

QVariantList chimeSilentDurations()
{
    return {1800, 3600, 7200, 21600, 43200};
}

// A doorbell's Chime page and which entries it shows. The Home Hub ring entry
// (hub cameras) is the QML's (page.hostIsHub); smart integration is the
// cloud's.
QVariantMap chimeGatesRange(const QHash<QString, int> *a)
{
    if (!a)
        return {};
    const quint32 v = quint32(leaf(a, QStringLiteral("doorbellVersion")));
    const bool doorbell = isDoorbellDevice(a);
    const bool twoWay = v & 1u, oneWay = (v >> 5) & 1u;
    return {{QStringLiteral("doorbell"), doorbell},
            {QStringLiteral("twoWay"), twoWay},
            {QStringLiteral("oneWay"), oneWay},
            {QStringLiteral("reolinkChime"), doorbell && (twoWay || oneWay)},
            {QStringLiteral("wiredChime"), doorbell && ((v >> 1) & 1u)},
            {QStringLiteral("update"), bool((v >> 2) & 1u)},
            {QStringLiteral("silentMode"), bool((v >> 4) & 1u)}};
}

} // namespace rl::bcfeatures
