// SNMP over Baichuan.
// - Request ("net_snmp_cfg_s2x"): <body><snmpCfg version="1.1"><port/>
//   <v1Andv2c><v1Enable/><v2cEnable/><readCommunity/><writeCommunity/>
//   <trap><ipAddr/><port/><community/></trap></v1Andv2c>
//   <v3><enable/><read>USER</read><write>USER</write></v3></snmpCfg> USER =
//   <userName/><securityLevel/><authAlgo/><privAlgo/><authPasswd/>
//   <privPasswd/>. Enums travel as text: securityLevel none / auth /
//   authAndPrivate (struct 0/1/2), authAlgo md5 sha1 sha224 sha256 sha384
//   sha512 (1..6), privAlgo DES / AES (1/2). The reply parser right after it
//   reads the same tree.
// sha512], privAlgo [DES, AES]} (table entry 0 "unknown" skipped).
// - Form rules: communities and user names required, printable ASCII
//   (/^[\x20-\x7E]+$/), trimmed on save; trap address an IPv4; ports 1-65535;
//   keys max 31; security level none -> authAlgo md5 and no key, not
//   authAndPrivate -> privAlgo DES and no key.
#include "BaichuanFeatures.h"
#include "BaichuanFeaturesInternal.h"

namespace rl::bcfeatures {
namespace detail {
int abilityValue(const QHash<QString, int> *a, QLatin1String key);
}
using namespace detail;

namespace {
const char *const kSecurityLevels[] = {"none", "auth", "authAndPrivate"};
const char *const kAuthAlgos[] = {"md5", "sha1", "sha224", "sha256", "sha384", "sha512"};
const char *const kPrivAlgos[] = {"DES", "AES"};
constexpr int kSnmpTextMax = 32;
constexpr int kSnmpKeyMax = 31;

template<size_t N>
QStringList names(const char *const (&list)[N])
{
    QStringList l;
    for (const char *s : list)
        l << QString::fromLatin1(s);
    return l;
}

template<size_t N>
QString oneOf(const QString &v, const char *const (&list)[N], const char *fallback)
{
    for (const char *s : list)
        if (v.compare(QLatin1String(s), Qt::CaseInsensitive) == 0)
            return QString::fromLatin1(s);
    return QString::fromLatin1(fallback);
}

QVariantMap parseUser(const Node *u)
{
    const Node empty;
    if (!u)
        u = &empty;
    return {{QStringLiteral("userName"), u->str(u"userName")},
            {QStringLiteral("securityLevel"), oneOf(u->str(u"securityLevel"), kSecurityLevels, "none")},
            {QStringLiteral("authAlgo"), oneOf(u->str(u"authAlgo"), kAuthAlgos, "md5")},
            {QStringLiteral("authPasswd"), u->str(u"authPasswd")},
            {QStringLiteral("privAlgo"), oneOf(u->str(u"privAlgo"), kPrivAlgos, "DES")},
            {QStringLiteral("privPasswd"), u->str(u"privPasswd")}};
}

// 's per-user step (trim the name; reset what the security level hides).
QVariantMap normalizedUser(const QVariantMap &u)
{
    const QString level = oneOf(u.value(QStringLiteral("securityLevel")).toString(), kSecurityLevels, "none");
    const bool auth = level != QLatin1String("none");
    const bool priv = level == QLatin1String("authAndPrivate");
    return {{QStringLiteral("userName"), u.value(QStringLiteral("userName")).toString().trimmed().left(kSnmpTextMax)},
            {QStringLiteral("securityLevel"), level},
            {QStringLiteral("authAlgo"), auth ? oneOf(u.value(QStringLiteral("authAlgo")).toString(), kAuthAlgos, "md5")
                                              : QStringLiteral("md5")},
            {QStringLiteral("authPasswd"), auth ? u.value(QStringLiteral("authPasswd")).toString().left(kSnmpKeyMax) : QString()},
            {QStringLiteral("privAlgo"), priv ? oneOf(u.value(QStringLiteral("privAlgo")).toString(), kPrivAlgos, "DES")
                                              : QStringLiteral("DES")},
            {QStringLiteral("privPasswd"), priv ? u.value(QStringLiteral("privPasswd")).toString().left(kSnmpKeyMax) : QString()}};
}

QByteArray buildUser(const char *tag, const QVariantMap &raw)
{
    const QVariantMap u = normalizedUser(raw);
    QByteArray b = QByteArray("<") + tag + ">";
    b += el("userName", u.value(QStringLiteral("userName")).toString());
    b += el("securityLevel", u.value(QStringLiteral("securityLevel")).toString());
    b += el("authAlgo", u.value(QStringLiteral("authAlgo")).toString());
    b += el("privAlgo", u.value(QStringLiteral("privAlgo")).toString());
    b += el("authPasswd", u.value(QStringLiteral("authPasswd")).toString());
    b += el("privPasswd", u.value(QStringLiteral("privPasswd")).toString());
    b += QByteArray("</") + tag + ">";
    return b;
}

qint64 port(const QVariant &v, qint64 def)
{
    const qint64 p = v.toLongLong();
    return p >= 1 && p <= 65535 ? p : def;
}
} // namespace

QVariantMap parseSnmpCfg(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"snmpCfg", &n))
        return {};
    const Node empty;
    const Node *v12 = n.child(u"v1Andv2c");
    if (!v12)
        v12 = &empty;
    const Node *trap = v12->child(u"trap");
    if (!trap)
        trap = &empty;
    const Node *v3 = n.child(u"v3");
    if (!v3)
        v3 = &empty;
    return {{QStringLiteral("port"), n.num(u"port")},
            {QStringLiteral("v1Enable"), v12->num(u"v1Enable") != 0},
            {QStringLiteral("v2cEnable"), v12->num(u"v2cEnable") != 0},
            {QStringLiteral("readCommunity"), v12->str(u"readCommunity")},
            {QStringLiteral("writeCommunity"), v12->str(u"writeCommunity")},
            {QStringLiteral("trap"), QVariantMap{{QStringLiteral("ipAddr"), trap->str(u"ipAddr")},
                                                 {QStringLiteral("port"), trap->num(u"port")},
                                                 {QStringLiteral("community"), trap->str(u"community")}}},
            {QStringLiteral("v3Enable"), v3->num(u"enable") != 0},
            {QStringLiteral("read"), parseUser(v3->child(u"read"))},
            {QStringLiteral("write"), parseUser(v3->child(u"write"))}};
}

QByteArray buildSnmpCfg(int, const QVariantMap &v)
{
    const QVariantMap trap = v.value(QStringLiteral("trap")).toMap();
    QByteArray b = "<snmpCfg version=\"1.1\">";
    b += el("port", port(v.value(QStringLiteral("port")), 161));
    b += "<v1Andv2c>";
    b += el("v1Enable", qint64(v.value(QStringLiteral("v1Enable")).toBool() ? 1 : 0));
    b += el("v2cEnable", qint64(v.value(QStringLiteral("v2cEnable")).toBool() ? 1 : 0));
    b += el("readCommunity", v.value(QStringLiteral("readCommunity")).toString().trimmed().left(kSnmpTextMax));
    b += el("writeCommunity", v.value(QStringLiteral("writeCommunity")).toString().trimmed().left(kSnmpTextMax));
    b += "<trap>";
    b += el("ipAddr", trap.value(QStringLiteral("ipAddr")).toString().trimmed());
    b += el("port", port(trap.value(QStringLiteral("port")), 162));
    b += el("community", trap.value(QStringLiteral("community")).toString().trimmed().left(kSnmpTextMax));
    b += "</trap></v1Andv2c><v3>";
    b += el("enable", qint64(v.value(QStringLiteral("v3Enable")).toBool() ? 1 : 0));
    b += buildUser("read", v.value(QStringLiteral("read")).toMap());
    b += buildUser("write", v.value(QStringLiteral("write")).toMap());
    b += "</v3></snmpCfg>";
    return wrap(b);
}

bool snmpSupported(const QHash<QString, int> *a)
{
    return (abilityValue(a, QLatin1String("SNMPVersion")) & 3) != 0;
}

QVariantMap snmpRange(const QHash<QString, int> *a)
{
    const int bits = abilityValue(a, QLatin1String("SNMPVersion"));
    return {{QStringLiteral("v1v2c"), (bits & 1) != 0},
            {QStringLiteral("v3"), (bits & 2) != 0},
            {QStringLiteral("securityLevel"), names(kSecurityLevels)},
            {QStringLiteral("authAlgo"), names(kAuthAlgos)},
            {QStringLiteral("privAlgo"), names(kPrivAlgos)},
            {QStringLiteral("textMax"), kSnmpTextMax},
            {QStringLiteral("keyMax"), kSnmpKeyMax}};
}

// Compares what the write sent, not the keys: a device may blank or mask
// passwords in its reply.
bool snmpReadBackMatches(const QVariantMap &wanted, const QVariantMap &after)
{
    if (port(wanted.value(QStringLiteral("port")), 161) != after.value(QStringLiteral("port")).toLongLong())
        return false;
    for (const char *k : {"v1Enable", "v2cEnable", "v3Enable"})
        if (wanted.value(QLatin1String(k)).toBool() != after.value(QLatin1String(k)).toBool())
            return false;
    for (const char *k : {"readCommunity", "writeCommunity"})
        if (wanted.value(QLatin1String(k)).toString().trimmed().left(kSnmpTextMax) != after.value(QLatin1String(k)).toString())
            return false;
    const QVariantMap wt = wanted.value(QStringLiteral("trap")).toMap(), at = after.value(QStringLiteral("trap")).toMap();
    if (wt.value(QStringLiteral("ipAddr")).toString().trimmed() != at.value(QStringLiteral("ipAddr")).toString()
        || port(wt.value(QStringLiteral("port")), 162) != at.value(QStringLiteral("port")).toLongLong()
        || wt.value(QStringLiteral("community")).toString().trimmed().left(kSnmpTextMax)
               != at.value(QStringLiteral("community")).toString())
        return false;
    for (const char *u : {"read", "write"}) {
        const QVariantMap w = normalizedUser(wanted.value(QLatin1String(u)).toMap());
        const QVariantMap r = after.value(QLatin1String(u)).toMap();
        for (const char *k : {"userName", "securityLevel"})
            if (w.value(QLatin1String(k)) != r.value(QLatin1String(k)))
                return false;
    }
    return true;
}
} // namespace rl::bcfeatures
