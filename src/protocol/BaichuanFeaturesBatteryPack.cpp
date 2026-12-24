// The battery pack paired to a large-battery camera.
// <largeBattery> bit 0 of the channel's block or the host's; fetches the info
// only then.
// Paired = the address, trimmed, not empty and not "00000000"; abnormal = the
// version, trimmed, empty. Length in [min, max] and every character in the
// white list, else "invalid ID"; What the camera reports back isn't compared.
#include "BaichuanFeatures.h"
#include "BaichuanFeaturesInternal.h"

namespace rl::bcfeatures {
using namespace detail;

namespace {
constexpr int kAddressMin = 8;
constexpr int kAddressMax = 16;
const QString &whiteList()
{
    static const QString s = QStringLiteral(
        "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ");
    return s;
}
} // namespace

QVariantMap parseLargeBattery(const QByteArray &xml)
{
    if (xml.trimmed().isEmpty())
        return {};
    return {{QStringLiteral("version"), firstLeaf(xml, QLatin1String("version")).trimmed()},
            {QStringLiteral("address"), firstLeaf(xml, QLatin1String("addr"))}};
}

QByteArray buildLargeBattery(int, const QVariantMap &v)
{
    return wrap("<largeBattery version=\"1.1\">" + el("addr", v.value(QStringLiteral("address")).toString())
                + "</largeBattery>");
}

bool largeBatterySupported(const QHash<QString, int> *a)
{
    return a && ((a->value(QStringLiteral("largeBattery")) | a->value(QStringLiteral("host.largeBattery"))) & 1);
}

QVariantMap largeBatteryRange(const QHash<QString, int> *)
{
    return {{QStringLiteral("addressMin"), kAddressMin},
            {QStringLiteral("addressMax"), kAddressMax},
            {QStringLiteral("addressWhiteList"), whiteList()}};
}

bool largeBatteryAddressValid(const QString &address)
{
    if (address.size() < kAddressMin || address.size() > kAddressMax)
        return false;
    for (const QChar c : address)
        if (!whiteList().contains(c))
            return false;
    return true;
}
} // namespace rl::bcfeatures
