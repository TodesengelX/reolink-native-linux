#include "BaichuanFeaturesInternal.h"

#include <QCryptographicHash>
#include <QDate>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QTimeZone>
#include <QUrl>
#include <QUrlQuery>
#include <QVariantList>
#include <QXmlStreamReader>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <QVector>

namespace rl::bcfeatures {

// ---- Date and time: SystemGeneral (104/105), Dst (106/107), Ntp (38/39)
// ----
// SystemGeneral reply: <SystemGeneral><timeZone> <osdFormat> (YMD, MDY)
// <timeFormat> (0 = 24-hour, 1 = 12-hour) <year>..<second> <deviceId>
// <language> <deviceName> <loginLock> <lockTime> <allowedTimes> <syncTime>
// <isDst>, then a separate <Norm><norm>PAL|NTSC</norm></Norm>. The parser
// presets loginLock, syncTime and isDst to -1, so -1 means "not in the
// reply".
// timeZone, osdFormat, timeFormat, then <year>..<second> when <iYear> is
// named, or else always <year>0</year> ("leave the clock alone"), language,
// deviceName, loginLock (unless -1), syncTime (unless -1), and a <Norm> block
// for <eTS>. The writes
//   - sync with the phone/computer:
//     <iTimeZone><eTimeFormat><eDateFormat><iYear>..<iSecond>
//   - illegal-login lockout: <iLoginLock> only and renaming goes through its
//     own writer (context 2202):
//     <year>0</year><deviceName/><deviceNameOnly>1</deviceNameOnly>. (which
//     re-sends the clock read when the page opened, the field-limited forms
//     above are the same wire format and don't move the device clock.)
QVariantMap parseSysGeneral(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"SystemGeneral", &n))
        return {};
    QVariantMap v;
    for (const char *k : {"timeZone", "timeFormat", "year", "month", "day", "hour", "minute",
                          "second", "deviceId", "lockTime", "allowedTimes"})
        v.insert(QString::fromLatin1(k), int(n.num(QString::fromLatin1(k))));
    for (const char *k : {"loginLock", "syncTime", "isDst"})
        v.insert(QString::fromLatin1(k), int(n.num(QString::fromLatin1(k), -1)));
    v.insert(QStringLiteral("osdFormat"), n.str(u"osdFormat"));
    v.insert(QStringLiteral("language"), n.str(u"language"));
    v.insert(QStringLiteral("deviceName"), n.str(u"deviceName"));
    Node norm;
    if (parseTree(xml, u"Norm", &norm))
        v.insert(QStringLiteral("norm"), norm.str(u"norm"));
    return v;
}

namespace detail {
QByteArray sysGeneralHead()
{
    return "<SystemGeneral version=\"1.1\">";
}
} // namespace detail

// The Date & Time page compares the formats only when those ranges are there.
QVariantMap systemTimeRange(const QHash<QString, int> *a)
{
    const bool dateListed = hostHas(a, "dateFormat");
    return {{QStringLiteral("dateFormat"), dateListed ? (hostVal(a, "dateFormat") & 1) != 0 : true},
            {QStringLiteral("timeFormat"), hostVal(a, "timeFormat") > 0}};
}

QByteArray buildSystemTime(int, const QVariantMap &v)
{
    QByteArray b = sysGeneralHead();
    b += el("timeZone", v.value(QStringLiteral("timeZone")).toInt());
    b += el("osdFormat", v.value(QStringLiteral("osdFormat")).toString());
    b += el("timeFormat", v.value(QStringLiteral("timeFormat")).toInt());
    const int year = v.value(QStringLiteral("year")).toInt();
    b += el("year", year);
    // The writer sends the rest of the clock only for a non-zero year.
    if (year != 0)
        for (const char *k : {"month", "day", "hour", "minute", "second"})
            b += el(k, v.value(QString::fromLatin1(k)).toInt());
    return wrap(b + "</SystemGeneral>");
}

QByteArray buildLoginLock(int, const QVariantMap &v)
{
    QByteArray b = sysGeneralHead();
    b += el("year", 0);
    const int lock = v.value(QStringLiteral("loginLock")).toInt();
    if (lock != -1)
        b += el("loginLock", lock);
    return wrap(b + "</SystemGeneral>");
}

QByteArray buildDeviceName(int, const QVariantMap &v)
{
    QByteArray b = sysGeneralHead();
    b += el("year", 0);
    b += el("deviceName", v.value(QStringLiteral("deviceName")).toString());
    b += el("deviceNameOnly", 1);
    return wrap(b + "</SystemGeneral>");
}

// Dst: <Dst><enable/><offset/> (hours) and for start and end
// <xMonth/><xWeekIndex/> (1-4, 5 = last) <xWeekday/> (Sunday. Saturday)
// <xHour/><xMinute/><xSecond/>. The writer always sends every field; the
// reply's trailing <version> isn't written.
namespace detail {
const char *const kWeekdays[] = {"Sunday", "Monday", "Tuesday", "Wednesday",
                                 "Thursday", "Friday", "Saturday"};
const char *const kDstEdge[] = {"start", "end"};
} // namespace detail

QVariantMap parseDst(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"Dst", &n))
        return {};
    QVariantMap v{{QStringLiteral("enable"), n.num(u"enable") != 0},
                  {QStringLiteral("offset"), int(n.num(u"offset"))}};
    for (const char *edge : kDstEdge) {
        const QString e = QString::fromLatin1(edge);
        QVariantMap r;
        r.insert(QStringLiteral("month"), int(n.num(e + QLatin1String("Month"))));
        r.insert(QStringLiteral("index"), int(n.num(e + QLatin1String("WeekIndex"))));
        int wd = 0;
        const QString name = n.str(e + QLatin1String("Weekday"));
        for (int i = 0; i < 7; ++i)
            if (name.compare(QLatin1String(kWeekdays[i]), Qt::CaseInsensitive) == 0)
                wd = i;
        r.insert(QStringLiteral("weekday"), wd);
        r.insert(QStringLiteral("hour"), int(n.num(e + QLatin1String("Hour"))));
        r.insert(QStringLiteral("min"), int(n.num(e + QLatin1String("Minute"))));
        r.insert(QStringLiteral("second"), int(n.num(e + QLatin1String("Second"))));
        v.insert(e, r);
    }
    return v;
}

QByteArray buildDst(int, const QVariantMap &v)
{
    QByteArray b = "<Dst version=\"1.1\">";
    b += el("enable", v.value(QStringLiteral("enable")).toBool() ? 1 : 0);
    b += el("offset", v.value(QStringLiteral("offset")).toInt());
    for (const char *edge : kDstEdge) {
        const QVariantMap r = v.value(QString::fromLatin1(edge)).toMap();
        const QByteArray e(edge);
        b += el((e + "Month").constData(), r.value(QStringLiteral("month")).toInt());
        b += el((e + "WeekIndex").constData(), r.value(QStringLiteral("index")).toInt());
        b += el((e + "Weekday").constData(),
                QString::fromLatin1(kWeekdays[qBound(0, r.value(QStringLiteral("weekday")).toInt(), 6)]));
        b += el((e + "Hour").constData(), r.value(QStringLiteral("hour")).toInt());
        b += el((e + "Minute").constData(), r.value(QStringLiteral("min")).toInt());
        b += el((e + "Second").constData(), r.value(QStringLiteral("second")).toInt());
    }
    return wrap(b + "</Dst>");
}

// Ntp: <Ntp><enable/><server/><synchronizeInterval/> (minutes) <port/></Ntp>,
// all four always written. max/60 = 60-65535. Its server list and the
// custom-server rule /^[a-zA-Z0-9%+\-@.:/_]+$/ are in ntpRange.
QVariantMap parseNtp(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"Ntp", &n))
        return {};
    return {{QStringLiteral("enable"), n.num(u"enable") != 0},
            {QStringLiteral("server"), n.str(u"server")},
            {QStringLiteral("interval"), int(n.num(u"synchronizeInterval"))},
            {QStringLiteral("port"), int(n.num(u"port"))}};
}

QByteArray buildNtp(int, const QVariantMap &v)
{
    QByteArray b = "<Ntp version=\"1.1\">";
    b += el("enable", v.value(QStringLiteral("enable")).toBool() ? 1 : 0);
    b += el("server", v.value(QStringLiteral("server")).toString());
    b += el("synchronizeInterval", v.value(QStringLiteral("interval")).toInt());
    b += el("port", v.value(QStringLiteral("port")).toInt());
    return wrap(b + "</Ntp>");
}

QVariantMap ntpRange(const QHash<QString, int> *)
{
    return {{QStringLiteral("servers"),
             QStringList{QStringLiteral("pool.ntp.org"), QStringLiteral("time.windows.com"),
                         QStringLiteral("time-a.nist.gov"), QStringLiteral("time-b.nist.gov"),
                         QStringLiteral("time-nw.nist.gov")}},
            {QStringLiteral("serverPattern"), QStringLiteral("^[a-zA-Z0-9%+\\-@.:/_]+$")},
            {QStringLiteral("portMin"), 1},
            {QStringLiteral("portMax"), 65535},
            {QStringLiteral("intervalMin"), 3600 / 60},
            {QStringLiteral("intervalMax"), 3932100 / 60}};
}

// This computer's time as the device wants it
//   - transitions of the local year (offset changes from local Jan 1 to the
//     next Jan 1); DST start = the one entering daylight time, end = leaving.
//   - none and not in DST now: DST off. offset (minutes) 30 counts as 1 hour,
//     otherwise offset/60, which must be 1 or 2.
//   - each of 7 years from this one must have exactly one start and one end,
//     the standard offset never changing; their wall times BEFORE the
//     transition must share month, weekday, hour, minute and second, and
//     either all fall in the month's last week (index 5) or all in the same
//     ceil(day/7) week. Otherwise the rule is unsupported: DST off and
//     timeZone = -current UTC offset.
//   - timeZone = -standard offset; weekday Sunday = 0.
//   When the computer has no DST rule the device's own rule is kept with
//   enable = false.
//   - the time: local wall clock, timeFormat 24h ? 0 : 1, dateFormat from the
//     system locale.
namespace detail {

struct DstRuleError {};

QList<QTimeZone::OffsetData> yearTransitions(const QTimeZone &tz, int year)
{
    const QDateTime from = QDate(year, 1, 1).startOfDay(tz);
    const QDateTime to = QDate(year + 1, 1, 1).startOfDay(tz);
    QList<QTimeZone::OffsetData> out;
    const auto all = tz.transitions(from, to.addMSecs(-1));
    for (const auto &t : all) {
        if (t.atUtc < from || t.atUtc >= to)
            continue;
        if (tz.offsetFromUtc(t.atUtc.addMSecs(-1)) == t.offsetFromUtc)
            continue;
        out << t;
    }
    return out;
}

QVariantMap ruleFor(const QList<QDateTime> &walls)
{
    const QDateTime &t = walls.first();
    bool same = true, last = true, sameIdx = true;
    const int idx = (t.date().day() + 6) / 7;
    for (const QDateTime &w : walls) {
        same = same && w.date().month() == t.date().month()
               && w.date().dayOfWeek() == t.date().dayOfWeek() && w.time().hour() == t.time().hour()
               && w.time().minute() == t.time().minute() && w.time().second() == t.time().second();
        last = last && w.date().day() + 7 > w.date().daysInMonth();
        sameIdx = sameIdx && (w.date().day() + 6) / 7 == idx;
    }
    if (!same || !(last || sameIdx))
        throw DstRuleError{};
    return {{QStringLiteral("month"), t.date().month()},
            {QStringLiteral("index"), last ? 5 : idx},
            {QStringLiteral("weekday"), t.date().dayOfWeek() % 7},
            {QStringLiteral("hour"), t.time().hour()},
            {QStringLiteral("min"), t.time().minute()},
            {QStringLiteral("second"), t.time().second()}};
}

QVariantMap boardDstConfig(const QDateTime &now, const QTimeZone &tz)
{
    const int year = now.toTimeZone(tz).date().year();
    const int standard = tz.standardTimeOffset(now);
    const auto trans = yearTransitions(tz, year);
    auto dstAt = [&](const QDateTime &utc) { return tz.daylightTimeOffset(utc); };
    if (trans.isEmpty() && !tz.isDaylightTime(now))
        return {{QStringLiteral("enable"), false}};
    // The DST amount at the start, else just before the end, else the current
    // one.
    int offsetSecs = tz.daylightTimeOffset(now);
    const QTimeZone::OffsetData *startT = nullptr, *endT = nullptr;
    for (const auto &t : trans) {
        if (!startT && dstAt(t.atUtc.addMSecs(-1)) == 0 && dstAt(t.atUtc) != 0)
            startT = &t;
        if (!endT && dstAt(t.atUtc.addMSecs(-1)) != 0 && dstAt(t.atUtc) == 0)
            endT = &t;
    }
    if (startT)
        offsetSecs = dstAt(startT->atUtc);
    else if (endT)
        offsetSecs = dstAt(endT->atUtc.addMSecs(-1));
    const int offsetMin = offsetSecs / 60;
    if (offsetMin != 30 && offsetMin % 60 != 0)
        throw DstRuleError{};
    const int hours = offsetMin == 30 ? 1 : offsetMin / 60;
    if (hours != 1 && hours != 2)
        throw DstRuleError{};
    QList<QDateTime> starts, ends;
    for (int y = year; y < year + 7; ++y) {
        const auto h = y == year ? trans : yearTransitions(tz, y);
        if (h.size() != 2)
            throw DstRuleError{};
        const QDateTime *start = nullptr, *end = nullptr;
        QDateTime walls[2];
        for (int i = 0; i < 2; ++i) {
            const QDateTime at = h[i].atUtc, before = at.addMSecs(-1);
            if (tz.standardTimeOffset(before) != standard || tz.standardTimeOffset(at) != standard)
                throw DstRuleError{};
            // The transition instant on the old offset's clock.
            walls[i] = at.toOffsetFromUtc(tz.offsetFromUtc(before));
            const int was = dstAt(before), is = dstAt(at);
            if (was == 0 && is == offsetSecs)
                start = &walls[i];
            else if (was == offsetSecs && is == 0)
                end = &walls[i];
        }
        if (!start || !end)
            throw DstRuleError{};
        starts << *start;
        ends << *end;
    }
    return {{QStringLiteral("enable"), true},
            {QStringLiteral("offset"), hours},
            {QStringLiteral("start"), ruleFor(starts)},
            {QStringLiteral("end"), ruleFor(ends)}};
}

QVariantMap disabledEdge(const QVariantMap &e)
{
    QVariantMap r{{QStringLiteral("month"), 1}, {QStringLiteral("index"), 1},
                  {QStringLiteral("weekday"), 0}, {QStringLiteral("hour"), 0},
                  {QStringLiteral("min"), 0}, {QStringLiteral("second"), 0}};
    for (auto it = e.constBegin(); it != e.constEnd(); ++it)
        r.insert(it.key(), it.value());
    return r;
}

} // namespace detail

QVariantMap localTimeSync(const QDateTime &now, const QTimeZone &tz, const QVariantMap &deviceDst,
                          const QString &dateFormat, bool use24Hour)
{
    QVariantMap dst;
    bool supported = true;
    int timeZone = -tz.standardTimeOffset(now);
    try {
        dst = boardDstConfig(now, tz);
    } catch (const DstRuleError &) {
        supported = false;
        timeZone = -tz.offsetFromUtc(now);
        dst = {{QStringLiteral("enable"), false}};
    }
    if (!dst.value(QStringLiteral("enable")).toBool()) {
        // Over the device's rule (or the defaults).
        const QVariantMap base = deviceDst.isEmpty() ? dst : deviceDst;
        dst = {{QStringLiteral("enable"), false},
               {QStringLiteral("offset"), base.value(QStringLiteral("offset"), 1).toInt()},
               {QStringLiteral("start"), disabledEdge(base.value(QStringLiteral("start")).toMap())},
               {QStringLiteral("end"), disabledEdge(base.value(QStringLiteral("end")).toMap())}};
    }
    const QDateTime local = now.toTimeZone(tz);
    const QVariantMap time{{QStringLiteral("timeZone"), timeZone},
                           {QStringLiteral("osdFormat"), dateFormat},
                           {QStringLiteral("timeFormat"), use24Hour ? 0 : 1},
                           {QStringLiteral("year"), local.date().year()},
                           {QStringLiteral("month"), local.date().month()},
                           {QStringLiteral("day"), local.date().day()},
                           {QStringLiteral("hour"), local.time().hour()},
                           {QStringLiteral("minute"), local.time().minute()},
                           {QStringLiteral("second"), local.time().second()},
                           {QStringLiteral("isDst"), supported && tz.isDaylightTime(now) ? 1 : 0}};
    return {{QStringLiteral("time"), time}, {QStringLiteral("dst"), dst},
            {QStringLiteral("supported"), supported}};
}

// The order of day, month and year in the locale's short date (MDY, YMD,
// anything else DMY).
QString boardDateFormat(const QString &shortDatePattern)
{
    const qsizetype d = shortDatePattern.indexOf(QLatin1Char('d'));
    const qsizetype m = shortDatePattern.indexOf(QLatin1Char('M'));
    const qsizetype y = shortDatePattern.indexOf(QLatin1Char('y'));
    if (m >= 0 && d >= 0 && m < d && (y < 0 || d < y))
        return QStringLiteral("MDY");
    if (y >= 0 && m >= 0 && y < m)
        return QStringLiteral("YMD");
    return QStringLiteral("DMY");
}

// ---- Network: local link 76/77, UPnP 97/98, DDNS 40/41, P2P (UID) 210/211,
// HyBridge 682/683 ----
//  Host <upnp> when listed is the answer; else every device type but 8 (base)
//  and 126.
//  Host <ddnsCfg> when listed.
//  Host <p2pCfg> bits 2/1/0 when listed.
//  Host <netSecurity> bit 0.
//  Host <hybridgeVersion> bit 0.
//  <netPort> bit 6. Upnp, ddns, netPort = any of the
//  media/http/https/onvif/rtsp/rtmp port supports.
// Advanced Network Settings with UPnP (upnp.ver), the UID switch and DDNS
// (ddns.ver), then HyBridge Mode (hybridge.ver and an NVR).
namespace detail {
bool hostHas(const QHash<QString, int> *a, const char *key)
{
    return a && a->contains(QString::fromLatin1(key));
}
int hostVal(const QHash<QString, int> *a, const char *key)
{
    return a ? a->value(QString::fromLatin1(key)) : 0;
}
} // namespace detail

// LocalLink: <Dhcp><enable/></Dhcp>
// <AutoDns><enable/></AutoDns><Ip><ip/><mask/><mac/><gateway/></Ip>
// <Dns><dns1/><dns2/></Dns>, every element always written. JSON: type "DHCP"
// = Dhcp enable 1, "Static" = 0; dns.auto = AutoDns enable.
QVariantMap parseLocalLink(const QByteArray &xml)
{
    Node dhcp, autoDns, ip, dns;
    if (!parseTree(xml, u"Ip", &ip))
        return {};
    parseTree(xml, u"Dhcp", &dhcp);
    parseTree(xml, u"AutoDns", &autoDns);
    parseTree(xml, u"Dns", &dns);
    return {{QStringLiteral("type"), dhcp.num(u"enable") != 0 ? QStringLiteral("DHCP") : QStringLiteral("Static")},
            {QStringLiteral("ip"), ip.str(u"ip")},
            {QStringLiteral("mask"), ip.str(u"mask")},
            {QStringLiteral("gateway"), ip.str(u"gateway")},
            {QStringLiteral("mac"), ip.str(u"mac")},
            {QStringLiteral("dnsAuto"), autoDns.num(u"enable") != 0},
            {QStringLiteral("dns1"), dns.str(u"dns1")},
            {QStringLiteral("dns2"), dns.str(u"dns2")}};
}

QByteArray buildLocalLink(int, const QVariantMap &v)
{
    auto s = [&v](const char *k) { return v.value(QString::fromLatin1(k)).toString(); };
    QByteArray b = "<Dhcp version=\"1.1\">";
    b += el("enable", s("type") == QLatin1String("DHCP") ? 1 : 0);
    b += "</Dhcp><AutoDns version=\"1.1\">";
    b += el("enable", v.value(QStringLiteral("dnsAuto")).toBool() ? 1 : 0);
    b += "</AutoDns><Ip version=\"1.1\">";
    b += el("ip", s("ip")) + el("mask", s("mask")) + el("mac", s("mac")) + el("gateway", s("gateway"));
    b += "</Ip><Dns version=\"1.1\">";
    b += el("dns1", s("dns1")) + el("dns2", s("dns2"));
    return wrap(b + "</Dns>");
}

// Ability netPort.ver > 0 &&. The profile comes from Reolink's cloud by UID,
// which we don't query: a SIM camera stays without the page.
bool localLinkSupported(const QHash<QString, int> *a)
{
    const QVariantMap r = netPortRange(a);
    const bool netPort = r.value(QStringLiteral("supportServer")).toBool()
                         || r.value(QStringLiteral("supportHttp")).toBool()
                         || r.value(QStringLiteral("supportHttps")).toBool()
                         || r.value(QStringLiteral("supportRtsp")).toBool()
                         || r.value(QStringLiteral("supportOnvif")).toBool()
                         || r.value(QStringLiteral("supportRtmp")).toBool();
    const bool sim = (hostVal(a, "mobComVersion") >> 1) & 1;
    return netPort && !sim;
}

// Read-only on a battery camera, a floodlight (BC type 11), a Home Hub
// camera, an uninitialized device or a non-admin user; the page checks the
// user.
QVariantMap localLinkRange(const QHash<QString, int> *a)
{
    const int type = a ? a->value(kDeviceTypeKey) : 0;
    return {{QStringLiteral("editable"), !(hostVal(a, "battery") > 0) && type != 11}};
}

// Upnp: <Upnp><enable/></Upnp>.
namespace detail {
QVariantMap parseEnableOnly(const QByteArray &xml, QStringView root)
{
    Node n;
    if (!parseTree(xml, root, &n))
        return {};
    return {{QStringLiteral("enable"), n.num(u"enable") != 0}};
}
} // namespace detail

QVariantMap parseUpnp(const QByteArray &xml) { return parseEnableOnly(xml, u"Upnp"); }

QByteArray buildUpnp(int, const QVariantMap &v)
{
    return wrap("<Upnp version=\"1.1\">" + el("enable", v.value(QStringLiteral("enable")).toBool() ? 1 : 0)
                + "</Upnp>");
}

bool upnpSupported(const QHash<QString, int> *a)
{
    if (hostHas(a, "upnp"))
        return hostVal(a, "upnp") != 0;
    const int type = a ? a->value(kDeviceTypeKey) : 0;
    return type != 8 && type != 126;
}

// Ddns: <Ddns><enable/><ddnsType/> <ddnsName/><userName/><password/></Ddns>,
// all always written. Swann, dyndns, peatnuts, 3322, no-ip (JSON names swann,
// dyndns, peatnuts, 3322, noip; all five are the JSON range). Name 128 bytes,
// user 32. userName and password 0-127 without \/'" `^$?;<>|&.
QVariantMap parseDdns(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"Ddns", &n))
        return {};
    return {{QStringLiteral("enable"), n.num(u"enable") != 0},
            {QStringLiteral("type"), n.str(u"ddnsType")},
            {QStringLiteral("domainName"), n.str(u"ddnsName")},
            {QStringLiteral("userName"), n.str(u"userName")},
            {QStringLiteral("password"), n.str(u"password")}};
}

QByteArray buildDdns(int, const QVariantMap &v)
{
    QByteArray b = "<Ddns version=\"1.1\">";
    b += el("enable", v.value(QStringLiteral("enable")).toBool() ? 1 : 0);
    b += el("ddnsType", v.value(QStringLiteral("type")).toString());
    b += el("ddnsName", v.value(QStringLiteral("domainName")).toString());
    b += el("userName", v.value(QStringLiteral("userName")).toString());
    b += el("password", v.value(QStringLiteral("password")).toString());
    return wrap(b + "</Ddns>");
}

bool ddnsSupported(const QHash<QString, int> *a)
{
    if (hostHas(a, "ddnsCfg"))
        return hostVal(a, "ddnsCfg") != 0;
    return !(hostVal(a, "battery") > 0);
}

QVariantMap ddnsRange(const QHash<QString, int> *)
{
    return {{QStringLiteral("types"), QStringList{QStringLiteral("swann"), QStringLiteral("dyndns"),
                                                  QStringLiteral("peatnuts"), QStringLiteral("3322"),
                                                  QStringLiteral("no-ip")}},
            {QStringLiteral("domainChars"),
             QStringLiteral("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_-.")},
            {QStringLiteral("domainMax"), 127},
            {QStringLiteral("userMax"), 127},
            {QStringLiteral("passwordMax"), 127},
            {QStringLiteral("forbidden"), QStringLiteral("\\/'\" `^$?;<>|&")}};
}

// PTOP: <PTOP><enable/><port/><domainName/> </PTOP>, all three always
// written. The UID switch writes only enable.
QVariantMap parseP2p(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"PTOP", &n))
        return {};
    return {{QStringLiteral("enable"), n.num(u"enable") != 0},
            {QStringLiteral("port"), int(n.num(u"port"))},
            {QStringLiteral("domainName"), n.str(u"domainName")}};
}

QByteArray buildP2p(int, const QVariantMap &v)
{
    QByteArray b = "<PTOP version=\"1.1\">";
    b += el("enable", v.value(QStringLiteral("enable")).toBool() ? 1 : 0);
    b += el("port", v.value(QStringLiteral("port")).toInt());
    b += el("domainName", v.value(QStringLiteral("domainName")).toString());
    return wrap(b + "</PTOP>");
}

QVariantMap p2pRange(const QHash<QString, int> *a)
{
    if (hostHas(a, "p2pCfg")) {
        const int bits = hostVal(a, "p2pCfg");
        return {{QStringLiteral("supportEnable"), bool(bits & 4)},
                {QStringLiteral("supportPort"), bool(bits & 2)},
                {QStringLiteral("supportDomainName"), bool(bits & 1)}};
    }
    return {{QStringLiteral("supportEnable"), hostVal(a, "@user.network.ptop") != 0},
            {QStringLiteral("supportPort"), false},
            {QStringLiteral("supportDomainName"), false}};
}

// hybridge: <hybridge><enable/></hybridge>. The NVR restarts either way.
QVariantMap parseHybridge(const QByteArray &xml) { return parseEnableOnly(xml, u"hybridge"); }

QByteArray buildHybridge(int, const QVariantMap &v)
{
    return wrap("<hybridge version=\"1.1\">" + el("enable", v.value(QStringLiteral("enable")).toBool() ? 1 : 0)
                + "</hybridge>");
}

bool hybridgeSupported(const QHash<QString, int> *a)
{
    const int type = a ? a->value(kDeviceTypeKey) : 0;
    return (hostVal(a, "hybridgeVersion") & 1) && (type == 3 || type == 5);
}

// ---- HTTPS certificate (455 read, 456 write) ------------------------------
// Read: the root's children certName and keyName (128 bytes each) and enable,
// matched case-insensitively. The RLN8-410 with its self-signed certificate
// replies enable 0 and empty names. Write (0xa104 bytes: action, cert, key,
// certName, keyName, so cert and key are the files' bytes in base64).
//   import: <certificateInfo version="1.1"><option>import</option><cert/>
//           <certName/><key/><keyName/></certificateInfo>
//   clear: <certificateInfo
//   version="1.1"><option>clear</option></certificateInfo> Gate:
//   httpsCert.ver = host <netSecurity> bit 0.
QVariantMap parseHttpsCert(const QByteArray &xml)
{
    if (!xml.contains("certName") && !xml.contains("keyName") && !xml.contains("enable"))
        return {};
    return {{QStringLiteral("enable"), leafInt(xml, QLatin1String("enable")) > 0},
            {QStringLiteral("certName"), firstLeaf(xml, QLatin1String("certName"))},
            {QStringLiteral("keyName"), firstLeaf(xml, QLatin1String("keyName"))}};
}

QByteArray buildHttpsCert(int, const QVariantMap &v)
{
    QByteArray b = "<certificateInfo version=\"1.1\">";
    if (v.value(QStringLiteral("action")).toString() == QLatin1String("import")) {
        b += el("option", QStringLiteral("import"));
        b += el("cert", v.value(QStringLiteral("cert")).toString());
        b += el("certName", v.value(QStringLiteral("certName")).toString());
        b += el("key", v.value(QStringLiteral("key")).toString());
        b += el("keyName", v.value(QStringLiteral("keyName")).toString());
    } else {
        b += el("option", QStringLiteral("clear"));
    }
    return wrap(b + "</certificateInfo>");
}

bool httpsCertSupported(const QHash<QString, int> *a)
{
    return hostVal(a, "netSecurity") & 1;
}

QVariantMap httpsCertRange(const QHash<QString, int> *)
{
    // Base64 text up to 0x5000 - 1 characters, names up to 0x80 - 1 (it
    // truncates; this client refuses instead).
    return {{QStringLiteral("maxData"), 0x5000 - 1}, {QStringLiteral("maxName"), 0x80 - 1}};
}

// ---- Users (cmd 58 read, 59 write; host scope) ----------------------------
//  The reply has <AbilitySuppport> and
//  <UserList><User><userId/><userName/><userLevel/>
//  <validpassword/><loginState/><userSetState/></User>…; Its range: userName
//  1..31 and password 7..31 characters, from fixed character lists.
//  For each user userName and password (32 bytes each), userLevel "admin" ->
//  1 else 0, action add 1 / delete 2 / modify 3 / none 0. The writer sends
//  <UserList version="1.1"> then per user <User><userName/><nickname/>
//  <password/><userLevel/><userSetState/></User> (the page never sets them),
//  with the same login-user <Extension>.
//  * the pages send every user, the one changed carrying its action and the
//    rest "none". The multi-user page needs the login DeviceInfo <userVer> >=
//    1; repeaters, floodlights, plugs and battery devices get the single
//    "Change Password" page instead.

namespace detail {
QString loginUser(const QVariantMap &v)
{
    return v.value(QStringLiteral("@loginUser")).toString();
}
} // namespace detail

QVariantMap parseUserCfg(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"UserList", &n))
        return {};
    QVariantList users;
    for (const Node &c : n.children) {
        if (c.name.compare(u"User", Qt::CaseInsensitive) != 0)
            continue;
        const qint64 level = c.num(u"userLevel", -1);
        if (level != 0 && level != 1)
            continue;
        QVariantMap u;
        u.insert(QStringLiteral("userName"), c.str(u"userName"));
        u.insert(QStringLiteral("userLevel"), level == 1 ? QStringLiteral("admin") : QStringLiteral("normal"));
        u.insert(QStringLiteral("loginState"), int(c.num(u"loginState")));
        users.append(u);
    }
    return {{QStringLiteral("user"), users}};
}

QByteArray buildUserCfg(int, const QVariantMap &v)
{
    QByteArray b = "<UserList version=\"1.1\">";
    const QVariantList users = v.value(QStringLiteral("user")).toList();
    for (const QVariant &it : users) {
        const QVariantMap u = it.toMap();
        const QString action = u.value(QStringLiteral("action")).toString();
        const bool known = action == QLatin1String("add") || action == QLatin1String("delete")
                           || action == QLatin1String("modify");
        b += "<User>";
        b += el("userName", u.value(QStringLiteral("userName")).toString().left(31));
        b += el("nickname", QString());
        b += el("password", u.value(QStringLiteral("password")).toString().left(31));
        b += el("userLevel", u.value(QStringLiteral("userLevel")).toString() == QLatin1String("admin") ? 1 : 0);
        b += el("userSetState", known ? action : QStringLiteral("none"));
        b += "</User>";
    }
    return wrap(b + "</UserList>");
}

QByteArray userCfgExtension(int, const QVariantMap &v)
{
    return "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<Extension version=\"1.1\">\n"
           + el("userName", loginUser(v)) + "\n</Extension>\n";
}

namespace detail {
int abilityValue(const QHash<QString, int> *a, QLatin1String key);
}

QVariantMap userCfgRange(const QHash<QString, int> *a)
{
    // battery: host <battery>.
    const int type = a ? a->value(kDeviceTypeKey) : 0;
    const bool single = type == 9 || type == 11 || type == 14 || (a && a->value(QStringLiteral("battery")) > 0);
    const int ver = a ? a->value(kUserVerKey) : 0;
    QVariantMap r;
    r.insert(QStringLiteral("multiUser"), !single && ver >= 1);
    const int userBits = abilityValue(a, QLatin1String("user"));
    const bool nvr = type == 3 || type == 5;
    r.insert(QStringLiteral("deviceShare"), (userBits & (nvr ? 0x08 : 0x02)) != 0);
    r.insert(QStringLiteral("maxUsers"), 20); // >= 20 -> max tip
    // The Home Hub's settings template gives the advanced-settings group
    // (users, lockout) to psd-super only.
    r.insert(QStringLiteral("homeHub"), type == 13);
    r.insert(QStringLiteral("userName"),
             QVariantMap{{QStringLiteral("min"), 1}, {QStringLiteral("max"), 31},
                         {QStringLiteral("whiteList"),
                          QStringLiteral("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ@%*_-+. ")}});
    r.insert(QStringLiteral("password"),
             QVariantMap{{QStringLiteral("min"), 8}, {QStringLiteral("max"), 31},
                         {QStringLiteral("whiteList"),
                          QStringLiteral("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"
                                         "!\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~ ")}});
    return r;
}

// ---- A camera's password through its NVR / hub (cmd 59 on the channel) ----
//  Is never true through an NVR or hub (see BaichuanFeaturesGates.cpp); this
//  client's channel rows are the IPC channels (cmd 145 without <IOTInfo>).
//  * the screen: only for the login user named "admin" on a password-mode
//    device; else "Login denied." and back.
//  [{action: modify, userName, password}]} through the channel's
//  configurator. userName is the login user's.
//  * the cmd-59 writer builds the same <UserList> as the host page, and its
//    <Extension> has <userName> (the login user) then <channelId> when the
//    channel is >= 0. Nothing is read first, so this feature only writes.

bool chPasswordSupported(const QHash<QString, int> *a)
{
    return (abilityValue(a, QLatin1String("host.user")) & 0x80) != 0;
}

QVariantMap chPasswordRange(const QHash<QString, int> *a)
{
    QVariantMap r = userCfgRange(a);
    r.insert(QStringLiteral("passwordMode"), !(a && (a->value(kAuthModeKey) == 1 || a->value(kAuthModeKey) == 2)));
    return r;
}

QByteArray chPasswordExtension(int channel, const QVariantMap &v)
{
    QByteArray b = "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<Extension version=\"1.1\">\n"
                   + el("userName", loginUser(v)) + "\n";
    if (channel >= 0)
        b += el("channelId", channel) + "\n";
    return b + "</Extension>\n";
}

// ---- Online users (cmd 120 read; host scope) ------------------------------
// <OnlineUserList><OnlineUser><userId/><sessionId/><userName/><userLevel/>
// <ipAddress/><macAddress/><enableOutoffLine/><isOnline/></OnlineUser>…
// (isOnline -> onlineState). The user page marks a user online when one of
// these has its name and onlineState, and lists their IP addresses (not '' or
// "unknow"). A user is never forced off (cmd 121).
QVariantMap parseOnlineUsers(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"OnlineUserList", &n))
        return {};
    QVariantList list;
    for (const Node &c : n.children) {
        if (c.name.compare(u"OnlineUser", Qt::CaseInsensitive) != 0)
            continue;
        QVariantMap u;
        u.insert(QStringLiteral("userName"), c.str(u"userName"));
        u.insert(QStringLiteral("userLevel"), c.num(u"userLevel") == 1 ? QStringLiteral("admin") : QStringLiteral("normal"));
        u.insert(QStringLiteral("ipAddress"), c.str(u"ipAddress"));
        u.insert(QStringLiteral("sessionId"), c.str(u"sessionId"));
        u.insert(QStringLiteral("onlineState"), c.num(u"isOnline") != 0);
        list.append(u);
    }
    return {{QStringLiteral("onlineUser"), list}};
}

QByteArray buildNothing(int, const QVariantMap &)
{
    return {};
}

// ---- Administration: auto reboot (cmd 101 read, 100 write; host) ----------
// Saturday. 's range.weekday lists everyday, sunday. saturday. Read verified
// on the RLN8-410: wire 101 answers <AutoReboot
// version="1.1"><enable>1</enable><weekDay>Sunday</weekDay>
// <hour>2</hour><minute>0</minute><second>0</second></AutoReboot>. Day names
// are the schedule's kWeekDays.

QVariantMap parseAutoReboot(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"AutoReboot", &n))
        return {};
    const QString wd = n.str(u"weekDay");
    int day = 0;
    for (int i = 0; i < 7; ++i)
        if (wd.compare(QLatin1String(kWeekDays[i]), Qt::CaseInsensitive) == 0)
            day = i + 1;
    return {{QStringLiteral("enable"), n.num(u"enable") != 0},
            {QStringLiteral("weekDay"), day},
            {QStringLiteral("hour"), int(n.num(u"hour"))},
            {QStringLiteral("minute"), int(n.num(u"minute"))},
            {QStringLiteral("second"), int(n.num(u"second"))}};
}

QByteArray buildAutoReboot(int, const QVariantMap &v)
{
    const int day = v.value(QStringLiteral("weekDay")).toInt();
    const QString wd = day >= 1 && day <= 7 ? QString::fromLatin1(kWeekDays[day - 1]) : QStringLiteral("Everyday");
    return wrap("<AutoReboot version=\"1.1\">" + el("enable", v.value(QStringLiteral("enable")).toBool() ? 1 : 0)
                + el("weekDay", wd) + el("hour", v.value(QStringLiteral("hour")).toInt())
                + el("minute", v.value(QStringLiteral("minute")).toInt())
                + el("second", v.value(QStringLiteral("second")).toInt()) + "</AutoReboot>");
}

// ---- Administration: reboot (23) and restore (99) -------------------------
// With all flags, <Restore
// version="1.1"><all>1</all><keepPassword>N</keepPassword> </Restore> (one
// element per flag otherwise).
QByteArray buildRestore(bool keepPassword)
{
    return wrap("<Restore version=\"1.1\">" + el("all", 1) + el("keepPassword", keepPassword ? 1 : 0)
                + "</Restore>");
}

// The Administration page reads the device info (cmd 80) only to carry the
// range below; any reply will do.
QVariantMap parseMaintenance(const QByteArray &xml)
{
    if (xml.trimmed().isEmpty())
        return {};
    return {{QStringLiteral("loaded"), true}};
}

namespace detail {
bool abilityListed(const QHash<QString, int> *a, QLatin1String key)
{
    if (a)
        for (auto it = a->constBegin(); it != a->constEnd(); ++it)
            if (it.key().compare(key, Qt::CaseInsensitive) == 0)
                return true;
    return false;
}

int abilityValue(const QHash<QString, int> *a, QLatin1String key)
{
    if (a)
        for (auto it = a->constBegin(); it != a->constEnd(); ++it)
            if (it.key().compare(key, Qt::CaseInsensitive) == 0)
                return it.value();
    return 0;
}
} // namespace detail

// What the Restore screen reads, from the host ability.
// For these camera types each getter first wants the login DeviceInfo
// <sdCard> or <diskNum> >= 1, else 0.
// rebootChannels: the hub cameras whose page has Reboot (ch, 0): the
// channel's <reboot> != 0 when listed; unlisted, false on a battery device,
// else the channel's <battery> < 1.
QVariantMap maintenanceRange(const QHash<QString, int> *a)
{
    QVariantList rebootChannels;
    if (a) {
        const bool batteryDevice = abilityValue(a, QLatin1String("battery")) > 0;
        QHash<int, QHash<QString, int>> chans;
        for (auto it = a->constBegin(); it != a->constEnd(); ++it) {
            if (!it.key().startsWith(QLatin1String("ch")))
                continue;
            const int dot = it.key().indexOf(QLatin1Char('.'));
            bool ok = false;
            const int ch = it.key().mid(2, dot - 2).toInt(&ok);
            if (dot > 2 && ok)
                chans[ch].insert(it.key().mid(dot + 1), it.value());
        }
        QList<int> keys = chans.keys();
        std::sort(keys.begin(), keys.end());
        for (int ch : keys) {
            const auto &c = chans[ch];
            const bool yes = abilityListed(&c, QLatin1String("reboot"))
                                 ? abilityValue(&c, QLatin1String("reboot")) != 0
                                 : !batteryDevice && abilityValue(&c, QLatin1String("battery")) < 1;
            if (yes)
                rebootChannels << ch;
        }
    }
    const int type = a ? a->value(kDeviceTypeKey) : 0;
    const bool camera = type == 2 || type == 4 || type == 6 || type == 7 || type == 10 || type == 12;
    const bool storage = a && (a->value(kSdCardKey) != 0 || a->value(kDiskNumKey) >= 1);
    bool rec = false;
    if (camera && storage) {
        if (abilityListed(a, QLatin1String("recordCfg"))) {
            const int bits = abilityValue(a, QLatin1String("recordCfg"));
            rec = (bits & 0xff) != 0 || (bits & 0x20) || (bits & 0x40);
        } else {
            rec = !(abilityValue(a, QLatin1String("battery")) > 0);
        }
    }
    if (camera && !rec)
        rec = supportRf(a) && !supportEmailTask(a);
    return {{QStringLiteral("restoreKeepPassword"), (abilityValue(a, QLatin1String("user")) & 0x10) != 0},
            {QStringLiteral("wifi"), abilityValue(a, QLatin1String("wifi")) != 0},
            {QStringLiteral("record"), rec},
            {QStringLiteral("proximityCheck"), a && (a->value(kAuthTypeKey) & 0xf) != 0},
            {QStringLiteral("homeHub"), type == 13},
            {QStringLiteral("hubDeviceSwitch"), (abilityValue(a, QLatin1String("systemAbility")) & 1) != 0},
            {QStringLiteral("rebootChannels"), rebootChannels},
            {QStringLiteral("deviceType"), type}};
}

// ---- Firmware upgrade -----------------------------------------------------

// Step 0 of the upgrade session: <body><ConfigFileInfo
// version="1.1"><fileName> (the path after its last '/')
// <fileSize/><updateParameter/> (the JSON 'reset') <channelBits/>.
QByteArray upgradeFileInfoBody(const QString &fileName, qint64 fileSize, bool reset, quint64 channelBits)
{
    const QString base = fileName.section(QLatin1Char('/'), -1);
    return wrap("<ConfigFileInfo version=\"1.1\">" + el("fileName", base) + el("fileSize", fileSize)
                + el("updateParameter", qint64(reset ? 1 : 0))
                + "<channelBits>" + QByteArray::number(channelBits) + "</channelBits></ConfigFileInfo>");
}

// cmd 80 (host) / 318 (channel) <VersionInfo>.
QVariantMap parseFirmwareInfo(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"VersionInfo", &n))
        return {};
    return {{QStringLiteral("name"), n.str(u"name")},
            {QStringLiteral("model"), n.str(u"type")},
            {QStringLiteral("serialNo"), n.str(u"serialNumber")},
            {QStringLiteral("buildDay"), n.str(u"buildDay")},
            {QStringLiteral("hardwareVer"), n.str(u"hardwareVersion")},
            {QStringLiteral("cfgVer"), n.str(u"cfgVersion")},
            {QStringLiteral("firmwareVer"), n.str(u"firmwareVersion")},
            {QStringLiteral("pakSuffix"), n.str(u"pakSuffix")},
            {QStringLiteral("detail"), n.str(u"detail")},
            {QStringLiteral("itemNum"), n.str(u"itemNo")},
            {QStringLiteral("cc3200Ver"), n.str(u"cc3200Version")},
            {QStringLiteral("spVer"), n.str(u"spVersion")},
            {QStringLiteral("aiVersion"), n.str(u"aiVersion")}};
}

// Shows the Auto Upgrade switch when its ver > 0.
QVariantMap firmwareRange(const QHash<QString, int> *a)
{
    const int type = a ? a->value(kDeviceTypeKey) : 0;
    const bool hostOrHub = type == 3 || type == 5 || type == 13;
    const int upgrade = abilityValue(a, QLatin1String("upgrade"));
    const int aiHost = abilityValue(a, QLatin1String("aiUpdateAbility"));
    const int aiCh0 = abilityListed(a, QLatin1String("ch0.aiUpdateAbility"))
                          ? abilityValue(a, QLatin1String("ch0.aiUpdateAbility"))
                          : aiHost;
    return {{QStringLiteral("autoUpdate"), abilityValue(a, QLatin1String("autoUpdate")) > 0},
            {QStringLiteral("noAck"), (upgrade & 1) != 0},
            {QStringLiteral("speedControl"), (upgrade & 2) != 0},
            {QStringLiteral("homeHub"), type == 13},
            {QStringLiteral("hubDeviceSwitch"), (abilityValue(a, QLatin1String("systemAbility")) & 1) != 0},
            {QStringLiteral("hostOrHub"), hostOrHub},
            {QStringLiteral("aiUpdate"), ((hostOrHub ? aiHost : aiCh0) & 1) != 0}};
}

// Auto update (195/196): <AutoUpdate version="1.1"><enable/></AutoUpdate>.
QVariantMap parseAutoUpdate(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"AutoUpdate", &n))
        return {};
    return {{QStringLiteral("enable"), n.num(u"enable") != 0}};
}

QByteArray buildAutoUpdate(int, const QVariantMap &v)
{
    return wrap("<AutoUpdate version=\"1.1\">"
                + el("enable", qint64(v.value(QStringLiteral("enable")).toBool() ? 1 : 0)) + "</AutoUpdate>");
}

bool autoUpdateSupported(const QHash<QString, int> *a)
{
    return abilityValue(a, QLatin1String("autoUpdate")) > 0;
}

int upgradeErrorCode(int status)
{
    switch (status) {
    case 401: return 2001;
    case 402: return 2002;
    case 403: return 2003;
    case 404: return 2004;
    case 408: return 2005;
    case 409: return 2006;
    case 410: return 2007;
    default: return 19;
    }
}

// Reolink's latest-firmware lookup: GET
// https://apis.reolink.com/v1.0/devices/roms/latests/ with uid (upper case),
// build (the current firmwareVer or aiVersion), mode=full,
// method=app, scene, language, qs=1.
QUrl latestRomUrl(const QString &uid, const QString &build, const QString &scene, const QString &language)
{
    QUrl u(QStringLiteral("https://apis.reolink.com/v1.0/devices/roms/latests/"));
    QUrlQuery q;
    q.addQueryItem(QStringLiteral("uid"), uid.toUpper());
    q.addQueryItem(QStringLiteral("build"), build);
    q.addQueryItem(QStringLiteral("mode"), QStringLiteral("full"));
    q.addQueryItem(QStringLiteral("method"), QStringLiteral("app"));
    q.addQueryItem(QStringLiteral("scene"), scene);
    q.addQueryItem(QStringLiteral("language"), language);
    q.addQueryItem(QStringLiteral("qs"), QStringLiteral("1"));
    u.setQuery(q);
    return u;
}

// The reply (version, board, changelog, files[type,url,name,crc,size,ver]):
// the first 'full' file with a url is the new firmware, its ver defaulting to
// the reply's version. Empty map: none newer.
QVariantMap parseLatestRom(const QByteArray &json)
{
    const QJsonObject o = QJsonDocument::fromJson(json).object();
    for (const QJsonValue &fv : o.value(QStringLiteral("files")).toArray()) {
        const QJsonObject f = fv.toObject();
        if (f.value(QStringLiteral("type")).toString() != QLatin1String("full")
            || f.value(QStringLiteral("url")).toString().isEmpty())
            continue;
        QString ver = f.value(QStringLiteral("ver")).toString();
        if (ver.isEmpty())
            ver = o.value(QStringLiteral("version")).toString();
        return {{QStringLiteral("url"), f.value(QStringLiteral("url")).toString()},
                {QStringLiteral("name"), f.value(QStringLiteral("name")).toString()},
                {QStringLiteral("size"), f.value(QStringLiteral("size")).toVariant().toLongLong()},
                {QStringLiteral("crc"), f.value(QStringLiteral("crc")).toVariant().toLongLong()},
                {QStringLiteral("ver"), ver},
                {QStringLiteral("changelog"), o.value(QStringLiteral("changelog")).toString()}};
    }
    return {};
}
// ---- Hub device migration -------------------------------------------------

// Wire 781 / 782 request: <deviceSwitchFile version="1.1"><type> deviceInfo |
// deviceConfig; the set adds <fileSize> (the file's length).
QByteArray switchDeviceFileBody(const QString &type, qint64 fileSize)
{
    QByteArray x = "<deviceSwitchFile version=\"1.1\">" + el("type", type);
    if (fileSize >= 0)
        x += el("fileSize", fileSize);
    return wrap(x + "</deviceSwitchFile>");
}

// Wire 784: <deviceSwitchStatus version="1.1"><status>success | fail.
QByteArray switchDeviceResultBody(bool success)
{
    return wrap("<deviceSwitchStatus version=\"1.1\">" + el("status", success ? QStringLiteral("success") : QStringLiteral("fail"))
                + "</deviceSwitchStatus>");
}

// The 781 reply's <fileSize>; -1 when absent.
qint64 parseSwitchDeviceFileSize(const QByteArray &xml)
{
    const QString v = firstLeaf(xml, QLatin1String("fileSize"));
    bool ok = false;
    const qint64 n = v.toLongLong(&ok);
    return ok ? n : -1;
}

// Wire 783 reply: <statusList><item><channelId/><uid/><name/> <status>offline
// | connecting | online</status></item>…</statusList> and the migration's own
// <status> idle | running | success | fail, which is polled.
QVariantMap parseSwitchDeviceStatus(const QByteArray &xml)
{
    QVariantMap out;
    QByteArray rest = xml;
    const int ls = xml.indexOf("<statusList>");
    const int le = xml.indexOf("</statusList>");
    QVariantList items;
    if (ls >= 0 && le > ls) {
        const QByteArray list = xml.mid(ls, le - ls);
        int from = 0;
        while (true) {
            const int a = list.indexOf("<item>", from);
            const int b = a < 0 ? -1 : list.indexOf("</item>", a);
            if (a < 0 || b < 0)
                break;
            const QByteArray it = list.mid(a, b - a);
            items << QVariantMap{{QStringLiteral("channelId"), leafInt(it, QLatin1String("channelId"))},
                                 {QStringLiteral("uid"), firstLeaf(it, QLatin1String("uid"))},
                                 {QStringLiteral("name"), firstLeaf(it, QLatin1String("name"))},
                                 {QStringLiteral("status"), firstLeaf(it, QLatin1String("status"))}};
            from = b;
        }
        rest = xml.left(ls) + xml.mid(le + 13);
    }
    out.insert(QStringLiteral("statusList"), items);
    const QString st = firstLeaf(rest, QLatin1String("status"));
    if (!st.isEmpty())
        out.insert(QStringLiteral("status"), st);
    return out;
}

// 441..447 -> 120 busy, 121 version low, 122 not same LAN, 123 resource
// insufficient, 124 new hub has devices, 125 old hub not checked, 126 file
// error. 0 for any other status.
int switchDeviceErrorCode(int wireStatus)
{
    return wireStatus >= 441 && wireStatus <= 447 ? wireStatus - 441 + 120 : 0;
}
} // namespace rl::bcfeatures
