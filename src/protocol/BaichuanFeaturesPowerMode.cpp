#include "BaichuanFeaturesInternal.h"

// The record page's timer-group battery settings and the alarm group's
// Trigger Recording.
// The GET has no body (channel in the Extension).
// - JSON: value{mode (bool), lowPercent, highPercent, infraredLedBrightness,
//   fps, aiEnable (bool)}, range{lowDefPercent, minPercent, maxPercent,
//   fps[], fpsConfig{"<fps>": {runningTime, sunshineTime}}, recommendFps}.
// Gates: each is the channel's getter OR the device's (channel -1):
// supportPowerMode and supportPowerModeV2, bits 1 and 5 of the ability
// block's, the cmd-199 <largeBattery>; the channel block when ch >= 0, the
// host block for -1.

namespace rl::bcfeatures {
using namespace detail;

namespace {
int largeBatteryBits(const QHash<QString, int> *a)
{
    return a ? (a->value(QStringLiteral("largeBattery")) | a->value(QStringLiteral("host.largeBattery"))) : 0;
}
} // namespace

QVariantMap parsePowerMode(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"powerMode", &n))
        return {};
    QVariantList fps;
    if (const Node *l = n.child(u"listOfFps"))
        for (const Node &c : l->children)
            if (c.name.compare(u"item", Qt::CaseInsensitive) == 0 && fps.size() < 16)
                fps << c.text.trimmed().toLongLong();
    QVariantMap cfg;
    if (const Node *l = n.child(u"configList")) {
        int k = 0;
        for (const Node &c : l->children) {
            if (c.name.compare(u"configItem", Qt::CaseInsensitive) != 0)
                continue;
            if (++k > 16)
                break;
            cfg.insert(QString::number(c.num(u"fps")),
                       QVariantMap{{QStringLiteral("runningTime"), c.num(u"runningTime")},
                                   {QStringLiteral("sunshineTime"), c.num(u"sunshineTime")}});
        }
    }
    return {{QStringLiteral("mode"), n.num(u"mode") != 0},
            {QStringLiteral("lowPercent"), n.num(u"low")},
            {QStringLiteral("highPercent"), n.num(u"high")},
            {QStringLiteral("infraredLedBrightness"), n.num(u"infraredLedBrightness")},
            {QStringLiteral("fps"), n.num(u"videoFps")},
            {QStringLiteral("aiEnable"), n.num(u"aiEnable") != 0},
            {QStringLiteral("lowDefPercent"), n.num(u"lowDef", 10)},
            {QStringLiteral("minPercent"), n.num(u"min")},
            {QStringLiteral("maxPercent"), n.num(u"max")},
            {QStringLiteral("fpsList"), fps},
            {QStringLiteral("fpsConfig"), cfg},
            {QStringLiteral("recommendFps"), n.num(u"recommendFps")}};
}

QByteArray buildPowerMode(int, const QVariantMap &v)
{
    auto i = [&](const char *k) { return v.value(QString::fromLatin1(k)).toLongLong(); };
    auto b = [&](const char *k) { return qint64(v.value(QString::fromLatin1(k)).toBool() ? 1 : 0); };
    return wrap("<powerMode version=\"1.1\">" + el("mode", b("mode")) + el("low", i("lowPercent"))
                + el("high", i("highPercent")) + el("infraredLedBrightness", i("infraredLedBrightness"))
                + el("videoFps", i("fps")) + el("aiEnable", b("aiEnable")) + "</powerMode>");
}

bool powerModeSupported(const QHash<QString, int> *a)
{
    return (largeBatteryBits(a) & 0x22) != 0;
}

QVariantMap powerModeRange(const QHash<QString, int> *a)
{
    const int v = largeBatteryBits(a);
    return {{QStringLiteral("supportPowerMode"), (v & 0x2) != 0},
            {QStringLiteral("supportPowerModeV2"), (v & 0x20) != 0}};
}

bool powerModeReadBackMatches(const QVariantMap &wanted, const QVariantMap &after)
{
    for (const char *k : {"mode", "lowPercent", "highPercent", "fps"})
        if (wanted.contains(QString::fromLatin1(k))
            && wanted.value(QString::fromLatin1(k)).toLongLong() != after.value(QString::fromLatin1(k)).toLongLong())
            return false;
    return true;
}

// (alarm card of the NVR channel's Settings page): "Trigger Recording" lists
// the host's other channels (connected ones; on a battery host every channel
// whose state isn't 'none'). True at the picked indices, false elsewhere (the
// channel's own index too, as it isn't offered), length max(old length,
// highest + 1).
// reads <handleException><chnHandleType> (comma separated, 64 ints, default
// 0); the read conversion turns each into value != 0.
// The rest of <MD> goes out as read, as mdAlarmAudio does.
// (the record gate: device types 1/3/5/8/13, never 126, else login <sdCard>
// or <diskNum>) && the channel item's <mdConfig> bit 1 when listed, else
// true.

QVariantMap parseMdTriggerRecord(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"MD", &n))
        return {};
    QVariantList on;
    const Node *he = n.child(u"handleException");
    const QStringList parts = he ? he->str(u"chnHandleType").split(QLatin1Char(','), Qt::SkipEmptyParts)
                                 : QStringList();
    for (int i = 0; i < 64; ++i)
        on << (i < parts.size() && parts.at(i).trimmed().toInt() != 0);
    QVariantMap v{{QStringLiteral("channels"), on}};
    const int s = xml.indexOf("<MD");
    const int e = xml.lastIndexOf("</MD>");
    if (s >= 0 && e > s)
        v.insert(QStringLiteral("raw"), QString::fromUtf8(xml.mid(s, e + 5 - s)));
    return v;
}

QByteArray buildMdTriggerRecord(int, const QVariantMap &v)
{
    const QVariantList on = v.value(QStringLiteral("channels")).toList();
    int last = -1;
    for (int i = 0; i < qMin(int(on.size()), 64); ++i)
        if (on.at(i).toBool())
            last = i;
    QStringList vals;
    for (int i = 0; i <= last; ++i)
        vals << (on.at(i).toBool() ? QStringLiteral("1") : QStringLiteral("0"));
    const QByteArray chn = last < 0 ? QByteArray("<chnHandleType />")
                                    : "<chnHandleType>" + vals.join(QLatin1Char(',')).toUtf8() + "</chnHandleType>";
    QByteArray md = v.value(QStringLiteral("raw")).toString().toUtf8();
    // Replace the element as read (either spelling of an empty one).
    if (const int c0 = md.indexOf("<chnHandleType>"); c0 >= 0) {
        const int c1 = md.indexOf("</chnHandleType>", c0);
        if (c1 > c0)
            return wrap(md.left(c0) + chn + md.mid(c1 + 16));
    }
    if (const int c0 = md.indexOf("<chnHandleType"); c0 >= 0) {
        const int c1 = md.indexOf("/>", c0);
        if (c1 > c0)
            return wrap(md.left(c0) + chn + md.mid(c1 + 2));
    }
    // The writer's order inside handleException: handleType, relAlarmOut,
    // chnHandleType, so a missing one goes last.
    if (const int he = md.indexOf("</handleException>"); he >= 0) {
        md.insert(he, chn);
    } else if (const int hs = md.indexOf("<handleException />"); hs >= 0) {
        md.replace(hs, 19, "<handleException>" + chn + "</handleException>");
    } else {
        QByteArray block = "<handleException>" + chn + "</handleException>";
        int at = md.indexOf("</timeBlockList>");
        if (at >= 0)
            at += 16;
        else if ((at = md.indexOf("<timeBlockList />")) >= 0)
            at += 17;
        else
            at = md.lastIndexOf("</MD>");
        md.insert(at, block);
    }
    return wrap(md);
}

bool mdTriggerRecordSupported(const QHash<QString, int> *a)
{
    if (!a || !supportMd(a) || !recordBlockGate(a) || supportEmailTask(a))
        return false;
    bool listed = false;
    const int v = leaf(a, QStringLiteral("mdConfig"), &listed);
    return !listed || (v & 0x2);
}

bool mdTriggerRecordReadBackMatches(const QVariantMap &wanted, const QVariantMap &after)
{
    if (!wanted.contains(QStringLiteral("channels")))
        return true;
    const QVariantList w = wanted.value(QStringLiteral("channels")).toList();
    const QVariantList g = after.value(QStringLiteral("channels")).toList();
    for (int i = 0; i < 64; ++i)
        if ((i < w.size() && w.at(i).toBool()) != (i < g.size() && g.at(i).toBool()))
            return false;
    return true;
}

} // namespace rl::bcfeatures
