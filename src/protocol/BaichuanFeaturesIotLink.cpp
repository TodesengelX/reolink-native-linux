#include "BaichuanFeatures.h"
#include "BaichuanFeaturesInternal.h"

#include <QJsonDocument>
#include <QJsonObject>

// Smart Linking: a lone camera's alarms switch a Reolink IoT light. All
// requests are host-level (channel -1), 8 s.
// Reads every <item>: actionID, name, uid, deviceType (int), channelBits
// (u64), alarmType (comma names), content (base64 JSON), timeTable (168
// '0'/'1'). Reports them as actionList [{id, channelBits, deviceName, uid,
// deviceType (name), alarmType [], content {plug, light, bell}, timeTable}],
// with range.actionList {maxNum (host <IOTLinkActionMax>), alarmType (channel
// <IOTLinkAbility> bits)} and range.content {light {type [alwaysOn, flash],
// brightness 1-100}, bell {type [times, duration], times 1-100, duration
// 1-3600}}.
// The writer lambda sends <IOTAction version="1.1"><setState/> (op: add 1,
// delete 2, modify 3) <actionID/><deviceType/> (index in the device-type
// table) <channelBits/> <uid/><timeTable/><alarmType/> <content/> = base64 of
// the compact JSON {"plug":{"S","D"},"light":{"S",
// "D","T","B","F"},"bell":{"S","T","R","D","V","I"}}, each block only when
// one of its fields was given (type alwaysOn 0 / flash 1 and times 0 /
// duration 1, the rest numbers). No <name>.
// - 391 / 392 IOTBind / IOTUnbind (2324 / 2325): <IOTBindUnBind
//   version="1.1"><uid/><name/><user/><password/> <deviceType/>
//   (DeviceManager::iotLinkBind builds it: it needs the device's password).
// <item>s (at most 64): name, uid, deviceType, mode (0 passive, 1 initiative)

namespace rl::bcfeatures {
namespace detail {
int abilityValue(const QHash<QString, int> *a, QLatin1String key);
}
using namespace detail;

namespace {
const char *const kTypes[] = {"",         "dvr",       "ipc",       "nvr",       "wifiIpc",
                              "wifiNvr",  "nxpIpc",    "wifiSoloIpc", "base",    "smartPlug",
                              "smartBell", "floodlight", "fisheyeIpc", "homebase", "repeater"};
constexpr int kTypeCount = int(sizeof(kTypes) / sizeof(kTypes[0]));
// Alarm types: JSON names and wire names.
const char *const kAlarms[] = {"BTC", "CTB", "md", "people", "face", "vehicle",
                               "dogCat", "other", "visitor", "pir", "package", "sound"};
constexpr int kAlarmCount = 12;
QString wireAlarm(int i)
{
    return i == 6 ? QStringLiteral("dog_cat") : QString::fromLatin1(kAlarms[i]);
}

QString typeName(qint64 t)
{
    return t >= 0 && t < kTypeCount ? QString::fromLatin1(kTypes[t]) : QString();
}

int typeIndex(const QVariant &v)
{
    bool ok = false;
    const int n = v.toInt(&ok);
    if (ok && v.typeId() != QMetaType::QString)
        return n;
    const QString s = v.toString();
    for (int i = 1; i < kTypeCount; ++i)
        if (s == QLatin1String(kTypes[i]))
            return i;
    return 0;
}

QVariantMap decodeContent(const QString &b64)
{
    const QJsonObject o = QJsonDocument::fromJson(QByteArray::fromBase64(b64.toLatin1())).object();
    QVariantMap content;
    auto num = [](const QJsonObject &b, const char *k, QVariantMap &out, const char *name) {
        if (b.contains(QLatin1String(k)))
            out.insert(QString::fromLatin1(name), b.value(QLatin1String(k)).toInt());
    };
    if (o.value(QLatin1String("plug")).isObject()) {
        const QJsonObject b = o.value(QLatin1String("plug")).toObject();
        QVariantMap m;
        if (b.contains(QLatin1String("S")))
            m.insert(QStringLiteral("state"), b.value(QLatin1String("S")).toInt() != 0);
        num(b, "D", m, "duration");
        content.insert(QStringLiteral("plug"), m);
    }
    if (o.value(QLatin1String("light")).isObject()) {
        const QJsonObject b = o.value(QLatin1String("light")).toObject();
        QVariantMap m;
        if (b.contains(QLatin1String("S")))
            m.insert(QStringLiteral("state"), b.value(QLatin1String("S")).toInt() != 0);
        num(b, "D", m, "duration");
        // Type only for T <= 1, flashFreq only with T == 1 (flash).
        const int lt = b.value(QLatin1String("T")).toInt(-1);
        if (b.contains(QLatin1String("T")) && lt >= 0 && lt <= 1)
            m.insert(QStringLiteral("type"), lt ? QStringLiteral("flash") : QStringLiteral("alwaysOn"));
        num(b, "B", m, "brightness");
        if (lt == 1)
            num(b, "F", m, "flashFreq");
        content.insert(QStringLiteral("light"), m);
    }
    if (o.value(QLatin1String("bell")).isObject()) {
        const QJsonObject b = o.value(QLatin1String("bell")).toObject();
        QVariantMap m;
        if (b.contains(QLatin1String("S")))
            m.insert(QStringLiteral("state"), b.value(QLatin1String("S")).toInt() != 0);
        const int bt = b.value(QLatin1String("T")).toInt(-1);
        if (b.contains(QLatin1String("T")) && bt >= 0 && bt <= 1)
            m.insert(QStringLiteral("type"), bt ? QStringLiteral("duration") : QStringLiteral("times"));
        num(b, "R", m, "times");
        num(b, "D", m, "duration");
        num(b, "V", m, "volume");
        num(b, "I", m, "audioId");
        content.insert(QStringLiteral("bell"), m);
    }
    return content;
}

// rapidjson's compact Writer output, members in the writer's order.
QByteArray encodeContent(const QVariantMap &content)
{
    QByteArray out = "{";
    bool firstBlock = true;
    auto block = [&](const char *name, const QVariantMap &m, const QList<std::pair<const char *, int>> &fields) {
        QByteArray inner;
        for (const auto &f : fields)
            if (f.second != INT_MIN) {
                if (!inner.isEmpty())
                    inner += ',';
                inner += '"' + QByteArray(f.first) + "\":" + QByteArray::number(f.second);
            }
        Q_UNUSED(m);
        if (inner.isEmpty())
            return;
        if (!firstBlock)
            out += ',';
        firstBlock = false;
        out += '"' + QByteArray(name) + "\":{" + inner + '}';
    };
    auto val = [](const QVariantMap &m, const char *k) {
        const QVariant v = m.value(QString::fromLatin1(k));
        return v.isValid() && !v.isNull() ? v.toInt() : INT_MIN;
    };
    auto state = [](const QVariantMap &m) {
        const QVariant v = m.value(QStringLiteral("state"));
        return v.typeId() == QMetaType::Bool ? (v.toBool() ? 1 : 0) : INT_MIN;
    };
    if (content.contains(QStringLiteral("plug"))) {
        const QVariantMap m = content.value(QStringLiteral("plug")).toMap();
        block("plug", m, {{"S", state(m)}, {"D", val(m, "duration")}});
    }
    if (content.contains(QStringLiteral("light"))) {
        const QVariantMap m = content.value(QStringLiteral("light")).toMap();
        const QString t = m.value(QStringLiteral("type")).toString();
        const int type = t == QLatin1String("alwaysOn") ? 0 : t == QLatin1String("flash") ? 1 : INT_MIN;
        block("light", m,
              {{"S", state(m)}, {"D", val(m, "duration")}, {"T", type}, {"B", val(m, "brightness")},
               {"F", val(m, "flashFreq")}});
    }
    if (content.contains(QStringLiteral("bell"))) {
        const QVariantMap m = content.value(QStringLiteral("bell")).toMap();
        const QString t = m.value(QStringLiteral("type")).toString();
        const int type = t == QLatin1String("times") ? 0 : t == QLatin1String("duration") ? 1 : INT_MIN;
        block("bell", m,
              {{"S", state(m)}, {"T", type}, {"R", val(m, "times")}, {"D", val(m, "duration")},
               {"V", val(m, "volume")}, {"I", val(m, "audioId")}});
    }
    return out + '}';
}

// At most 31 bytes.
QString clip31(const QString &s)
{
    QByteArray u = s.toUtf8();
    if (u.size() <= 31)
        return s;
    u.truncate(31);
    return QString::fromUtf8(u);
}

QString tableString(const QVariant &v)
{
    // '1' = on, anything else off; 168 hours.
    const QString s = v.toString();
    QString t(168, u'0');
    for (int i = 0; i < 168 && i < s.size(); ++i)
        if (s.at(i) == u'1')
            t[i] = u'1';
    return t;
}
} // namespace

QVariantMap parseIotAction(const QByteArray &xml)
{
    Node body;
    if (!parseTree(xml, u"body", &body))
        return {};
    const Node *list = body.children.isEmpty() ? nullptr : &body.children.first();
    if (!list)
        return {{QStringLiteral("actionList"), QVariantList()}};
    QVariantList actions;
    for (const Node &it : list->children) {
        // At most 64 items.
        if (it.name.compare(QLatin1String("item"), Qt::CaseInsensitive) != 0 || actions.size() >= 64)
            continue;
        QStringList alarms;
        const QStringList names = it.str(u"alarmType").split(QLatin1Char(','), Qt::SkipEmptyParts);
        for (int i = 0; i < kAlarmCount; ++i)
            for (const QString &n : names)
                if (n.trimmed().compare(wireAlarm(i), Qt::CaseInsensitive) == 0)
                    alarms << QString::fromLatin1(kAlarms[i]);
        actions << QVariantMap{{QStringLiteral("id"), it.num(u"actionID")},
                               {QStringLiteral("channelBits"), it.num(u"channelBits")},
                               {QStringLiteral("deviceName"), it.str(u"name")},
                               {QStringLiteral("uid"), it.str(u"uid")},
                               {QStringLiteral("deviceType"), typeName(it.num(u"deviceType"))},
                               {QStringLiteral("alarmType"), alarms},
                               {QStringLiteral("content"), decodeContent(it.str(u"content"))},
                               {QStringLiteral("timeTable"), tableString(it.str(u"timeTable"))}};
    }
    return {{QStringLiteral("actionList"), actions}};
}

QByteArray buildIotActionSet(int, const QVariantMap &v)
{
    const QString op = v.value(QStringLiteral("op")).toString();
    const int setState = op == QLatin1String("add") ? 1 : op == QLatin1String("delete") ? 2
                         : op == QLatin1String("modify")                                 ? 3
                                                                                         : 0;
    const QStringList wanted = v.value(QStringLiteral("alarmType")).toStringList();
    QStringList alarms;
    for (int i = 0; i < kAlarmCount; ++i)
        if (wanted.contains(QString::fromLatin1(kAlarms[i])))
            alarms << wireAlarm(i);
    return wrap("<IOTAction version=\"1.1\">" + el("setState", setState)
                + el("actionID", v.value(QStringLiteral("id")).toLongLong())
                + el("deviceType", typeIndex(v.value(QStringLiteral("deviceType"))))
                + el("channelBits", v.value(QStringLiteral("channelBits")).toLongLong())
                + el("uid", clip31(v.value(QStringLiteral("uid")).toString()))
                + el("timeTable", tableString(v.value(QStringLiteral("timeTable"))))
                + el("alarmType", alarms.isEmpty() ? QStringLiteral("none") : alarms.join(QLatin1Char(',')))
                + el("content", QString::fromLatin1(
                                    encodeContent(v.value(QStringLiteral("content")).toMap()).toBase64()))
                + "</IOTAction>");
}

bool iotActionSupported(const QHash<QString, int> *a)
{
    return a && (abilityValue(a, QLatin1String("IOTLink")) & 1) != 0;
}

QVariantMap iotActionRange(const QHash<QString, int> *a)
{
    auto span = [](int lo, int hi) {
        return QVariantMap{{QStringLiteral("min"), lo}, {QStringLiteral("max"), hi}};
    };
    return {{QStringLiteral("maxNum"), abilityValue(a, QLatin1String("IOTLinkActionMax"))},
            {QStringLiteral("light"),
             QVariantMap{{QStringLiteral("type"), QStringList{QStringLiteral("alwaysOn"), QStringLiteral("flash")}},
                         {QStringLiteral("brightness"), span(1, 100)}}},
            {QStringLiteral("bell"),
             QVariantMap{{QStringLiteral("type"), QStringList{QStringLiteral("times"), QStringLiteral("duration")}},
                         {QStringLiteral("times"), span(1, 100)},
                         {QStringLiteral("duration"), span(1, 3600)}}}};
}

// The camera's channel item: <IOTLinkAbility> -> the alarm types the action
// may react to, in table order.
QVariantMap iotLinkGatesRange(const QHash<QString, int> *a)
{
    const int bits = leaf(a, QStringLiteral("IOTLinkAbility"));
    QStringList types;
    for (int i = 0; i < kAlarmCount; ++i)
        if ((bits >> i) & 1)
            types << QString::fromLatin1(kAlarms[i]);
    return {{QStringLiteral("supported"), (leaf(a, QStringLiteral("host.IOTLink")) & 1) != 0},
            {QStringLiteral("alarmType"), types},
            {QStringLiteral("audioCfg"), leaf(a, QStringLiteral("noAudio")) != 1}};
}

QVariantMap parseIotBindInfo(const QByteArray &xml)
{
    Node body;
    if (!parseTree(xml, u"body", &body))
        return {};
    QVariantList items;
    if (!body.children.isEmpty())
        for (const Node &it : body.children.first().children) {
            if (it.name.compare(QLatin1String("item"), Qt::CaseInsensitive) != 0 || items.size() >= 64)
                continue;
            const qint64 mode = it.num(u"mode");
            items << QVariantMap{{QStringLiteral("deviceName"), it.str(u"name")},
                                 {QStringLiteral("uid"), it.str(u"uid")},
                                 {QStringLiteral("deviceType"), typeName(it.num(u"deviceType"))},
                                 {QStringLiteral("mode"), mode == 1 ? QStringLiteral("initiative")
                                                                    : QStringLiteral("passive")}};
        }
    return {{QStringLiteral("bindInfoList"), items}};
}

// openClose 1 -> power, type -> type, duration, brightness, flashfreq; the
// bell's: startStop, type, duration, repeatCount (times), volume, audioID.
// Each counts when the leaf is 1. Kept by parseAbilityHost as
// "IOTsupport.<block>.<leaf>".
QVariantMap iotBindInfoRange(const QHash<QString, int> *a)
{
    auto on = [a](const char *block, const char *leafName) {
        return abilityValue(a, QLatin1String(QByteArray("IOTsupport.") + block + '.' + leafName)) == 1;
    };
    int max = abilityValue(a, QLatin1String("IOTLinkActionMax"));
    return {{QStringLiteral("iotActionMaxNum"), max},
            {QStringLiteral("plug"),
             QVariantMap{{QStringLiteral("supportPower"), on("smartPlug", "openClose")},
                         {QStringLiteral("supportDuration"), on("smartPlug", "duration")}}},
            {QStringLiteral("light"),
             QVariantMap{{QStringLiteral("supportPower"), on("alertorLight", "openClose")},
                         {QStringLiteral("supportType"), on("alertorLight", "type")},
                         {QStringLiteral("supportDuration"), on("alertorLight", "duration")},
                         {QStringLiteral("supportBrightness"), on("alertorLight", "brightness")},
                         {QStringLiteral("supportFlashFreq"), on("alertorLight", "flashfreq")}}},
            {QStringLiteral("bell"),
             QVariantMap{{QStringLiteral("supportPower"), on("alertorBell", "startStop")},
                         {QStringLiteral("supportType"), on("alertorBell", "type")},
                         {QStringLiteral("supportDuration"), on("alertorBell", "duration")},
                         {QStringLiteral("supportTimes"), on("alertorBell", "repeatCount")},
                         {QStringLiteral("supportVolume"), on("alertorBell", "volume")},
                         {QStringLiteral("supportAudioId"), on("alertorBell", "audioID")}}}};
}

// User, password and deviceType only for IOTBind; IOTUnbind carries uid and
// name.
QByteArray iotBindBody(const QString &name, const QString &uid, const QString &user, const QString &password,
                       int deviceType, bool bind)
{
    QByteArray b = "<IOTBindUnBind version=\"1.1\">" + el("uid", clip31(uid)) + el("name", clip31(name));
    if (bind)
        b += el("user", clip31(user)) + el("password", clip31(password)) + el("deviceType", qint64(deviceType));
    return wrap(b + "</IOTBindUnBind>");
}
} // namespace rl::bcfeatures
