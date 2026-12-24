#include "BaichuanFeaturesInternal.h"

// One switch, value.enable 1|0.
// ai.ver is <aitype> bit 0 (BaichuanFeaturesGates.cpp). The host has no
// channel.

namespace rl::bcfeatures {
using namespace detail;

QVariantMap parseTamperAlarm(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"tamperAlarmCfg", &n))
        return {};
    return {{QStringLiteral("enable"), n.num(u"enable") == 1}};
}

QByteArray buildTamperAlarm(int, const QVariantMap &v)
{
    return wrap(QByteArray("<tamperAlarmCfg version=\"1.1\">")
                + el("enable", qint64(v.value(QStringLiteral("enable")).toBool() ? 1 : 0)) + "</tamperAlarmCfg>");
}

bool tamperAlarmSupported(const QHash<QString, int> *a)
{
    if (!a)
        return false;
    const quint32 ai = quint32(leaf(a, QStringLiteral("aitype")));
    return (ai & 1u) && ((ai >> 25) & 1u);
}

} // namespace rl::bcfeatures
