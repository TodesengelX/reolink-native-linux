#include "BaichuanFeaturesInternal.h"

#include <QVariantList>

#include <iterator>

// Expansion devices: a standalone battery camera's DK1 dongle kit, a sub-1
// GHz dongle with a humidity / temperature sensor, and the RLA-BP1 battery
// packs paired to it. sub-screens-8921.
// <Device> items of <type> (int, 1 doorbell, 2 doorbellBat, 3 homehub, 4
// dongle, 5 batteryPack), <name>, <id>, <netState> (int, 1 offline, 2
// online).
// <DongleLargeBatteryInfo version="1.1"><deviceId/>[<deviceType/>] [<name/>]:
// deviceType (int) only when it is 4 or 5, name on the SET only. Reply
// version, boardType, name, modelName, deviceId, deviceType.
// <DongleLargeBatteryStatus version="1.1"><deviceId/>, the SET adding
// <bpLight>on|off</bpLight>. Reply: voltage, current, fcc, rc, cycle, soc,
// ntc, gTs5, cTs1-4, lowPowerState, cTempState (int, lowChargeForbid,
// lowDischargeForbid, highDischargeForbid, sensorAbnormal), chargeStatus
// (none | charging | chargeComplete), adapterStatus (none | adapter |
// solarPanel | ACAdapter | DCAdapter; JSON says solarPanels), bpLight ("on"
// -> 1, else 0, absent -> -1).
// <dongleSub1gCtrl version="1.1"> <opt>exit|enter|reset</opt>.
// <dongleSub1gDevOpt version="1.1"> <opt>addDevice|delDevice</opt><id/>.
// <timeOut>, <maxPairNumber>, and the <dev> items of <pairedList> and
// <scanList> in one list (name, netState, type, type 5 when absent).
// Temperature, humidity (floats), sub1gFreq (int, shown as it is).
// <dingdongUpgradeStat> items of id, stat, modelName, name, type (type
// containing batteryPack or dongle, else a chime).

namespace rl::bcfeatures {
using namespace detail;

namespace {
const char *const kPeripheralTypes[] = {"dingdong", "doorbell", "doorbellBat", "homehub", "dongle", "batteryPack"};
const char *const kNetStates[] = {"unpaired", "offline", "online"};
const char *const kTempStates[] = {"normal", "lowChargeForbid", "highChargeForbid",
                                   "lowDischargeForbid", "highDischargeForbid", "sensorAbnormal"};

QString tableName(const char *const *table, int count, qint64 v, const char *def = "")
{
    return v >= 0 && v < count ? QString::fromLatin1(table[v]) : QString::fromLatin1(def);
}

void collect(const Node &n, QStringView name, QList<const Node *> &out)
{
    for (const Node &c : n.children) {
        if (c.name.compare(name, Qt::CaseInsensitive) == 0)
            out.append(&c);
        else
            collect(c, name, out);
    }
}

// The first element anywhere under the body with this name.
const Node *find(const Node &n, QStringView name)
{
    for (const Node &c : n.children) {
        if (c.name.compare(name, Qt::CaseInsensitive) == 0)
            return &c;
        if (const Node *d = find(c, name))
            return d;
    }
    return nullptr;
}

bool body(const QByteArray &xml, Node *out)
{
    return parseTree(xml, u"body", out);
}
} // namespace

int peripheralTypeCode(const QString &type)
{
    for (int i = 0; i < int(std::size(kPeripheralTypes)); ++i)
        if (type == QLatin1String(kPeripheralTypes[i]))
            return i;
    return -1;
}

QVariantList parsePeripheralList(const QByteArray &xml)
{
    Node b;
    QVariantList out;
    if (!body(xml, &b))
        return out;
    QList<const Node *> items;
    collect(b, u"Device", items);
    for (const Node *d : items)
        out.append(QVariantMap{
            {QStringLiteral("deviceId"), d->num(u"id")},
            {QStringLiteral("deviceName"), d->str(u"name")},
            {QStringLiteral("deviceType"), tableName(kPeripheralTypes, 6, d->num(u"type", -1))},
            {QStringLiteral("netState"), tableName(kNetStates, 3, d->num(u"netState", -1), "unpaired")}});
    return out;
}

QVariantMap parseDongleList(const QByteArray &xml)
{
    Node b;
    if (!body(xml, &b))
        return {};
    QVariantList list;
    for (const char *group : {"pairedList", "scanList"}) {
        const Node *g = find(b, QString::fromLatin1(group));
        if (!g)
            continue;
        for (const Node &d : g->children) {
            if (d.name.compare(u"dev", Qt::CaseInsensitive) != 0)
                continue;
            list.append(QVariantMap{
                {QStringLiteral("id"), d.num(u"id")},
                {QStringLiteral("name"), d.str(u"name")},
                {QStringLiteral("netState"), tableName(kNetStates, 3, d.num(u"netState", -1), "unpaired")},
                {QStringLiteral("deviceType"), tableName(kPeripheralTypes, 6, d.num(u"type", 5))}});
        }
    }
    const Node *t = find(b, u"timeOut");
    const Node *m = find(b, u"maxPairNumber");
    // maxPairNumber 10 when the reply has none.
    return {{QStringLiteral("timeout"), t ? t->text.trimmed().toLongLong() : 0},
            {QStringLiteral("maxPairNumber"), m ? m->text.trimmed().toInt() : 10},
            {QStringLiteral("dongleList"), list}};
}

QVariantMap parseDongleSensorInfo(const QByteArray &xml)
{
    Node b;
    if (!body(xml, &b))
        return {};
    auto val = [&b](QStringView tag) -> const Node * { return find(b, tag); };
    const Node *t = val(u"temperature"), *h = val(u"humidity"), *f = val(u"sub1gFreq");
    if (!t && !h && !f)
        return {};
    return {{QStringLiteral("temperature"), t ? t->text.trimmed().toDouble() : 0.0},
            {QStringLiteral("humidity"), h ? h->text.trimmed().toDouble() : 0.0},
            {QStringLiteral("sub1gFreq"), f ? f->text.trimmed().toInt() : 0}};
}

QVariantMap parseLargeBatteryInfo(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"DongleLargeBatteryInfo", &n))
        return {};
    return {{QStringLiteral("deviceId"), n.num(u"deviceId")},
            {QStringLiteral("deviceName"), n.str(u"name")},
            {QStringLiteral("modelName"), n.str(u"modelName")},
            {QStringLiteral("boardType"), n.str(u"boardType")},
            {QStringLiteral("version"), n.str(u"version")},
            {QStringLiteral("deviceType"), tableName(kPeripheralTypes, 6, n.num(u"deviceType", -1))}};
}

QVariantMap parseLargeBatteryStatus(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"DongleLargeBatteryStatus", &n))
        return {};
    QVariantMap m{{QStringLiteral("deviceId"), n.num(u"deviceId")}};
    for (const char *k : {"voltage", "current", "fcc", "rc", "cycle", "soc", "ntc", "lowPowerState"})
        m.insert(QString::fromLatin1(k), n.num(QString::fromLatin1(k)));
    // The JSON names.
    m.insert(QStringLiteral("gts5"), n.num(u"gTs5"));
    for (int i = 1; i <= 4; ++i)
        m.insert(QStringLiteral("cts%1").arg(i), n.num(QStringLiteral("cTs%1").arg(i)));
    m.insert(QStringLiteral("temperature"), tableName(kTempStates, 6, n.num(u"cTempState", 0), "normal"));
    const QString cs = n.str(u"chargeStatus");
    m.insert(QStringLiteral("chargingStatus"),
             cs.compare(u"charging", Qt::CaseInsensitive) == 0         ? QStringLiteral("charging")
             : cs.compare(u"chargeComplete", Qt::CaseInsensitive) == 0 ? QStringLiteral("chargeComplete")
                                                                       : QStringLiteral("none"));
    const QString as = n.str(u"adapterStatus");
    QString adapter = QStringLiteral("none");
    for (const char *a : {"adapter", "solarPanel", "ACAdapter", "DCAdapter"})
        if (as.compare(QLatin1String(a), Qt::CaseInsensitive) == 0)
            adapter = QString::fromLatin1(a);
    if (adapter == QLatin1String("solarPanel"))
        adapter = QStringLiteral("solarPanels");
    m.insert(QStringLiteral("adapterStatus"), adapter);
    const Node *bp = n.child(u"bpLight");
    m.insert(QStringLiteral("supportBpLightStat"), bp != nullptr);
    m.insert(QStringLiteral("bpLightStat"), bp && bp->text.trimmed().compare(u"on", Qt::CaseInsensitive) == 0);
    return m;
}

QVariantList parseDingDongUpgradeState(const QByteArray &xml)
{
    Node b;
    QVariantList out;
    if (!body(xml, &b))
        return out;
    const Node *root = find(b, u"dingdongUpgradeStat");
    if (!root)
        return out;
    for (const Node &c : root->children) {
        if (!c.child(u"stat") && !c.child(u"id"))
            continue;
        const QString stat = c.str(u"stat"), type = c.str(u"type");
        QString state = QStringLiteral("unknow");
        for (const char *s : {"noneed", "upgrading", "success", "fail"})
            if (stat.contains(QLatin1String(s), Qt::CaseInsensitive))
                state = QString::fromLatin1(s);
        const QString dt = type.contains(u"batteryPack", Qt::CaseInsensitive) ? QStringLiteral("batteryPack")
                           : type.contains(u"dongle", Qt::CaseInsensitive)    ? QStringLiteral("dongle")
                                                                              : QStringLiteral("dingdong");
        out.append(QVariantMap{{QStringLiteral("id"), c.num(u"id")},
                               {QStringLiteral("state"), state},
                               {QStringLiteral("modelName"), c.str(u"modelName")},
                               {QStringLiteral("deviceName"), c.str(u"name")},
                               {QStringLiteral("deviceType"), dt}});
    }
    return out;
}

QByteArray buildLargeBatteryQuery(qint64 deviceId, const QString &deviceType)
{
    QByteArray x = "<DongleLargeBatteryInfo version=\"1.1\">" + el("deviceId", deviceId);
    const int t = peripheralTypeCode(deviceType);
    if (t == 4 || t == 5)
        x += el("deviceType", qint64(t));
    return wrap(x + "</DongleLargeBatteryInfo>");
}

QByteArray buildLargeBatteryInfo(qint64 deviceId, const QString &deviceType, const QString &name)
{
    QByteArray x = "<DongleLargeBatteryInfo version=\"1.1\">" + el("deviceId", deviceId);
    const int t = peripheralTypeCode(deviceType);
    if (t == 4 || t == 5)
        x += el("deviceType", qint64(t));
    return wrap(x + el("name", name) + "</DongleLargeBatteryInfo>");
}

QByteArray buildLargeBatteryStatusQuery(qint64 deviceId)
{
    return wrap("<DongleLargeBatteryStatus version=\"1.1\">" + el("deviceId", deviceId)
                + "</DongleLargeBatteryStatus>");
}

QByteArray buildBpLight(qint64 deviceId, bool on)
{
    return wrap("<DongleLargeBatteryStatus version=\"1.1\">" + el("deviceId", deviceId)
                + el("bpLight", on ? QStringLiteral("on") : QStringLiteral("off"))
                + "</DongleLargeBatteryStatus>");
}

QByteArray buildSub1gCtrl(const QString &ctrl)
{
    // JSON ctrl names -> the wire's opt table.
    const QString opt = ctrl == QLatin1String("exitPairingMode")    ? QStringLiteral("exit")
                        : ctrl == QLatin1String("enterPairingMode") ? QStringLiteral("enter")
                                                                    : QStringLiteral("reset");
    return wrap("<dongleSub1gCtrl version=\"1.1\">" + el("opt", opt) + "</dongleSub1gCtrl>");
}

QByteArray buildDongleDevOpt(bool pair, qint64 id)
{
    return wrap("<dongleSub1gDevOpt version=\"1.1\">"
                + el("opt", pair ? QStringLiteral("addDevice") : QStringLiteral("delDevice")) + el("id", id)
                + "</dongleSub1gDevOpt>");
}

ExpansionAbility expansionAbility(const QHash<QString, int> &host)
{
    ExpansionAbility a;
    for (auto it = host.cbegin(); it != host.cend(); ++it) {
        if (it.key().compare(QLatin1String("IOTLink"), Qt::CaseInsensitive) == 0) {
            a.peripheralList = (it.value() >> 3) & 1;
            a.upgradeStat = (it.value() >> 8) & 1;
        } else if (it.key().compare(QLatin1String("DK1Version"), Qt::CaseInsensitive) == 0) {
            a.pairBatteryPack = it.value() & 1;
        }
    }
    return a;
}

} // namespace rl::bcfeatures
