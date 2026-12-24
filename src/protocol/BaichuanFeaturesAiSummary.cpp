// Hub / NVR "Smart Security Summary". The wire, gates and data shaping; the
// pages are src/ui/qml/pages/aisummary/, the requests
// DeviceManagerAiSummary.cpp.
// No body. <AiBox><totalCapacity/> <usedCapacity/></AiBox> <chnbits/>
// <boostAbility> = a comma list of alarmTask, searchTask, summaryReport,
// eventLog, TBIR, historySummary (bits 0..5; another name is logged "Unknown
// boostAbility" and skipped).
// Every <ability> child's text, a comma list (spaces trimmed) of
// alarmSummary, alarmTypes, frequentlyPeople, alarmTrend, alarmTypeSummary
// ("Unknown alility" otherwise).
#include "BaichuanFeatures.h"
#include "BaichuanFeaturesInternal.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QtAlgorithms>

#include <cmath>

namespace rl::bcfeatures {
using namespace detail;

namespace {
const Node *findNode(const Node &n, QStringView name)
{
    if (n.name.compare(name, Qt::CaseInsensitive) == 0)
        return &n;
    for (const Node &c : n.children)
        if (const Node *f = findNode(c, name))
            return f;
    return nullptr;
}

// The comma lists of 750 / 757: split on ',', spaces trimmed, only the
// names the x2s knows (case-insensitive), as the respond writes them.
QStringList knownNames(const QString &text, std::initializer_list<const char *> known)
{
    QStringList out;
    for (const QString &part : text.split(QLatin1Char(','))) {
        const QString p = part.trimmed();
        for (const char *k : known)
            if (p.compare(QLatin1String(k), Qt::CaseInsensitive) == 0 && !out.contains(QLatin1String(k)))
                out << QString::fromLatin1(k);
    }
    return out;
}
} // namespace

bool aiBoostSupported(const QHash<QString, int> *a)
{
    return hostVal(a, "AiBoost") & 1;
}

QVariantMap parseAiBoostInfo(const QByteArray &xml)
{
    Node body;
    if (!parseTree(xml, u"body", &body))
        return {};
    const Node *ab = findNode(body, u"boostAbility");
    const Node *box = findNode(body, u"AiBox");
    const Node *chn = findNode(body, u"chnbits");
    if (!ab && !box && !chn)
        return {};
    QStringList names;
    if (ab)
        names = knownNames(ab->text, {"alarmTask", "searchTask", "summaryReport", "eventLog", "TBIR", "historySummary"});
    // {aiBox, chnbits, boostAbility}}.
    QVariantMap range{{QStringLiteral("boostAbility"), names},
                      {QStringLiteral("chnbits"), chn ? chn->text.trimmed().toULongLong() : 0}};
    if (box)
        range.insert(QStringLiteral("aiBox"), QVariantMap{{QStringLiteral("totalCapacity"), box->num(u"totalCapacity")},
                                                          {QStringLiteral("usedCapacity"), box->num(u"usedCapacity")}});
    return {{QStringLiteral("range"), range}};
}

QVariantMap parseSummaryReportInfo(const QByteArray &xml)
{
    Node body;
    if (!parseTree(xml, u"body", &body))
        return {};
    const Node *sr = findNode(body, u"SummaryReport");
    if (!sr)
        sr = &body;
    QStringList names;
    bool any = false;
    for (const Node &c : sr->children) {
        if (c.name.compare(u"ability", Qt::CaseInsensitive) != 0)
            continue;
        any = true;
        for (const QString &n : knownNames(c.text, {"alarmSummary", "alarmTypes", "frequentlyPeople", "alarmTrend",
                                                    "alarmTypeSummary"}))
            if (!names.contains(n))
                names << n;
    }
    if (!any)
        return {};
    return {{QStringLiteral("range"), QVariantMap{{QStringLiteral("ability"), names}}}};
}

bool summaryReportStructured(const QVariantMap &summaryReportInfo)
{
    return summaryReportInfo.value(QStringLiteral("range")).toMap().value(QStringLiteral("ability")).toStringList().contains(
        QStringLiteral("alarmTypes"));
}

// <SummaryReport version="1.1"><queryParam/> (the name of the enum 1..5:
// alarmSummary, alarmTypes, frequentlyPeople, alarmTrend, alarmTypeSummary;
// any other value fails the request) <chnbits/> (u64) <startTime/> <endTime/>
// ("%04d-%02d-%02d %02d:%02d:%02d"), then <devices> only when an entry was
// written: per entry (64 slotList of 0x30)
// <deviceInfo><uid/><logicChnBitmap/></deviceInfo> when the uid is set and
// the bitmap isn't 0, else <deviceInfo><channelID/></deviceInfo> when the
// entry carries a channel.
QByteArray buildSummaryReportQuery(const QVariantMap &f)
{
    static const QStringList params{QStringLiteral("alarmSummary"), QStringLiteral("alarmTypes"),
                                    QStringLiteral("frequentlyPeople"), QStringLiteral("alarmTrend"),
                                    QStringLiteral("alarmTypeSummary")};
    const QString q = f.value(QStringLiteral("queryParam")).toString();
    if (!params.contains(q))
        return {};
    const auto time = [](const QString &s) {
        const QDateTime t = QDateTime::fromString(s, QStringLiteral("yyyy-MM-dd HH:mm:ss"));
        return t.isValid() ? t.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")) : QStringLiteral("0000-00-00 00:00:00");
    };
    QByteArray x = "<SummaryReport version=\"1.1\">";
    x += el("queryParam", q);
    x += "<chnbits>" + QByteArray::number(f.value(QStringLiteral("chnbits")).toULongLong()) + "</chnbits>";
    x += el("startTime", time(f.value(QStringLiteral("start")).toString()));
    x += el("endTime", time(f.value(QStringLiteral("end")).toString()));
    QByteArray devs;
    int n = 0;
    for (const QVariant &v : f.value(QStringLiteral("devices")).toList()) {
        if (n++ >= 64)
            break;
        const QVariantMap d = v.toMap();
        const QString uid = d.value(QStringLiteral("uid")).toString();
        const quint64 bitmap = d.value(QStringLiteral("logicChnBitmap")).toULongLong();
        if (!uid.isEmpty() && bitmap)
            devs += "<deviceInfo>" + el("uid", uid) + "<logicChnBitmap>" + QByteArray::number(bitmap)
                    + "</logicChnBitmap></deviceInfo>";
        else if (d.contains(QStringLiteral("channel")))
            devs += "<deviceInfo>" + el("channelID", d.value(QStringLiteral("channel")).toInt()) + "</deviceInfo>";
    }
    if (!devs.isEmpty())
        x += "<devices>" + devs + "</devices>";
    return wrap(x + "</SummaryReport>");
}

// Up to 16 <alarmInfo> {<type/> (32), <dayStatistics> up to 7 <dayInfo>
// {<day/> (16), <count/>, <clipInfo/>, <yoloLabels><label>..}}. type and
// dayStatistics [{day, count, clipInfo}] are kept (the yoloLabels are not
// read by the summary pages). Returns {ok, alarmTypes}; ok false when the
// reply has no <alarmTypes>. Each <type> goes (case-insensitive SUBSTRING
// tests, every hit ORs its bit. The raw text would only stay when the
// conversion fails, which it can't with a non-null type and buffer).
QString summaryAlarmTypeName(const QString &wire)
{
    struct Hit { const char *needle; int bit; };
    static const Hit hits[] = {
        {"IO", 2}, {"MD", 0}, {"RF", 8}, {"pir", 15}, {"videoloss", 1}, {"people", 17}, {"face", 18},
        {"vehicle", 19}, {"dog_cat", 20}, {"other", 21}, {"Normal", 16}, {"visitor", 22}, {"package", 23},
        {"answer", 41}, {"cry", 24}, {"sound", 25}, {"crossline", 26}, {"intrude", 29}, {"loitering", 32},
        {"legacy", 35}, {"loss", 38}, {"nonmotorveh", 42}, {"movementDetect", 43}, {"lmsg", 46},
        {"linkage", 44}, {"unlock", 47}, {"periodicClip", 48}, {"tamper", 45},
    };
    quint64 v = 0;
    for (const Hit &h : hits)
        if (wire.contains(QLatin1String(h.needle), Qt::CaseInsensitive))
            v |= 1ull << h.bit;
    if ((v & (3ull << 24)) == (3ull << 24))
        v &= ~(1ull << 24);
    static const QHash<int, QString> names{
        {0, QStringLiteral("md")}, {8, QStringLiteral("rf")}, {15, QStringLiteral("pir")},
        {16, QStringLiteral("timer")}, {17, QStringLiteral("people")}, {19, QStringLiteral("vehicle")},
        {20, QStringLiteral("dogCat")}, {21, QStringLiteral("other")}, {22, QStringLiteral("visitor")},
        {23, QStringLiteral("package")}, {24, QStringLiteral("cry")}, {25, QStringLiteral("sound")},
        {26, QStringLiteral("crossline0")}, {27, QStringLiteral("crossline1")}, {28, QStringLiteral("crossline2")},
        {29, QStringLiteral("intrusion0")}, {30, QStringLiteral("intrusion1")}, {31, QStringLiteral("intrusion2")},
        {32, QStringLiteral("loitering0")}, {33, QStringLiteral("loitering1")}, {34, QStringLiteral("loitering2")},
        {35, QStringLiteral("legacy0")}, {36, QStringLiteral("legacy1")}, {37, QStringLiteral("legacy2")},
        {38, QStringLiteral("loss0")}, {39, QStringLiteral("loss1")}, {40, QStringLiteral("loss2")},
        {42, QStringLiteral("nonMotorVehicle")}, {43, QStringLiteral("movementDetect")},
        {46, QStringLiteral("lmsg")}, {47, QStringLiteral("unlock")}, {48, QStringLiteral("periodicClip")},
    };
    if (v == 0 || (v & (v - 1)) != 0)
        return QStringLiteral("none");
    return names.value(qCountTrailingZeroBits(v), QStringLiteral("none"));
}

QVariantMap parseSummaryReportQuery(const QByteArray &xml)
{
    Node body;
    if (!parseTree(xml, u"body", &body))
        return {};
    const Node *at = findNode(body, u"alarmTypes");
    if (!at)
        return {};
    QVariantList types;
    for (const Node &ai : at->children) {
        if (ai.name.compare(u"alarmInfo", Qt::CaseInsensitive) != 0)
            continue;
        if (types.size() >= 16)
            break;
        QVariantList days;
        if (const Node *ds = ai.child(u"dayStatistics"))
            for (const Node &d : ds->children) {
                if (d.name.compare(u"dayInfo", Qt::CaseInsensitive) != 0)
                    continue;
                if (days.size() >= 7)
                    break;
                days << QVariantMap{{QStringLiteral("day"), d.str(u"day").left(15)},
                                    {QStringLiteral("count"), d.num(u"count")},
                                    {QStringLiteral("clipInfo"), d.str(u"clipInfo").left(4096)}};
            }
        types << QVariantMap{{QStringLiteral("type"), summaryAlarmTypeName(ai.str(u"type").left(31))},
                             {QStringLiteral("dayStatistics"), days}};
    }
    return {{QStringLiteral("alarmTypes"), types}};
}

// The others keep their order, the folded ones follow in first-seen order.
QVariantList mergeSummaryAlarmTypes(const QVariantList &types)
{
    static const QRegularExpression rx(QStringLiteral("^(crossline|intrusion|loitering|legacy|loss)\\d+$"));
    QVariantList plain;
    QStringList order;
    QHash<QString, QStringList> dayOrder;
    QHash<QString, QHash<QString, QVariantMap>> folded;
    for (const QVariant &v : types) {
        const QVariantMap t = v.toMap();
        const QString type = t.value(QStringLiteral("type")).toString();
        const QRegularExpressionMatch m = rx.match(type);
        if (!m.hasMatch()) {
            plain << QVariantMap{{QStringLiteral("type"), type},
                                 {QStringLiteral("dayStatistics"), t.value(QStringLiteral("dayStatistics"))}};
            continue;
        }
        const QString p = m.captured(1);
        if (!order.contains(p))
            order << p;
        auto &days = folded[p];
        for (const QVariant &dv : t.value(QStringLiteral("dayStatistics")).toList()) {
            const QVariantMap d = dv.toMap();
            const QString day = d.value(QStringLiteral("day")).toString();
            auto it = days.find(day);
            if (it == days.end()) {
                days.insert(day, d);
                dayOrder[p] << day;
                continue;
            }
            it->insert(QStringLiteral("count"),
                       it->value(QStringLiteral("count")).toLongLong() + d.value(QStringLiteral("count")).toLongLong());
            if (it->value(QStringLiteral("clipInfo")).toString().isEmpty())
                it->insert(QStringLiteral("clipInfo"), d.value(QStringLiteral("clipInfo")));
        }
    }
    for (const QString &p : std::as_const(order)) {
        QVariantList days;
        for (const QString &day : dayOrder.value(p))
            days << folded.value(p).value(day);
        plain << QVariantMap{{QStringLiteral("type"), p}, {QStringLiteral("dayStatistics"), days}};
    }
    QVariantList out;
    for (const QVariant &v : std::as_const(plain))
        if (!v.toMap().value(QStringLiteral("type")).toString().isEmpty())
            out << v;
    return out;
}

// clipInfo.person {age, hair, accessories: [{value, count}] (finite counts),
// cloth: {<sleeve>: {<colour>: count}} (count > 0, a map keyed
// [colour][sleeve])}. Returns [{key, count}] with key "age:<v>", "hair:<v>",
// "accessory:<v>" or "cloth:<colour>:<sleeve>" in that order; the page names
// them (which the page does).
QVariantList summaryClipLabels(const QString &clipInfo)
{
    QVariantList out;
    const QByteArray raw = QByteArray::fromBase64(clipInfo.trimmed().toLatin1());
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(raw, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject())
        return out;
    const QJsonValue pv = doc.object().value(QStringLiteral("person"));
    if (!pv.isObject())
        return out;
    const QJsonObject person = pv.toObject();
    const auto counts = [&](const char *field, const char *prefix) {
        const QJsonValue v = person.value(QLatin1String(field));
        if (!v.isArray())
            return;
        for (const QJsonValue &e : v.toArray()) {
            if (!e.isObject())
                continue;
            const QJsonObject o = e.toObject();
            if (!o.contains(QStringLiteral("value")) || !o.contains(QStringLiteral("count")))
                continue;
            const QJsonValue c = o.value(QStringLiteral("count"));
            const double n = c.isString() ? c.toString().toDouble() : c.toDouble(std::nan(""));
            if (!std::isfinite(n))
                continue;
            const QJsonValue val = o.value(QStringLiteral("value"));
            const QString s = val.isString() ? val.toString() : val.toVariant().toString();
            out << QVariantMap{{QStringLiteral("key"), QLatin1String(prefix) + QLatin1Char(':') + s},
                               {QStringLiteral("count"), n}};
        }
    };
    counts("age", "age");
    counts("hair", "hair");
    counts("accessories", "accessory");
    const QJsonValue cv = person.value(QStringLiteral("cloth"));
    if (cv.isObject()) {
        const QJsonObject cloth = cv.toObject();
        for (auto it = cloth.begin(); it != cloth.end(); ++it) {
            if (!it.value().isObject())
                continue;
            const QJsonObject sleeves = it.value().toObject();
            for (auto s = sleeves.begin(); s != sleeves.end(); ++s) {
                const QJsonValue c = s.value();
                const double n = c.isString() ? c.toString().toDouble() : c.toDouble(std::nan(""));
                if (!std::isfinite(n) || n <= 0)
                    continue;
                out << QVariantMap{{QStringLiteral("key"), QStringLiteral("cloth:%1:%2").arg(s.key(), it.key())},
                                   {QStringLiteral("count"), n}};
            }
        }
    }
    return out;
}

// slotList: [{channel, uid, state, subChannels}].
QVariantList summaryDeviceList(const QVariantList &slotList, bool nvr)
{
    QVariantList out;
    for (const QVariant &v : slotList) {
        const QVariantMap s = v.toMap();
        const QString uid = s.value(QStringLiteral("uid")).toString();
        if (uid.isEmpty())
            continue;
        const int n = s.value(QStringLiteral("subChannels")).toInt();
        QVariantMap d{{QStringLiteral("uid"), uid},
                      {QStringLiteral("logicChnBitmap"), n <= 1 ? 1 : (1 << n) - 1}};
        if (nvr)
            d.insert(QStringLiteral("channel"), s.value(QStringLiteral("channel")));
        out << d;
    }
    return out;
}

// JS shifts in 32 bits (1 << 31 is negative, 1 << 32 is 1); it is sent as 0
// and noted.
quint64 summaryChannelBits(const QVariantList &slotList)
{
    double sum = 0;
    for (const QVariant &v : slotList) {
        const QVariantMap s = v.toMap();
        if (s.value(QStringLiteral("state")).toString().compare(QLatin1String("none"), Qt::CaseInsensitive) == 0)
            continue;
        const int ch = s.value(QStringLiteral("channel")).toInt();
        sum += double(qint32(quint32(1) << (ch & 31)));
    }
    return sum > 0 ? quint64(sum) : 0;
}

} // namespace rl::bcfeatures
