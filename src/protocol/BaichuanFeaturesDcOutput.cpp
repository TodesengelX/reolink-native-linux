#include "BaichuanFeaturesInternal.h"

// DC Output: the IoT floodlight's switch for its DC power output to an IPC.
// Only the IoT light's settings template uses it.
// Read as value.enable (bool) and value.exceptionReason (string),
// with range.exceptionReason the name list.
// - Gate: channelAbility[channel >= 0 ? channel : 0].dcCtrl.ver > 0, the
//   cmd-199 item's <dcCtrl> bit 0.

namespace rl::bcfeatures {
using namespace detail;

QVariantMap parseDcOutput(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"dcOutPut", &n))
        return {};
    // Exact "overload"; anything else = none.
    const bool overload = n.str(u"exceptionReason") == QLatin1String("overload");
    return {{QStringLiteral("enable"), n.num(u"enable") != 0},
            {QStringLiteral("exceptionReason"), overload ? QStringLiteral("overload") : QStringLiteral("none")}};
}

QByteArray buildDcOutput(int, const QVariantMap &v)
{
    return wrap("<dcOutPut version=\"1.1\">" + el("enable", v.value(QStringLiteral("enable")).toBool() ? 1 : 0)
                + "</dcOutPut>");
}

bool dcOutputSupported(const QHash<QString, int> *a)
{
    // GetAbility writes it as ver 0 / 1.
    return a && (leaf(a, QStringLiteral("dcCtrl")) & 1) != 0;
}
} // namespace rl::bcfeatures
