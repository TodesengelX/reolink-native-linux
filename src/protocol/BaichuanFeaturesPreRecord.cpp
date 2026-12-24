#include "BaichuanFeaturesInternal.h"

// Long-run pre-record.
// ---- preRecord: longRunModeCfg (wire 594 / 595) ---------------------------
// The GET has no body (channel in the Extension), as the other channel
// configs.
// listOfFps/item and configList/configItem{fps, runningTime, sunshineTime}
// (at most 16), as powerMode's.
// - JSON: value{enable (bool), powerThreshold = <value>, preTime, fps, mode =
//   ["alwaysOn","planTime"] [usePlanList] (absent when > 1), planTime[{enable
//   (bool), planType = ["","daily","weekly"][planType] (absent when > 2),
//   weekTable = 7 bools (bit i of <weekTable>, index 0 = Sunday: WEEKDAY),
//   startTime {hour, minute}, endTime{hour, minute}}]}, range{powerThreshold
//   {min 10, max 80} (constants), preTime = preRecordList, fps = listOfFps,
//   fpsConfig{"<fps>": {runningTime, sunshineTime}}, recommendFps, mode
//   ["alwaysOn","planTime"], planTime.planType ["daily","weekly"],
//   preTimeRange{min = minTime, max = maxTime} only when <ability> != 0},
//   initial.fps 5.
// The writer: <longRunModeCfg version="1.1">
// <enable/><value/><preTime/><usePlanList/><fps/> (+ <minTime/><maxTime/>
// only when ability != 0), then a <planTime> per entry (at most 24): enable,
// planType, startHour, startMin, endHour, endMin and, for planType 2 only,
// <weekTable> (bit i = day i); no entries -> one empty <planTime/>. The whole
// value is sent merged with the change, so every field goes out as read.
// The record gate (types 1/3/5/8/13, never 126, else <sdCard> / <diskNum>),
// then the block's <recordCfg> listed and bit 7; the channel block for ch >=
// 0, the host block for -1.

namespace rl::bcfeatures {
using namespace detail;

namespace {
const char *const kModes[] = {"alwaysOn", "planTime"};
} // namespace

namespace detail {
namespace {
const char *const kPlanTypes[] = {"", "daily", "weekly"};

QVariantMap hm(qint64 h, qint64 m)
{
    return {{QStringLiteral("hour"), h}, {QStringLiteral("minute"), m}};
}
} // namespace

// An empty <planTime/> (the writer's "no entries") holds no fields; it still
// counts, as one blank entry that the plan page filters out (planType "").
QVariantMap planTimeEntry(const Node &c)
{
    const qint64 type = c.num(u"planType");
    const qint64 week = c.num(u"weekTable");
    QVariantList days;
    for (int d = 0; d < 7; ++d)
        days << bool((week >> d) & 1);
    QVariantMap e{{QStringLiteral("enable"), c.num(u"enable") != 0},
                  {QStringLiteral("weekTable"), days},
                  {QStringLiteral("startTime"), hm(c.num(u"startHour"), c.num(u"startMin"))},
                  {QStringLiteral("endTime"), hm(c.num(u"endHour"), c.num(u"endMin"))}};
    if (type >= 0 && type <= 2)
        e.insert(QStringLiteral("planType"), QString::fromLatin1(kPlanTypes[type]));
    return e;
}

// The writers' <planTime> list: at most 24, weekTable only for planType 2,
// none -> one empty <planTime/>.
QByteArray planTimesXml(const QVariantList &plans)
{
    QByteArray x;
    if (plans.isEmpty())
        x += "<planTime />";
    for (int i = 0; i < plans.size() && i < 24; ++i) {
        const QVariantMap e = plans.at(i).toMap();
        const QString t = e.value(QStringLiteral("planType")).toString();
        const int type = t == QLatin1String("daily") ? 1 : t == QLatin1String("weekly") ? 2 : 0;
        const QVariantMap s = e.value(QStringLiteral("startTime")).toMap(), en = e.value(QStringLiteral("endTime")).toMap();
        x += "<planTime>" + el("enable", e.value(QStringLiteral("enable")).toBool() ? 1 : 0) + el("planType", type)
             + el("startHour", s.value(QStringLiteral("hour")).toLongLong())
             + el("startMin", s.value(QStringLiteral("minute")).toLongLong())
             + el("endHour", en.value(QStringLiteral("hour")).toLongLong())
             + el("endMin", en.value(QStringLiteral("minute")).toLongLong());
        if (type == 2) {
            qint64 bits = 0;
            const QVariantList days = e.value(QStringLiteral("weekTable")).toList();
            for (int d = 0; d < days.size() && d < 7; ++d)
                if (days.at(d).toBool())
                    bits |= qint64(1) << d;
            x += el("weekTable", bits);
        }
        x += "</planTime>";
    }
    return x;
}
} // namespace detail

QVariantMap parsePreRecord(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"longRunModeCfg", &n))
        return {};
    QVariantList pre, fps, plans;
    QVariantMap cfg;
    for (const Node &c : n.children) {
        if (c.name.compare(u"preRecordList", Qt::CaseInsensitive) == 0) {
            pre.clear();
            for (const Node &p : c.children)
                if (p.name.compare(u"preRecord", Qt::CaseInsensitive) == 0 && pre.size() < 16)
                    pre << p.text.trimmed().toLongLong();
        } else if (c.name.compare(u"listOfFps", Qt::CaseInsensitive) == 0) {
            for (const Node &p : c.children)
                if (p.name.compare(u"item", Qt::CaseInsensitive) == 0 && fps.size() < 16)
                    fps << p.text.trimmed().toLongLong();
        } else if (c.name.compare(u"configList", Qt::CaseInsensitive) == 0) {
            int k = 0;
            for (const Node &p : c.children) {
                if (p.name.compare(u"configItem", Qt::CaseInsensitive) != 0)
                    continue;
                if (++k > 16)
                    break;
                cfg.insert(QString::number(p.num(u"fps")),
                           QVariantMap{{QStringLiteral("runningTime"), p.num(u"runningTime")},
                                       {QStringLiteral("sunshineTime"), p.num(u"sunshineTime")}});
            }
        } else if (c.name.compare(u"planTime", Qt::CaseInsensitive) == 0 && plans.size() < 24) {
            plans << planTimeEntry(c);
        }
    }
    QVariantMap v{{QStringLiteral("enable"), n.num(u"enable") != 0},
                  {QStringLiteral("powerThreshold"), n.num(u"value")},
                  {QStringLiteral("preTime"), n.num(u"preTime")},
                  {QStringLiteral("fps"), n.num(u"fps")},
                  {QStringLiteral("planTime"), plans},
                  {QStringLiteral("preTimeList"), pre},
                  {QStringLiteral("fpsList"), fps},
                  {QStringLiteral("fpsConfig"), cfg},
                  {QStringLiteral("recommendFps"), n.num(u"recommendFps")},
                  // range.powerThreshold: the responder's constants.
                  {QStringLiteral("powerThresholdRange"), QVariantMap{{QStringLiteral("min"), 10},
                                                                      {QStringLiteral("max"), 80}}}};
    const qint64 use = n.num(u"usePlanList");
    if (use >= 0 && use <= 1)
        v.insert(QStringLiteral("mode"), QString::fromLatin1(kModes[use]));
    if (n.num(u"ability") != 0)
        v.insert(QStringLiteral("preTimeRange"), QVariantMap{{QStringLiteral("min"), n.num(u"minTime")},
                                                             {QStringLiteral("max"), n.num(u"maxTime")}});
    return v;
}

QByteArray buildPreRecord(int, const QVariantMap &v)
{
    const QString mode = v.value(QStringLiteral("mode")).toString();
    QByteArray x = "<longRunModeCfg version=\"1.1\">" + el("enable", v.value(QStringLiteral("enable")).toBool() ? 1 : 0)
                   + el("value", v.value(QStringLiteral("powerThreshold")).toLongLong())
                   + el("preTime", v.value(QStringLiteral("preTime")).toLongLong())
                   + el("usePlanList", mode == QLatin1String("planTime") ? 1 : 0)
                   + el("fps", v.value(QStringLiteral("fps")).toLongLong());
    x += planTimesXml(v.value(QStringLiteral("planTime")).toList());
    return wrap(x + "</longRunModeCfg>");
}

bool preRecordSupported(const QHash<QString, int> *a)
{
    if (!a || !recordBlockGate(a))
        return false;
    bool ch = false, host = false;
    const int c = leaf(a, QStringLiteral("recordCfg"), &ch);
    const int h = leaf(a, QStringLiteral("host.recordCfg"), &host);
    return (ch && (c & 0x80)) || (host && (h & 0x80));
}

bool preRecordReadBackMatches(const QVariantMap &wanted, const QVariantMap &after)
{
    for (const char *k : {"enable", "powerThreshold", "preTime", "fps", "mode"})
        if (wanted.contains(QString::fromLatin1(k))
            && wanted.value(QString::fromLatin1(k)).toString() != after.value(QString::fromLatin1(k)).toString())
            return false;
    if (wanted.contains(QStringLiteral("planTime"))) {
        // weekTable is written only for weekly entries.
        auto norm = [](const QVariantList &l) {
            QVariantList out;
            for (const QVariant &x : l) {
                QVariantMap e = x.toMap();
                if (e.value(QStringLiteral("planType")).toString() != QLatin1String("weekly"))
                    e.remove(QStringLiteral("weekTable"));
                out << e;
            }
            return out;
        };
        QVariantList w = wanted.value(QStringLiteral("planTime")).toList();
        QVariantList a = after.value(QStringLiteral("planTime")).toList();
        if (w.isEmpty() && a.size() == 1 && a.at(0).toMap().value(QStringLiteral("planType")).toString().isEmpty())
            a.clear();
        if (norm(w) != norm(a))
            return false;
    }
    return true;
}

} // namespace rl::bcfeatures
