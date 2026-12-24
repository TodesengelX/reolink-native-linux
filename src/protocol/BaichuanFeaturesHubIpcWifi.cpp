// A Home Hub camera's Wi-Fi. Gate: false on a wifi_nvr (DeviceInfo type 5),
// else the host <wifi> != 0.
// scanAp goes out true unless told otherwise, and the hub page never does.
// Mode station|ap, authMode, encryptType, ssid, key, channel (a value below 1
// fails the whole parse), signal, type (the band), freqPolicy,
// <supportFreqPolicy><policy/>… (at most 5), protocol, isNVRSsid, closeWifi,
// closeDFS, ability, countryCode and the scan list <udidList><udid> (signal,
// encrypt (default -1), type, protocol, at most 128).
// - JSON: wifiInfo {mode, ssid, password, countryCode, wifiFreq [unknown,
//   2.4g, 5g], freqPolicy, protocol [unknown, WIFI4, WIFI5, WIFI6],
//   isNVRSsid, disableWifi, disableDFS, channel, ability [2.4G, 5G, DFS by
//   bits 0-2, only when non-zero]}, freqPolicy: [none, auto, 2.4gPreferred,
//   5gOnly, 2.4gOnly] when the device sends no supportFreqPolicy, else 3 ->
//   5gPreferred and 4 -> 2.4gPreferred; wifiList [{ssid, signal, level (< -80
//   1, < -70 2, > -51 4, else 3), encrypt [unEncrypted, encrypt], wifiFreq,
//   protocol}].
// The request never fills authMode, encryptType or protocol (struct zeroed:
// open, none, 0); freqPolicy names: none 0, auto 1, 5gOnly / 5gPreferred 3,
// 2.4gOnly / 2.4gPreferred 4, anything else (or absent) 0.
// Only ssid, key and countryCode come from the JSON.
// - Single-band config (wifiCfg.range.supportWifiSdbCfg): 537 / 538. Ssid,
//   key, channel (0-13), type, countryCode, isNVRSsid (0/1), isCurWifi (0/1),
//   assocTendency (0-2), protocol; an out-of-range value fails the parse.
//   <WifiSDB
//   version="1.1"><Wifi><ssid/><key/><channel/><type/>[<countryCode/>]
//   <assocTendency/><isNVRSsid/><isCurWifi/></Wifi>…
// supportWifiTestAtWireless = (host <wifiVersion> bit 10) supportWifiSdbCfg =
// (channel <wifiVersion> bit 4) freq policy = (channel <wifiVersion> bit 2)
// supportWire bit 0, supportWifi 1, supportWifi24G 2, supportWifi5G 3,
// supportCellular 4.
#include "BaichuanFeatures.h"
#include "BaichuanFeaturesInternal.h"

#include <algorithm>

namespace rl::bcfeatures {
namespace detail {
int abilityValue(const QHash<QString, int> *a, QLatin1String key);
}
using namespace detail;

namespace {
constexpr int kMaxScan = 128;
constexpr int kMaxPolicies = 5;
constexpr int kMaxSdb = 10;

const char *const kFreqNames[] = {"unknown", "2.4g", "5g"};
const char *const kProtocols[] = {"unknown", "WIFI4", "WIFI5", "WIFI6"};
// 's stack table, also the request's lookup table.
const char *const kPolicyTable[] = {"none", "auto", "2.4gPreferred", "5gOnly", "2.4gOnly"};

QString rawText(const Node &n, QStringView tag)
{
    const Node *c = n.child(tag);
    return c ? c->text : QString();
}

QString tableName(const char *const *table, int size, qint64 v, const QString &def = {})
{
    return v >= 0 && v < size ? QString::fromLatin1(table[v]) : def;
}

int freqIndex(const QString &f)
{
    if (f == QLatin1String("2.4g"))
        return 1;
    if (f == QLatin1String("5g"))
        return 2;
    return 0;
}

bool truthy(const QVariant &v)
{
    return v.typeId() == QMetaType::Bool ? v.toBool() : v.toLongLong() != 0;
}

// The table loop, then the two explicit names.
int policyWire(const QString &p)
{
    if (p == QLatin1String("5gPreferred") || p == QLatin1String("5gOnly"))
        return 3;
    if (p == QLatin1String("2.4gPreferred") || p == QLatin1String("2.4gOnly"))
        return 4;
    if (p == QLatin1String("auto"))
        return 1;
    return 0;
}

int level(int signal)
{
    return signal < -80 ? 1 : signal < -70 ? 2 : signal > -51 ? 4 : 3;
}

// A <udidList>; sorts the 116 list by signal, strongest first.
QVariantList scanList(const Node *list, bool sorted, bool withLevel = true)
{
    struct Scan { QString ssid; int signal; qint64 encrypt, freq, proto; };
    QList<Scan> scans;
    if (list)
        for (const Node &u : list->children) {
            if (u.name.compare(QLatin1String("udid"), Qt::CaseInsensitive) != 0)
                continue;
            if (scans.size() >= kMaxScan)
                break;
            scans << Scan{rawText(u, u"name"), int(u.num(u"signal")), u.num(u"encrypt", -1), u.num(u"type"),
                          u.num(u"protocol")};
        }
    if (sorted)
        std::stable_sort(scans.begin(), scans.end(), [](const Scan &x, const Scan &y) { return x.signal > y.signal; });
    QVariantList wifiList;
    for (const Scan &s : scans) {
        QVariantMap m{{QStringLiteral("ssid"), s.ssid}, {QStringLiteral("signal"), s.signal}};
        if (withLevel)
            m.insert(QStringLiteral("level"), level(s.signal));
        if (s.encrypt == 0 || s.encrypt == 1)
            m.insert(QStringLiteral("encrypt"), s.encrypt ? QStringLiteral("encrypt") : QStringLiteral("unEncrypted"));
        if (s.freq >= 0 && s.freq < 3)
            m.insert(QStringLiteral("wifiFreq"), QString::fromLatin1(kFreqNames[s.freq]));
        if (s.proto >= 0 && s.proto < 4)
            m.insert(QStringLiteral("protocol"), QString::fromLatin1(kProtocols[s.proto]));
        wifiList << m;
    }
    return wifiList;
}

// The shared <Wifi> head of 117 and 200 ($_46 / $_49).
QByteArray wifiHead(const QVariantMap &info, bool testOnly)
{
    QByteArray b;
    b += el("mode", info.value(QStringLiteral("mode")).toString() == QLatin1String("ap") && !testOnly
                        ? QStringLiteral("ap")
                        : QStringLiteral("station"));
    b += el("authMode", QStringLiteral("open"));
    b += el("encryptType", QStringLiteral("none"));
    b += el("ssid", info.value(QStringLiteral("ssid")).toString());
    b += el("key", info.value(QStringLiteral("password")).toString());
    b += el("channel", testOnly ? qint64(0) : info.value(QStringLiteral("channel")).toLongLong());
    const QString cc = info.value(QStringLiteral("countryCode")).toString().left(7);
    if (!cc.isEmpty())
        b += el("countryCode", cc);
    return b;
}
} // namespace

QByteArray hubIpcWifiQuery(int, const QVariantMap &args)
{
    // True unless the caller passes false.
    const bool scan = !args.contains(QStringLiteral("scanAp")) || truthy(args.value(QStringLiteral("scanAp")));
    return wrap("<Wifi version=\"1.1\">" + el("scanAp", qint64(scan ? 1 : 0)) + "</Wifi>");
}

QVariantMap parseHubIpcWifi(const QByteArray &xml)
{
    Node body;
    if (!parseTree(xml, u"body", &body) || body.children.isEmpty())
        return {};
    const Node &n = body.children.first();
    if (n.name.compare(QLatin1String("Wifi"), Qt::CaseInsensitive) != 0)
        return {};
    if (n.child(u"channel") && n.num(u"channel") < 1)
        return {};
    QVariantList policies;
    if (const Node *sp = n.child(u"supportFreqPolicy"))
        for (const Node &c : sp->children)
            if (c.name.compare(QLatin1String("policy"), Qt::CaseInsensitive) == 0 && policies.size() < kMaxPolicies)
                policies << c.text.trimmed().toLongLong();
    const QString mode = n.str(u"mode");
    QVariantMap info;
    if (mode.compare(QLatin1String("ap"), Qt::CaseInsensitive) == 0)
        info.insert(QStringLiteral("mode"), QStringLiteral("ap"));
    else
        info.insert(QStringLiteral("mode"), QStringLiteral("station"));
    info.insert(QStringLiteral("ssid"), rawText(n, u"ssid"));
    info.insert(QStringLiteral("password"), rawText(n, u"key"));
    info.insert(QStringLiteral("countryCode"), n.str(u"countryCode").left(7));
    const qint64 type = n.num(u"type");
    if (type >= 0 && type < 3)
        info.insert(QStringLiteral("wifiFreq"), QString::fromLatin1(kFreqNames[type]));
    const qint64 policy = n.num(u"freqPolicy");
    if (policy >= 0 && policy < 5) {
        QString name = tableName(kPolicyTable, 5, policy);
        if (!policies.isEmpty() && policy == 3)
            name = QStringLiteral("5gPreferred");
        else if (!policies.isEmpty() && policy == 4)
            name = QStringLiteral("2.4gPreferred");
        info.insert(QStringLiteral("freqPolicy"), name);
    }
    const qint64 proto = n.num(u"protocol");
    if (proto >= 0 && proto < 4)
        info.insert(QStringLiteral("protocol"), QString::fromLatin1(kProtocols[proto]));
    info.insert(QStringLiteral("isNVRSsid"), n.num(u"isNVRSsid") != 0);
    info.insert(QStringLiteral("disableWifi"), n.num(u"closeWifi"));
    info.insert(QStringLiteral("disableDFS"), n.num(u"closeDFS") != 0);
    info.insert(QStringLiteral("channel"), n.num(u"channel"));
    const qint64 ability = n.num(u"ability");
    if (ability != 0) {
        QStringList a;
        if (ability & 1) a << QStringLiteral("2.4G");
        if (ability & 2) a << QStringLiteral("5G");
        if (ability & 4) a << QStringLiteral("DFS");
        info.insert(QStringLiteral("ability"), a);
    }

    return {{QStringLiteral("wifiInfo"), info},
            {QStringLiteral("wifiList"), scanList(n.child(u"udidList"), true)},
            {QStringLiteral("supportFreqPolicy"), policies}};
}

QByteArray buildHubIpcWifiSet(int, const QVariantMap &v)
{
    const QVariantMap info = v.value(QStringLiteral("wifiInfo")).toMap();
    QByteArray b = "<Wifi version=\"1.1\">" + wifiHead(info, false);
    b += el("freqPolicy", qint64(policyWire(info.value(QStringLiteral("freqPolicy")).toString())));
    b += el("protocol", qint64(0));
    b += el("closeDFS", qint64(truthy(info.value(QStringLiteral("disableDFS"))) ? 1 : 0));
    b += el("closeWifi", info.value(QStringLiteral("disableWifi")).toLongLong());
    b += "</Wifi>";
    return wrap(b);
}

QByteArray buildHubIpcWifiTest(int, const QVariantMap &v)
{
    // Reads only ssid, password and countryCode.
    return wrap("<Wifi version=\"1.1\">" + wifiHead(v.value(QStringLiteral("wifiInfo")).toMap(), true) + "</Wifi>");
}

QVariantMap parseHubIpcWifiSdb(const QByteArray &xml)
{
    Node body;
    if (!parseTree(xml, u"body", &body) || body.children.isEmpty())
        return {};
    const Node &n = body.children.first();
    if (n.name.compare(QLatin1String("WifiSDB"), Qt::CaseInsensitive) != 0)
        return {};
    QVariantList items;
    for (const Node &c : n.children) {
        if (c.name.compare(QLatin1String("Wifi"), Qt::CaseInsensitive) != 0)
            continue;
        if (items.size() >= kMaxSdb)
            break;
        const qint64 channel = c.num(u"channel");
        const qint64 nvr = c.num(u"isNVRSsid"), cur = c.num(u"isCurWifi"), tendency = c.num(u"assocTendency");
        if (channel < 0 || channel > 13 || nvr < 0 || nvr > 1 || cur < 0 || cur > 1 || tendency < 0 || tendency > 2)
            return {};
        items << QVariantMap{{QStringLiteral("isCurWifi"), cur != 0},
                             {QStringLiteral("ssid"), rawText(c, u"ssid")},
                             {QStringLiteral("key"), rawText(c, u"key")},
                             {QStringLiteral("countryCode"), c.str(u"countryCode").left(7)},
                             {QStringLiteral("channel"), channel},
                             {QStringLiteral("freq"), tableName(kFreqNames, 3, c.num(u"type"), QStringLiteral("unknown"))},
                             {QStringLiteral("assocTendency"), tendency},
                             {QStringLiteral("isNVRSsid"), nvr != 0}};
    }
    return {{QStringLiteral("wifiInfo"), items}};
}

QByteArray buildHubIpcWifiSdbSet(int, const QVariantMap &v)
{
    QByteArray b = "<WifiSDB version=\"1.1\">";
    const QVariantList items = v.value(QStringLiteral("wifiInfo")).toList();
    for (int i = 0; i < items.size() && i < kMaxSdb; ++i) {
        const QVariantMap it = items.at(i).toMap();
        b += "<Wifi>";
        b += el("ssid", it.value(QStringLiteral("ssid")).toString());
        b += el("key", it.value(QStringLiteral("key")).toString());
        b += el("channel", it.value(QStringLiteral("channel")).toLongLong());
        b += el("type", qint64(freqIndex(it.value(QStringLiteral("freq")).toString())));
        const QString cc = it.value(QStringLiteral("countryCode")).toString().left(7);
        if (!cc.isEmpty())
            b += el("countryCode", cc);
        b += el("assocTendency", it.value(QStringLiteral("assocTendency")).toLongLong());
        b += el("isNVRSsid", qint64(truthy(it.value(QStringLiteral("isNVRSsid"))) ? 1 : 0));
        b += el("isCurWifi", qint64(truthy(it.value(QStringLiteral("isCurWifi"))) ? 1 : 0));
        b += "</Wifi>";
    }
    b += "</WifiSDB>";
    return wrap(b);
}

// cmd 115 behind a hub: the camera's <signal>, or its <item><chnSignal>.
QVariantMap parseHubIpcWifiSignal(const QByteArray &xml)
{
    if (!xml.contains("<WifiSignal"))
        return {};
    QString s = firstLeaf(xml, QLatin1String("signal"));
    if (s.isEmpty())
        s = firstLeaf(xml, QLatin1String("chnSignal"));
    if (s.isEmpty())
        return {};
    const int signal = s.toInt();
    return {{QStringLiteral("signal"), signal},
            {QStringLiteral("level"), level(signal)},
            {QStringLiteral("isWiredConnect"), signal == 100}};
}

bool hubIpcWifiSupported(const QHash<QString, int> *a)
{
    if (!a)
        return false;
    return a->value(kDeviceTypeKey) == 13 && (abilityValue(a, QLatin1String("networkVersion")) & 2) != 0
           && abilityValue(a, QLatin1String("host.wifi")) != 0;
}

bool cameraWifiSupported(const QHash<QString, int> *a)
{
    return a && a->value(kDeviceTypeKey) != 5 && a->value(kDeviceTypeKey) != 13
           && abilityValue(a, QLatin1String("host.wifi")) != 0;
}

// No level. Not sorted: the sort is 116's copy step.
QVariantMap parseScanApList(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"udidList", &n))
        return {};
    return {{QStringLiteral("wifiList"), scanList(&n, false, false)}};
}

bool scanApListSupported(const QHash<QString, int> *a)
{
    return a && a->value(kOsKey) == 3;
}

QVariantMap hubIpcWifiRange(const QHash<QString, int> *a)
{
    const int ver = abilityValue(a, QLatin1String("wifiVersion"));
    const int net = abilityValue(a, QLatin1String("networkVersion"));
    return {{QStringLiteral("supportWifiTest"), abilityValue(a, QLatin1String("wifiTest")) != 0},
            {QStringLiteral("supportWifiTestAtWireless"),
             (abilityValue(a, QLatin1String("host.wifiVersion")) & (1 << 10)) != 0},
            {QStringLiteral("supportWifiSdbCfg"), (ver & (1 << 4)) != 0},
            {QStringLiteral("supportFreqPolicy"), (ver & (1 << 2)) != 0},
            {QStringLiteral("supportWire"), (net & 1) != 0},
            {QStringLiteral("supportWifi"), (net & 2) != 0},
            {QStringLiteral("supportWifi24G"), (net & 4) != 0},
            {QStringLiteral("supportWifi5G"), (net & 8) != 0},
            {QStringLiteral("supportCellular"), (net & 16) != 0}};
}

} // namespace rl::bcfeatures
