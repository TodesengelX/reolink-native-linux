// NVR / Home Hub Wi-Fi: the access point the NVR or Home Hub runs for its
// cameras. The camera's own Wi-Fi page is a different screen and not this
// one.
// Reply: up to 4 <apCfg> items {ssid, key, freq (text), countryCode, channel,
// authMode, encryptType, hideSSID, enableDfs, enableWifi} plus dhcp, ip,
// gateway, netmask, wifiAbility, meshFreq, meshEnable, wifi2D4GList,
// wifi5GList, DFSList. The struct is zeroed first, so an absent enableDfs
// reads 0.
// - Read conversion: freq "2.4G" -> 1, "5G" -> 2 (strncmp prefixes,
//   case-sensitive), else 0; the three lists are comma-separated integers (at
//   most 127).
// - JSON: apCfg = the freq-2 items, then the freq-1 items (unknown-freq items
//   are dropped); wifiFreq names {unknown, 2.4g, 5g}; enableDfs left out when
//   -1; advance {meshState, meshFreq (0 "2.4g", 1 "5g")}. range:
//   supportWifiEnable = wifiAbility bit 0; the three lists only when
//   wifiAbility bit 1, else empty; supportInitAp = <wifiVersion> bit 0;
//   supportMesh (<newExtensionAbility> bit 0) when that tag is listed, else
//   true
// - Write: <body><kitApCfg version="1.1">, per item (JSON order)
//   <apCfg><freq>5G when 2 else
//   2.4G</freq><hideSSID/><ssid/><key/><channel/><enableWifi/> [<enableDfs/>
//   unless -1, i.e. absent from the JSON]</apCfg>, then <gateway/> and
//   <meshFreq/>. gateway always goes out empty; mirrored.
// The first 200 reply carries <size>, then 200 replies with the file's bytes,
// 201 at the end.
#include "BaichuanFeatures.h"
#include "BaichuanFeaturesInternal.h"

namespace rl::bcfeatures {
namespace detail {
int abilityValue(const QHash<QString, int> *a, QLatin1String key);
}
using namespace detail;

namespace {
constexpr int kMaxAps = 4;
constexpr int kMaxListEntries = 127;

// The raw text of a child: SSIDs and keys stay untrimmed.
QString rawText(const Node &n, QStringView tag)
{
    const Node *c = n.child(tag);
    return c ? c->text : QString();
}

// Comma-separated integers (std::stoi stops at the first non-digit; an entry
// that isn't a number ends the list there).
QVariantList intList(const QString &s)
{
    QVariantList out;
    if (s.trimmed().isEmpty())
        return out;
    const QStringList parts = s.split(QLatin1Char(','));
    for (const QString &p : parts) {
        if (out.size() >= kMaxListEntries)
            break;
        bool ok = false;
        const int v = p.trimmed().toInt(&ok);
        if (!ok)
            break;
        out << v;
    }
    return out;
}

QString freqName(const QString &freq)
{
    if (freq.startsWith(QLatin1String("2.4G")))
        return QStringLiteral("2.4g");
    if (freq.startsWith(QLatin1String("5G")))
        return QStringLiteral("5g");
    return QStringLiteral("unknown");
}

// Case-insensitive presence of a cmd-199 leaf.
bool listed(const QHash<QString, int> *a, QLatin1String key)
{
    if (!a)
        return false;
    for (auto it = a->cbegin(); it != a->cend(); ++it)
        if (it.key().compare(key, Qt::CaseInsensitive) == 0)
            return true;
    return false;
}

QVariantMap parseAp(const Node &item)
{
    return {{QStringLiteral("ssid"), rawText(item, u"ssid")},
            {QStringLiteral("password"), rawText(item, u"key")},
            {QStringLiteral("wifiFreq"), freqName(item.str(u"freq"))},
            {QStringLiteral("countryCode"), item.str(u"countryCode")},
            {QStringLiteral("channel"), item.num(u"channel")},
            {QStringLiteral("hideSsid"), item.num(u"hideSSID") != 0},
            {QStringLiteral("enableDfs"), item.num(u"enableDfs") != 0},
            {QStringLiteral("enable"), item.num(u"enableWifi") != 0}};
}

bool truthy(const QVariant &v)
{
    return v.typeId() == QMetaType::Bool ? v.toBool() : v.toLongLong() != 0;
}
} // namespace

QVariantMap parseApCfg(const QByteArray &xml)
{
    Node body;
    if (!parseTree(xml, u"body", &body) || body.children.isEmpty())
        return {};
    const Node &n = body.children.first();
    if (!n.child(u"apCfg") && !n.child(u"wifiAbility"))
        return {};
    // JSON order: the 5 GHz items, then the 2.4 GHz ones.
    QVariantList five, two;
    int count = 0;
    for (const Node &c : n.children) {
        if (c.name.compare(QLatin1String("apCfg"), Qt::CaseInsensitive) != 0)
            continue;
        if (count++ >= kMaxAps)
            break;
        const QVariantMap ap = parseAp(c);
        const QString f = ap.value(QStringLiteral("wifiFreq")).toString();
        if (f == QLatin1String("5g"))
            five << ap;
        else if (f == QLatin1String("2.4g"))
            two << ap;
    }
    const int ability = int(n.num(u"wifiAbility"));
    const bool lists = (ability & 2) != 0;
    QVariantMap advance{{QStringLiteral("meshState"), n.num(u"meshEnable") != 0}};
    const qint64 mesh = n.num(u"meshFreq");
    if (mesh == 0 || mesh == 1)
        advance.insert(QStringLiteral("meshFreq"), mesh == 1 ? QStringLiteral("5g") : QStringLiteral("2.4g"));
    return {{QStringLiteral("apCfg"), five + two},
            {QStringLiteral("advance"), advance},
            {QStringLiteral("gateway"), n.str(u"gateway")},
            {QStringLiteral("supportWifiEnable"), (ability & 1) != 0},
            {QStringLiteral("wifi2D4GList"), lists ? intList(n.str(u"wifi2D4GList")) : QVariantList()},
            {QStringLiteral("wifi5GList"), lists ? intList(n.str(u"wifi5GList")) : QVariantList()},
            {QStringLiteral("DFSList"), lists ? intList(n.str(u"DFSList")) : QVariantList()}};
}

QByteArray buildApCfg(int, const QVariantMap &v)
{
    QByteArray b = "<kitApCfg version=\"1.1\">";
    const QVariantList aps = v.value(QStringLiteral("apCfg")).toList();
    for (int i = 0; i < aps.size() && i < kMaxAps; ++i) {
        const QVariantMap ap = aps.at(i).toMap();
        b += "<apCfg>";
        b += el("freq", ap.value(QStringLiteral("wifiFreq")).toString() == QLatin1String("5g") ? QStringLiteral("5G")
                                                                                             : QStringLiteral("2.4G"));
        b += el("hideSSID", qint64(truthy(ap.value(QStringLiteral("hideSsid"))) ? 1 : 0));
        b += el("ssid", ap.value(QStringLiteral("ssid")).toString());
        b += el("key", ap.value(QStringLiteral("password")).toString());
        b += el("channel", ap.value(QStringLiteral("channel")).toLongLong());
        b += el("enableWifi", qint64(truthy(ap.value(QStringLiteral("enable"))) ? 1 : 0));
        if (ap.contains(QStringLiteral("enableDfs")))
            b += el("enableDfs", qint64(truthy(ap.value(QStringLiteral("enableDfs"))) ? 1 : 0));
        b += "</apCfg>";
    }
    b += el("gateway", QString());
    const QString mesh = v.value(QStringLiteral("advance")).toMap().value(QStringLiteral("meshFreq")).toString();
    b += el("meshFreq", qint64(mesh == QLatin1String("5g") ? 1 : 0));
    b += "</kitApCfg>";
    return wrap(b);
}

bool apCfgSupported(const QHash<QString, int> *a)
{
    return (abilityValue(a, QLatin1String("wifiVersion")) & (1 << 3)) != 0;
}

QVariantMap apCfgRange(const QHash<QString, int> *a)
{
    const int wifi = abilityValue(a, QLatin1String("wifiVersion"));
    QStringList freqs{QStringLiteral("unknown"), QStringLiteral("2.4g")};
    if (!listed(a, QLatin1String("extensionAbility")) || (abilityValue(a, QLatin1String("extensionAbility")) & 1))
        freqs << QStringLiteral("5g");
    const QStringList mesh = (wifi & (1 << 9)) ? QStringList{QStringLiteral("2.4g"), QStringLiteral("5g")} : QStringList();
    const bool supportMesh = !listed(a, QLatin1String("newExtensionAbility"))
                             || (abilityValue(a, QLatin1String("newExtensionAbility")) & 1);
    const int type = a ? a->value(kDeviceTypeKey) : 0;
    return {{QStringLiteral("wifiFreq"), freqs},
            {QStringLiteral("meshFreq"), mesh},
            {QStringLiteral("supportMesh"), supportMesh},
            {QStringLiteral("supportInitAp"), (wifi & 1) != 0},
            {QStringLiteral("supportDiagnosisData"), (abilityValue(a, QLatin1String("networkDiagnosis")) & 1) != 0},
            {QStringLiteral("nvr"), type == 3 || type == 5},
            {QStringLiteral("homeHub"), type == 13}};
}

bool apCfgReadBackMatches(const QVariantMap &wanted, const QVariantMap &after)
{
    const QVariantList w = wanted.value(QStringLiteral("apCfg")).toList();
    const QVariantList r = after.value(QStringLiteral("apCfg")).toList();
    for (const QVariant &wv : w) {
        const QVariantMap wap = wv.toMap();
        const QString f = wap.value(QStringLiteral("wifiFreq")).toString();
        bool found = false;
        for (const QVariant &rv : r) {
            const QVariantMap rap = rv.toMap();
            if (rap.value(QStringLiteral("wifiFreq")).toString() != f)
                continue;
            found = true;
            if (truthy(wap.value(QStringLiteral("enable"))) != rap.value(QStringLiteral("enable")).toBool()
                || wap.value(QStringLiteral("ssid")).toString() != rap.value(QStringLiteral("ssid")).toString()
                || wap.value(QStringLiteral("channel")).toLongLong() != rap.value(QStringLiteral("channel")).toLongLong())
                return false;
            break;
        }
        if (!found && f != QLatin1String("unknown"))
            return false;
    }
    const QString wm = wanted.value(QStringLiteral("advance")).toMap().value(QStringLiteral("meshFreq")).toString();
    const QString rm = after.value(QStringLiteral("advance")).toMap().value(QStringLiteral("meshFreq")).toString();
    return wm.isEmpty() || rm.isEmpty() || wm == rm;
}

qint64 diagnosisDataSize(const QByteArray &xml)
{
    Node body;
    if (!parseTree(xml, u"body", &body) || body.children.isEmpty())
        return -1;
    return body.children.first().num(u"size", -1);
}
} // namespace rl::bcfeatures
