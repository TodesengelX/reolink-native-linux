// IO alarms over Baichuan.
// 401/402 read and write <IOInCfg
// version="1.1"><item><enable/><IOInName/></item>..., 403/404 <IOOutCfg
// version="1.1"><item><state/><IOOutName/></item>...: up to 16 items, names 32
// bytes. "defaultStatus" is the item's one int field. "duration"
// (range.duration) and "enable" of an
// output have no known tag and are left out.
// Every port the device lists is shown and the write sends them all, so
// a multi-port device keeps its other ports as read. The NVR's per-camera IO
// isn't covered.
#include "BaichuanFeatures.h"
#include "BaichuanFeaturesInternal.h"

namespace rl::bcfeatures {
namespace detail {
int abilityValue(const QHash<QString, int> *a, QLatin1String key);
}
using namespace detail;

namespace {
constexpr int kIoMaxItems = 16;
constexpr int kIoNameMax = 31;

QVariantMap parseIo(const QByteArray &xml, QStringView root, QStringView statusTag, QStringView nameTag)
{
    Node n;
    if (!parseTree(xml, root, &n))
        return {};
    QVariantList items;
    for (const Node &c : n.children) {
        if (c.name.compare(QLatin1String("item"), Qt::CaseInsensitive) != 0)
            continue;
        if (items.size() >= kIoMaxItems)
            break;
        items << QVariantMap{{QStringLiteral("status"), c.num(statusTag) != 0},
                             {QStringLiteral("name"), c.str(nameTag)}};
    }
    return {{QStringLiteral("items"), items}};
}

QByteArray buildIo(const QVariantMap &v, const char *root, const char *statusTag, const char *nameTag)
{
    QByteArray b = QByteArray("<") + root + " version=\"1.1\">";
    const QVariantList items = v.value(QStringLiteral("items")).toList();
    for (int i = 0; i < items.size() && i < kIoMaxItems; ++i) {
        const QVariantMap it = items.at(i).toMap();
        b += "<item>";
        b += el(statusTag, qint64(it.value(QStringLiteral("status")).toBool() ? 1 : 0));
        b += el(nameTag, it.value(QStringLiteral("name")).toString().left(kIoNameMax));
        b += "</item>";
    }
    b += QByteArray("</") + root + ">";
    return wrap(b);
}
} // namespace

QVariantMap parseIoInCfg(const QByteArray &xml)
{
    return parseIo(xml, u"IOInCfg", u"enable", u"IOInName");
}

QByteArray buildIoInCfg(int, const QVariantMap &value)
{
    return buildIo(value, "IOInCfg", "enable", "IOInName");
}

QVariantMap parseIoOutCfg(const QByteArray &xml)
{
    return parseIo(xml, u"IOOutCfg", u"state", u"IOOutName");
}

QByteArray buildIoOutCfg(int, const QVariantMap &value)
{
    return buildIo(value, "IOOutCfg", "state", "IOOutName");
}

bool ioInSupported(const QHash<QString, int> *a)
{
    return abilityValue(a, QLatin1String("IOInputNum")) > 0;
}

bool ioOutSupported(const QHash<QString, int> *a)
{
    return abilityValue(a, QLatin1String("IOOutputNum")) > 0;
}

// The port counts, and whether the host is an NVR, which has its own "NVR
// Alarm IO" title.
QVariantMap ioRange(const QHash<QString, int> *a)
{
    const int type = a ? a->value(kDeviceTypeKey) : 0;
    return {{QStringLiteral("inputs"), abilityValue(a, QLatin1String("IOInputNum"))},
            {QStringLiteral("outputs"), abilityValue(a, QLatin1String("IOOutputNum"))},
            {QStringLiteral("nvr"), type == 3 || type == 5},
            {QStringLiteral("nameMax"), kIoNameMax}};
}

bool ioReadBackMatches(const QVariantMap &wanted, const QVariantMap &after)
{
    const QVariantList w = wanted.value(QStringLiteral("items")).toList();
    const QVariantList a = after.value(QStringLiteral("items")).toList();
    if (a.size() < qMin(int(w.size()), kIoMaxItems))
        return false;
    for (int i = 0; i < w.size() && i < kIoMaxItems; ++i) {
        const QVariantMap wi = w.at(i).toMap(), ai = a.at(i).toMap();
        if (wi.value(QStringLiteral("status")).toBool() != ai.value(QStringLiteral("status")).toBool()
            || wi.value(QStringLiteral("name")).toString().left(kIoNameMax) != ai.value(QStringLiteral("name")).toString())
            return false;
    }
    return true;
}
} // namespace rl::bcfeatures
