// Wi-Fi repeater. A repeater logs in with DeviceInfo <type> "repeater"
// (deviceTypeCode 14) and has no video.
// <expandWifi> mode (int), meshName, openDFS, <inWifi> ssid / key / type, at
// most two <outWifi> with ssid, key, countryCode, type, channel and
// encryptType (OPEN 0, WPAPSK 1, WPA2PSK 2, MIXED 3, WPA3SAE 4). JSON: mode
// from the table [router, repeater, mesh] (written only when <= 2), dfs,
// meshName, wifiIn {ssid, key, freq}, wifiOut [{ssid, key, countryCode,
// channel, freq}], freq from the table [2.4g, 5g, unknown]. Write:
// <expandWifi version="1.1">
// <mode/><meshName/><openDFS/><inWifi><ssid/><key/><type/></inWifi>, then per
// wifiOut entry <outWifi><ssid/><key/><countryCode/><type/><channel/>
// <encryptType/></outWifi> (encryptType by name, OPEN when out of range).
// Takes mode / dfs / meshName / wifiIn / wifiOut (ssid, key, freq,
// countryCode, channel) by the same names; it never reads encryptType. We
// keep each entry's encryptType as the device sent it (our own choice: the
// JSON round trip can't carry it).
// - Wired link: wifiSignal.isWiredConnect = wire 115 (parseHubIpcWifiSignal).
// The page shows only the count of both lists ("{n} device(s)").
#include "BaichuanFeatures.h"
#include "BaichuanFeaturesInternal.h"

namespace rl::bcfeatures {
using namespace detail;

namespace {
const char *const kModes[] = {"router", "repeater", "mesh"};
const char *const kFreqs[] = {"2.4g", "5g", "unknown"};
const char *const kEncrypt[] = {"OPEN", "WPAPSK", "WPA2PSK", "MIXED", "WPA3SAE"};
constexpr int kMaxOut = 2;

QString text(const Node &n, QStringView tag)
{
    const Node *c = n.child(tag);
    return c ? c->text : QString();
}

int indexOf(const char *const *table, int size, const QString &name, int def)
{
    for (int i = 0; i < size; ++i)
        if (name.compare(QLatin1String(table[i]), Qt::CaseInsensitive) == 0)
            return i;
    return def;
}

QString freqName(qint64 v)
{
    return v >= 0 && v < 3 ? QString::fromLatin1(kFreqs[v]) : QString();
}
} // namespace

bool repeaterSupported(const QHash<QString, int> *a)
{
    return a && a->value(kDeviceTypeKey) == 14;
}

QVariantMap parseExpandWifi(const QByteArray &xml)
{
    Node body;
    if (!parseTree(xml, u"body", &body) || body.children.isEmpty())
        return {};
    const Node &n = body.children.first();
    if (n.name.compare(QLatin1String("expandWifi"), Qt::CaseInsensitive) != 0)
        return {};
    QVariantMap v;
    // The reader zeroes its struct, so no <mode> reads as 0.
    const qint64 mode = n.num(u"mode", 0);
    if (mode >= 0 && mode < 3)
        v.insert(QStringLiteral("mode"), QString::fromLatin1(kModes[mode]));
    v.insert(QStringLiteral("dfs"), n.num(u"openDFS"));
    v.insert(QStringLiteral("meshName"), text(n, u"meshName"));
    QVariantMap in{{QStringLiteral("ssid"), QString()}, {QStringLiteral("key"), QString()},
                   {QStringLiteral("freq"), QStringLiteral("2.4g")}};
    if (const Node *w = n.child(u"inWifi")) {
        in.insert(QStringLiteral("ssid"), text(*w, u"ssid"));
        in.insert(QStringLiteral("key"), text(*w, u"key"));
        const QString f = freqName(w->num(u"type"));
        if (!f.isEmpty())
            in.insert(QStringLiteral("freq"), f);
    }
    v.insert(QStringLiteral("wifiIn"), in);
    QVariantList out;
    for (const Node &c : n.children) {
        if (c.name.compare(QLatin1String("outWifi"), Qt::CaseInsensitive) != 0)
            continue;
        if (out.size() >= kMaxOut)
            break;
        QVariantMap o{{QStringLiteral("ssid"), text(c, u"ssid")},
                      {QStringLiteral("key"), text(c, u"key")},
                      {QStringLiteral("countryCode"), c.str(u"countryCode")},
                      {QStringLiteral("channel"), c.num(u"channel")},
                      {QStringLiteral("encryptType"), c.str(u"encryptType")}};
        const QString f = freqName(c.num(u"type"));
        o.insert(QStringLiteral("freq"), f.isEmpty() ? QStringLiteral("2.4g") : f);
        out << o;
    }
    v.insert(QStringLiteral("wifiOut"), out);
    return v;
}

QByteArray buildExpandWifi(int, const QVariantMap &v)
{
    QByteArray b = "<expandWifi version=\"1.1\">";
    b += el("mode", qint64(indexOf(kModes, 3, v.value(QStringLiteral("mode")).toString(), 0)));
    b += el("meshName", v.value(QStringLiteral("meshName")).toString());
    b += el("openDFS", v.value(QStringLiteral("dfs")).toLongLong());
    const QVariantMap in = v.value(QStringLiteral("wifiIn")).toMap();
    b += "<inWifi>" + el("ssid", in.value(QStringLiteral("ssid")).toString())
        + el("key", in.value(QStringLiteral("key")).toString())
        + el("type", qint64(indexOf(kFreqs, 3, in.value(QStringLiteral("freq")).toString(), 2))) + "</inWifi>";
    const QVariantList out = v.value(QStringLiteral("wifiOut")).toList();
    for (int i = 0; i < out.size() && i < kMaxOut; ++i) {
        const QVariantMap o = out.at(i).toMap();
        b += "<outWifi>" + el("ssid", o.value(QStringLiteral("ssid")).toString())
            + el("key", o.value(QStringLiteral("key")).toString())
            + el("countryCode", o.value(QStringLiteral("countryCode")).toString())
            + el("type", qint64(indexOf(kFreqs, 3, o.value(QStringLiteral("freq")).toString(), 2)))
            + el("channel", o.value(QStringLiteral("channel")).toLongLong())
            + el("encryptType", QString::fromLatin1(
                                    kEncrypt[indexOf(kEncrypt, 5, o.value(QStringLiteral("encryptType")).toString(), 0)]))
            + "</outWifi>";
    }
    b += "</expandWifi>";
    return wrap(b);
}

QVariantMap parseRptStations(const QByteArray &xml)
{
    Node body;
    if (!parseTree(xml, u"body", &body) || body.children.isEmpty())
        return {};
    const Node &root = body.children.first();
    const Node *l24 = root.child(u"wifi2DOT4G");
    const Node *l5 = root.child(u"wifi5G");
    if (!l24 && !l5)
        return {};
    auto list = [](const Node *l) {
        QVariantList out;
        if (!l)
            return out;
        for (const Node &s : l->children) {
            if (s.name.compare(QLatin1String("station"), Qt::CaseInsensitive) != 0)
                continue;
            out << QVariantMap{{QStringLiteral("mac"), s.str(u"mac")},
                               {QStringLiteral("rssi"), s.num(u"rssi")},
                               {QStringLiteral("txRate"), s.num(u"txRate")},
                               {QStringLiteral("linkTime"), s.num(u"linkTime")}};
        }
        return out;
    };
    return {{QStringLiteral("stationList24G"), list(l24)}, {QStringLiteral("stationList5G"), list(l5)}};
}

QVariantMap parseWifiTestRet(const QByteArray &)
{
    // Only reached on a success reply (see DeviceManager::fetchFeature).
    return {{QStringLiteral("ok"), true}};
}

} // namespace rl::bcfeatures
