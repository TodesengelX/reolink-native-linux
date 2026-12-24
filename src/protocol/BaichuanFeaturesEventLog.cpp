// Event History: the device's own log of alarm events across all channels,
// newest first, one entry per event with its clip.
// Requests go to the device (channel -1).
// Gate: the host's <replayVersion> bit 4 (Home Hubs always).
// A cloud device asks the Reolink cloud share role; otherwise only userRole
// 'auth-normal' can lack it (access user <ability> bit 1 from wire 511). That
// role needs authMode 'authCode' (1 signature, 2 authCode), i.e. a session
// opened with a share code. The login DeviceInfo <authMode> tells it
// (kAuthModeKey); when authCode, EventManager reads wire 511
// (BaichuanFeaturesAccessUser.cpp) and hides the log without permission.
// Probed 12-21 on an RLN8-410: <logVersion>15, <replayVersion>15095.
// Search modes: 1 = <mode>1</mode> <yoloWorldTypeList><subType/> ..; 2 =
// <mode>2</mode>
// <encoderVersion/> <textOfPicture/> <similarity/> [<textFeature/>
// <filterList><item><text/><feature/>..] <category/>; 4 = <mode>4</mode>
// <needReCluster/> <onlySearchCluster/> (plus the mode-0 alarm lists). Then
// <startTime> / <endTime> {year month day hour minute second} (each when
// non-zero) and, except in mode 3,
// <devices><deviceInfo><uid/><logicChnBitmap/> or
// <channelID/></deviceInfo>..</devices>. Reply: <handle/> <maxEventCount/>
// [<maxClusterSpan/>]. Without <alarmType> + <devices> the RLN8-410 answers
// 447.
// <findEventLog version="1.1"><handle/><maxEventCount/>. Reply:
// <eventLogInfo><handle/><bFinished/><eventLogList><eventLog>..; or
// <compressedEventLog algorithm="lz4" encoding="base64"><rawSize/>
// <compressedSize/><data/> holding the same <eventLogList>. Per event: uid,
// channelID, logicChn, fileName, bHasRecFile, bHasAiAlarmSample, bDeleted,
// bEncrypted, alarmType, linkage{source, linkageType}, startTime,
// newStartTime, endTime, newEndTime, yoloWorldType, score, passid, pts,
// offset, chnbits, typeExtension, dangerLevel, detailId, modelID, idList<id>,
// trackList<item>{channelID, trackId, targetId, startFlag}. The RLN8-410
// sends 50 events a page whatever maxEventCount says.
// <findEventLog version="1.1"><handle/> (empty 200 reply).
// <EventLogBrief version="1.1"><logType/><startTime/><endTime/> (one per day of
// the range). logTypeBits ALARM 0 / LINKAGE 1 / SCENARIO 2.
#include "BaichuanFeatures.h"
#include "BaichuanFeaturesInternal.h"

#include <QDateTime>
#include <QRegularExpression>

#include <functional>
#include <utility>

namespace rl::bcfeatures {
using namespace detail;

namespace {
struct BitName {
    int bit;
    const char *name;
};

// Its order; a Smart AI rule type is named once for its first-index bit (26,
// 29, 32, 35, 38).
const BitName kSearchText[] = {
    {16, "manual,sched"}, {2, "io"},       {15, "pir"},     {0, "md"},          {17, "people"},
    {19, "vehicle"},      {18, "face"},    {20, "dog_cat"}, {22, "visitor"},    {21, "other"},
    {23, "package"},      {41, "answer"},  {24, "cry"},     {25, "sound"},      {44, "linkage"},
    {46, "lmsg"},         {26, "crossline"}, {29, "intrude"}, {32, "loitering"}, {35, "legacy"},
    {38, "loss"},
};

// The 516 writer's <eventAlarmType><i/> list, in its order. No
// <i>loitering</i> is ever written.
const BitName kEventTypes[] = {
    {0, "md"},          {15, "pir"},     {21, "other"},     {23, "package"},   {2, "io"},
    {17, "people"},     {18, "face"},    {19, "vehicle"},   {20, "dog_cat"},   {22, "visitor"},
    {24, "cry"},        {26, "crossline"}, {29, "intrude"}, {35, "legacy"},
    {38, "loss"},       {41, "answer"},  {42, "nonmotorveh"}, {45, "tamper"},
};

// The alarmType names, in any case, -> bits; anything else is dropped
// ("customAi" goes to the custom list instead).
quint64 typeBit(const QString &name)
{
    static const BitName names[] = {
        {2, "io"},         {0, "md"},        {8, "rf"},          {15, "pir"},      {1, "videoloss"},
        {17, "people"},    {18, "face"},     {19, "vehicle"},    {20, "dogCat"},   {20, "animal"},
        {21, "other"},     {16, "Normal"},   {22, "visitor"},    {23, "package"},  {41, "answer"},
        {24, "cry"},       {26, "crossline"}, {29, "intrusion"}, {32, "loitering"}, {35, "legacy"},
        {38, "loss"},      {42, "nonMotorVehicle"}, {45, "tamper"}, {46, "lmsg"},  {47, "unlock"},
    };
    for (const BitName &b : names)
        if (name.compare(QLatin1String(b.name), Qt::CaseInsensitive) == 0)
            return 1ull << b.bit;
    return 0;
}

QByteArray timeEl(const char *tag, const QString &s)
{
    const QDateTime t = QDateTime::fromString(s, QStringLiteral("yyyy-MM-dd HH:mm:ss"));
    if (!t.isValid())
        return {};
    const QDate d = t.date();
    const QTime h = t.time();
    return QByteArray("<") + tag + ">" + el("year", d.year()) + el("month", d.month()) + el("day", d.day())
           + el("hour", h.hour()) + el("minute", h.minute()) + el("second", h.second()) + "</" + tag + ">";
}

QString timeText(const Node *t)
{
    if (!t || t->num(u"year") <= 0)
        return {};
    const QDateTime dt(QDate(int(t->num(u"year")), int(t->num(u"month")), int(t->num(u"day"))),
                       QTime(int(t->num(u"hour")), int(t->num(u"minute")), int(t->num(u"second"))));
    return dt.isValid() ? dt.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")) : QString();
}

QString textTime(const QString &s)
{
    const QStringList p = s.split(QRegularExpression(QStringLiteral("[- :]")), Qt::SkipEmptyParts);
    if (p.size() != 6)
        return {};
    const QDateTime dt(QDate(p[0].toInt(), p[1].toInt(), p[2].toInt()), QTime(p[3].toInt(), p[4].toInt(), p[5].toInt()));
    return dt.isValid() ? dt.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")) : QString();
}

const Node *findDeep(const Node &n, QStringView name)
{
    if (n.name.compare(name, Qt::CaseInsensitive) == 0)
        return &n;
    for (const Node &c : n.children)
        if (const Node *f = findDeep(c, name))
            return f;
    return nullptr;
}

QVariantMap parseEvent(const Node &e)
{
    QVariantMap m{{QStringLiteral("channel"), e.num(u"channelID", -1)},
                  {QStringLiteral("hasRecFile"), e.num(u"bHasRecFile") != 0},
                  {QStringLiteral("encrypted"), e.num(u"bEncrypted") != 0},
                  {QStringLiteral("alarmType"), e.str(u"alarmType")},
                  {QStringLiteral("start"), timeText(e.child(u"startTime"))},
                  {QStringLiteral("end"), timeText(e.child(u"endTime"))}};
    const auto text = [&](QStringView tag, const QString &key) {
        if (e.child(tag))
            m.insert(key, e.str(tag));
    };
    const auto number = [&](QStringView tag, const QString &key) {
        if (e.child(tag))
            m.insert(key, e.num(tag));
    };
    const auto flag = [&](QStringView tag, const QString &key) {
        if (e.child(tag))
            m.insert(key, e.num(tag) != 0);
    };
    text(u"uid", QStringLiteral("uid"));
    number(u"logicChn", QStringLiteral("logicChn"));
    text(u"fileName", QStringLiteral("fileName"));
    flag(u"bHasAiAlarmSample", QStringLiteral("hasAiAlarmSample"));
    flag(u"bDeleted", QStringLiteral("deleted"));
    text(u"yoloWorldType", QStringLiteral("yoloWorldType"));
    number(u"score", QStringLiteral("score"));
    text(u"passid", QStringLiteral("passId"));
    number(u"pts", QStringLiteral("pts"));
    number(u"offset", QStringLiteral("offset"));
    text(u"chnbits", QStringLiteral("chnbits"));
    number(u"typeExtension", QStringLiteral("typeExtension"));
    text(u"dangerLevel", QStringLiteral("dangerLevel"));
    text(u"detailId", QStringLiteral("detailId"));
    text(u"modelID", QStringLiteral("modelId"));
    // Text "%d-%d-%d %d:%d:%d" into the startTime / endTime slots: a valid
    // one replaces them.
    if (const QString s = textTime(e.str(u"newStartTime")); !s.isEmpty())
        m.insert(QStringLiteral("start"), s);
    if (const QString s = textTime(e.str(u"newEndTime")); !s.isEmpty())
        m.insert(QStringLiteral("end"), s);
    if (const Node *l = e.child(u"linkage"))
        m.insert(QStringLiteral("linkage"), QVariantMap{{QStringLiteral("source"), l->str(u"source")},
                                                        {QStringLiteral("linkageType"), l->str(u"linkageType")}});
    if (const Node *ids = e.child(u"idList")) {
        QStringList out; // At most 40
        for (const Node &c : ids->children)
            if (!c.text.trimmed().isEmpty() && out.size() < 40)
                out << c.text.trimmed();
        m.insert(QStringLiteral("idList"), out);
    }
    if (const Node *tl = e.child(u"trackList")) {
        QVariantList tracks;
        for (const Node &c : tl->children) {
            if (tracks.size() >= 16) // the parser keeps 16 items
                break;
            tracks << QVariantMap{{QStringLiteral("trackId"), c.str(u"trackId")},
                                  {QStringLiteral("targetId"), c.str(u"targetId")},
                                  {QStringLiteral("startFlag"), c.num(u"startFlag") != 0}};
        }
        m.insert(QStringLiteral("trackList"), tracks);
    }
    return m;
}
} // namespace

QString eventLogAlarmText(quint64 bits)
{
    QStringList names;
    for (const BitName &b : kSearchText)
        if (bits & (1ull << b.bit))
            names << QString::fromLatin1(b.name);
    return names.isEmpty() ? QStringLiteral("none") : names.join(QLatin1Char(',')).left(127);
}

// Bits, in the responder's order: 0 md, 1 people, 2 vehicle, 3 animal, 4
// package, 5 visitor, 6 cry, 14 nonMotorVehicle, 7 answer, 8 linkage, 9
// crossline, 10 intrusion, 11 loitering, 12 legacy, 13 loss, 18 tamper, 19
// lmsg, 20 unlock. The list then comes from wire 745 instead.
QStringList eventLogAlarmTypes(const QHash<QString, int> *a)
{
    static const BitName bits[] = {
        {0, "md"},       {1, "people"},     {2, "vehicle"},    {3, "animal"},     {4, "package"},
        {5, "visitor"},  {6, "cry"},        {14, "nonMotorVehicle"}, {9, "crossline"}, {10, "intrusion"},
        {11, "loitering"}, {12, "legacy"},  {13, "loss"},      {18, "tamper"},    {19, "lmsg"},
        {20, "unlock"},
    };
    QStringList out;
    if (!a)
        return out;
    const quint32 v = quint32(leaf(a, QStringLiteral("eventLogVersion")));
    for (const BitName &b : bits)
        if (v & (1u << b.bit))
            out << QString::fromLatin1(b.name);
    return out;
}

bool eventTypeListSupported(const QHash<QString, int> *a)
{
    return a && ((quint32(leaf(a, QStringLiteral("eventLogVersion"))) >> 16) & 1u);
}

// movementDetect (43) and periodicClip (48) have no JSON name; linkage is
// only named for a LINKAGE search (the writer's second argument), which is
// the only kind we run.
QStringList eventLogRnTypes(const QString &wire)
{
    static const BitName in[] = {
        {2, "IO"},        {0, "MD"},         {8, "RF"},        {15, "pir"},      {1, "videoloss"},
        {17, "people"},   {18, "face"},      {19, "vehicle"},  {20, "dog_cat"},  {21, "other"},
        {16, "Normal"},   {22, "visitor"},   {23, "package"},  {41, "answer"},   {24, "cry"},
        {25, "sound"},    {26, "crossline"}, {29, "intrude"},  {32, "loitering"}, {35, "legacy"},
        {38, "loss"},     {42, "nonmotorveh"}, {43, "movementDetect"}, {46, "lmsg"}, {44, "linkage"},
        {47, "unlock"},   {48, "periodicClip"}, {45, "tamper"},
    };
    static const BitName out[] = {
        {2, "io"},        {0, "md"},         {8, "rf"},        {15, "pir"},      {1, "videoloss"},
        {17, "people"},   {18, "face"},      {19, "vehicle"},  {20, "dogCat"},   {21, "other"},
        {16, "Normal"},   {22, "visitor"},   {23, "package"},  {41, "answer"},   {24, "cry"},
        {25, "sound"},    {42, "nonMotorVehicle"}, {26, "crossline"}, {29, "intrusion"},
        {32, "loitering"}, {35, "legacy"},   {38, "loss"},     {44, "linkage"},  {46, "lmsg"},
        {45, "tamper"},   {47, "unlock"},
    };
    quint64 bits = 0;
    for (const QString &part : wire.split(QLatin1Char(','), Qt::SkipEmptyParts))
        for (const BitName &b : in)
            if (part.trimmed().compare(QLatin1String(b.name), Qt::CaseInsensitive) == 0)
                bits |= 1ull << b.bit;
    QStringList names;
    for (const BitName &b : out)
        if (bits & (1ull << b.bit))
            names << QString::fromLatin1(b.name);
    return names;
}

// Wire 745 reply: <item> <channelId/><eventType><i>wire
// name</i>..</eventType></item>.., each name. The union of the items'
// alarmType lists is kept.
QStringList parseEventTypeList(const QByteArray &xml)
{
    Node root;
    QStringList out;
    if (!parseTree(xml, u"body", &root))
        return out;
    std::function<void(const Node &)> walk = [&](const Node &n) {
        if (n.name.compare(u"eventType", Qt::CaseInsensitive) == 0) {
            for (const Node &i : n.children)
                for (const QString &t : eventLogRnTypes(i.text.trimmed()))
                    if (!out.contains(t))
                        out << t;
            return;
        }
        for (const Node &c : n.children)
            walk(c);
    };
    walk(root);
    return out;
}

bool eventLogSupported(const QHash<QString, int> *a)
{
    // The tag matches case-insensitively ("logversion").
    return a && (leaf(a, QStringLiteral("logVersion")) & 1);
}

// filter: logTypeBits, desc (1), notSearchVideo (1), alarmTypes, start / end
// (endTime = the earlier, an empty bound is left out), devices [{channel} on
// an NVR, {uid, logicChnBitmap} on a hub / camera]. chnBit (u64, default 0):
// the list never sets it. mode 4 (+ onlySearchCluster / needReCluster): the
// cross-camera search.
QByteArray buildEventLogOpen(const QVariantMap &f)
{
    quint64 types = 0;
    QStringList custom;
    for (const QVariant &t : f.value(QStringLiteral("alarmTypes")).toList()) {
        const QString name = t.toString();
        if (name.compare(QLatin1String("customAi"), Qt::CaseInsensitive) == 0) {
            if (custom.size() < 16)
                custom << name.left(31);
            continue;
        }
        types |= typeBit(name);
    }
    const bool desc = f.value(QStringLiteral("desc"), true).toBool();
    QByteArray x = "<findEventLog version=\"1.1\">";
    x += el("logTypeBits", f.value(QStringLiteral("logTypeBits"), 1).toInt());
    x += el("notSearchVideo", f.value(QStringLiteral("notSearchVideo"), true).toBool() ? 1 : 0);
    x += el("desc", desc ? 1 : 0);
    // reads "chnBit" in every mode (absent = 0): the TEXT search and the AI
    // Summary people search set it.
    x += "<chnbits>" + QByteArray::number(f.value(QStringLiteral("chnBit")).toULongLong()) + "</chnbits>";
    x += el("alarmType", eventLogAlarmText(types));
    x += "<eventAlarmType>";
    for (const BitName &b : kEventTypes)
        if (types & (1ull << b.bit))
            x += el("i", QString::fromLatin1(b.name));
    for (const QString &c : custom)
        x += el("i", c);
    x += "</eventAlarmType>";
    // The event list sends onlySearchCluster (default false) and never
    // needReCluster.
    if (f.value(QStringLiteral("mode")).toInt() == 4) {
        x += el("mode", 4);
        x += el("needReCluster", f.value(QStringLiteral("needReCluster")).toBool() ? 1 : 0);
        x += el("onlySearchCluster", f.value(QStringLiteral("onlySearchCluster")).toBool() ? 1 : 0);
    }
    const QString early = f.value(QStringLiteral("start")).toString();
    const QString late = f.value(QStringLiteral("end")).toString();
    x += timeEl("startTime", desc ? late : early);
    x += timeEl("endTime", desc ? early : late);
    x += "<devices>";
    int n = 0;
    for (const QVariant &v : f.value(QStringLiteral("devices")).toList()) {
        if (n >= 64) // the writer's 0xc00 / 0x30 slots
            break;
        const QVariantMap d = v.toMap();
        const QString uid = d.value(QStringLiteral("uid")).toString();
        const quint64 bitmap = d.value(QStringLiteral("logicChnBitmap")).toULongLong();
        if (!uid.isEmpty() && bitmap) {
            x += "<deviceInfo>" + el("uid", uid) + "<logicChnBitmap>" + QByteArray::number(bitmap)
                 + "</logicChnBitmap></deviceInfo>";
            ++n;
        } else if (d.contains(QStringLiteral("channel"))) {
            x += "<deviceInfo>" + el("channelID", d.value(QStringLiteral("channel")).toInt()) + "</deviceInfo>";
            ++n;
        }
    }
    x += "</devices>";
    return wrap(x + "</findEventLog>");
}

QByteArray buildEventLogNext(qint64 handle, int maxEventCount)
{
    return wrap("<findEventLog version=\"1.1\">" + el("handle", handle) + el("maxEventCount", maxEventCount)
                + "</findEventLog>");
}

QByteArray buildEventLogClose(qint64 handle)
{
    return wrap("<findEventLog version=\"1.1\">" + el("handle", handle) + "</findEventLog>");
}

QVariantMap parseEventLogOpen(const QByteArray &xml)
{
    Node root;
    if (!parseTree(xml, u"body", &root))
        return {};
    const Node *n = findDeep(root, u"findEventLog");
    if (!n || !n->child(u"handle"))
        return {};
    QVariantMap out{{QStringLiteral("handle"), n->num(u"handle")},
                    {QStringLiteral("maxEventCount"), n->num(u"maxEventCount")}};
    if (n->child(u"maxClusterSpan"))
        out.insert(QStringLiteral("maxClusterSpan"), n->num(u"maxClusterSpan"));
    return out;
}

// LZ4 block format.
QByteArray lz4BlockDecode(const QByteArray &in, int rawSize)
{
    if (rawSize <= 0 || rawSize > 64 * 1024 * 1024)
        return {};
    QByteArray out;
    out.reserve(rawSize);
    const auto *p = reinterpret_cast<const uchar *>(in.constData());
    const uchar *end = p + in.size();
    while (p < end) {
        const uchar token = *p++;
        qsizetype lit = token >> 4;
        if (lit == 15) {
            uchar b;
            do {
                if (p >= end)
                    return {};
                b = *p++;
                lit += b;
            } while (b == 255);
        }
        if (end - p < lit || out.size() + lit > rawSize)
            return {};
        out.append(reinterpret_cast<const char *>(p), lit);
        p += lit;
        if (p >= end)
            break; // the last sequence has literals only
        if (end - p < 2)
            return {};
        const int offset = p[0] | (p[1] << 8);
        p += 2;
        if (offset == 0 || offset > out.size())
            return {};
        qsizetype len = token & 15;
        if (len == 15) {
            uchar b;
            do {
                if (p >= end)
                    return {};
                b = *p++;
                len += b;
            } while (b == 255);
        }
        len += 4;
        if (out.size() + len > rawSize)
            return {};
        const qsizetype from = out.size() - offset;
        for (qsizetype i = 0; i < len; ++i)
            out.append(out.at(from + i)); // overlapping copies repeat bytes
    }
    return out.size() == rawSize ? out : QByteArray();
}

QVariantMap parseEventLogPage(const QByteArray &xml)
{
    Node root;
    if (!parseTree(xml, u"body", &root))
        return {};
    const Node *info = findDeep(root, u"eventLogInfo");
    if (!info)
        info = &root;
    QVariantMap out;
    if (info->child(u"handle"))
        out.insert(QStringLiteral("handle"), info->num(u"handle"));
    out.insert(QStringLiteral("finished"), info->num(u"bFinished", 0) != 0);
    const Node *list = findDeep(*info, u"eventLogList");
    Node inner;
    if (!list) {
        if (const Node *c = findDeep(*info, u"compressedEventLog")) {
            const QByteArray raw = lz4BlockDecode(QByteArray::fromBase64(c->str(u"data").toLatin1()),
                                                  int(c->num(u"rawSize")));
            if (!raw.isEmpty() && parseTree("<body>" + raw + "</body>", u"body", &inner))
                list = findDeep(inner, u"eventLogList");
            if (!list)
                out.insert(QStringLiteral("decodeError"), true);
        }
    }
    QVariantList events;
    if (list)
        for (const Node &e : list->children)
            if (e.name.compare(u"eventLog", Qt::CaseInsensitive) == 0)
                events << parseEvent(e);
    out.insert(QStringLiteral("events"), events);
    return out;
}

QByteArray buildEventLogBrief(const QVariantMap &f)
{
    // The writer always writes both times.
    const auto t = [](const char *tag, const QString &s) {
        const QByteArray b = timeEl(tag, s);
        return b.isEmpty() ? QByteArray("<") + tag + ">" + el("year", 0) + el("month", 0) + el("day", 0)
                                 + el("hour", 0) + el("minute", 0) + el("second", 0) + "</" + tag + ">"
                           : b;
    };
    return wrap("<EventLogBrief version=\"1.1\">" + el("logType", f.value(QStringLiteral("logTypeBits"), 1).toInt())
                + t("startTime", f.value(QStringLiteral("start")).toString())
                + t("endTime", f.value(QStringLiteral("end")).toString()) + "</EventLogBrief>");
}

bool eventLogBriefSupported(const QHash<QString, int> *a)
{
    return a && ((leaf(a, QStringLiteral("logVersion")) >> 1) & 1);
}

QByteArray queryEventLogBrief(int, const QVariantMap &args)
{
    return buildEventLogBrief(args);
}

QVariantMap parseEventLogBrief(const QByteArray &xml)
{
    Node root;
    if (!parseTree(xml, u"body", &root))
        return {};
    const Node *n = findDeep(root, u"EventLogBrief");
    if (!n)
        return {};
    // Other tags are dropped.
    static const std::pair<const char *, const char *> known[] = {
        {"mdCount", "mdCount"},           {"peopleCount", "peopleCount"},       {"vehicleCount", "vehicleCount"},
        {"petCount", "petCount"},         {"visitorCount", "visitorCount"},     {"pirCount", "pirCount"},
        {"otherCount", "otherCount"},     {"packageCount", "packageCount"},     {"lmsgCount", "lmsgCount"},
        {"tamperCount", "tamperCount"},   {"loiteringCount", "loiteringCount"}, {"intrusionCount", "intrusionCount"},
        {"cryCount", "cryCount"},         {"crossCount", "crossCount"},         {"lossCount", "lossCount"},
        {"legacyCount", "legacyCount"},   {"nonmotorvehCount", "nonMotorVehicleCount"},
        {"ipcIOCount", "ipcIOCount"},
    };
    QVariantMap counts;
    for (const Node &c : n->children) {
        if (!c.children.isEmpty())
            continue;
        for (const auto &k : known)
            if (c.name.compare(QLatin1String(k.first), Qt::CaseInsensitive) == 0) {
                counts.insert(QLatin1String(k.second), c.text.trimmed().toLongLong());
                break;
            }
    }
    QVariantList devices;
    if (const Node *ds = n->child(u"deviceStatistics"))
        for (const Node &d : ds->children) {
            QVariantMap m{{QStringLiteral("channel"), d.num(u"channelID", -1)},
                          {QStringLiteral("eventCount"), d.num(u"eventCount")}};
            if (d.child(u"uid"))
                m.insert(QStringLiteral("uid"), d.str(u"uid"));
            if (const Node *l = d.child(u"logicChnEventCount")) {
                QVariantList per;
                for (const Node &c : l->children)
                    per << c.text.trimmed().toLongLong();
                m.insert(QStringLiteral("logicChnEventCount"), per);
            }
            devices << m;
        }
    QVariantList daily;
    if (const Node *dc = n->child(u"dailyEventCounts"))
        for (const Node &c : dc->children)
            daily << c.text.trimmed().toLongLong();
    return {{QStringLiteral("counts"), counts},
            {QStringLiteral("devices"), devices},
            {QStringLiteral("daily"), daily}};
}

} // namespace rl::bcfeatures
