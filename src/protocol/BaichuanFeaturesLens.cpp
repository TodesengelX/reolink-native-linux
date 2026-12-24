// Multi-lens and fisheye settings.
// Fisheye camera settings.
// reads <installType>, <imageType>, <expandAbility> (default -1 when absent)
// and <rotationAngle>.
// installType 0..2 = floor / top / wall, imageType 0..4 = original /
// fivePanel / fourPanel / twoPanel / twoPanoramic (out-of-range numbers are
// left out); rotationAngle = cur. range: rotationAngle {min, max},
// installType all three, imageType = original + one per expandAbility bit
// 0..3 (fivePanel, fourPanel, twoPanel, twoPanoramic), or original +
// fivePanel when expandAbility is -1; initial rotationAngle = def.
// - 444: <fishEyeCfg version="1.1"><installType/><imageType/>
//   <rotationAngle><cur/></rotationAngle>.
// - Support: channelAbility.fishEye.ver === 1; = <fishEye> bit 0 (bit 1 = sub
//   channel control).
// Image Stitching, binocular cameras.
// reads <distance> (float min/max/def/cur), <xpixel> and <ypixel> (ivalue).
// Value {distance, xPixel, yPixel} = cur, range {distance, xPixel, yPixel} =
// {min, max}, initial {distance, xPixel, yPixel} = def.
// - 418: <BinoStitch version="1.1"><distance>
//   <cur/></distance><xpixel><cur/></xpixel><ypixel><cur/></ypixel>.
// - Support: channelAbility.binoStitch.ver > 0.
// Cross-Camera Events, host level.
// sets {enable} only.

#include "BaichuanFeaturesInternal.h"

namespace rl::bcfeatures {

using namespace detail;

namespace {

const char *const kInstall[] = {"floor", "top", "wall"};
const char *const kImage[] = {"original", "fivePanel", "fourPanel", "twoPanel", "twoPanoramic"};

int indexOf(const char *const *names, int n, const QString &s)
{
    for (int i = 0; i < n; ++i)
        if (s == QLatin1String(names[i]))
            return i;
    return -1;
}

QVariantMap minMax(const Node *c)
{
    return {{QStringLiteral("min"), c ? int(c->num(u"min")) : 0},
            {QStringLiteral("max"), c ? int(c->num(u"max")) : 0}};
}

} // namespace

QVariantMap parseFishEyeCfg(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"fishEyeCfg", &n))
        return {};
    QVariantMap value, range, initial;
    // x2s starts from installType 0, imageType 0; Respond drops numbers past
    // the tables.
    const int install = int(n.num(u"installType", 0));
    if (install >= 0 && install < 3)
        value.insert(QStringLiteral("installType"), QLatin1String(kInstall[install]));
    const int image = int(n.num(u"imageType", 0));
    if (image >= 0 && image < 5)
        value.insert(QStringLiteral("imageType"), QLatin1String(kImage[image]));
    const Node *rot = n.child(u"rotationAngle");
    value.insert(QStringLiteral("rotationAngle"), rot ? int(rot->num(u"cur")) : 0);
    initial.insert(QStringLiteral("rotationAngle"), rot ? int(rot->num(u"def")) : 0);
    range.insert(QStringLiteral("rotationAngle"), minMax(rot));
    range.insert(QStringLiteral("installType"), QStringList{QStringLiteral("floor"), QStringLiteral("top"),
                                                            QStringLiteral("wall")});
    QStringList images{QStringLiteral("original")};
    const qint64 expand = n.child(u"expandAbility") ? n.num(u"expandAbility") : -1;
    if (expand == -1) {
        images << QStringLiteral("fivePanel");
    } else {
        for (int b = 0; b < 4; ++b)
            if (expand & (1 << b))
                images << QLatin1String(kImage[b + 1]);
    }
    range.insert(QStringLiteral("imageType"), images);
    return {{QStringLiteral("value"), value}, {QStringLiteral("range"), range},
            {QStringLiteral("initial"), initial}};
}

QByteArray buildFishEyeCfg(int, const QVariantMap &v)
{
    const QVariantMap value = v.value(QStringLiteral("value")).toMap();
    const int install = indexOf(kInstall, 3, value.value(QStringLiteral("installType")).toString());
    const int image = indexOf(kImage, 5, value.value(QStringLiteral("imageType")).toString());
    // An unknown string stays 0.
    return wrap("<fishEyeCfg version=\"1.1\">" + el("installType", qMax(0, install)) + el("imageType", qMax(0, image))
                + "<rotationAngle>" + el("cur", value.value(QStringLiteral("rotationAngle")).toInt())
                + "</rotationAngle></fishEyeCfg>");
}

// device.channelType behind an NVR / Home Hub, else the login type.
bool detail::isFisheyeIpc(const QHash<QString, int> *a)
{
    if (!a)
        return false;
    if (a->contains(QStringLiteral("@channelType")))
        return a->value(QStringLiteral("@channelType")) == 6;
    return a->value(kDeviceTypeKey) == 12;
}

bool fishEyeCfgSupported(const QHash<QString, int> *a)
{
    return isFisheyeIpc(a);
}

QVariantMap parseBinoStitchCfg(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"BinoStitch", &n))
        return {};
    const Node *d = n.child(u"distance");
    const Node *x = n.child(u"xpixel");
    const Node *y = n.child(u"ypixel");
    auto f = [](const Node *c, QStringView k) { return c ? c->str(k).toDouble() : 0.0; };
    auto i = [](const Node *c, QStringView k) { return c ? int(c->num(k)) : 0; };
    return {{QStringLiteral("value"),
             QVariantMap{{QStringLiteral("distance"), f(d, u"cur")},
                         {QStringLiteral("xPixel"), i(x, u"cur")},
                         {QStringLiteral("yPixel"), i(y, u"cur")}}},
            {QStringLiteral("range"),
             QVariantMap{{QStringLiteral("distance"),
                          QVariantMap{{QStringLiteral("min"), f(d, u"min")}, {QStringLiteral("max"), f(d, u"max")}}},
                         {QStringLiteral("xPixel"), minMax(x)},
                         {QStringLiteral("yPixel"), minMax(y)}}},
            {QStringLiteral("initial"),
             QVariantMap{{QStringLiteral("distance"), f(d, u"def")},
                         {QStringLiteral("xPixel"), i(x, u"def")},
                         {QStringLiteral("yPixel"), i(y, u"def")}}}};
}

QByteArray buildBinoStitchCfg(int, const QVariantMap &v)
{
    const QVariantMap value = v.value(QStringLiteral("value")).toMap();
    const float dist = value.value(QStringLiteral("distance")).toFloat();
    return wrap("<BinoStitch version=\"1.1\"><distance>"
                + el("cur", QString::asprintf("%e", double(dist))) + "</distance><xpixel>"
                + el("cur", value.value(QStringLiteral("xPixel")).toInt()) + "</xpixel><ypixel>"
                + el("cur", value.value(QStringLiteral("yPixel")).toInt()) + "</ypixel></BinoStitch>");
}

bool binoStitchSupported(const QHash<QString, int> *a)
{
    return (leaf(a, QStringLiteral("binoCfg")) & 1) != 0;
}

QVariantMap parseCrossCameraTrack(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"crossCameraTrackCfg", &n))
        return {};
    return {{QStringLiteral("enable"), n.num(u"enable") != 0},
            {QStringLiteral("chnbits"), n.str(u"chnbits").toULongLong()}};
}

QByteArray buildCrossCameraTrack(int, const QVariantMap &v)
{
    return wrap("<crossCameraTrackCfg version=\"1.1\">"
                + el("enable", v.value(QStringLiteral("enable")).toBool() ? 1 : 0) + "</crossCameraTrackCfg>");
}

bool crossCameraTrackSupported(const QHash<QString, int> *a)
{
    return (hostVal(a, "replayVersion") >> 14) & 1;
}

} // namespace rl::bcfeatures
