// The cameras on an NVR or Home Hub ("Channel Device Management", on an NVR,
// on a hub): automatic adding (wire 861/862), adding and removing (497/498),
// the search of the local network (448). The jobs are in
// DeviceManagerChannels.cpp.
#include "BaichuanFeaturesInternal.h"

namespace rl::bcfeatures {

// <UICfg><enableAutoAddDev/><enableAutoAddIot/>. We keep what the hub holds,
// so this switch changes nothing else.
QVariantMap parseUiCfg(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"UICfg", &n))
        return {};
    return {{QStringLiteral("enableAutoAddDev"), n.num(u"enableAutoAddDev") != 0},
            {QStringLiteral("enableAutoAddIot"), n.num(u"enableAutoAddIot") != 0}};
}

QByteArray buildUiCfg(int, const QVariantMap &v)
{
    return wrap("<UICfg version=\"1.1\">"
                + el("enableAutoAddDev", v.value(QStringLiteral("enableAutoAddDev")).toBool() ? 1 : 0)
                + el("enableAutoAddIot", v.value(QStringLiteral("enableAutoAddIot")).toBool() ? 1 : 0) + "</UICfg>");
}

// The host <user> bit 6.
bool uiCfgSupported(const QHash<QString, int> *a)
{
    return a && (leaf(a, QStringLiteral("user")) & 0x40) != 0;
}

// The host <user> bit 5.
bool deviceManagementSupported(const QHash<QString, int> *a)
{
    return a && (leaf(a, QStringLiteral("user")) & 0x20) != 0;
}

QByteArray buildDevManage(const QVariantMap &d)
{
    const auto text = [&d](const char *k) { return d.value(QString::fromLatin1(k)).toString(); };
    QByteArray x = "<devManage version=\"1.1\"><chnInfo>";
    x += el("channelId", d.value(QStringLiteral("channel")).toInt()) + el("chnType", d.value(QStringLiteral("chnType")).toInt())
         + el("chnNum", 1) + el("port", d.value(QStringLiteral("port")).toInt())
         + el("proto", d.value(QStringLiteral("proto")).toInt()) + el("ip", text("ip")) + el("uid", text("uid"))
         + el("userName", text("userName")) + el("password", text("password"));
    x += "</chnInfo></devManage>";
    return wrap(x);
}

QByteArray buildDeviceScan(int netType)
{
    return wrap("<ScanList version=\"1.1\"><ifType>2</ifType><devType>0</devType>" + el("netType", netType) + "</ScanList>");
}

// [{uid, ip, port, name, netType}], at most 30.
QVariantList parseDeviceScan(const QByteArray &xml, int netType)
{
    Node n;
    QVariantList out;
    if (!parseTree(xml, u"ScanList", &n))
        return out;
    for (const Node &it : n.children)
        if (it.name.compare(QLatin1String("item"), Qt::CaseInsensitive) == 0 && out.size() < 30)
            out << QVariantMap{{QStringLiteral("uid"), it.str(u"uid").trimmed().toUpper()},
                               {QStringLiteral("netType"), netType},
                               {QStringLiteral("ip"), it.str(u"ip")},
                               {QStringLiteral("port"), int(it.num(u"port"))},
                               {QStringLiteral("name"), it.str(u"devname")}};
    return out;
}

// One entry per UID (without one, per address); the IP search's wins.
QVariantList mergeDeviceScans(const QVariantList &byUid, const QVariantList &byIp)
{
    QVariantList out;
    const auto key = [](const QVariantMap &d) {
        const QString uid = d.value(QStringLiteral("uid")).toString();
        return uid.isEmpty() ? d.value(QStringLiteral("ip")).toString() + QLatin1Char(':')
                                   + d.value(QStringLiteral("port")).toString()
                             : uid;
    };
    QHash<QString, int> at;
    for (const QVariantList &list : {byUid, byIp})
        for (const QVariant &v : list) {
            const QVariantMap d = v.toMap();
            if (d.value(QStringLiteral("uid")).toString().isEmpty() && d.value(QStringLiteral("ip")).toString().isEmpty())
                continue;
            const auto it = at.constFind(key(d));
            if (it == at.cend()) {
                at.insert(key(d), int(out.size()));
                out << d;
            } else if (d.value(QStringLiteral("netType")).toInt() == 0) {
                out[*it] = d;
            }
        }
    return out;
}

QVariantMap parseDevManageReply(const QByteArray &xml)
{
    QVariantMap r{{QStringLiteral("channel"), -1}};
    if (Node c; parseTree(xml, u"chnInfo", &c) && c.child(u"channelId"))
        r.insert(QStringLiteral("channel"), int(c.num(u"channelId")));
    if (Node e; parseTree(xml, u"LoginErrInfo", &e)) {
        r.insert(QStringLiteral("remainTimes"), int(e.num(u"remainTimes")));
        r.insert(QStringLiteral("unlockTime"), int(e.num(u"unlockTime")));
    }
    return r;
}

// The email Motion Track switch of a camera on a Home Hub (wire 576/577):
// there <enable> lives here, and aiSnapTlps keeps only the timestamp. Same
// gate as aiSnapTlps, on a hub.
QVariantMap parseSnapTlpsEnable(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"snaptlpsEnableCfg", &n))
        return {};
    return {{QStringLiteral("enable"), n.num(u"enable") != 0}};
}

QByteArray buildSnapTlpsEnable(int, const QVariantMap &v)
{
    return wrap("<snaptlpsEnableCfg version=\"1.1\">"
                + el("enable", v.value(QStringLiteral("enable")).toBool() ? 1 : 0) + "</snaptlpsEnableCfg>");
}

bool snapTlpsEnableSupported(const QHash<QString, int> *a)
{
    return a && a->value(kDeviceTypeKey) == 13 && aiSnapTlpsSupported(a);
}

} // namespace rl::bcfeatures
