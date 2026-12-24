#include "BaichuanFeaturesInternal.h"

// HomeKit pairing state, read only.
// The root element's name is not checked there, so we read the <bpaired> leaf
// wherever it is.
// Value.isPaired = bpaired != 0 (cmp w8, #0; cset ne).
// The device itself (default channel), not an NVR, Wi-Fi NVR or Home Hub.
// To re-enable it, remove the camera from the Home app."

namespace rl::bcfeatures {
using namespace detail;

QVariantMap parseHomeKitInfo(const QByteArray &xml)
{
    if (!xml.contains("<bpaired"))
        return {};
    return {{QStringLiteral("isPaired"), firstLeaf(xml, QLatin1String("bpaired")).trimmed().toInt() != 0}};
}

bool homeKitInfoSupported(const QHash<QString, int> *a)
{
    return a && isIpc(a) && (leaf(a, QStringLiteral("supportHomeKit")) & 1);
}

} // namespace rl::bcfeatures
