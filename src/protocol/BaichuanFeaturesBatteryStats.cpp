// The Battery page's remaining-charge statistics.
// days = the leading values that are >= 0. Value{channel, days, batteryRemain
// = the 30 values}. Module: support =
// batteryInfo.range.supportBatteryAnalysis; visible = support, and with
// supportLargeBattery also a paired battery pack; the analysis is read only
// when visible. The chart drops the negative values, pads the front with 0 to
// 30 days and labels them MM/DD back from today; 0-100 %, steps of 10.
// Not ported: Running Time Statistics reads Reolink's cloud
// (/v2/devices/battery/usage-summary and /v2/devices/settings by UID), not
// the camera.
#include "BaichuanFeatures.h"
#include "BaichuanFeaturesInternal.h"

namespace rl::bcfeatures {
using namespace detail;

namespace {
int atoiLike(const QString &t)
{
    const QString s = t.trimmed();
    int i = 0;
    bool neg = false;
    if (i < s.size() && (s[i] == QLatin1Char('-') || s[i] == QLatin1Char('+')))
        neg = s[i++] == QLatin1Char('-');
    qint64 v = 0;
    while (i < s.size() && s[i].isDigit() && v < 100000000)
        v = v * 10 + s[i++].digitValue();
    return int(neg ? -v : v);
}
} // namespace

QVariantMap parseBatteryAnalysis(const QByteArray &xml)
{
    if (!xml.contains("batteryTable"))
        return {};
    const QStringList parts = firstLeaf(xml, QLatin1String("batteryTable")).split(QLatin1Char(','));
    QVariantList remain;
    int days = 0;
    bool leading = true;
    for (int i = 0; i < 30; ++i) {
        // Atoi on each token present (its leading integer, else 0), -1 past
        // the last.
        const int x = i < parts.size() ? atoiLike(parts.at(i)) : -1;
        remain.append(x);
        if (leading && x >= 0)
            ++days;
        else
            leading = false;
    }
    return {{QStringLiteral("channel"), firstLeaf(xml, QLatin1String("channelId")).toInt()},
            {QStringLiteral("days"), days},
            {QStringLiteral("batteryRemain"), remain}};
}

bool batteryAnalysisSupported(const QHash<QString, int> *a)
{
    bool listed = false;
    const int v = a ? leaf(a, QStringLiteral("batAnalysis"), &listed) : 0;
    return a && batteryDeviceSupported(a) && listed && (v & 1);
}
} // namespace rl::bcfeatures
