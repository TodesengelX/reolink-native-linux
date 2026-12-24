// Timed Sleep and Privacy Mode.
// Timed Sleep: the power saving task, device level.
// - 424: see buildPowerSaving.
// Privacy Mode: the sleep state, channel level.
// Gives value {state, mode, pPos, tPos, imageName} and
// range.supportSleepModePosition.
// - 575 state / position: see buildSleepState / buildSleepPosition.
// - Support: sleepMode.ver > 0.

#include "BaichuanFeaturesInternal.h"

#include <QXmlStreamReader>

namespace rl::bcfeatures {

using namespace detail;

namespace {

// '1' where the source has '1', '0' elsewhere, exactly n characters.
QString bits(const QString &t, int n)
{
    QString out(n, u'0');
    for (int i = 0; i < qMin(n, int(t.size())); ++i)
        if (t.at(i) == u'1')
            out[i] = u'1';
    return out;
}

// Strncasecmp over the device tag's own length, so a tag matches every name
// it begins.
bool sdkTag(QStringView name, QLatin1String tag)
{
    return !name.isEmpty() && tag.startsWith(name, Qt::CaseInsensitive);
}

// Leaves the reader at the element's end.
bool readSdkInt(QXmlStreamReader &r, int *out)
{
    bool first = true;
    bool ok = false;
    int depth = 0;
    while (!r.atEnd()) {
        const auto t = r.readNext();
        if (t == QXmlStreamReader::EndElement) {
            if (depth-- == 0)
                break;
        } else if (t == QXmlStreamReader::StartElement) {
            ++depth;
            first = false;
        } else if (t == QXmlStreamReader::Characters) {
            if (depth == 0 && first && !r.isWhitespace())
                ok = sdkXmlInt(r.text(), out);
            if (!r.isWhitespace())
                first = false;
        } else if (t == QXmlStreamReader::Comment || t == QXmlStreamReader::ProcessingInstruction) {
            first = false;
        }
    }
    return ok;
}

} // namespace

// 1 to 12 characters, an optional '-' then digits only, read with atoi.
// Bionic's atoi is (int) strtol with a 64-bit long, so a 12-digit number
// keeps its low 32 bits. (TinyXML condenses the text's outer white space,
// hence the trim.)
bool sdkXmlInt(QStringView text, int *out)
{
    const QStringView t = text.trimmed();
    if (t.isEmpty() || t.size() > 12)
        return false;
    const int from = t.startsWith(u'-') ? 1 : 0;
    for (int i = from; i < t.size(); ++i)
        if (t.at(i).unicode() < '0' || t.at(i).unicode() > '9')
            return false;
    *out = from == t.size() ? 0 : int(t.toLongLong());
    return true;
}

QVariantMap parsePowerSaving(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"PowerSaving", &n))
        return {};
    QVariantMap v;
    v.insert(QStringLiteral("enable"), n.num(u"enable") != 0);
    v.insert(QStringLiteral("timeTable"), bits(n.str(u"timeTable"), 168));
    v.insert(QStringLiteral("syncTime"), bits(n.str(u"syncTime"), 24));
    v.insert(QStringLiteral("syncMode"), n.str(u"syncMode"));
    return v;
}

// Only enable and timeTable.valueTable are filled, so syncMode "custom" and
// 24 zeros always go out.
QByteArray buildPowerSaving(int, const QVariantMap &v)
{
    return wrap("<PowerSaving version=\"1.1\">" + el("enable", v.value(QStringLiteral("enable")).toBool() ? 1 : 0)
                + el("timeTable", bits(v.value(QStringLiteral("timeTable")).toString(), 168))
                + el("syncMode", QStringLiteral("custom")) + el("syncTime", QString(24, u'0'))
                + "</PowerSaving>");
}

bool powerSavingSupported(const QHash<QString, int> *a)
{
    // GetAbility writes that bool as ver, so ver === 1 holds for any odd
    // value.
    return a && (a->value(QStringLiteral("powerSavingCfg")) & 1);
}

QVariantMap parseSleepCfg(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"sleepState", &n))
        return {};
    QVariantMap v;
    v.insert(QStringLiteral("state"), n.num(u"sleep") != 0);
    v.insert(QStringLiteral("mode"), n.num(u"mode") != 0);
    v.insert(QStringLiteral("pPos"), int(n.num(u"panPos")));
    v.insert(QStringLiteral("tPos"), int(n.num(u"tiltPos")));
    v.insert(QStringLiteral("imageName"), n.str(u"imageName"));
    return v;
}

// 575 state: <sleepState version="1.1"><operate>2</operate> <sleep/>.
QByteArray buildSleepState(int, const QVariantMap &v)
{
    return wrap("<sleepState version=\"1.1\">" + el("operate", 2)
                + el("sleep", v.value(QStringLiteral("state")).toBool() ? 1 : 0) + "</sleepState>");
}

// 575 position: <sleepState version="1.1"><operate>1</operate>
// <mode/><panPos/><tiltPos/><imageName/> (pPos, tPos, imageName into a
// 32-byte buffer).
QByteArray buildSleepPosition(int, const QVariantMap &v)
{
    QByteArray name = v.value(QStringLiteral("imageName")).toString().toUtf8();
    if (name.size() > 31)
        name.truncate(31);
    return wrap("<sleepState version=\"1.1\">" + el("operate", 1)
                + el("mode", v.value(QStringLiteral("mode")).toBool() ? 1 : 0)
                + el("panPos", v.value(QStringLiteral("pPos")).toInt())
                + el("tiltPos", v.value(QStringLiteral("tPos")).toInt())
                + el("imageName", QString::fromUtf8(name)) + "</sleepState>");
}

bool sleepModeSupported(const QHash<QString, int> *a)
{
    return a && (a->value(QStringLiteral("remoteAbility")) & 1);
}

QVariantMap sleepModeRange(const QHash<QString, int> *a)
{
    if (!a)
        return {};
    // Snaps the sub stream when the snap range lists it, else the main
    // stream.
    return {{QStringLiteral("supportSleepModePosition"), (a->value(QStringLiteral("remoteAbility")) & 2) != 0},
            {QStringLiteral("snapSubStream"), (a->value(QStringLiteral("snap")) & 0x10) != 0
                                              && (a->value(QStringLiteral("snap")) & 2) == 0}};
}

// - <statusList>: each <status> child is an item (<sleep>).
// - a <sleep> at the top is an item of its own, channel 0 (the struct starts
//   zeroed). Any int that doesn't read drops the whole report.
QList<SleepStatusItem> parseSleepStatusReport(const QByteArray &xml, bool *ok)
{
    QList<SleepStatusItem> out;
    if (ok)
        *ok = false;
    QXmlStreamReader r(xml);
    if (!r.readNextStartElement())
        return {};
    // x2s gets the element under <body>.
    if (r.name() == QLatin1String("body") && !r.readNextStartElement())
        return {};
    constexpr int kMaxItems = 64;
    while (r.readNextStartElement()) {
        const QString name = r.name().toString();
        if (sdkTag(name, QLatin1String("statusList"))) {
            while (r.readNextStartElement()) {
                if (!sdkTag(r.name(), QLatin1String("status")) || out.size() >= kMaxItems) {
                    r.skipCurrentElement();
                    continue;
                }
                SleepStatusItem item;
                int sleep = 0;
                while (r.readNextStartElement()) {
                    const QString leaf = r.name().toString();
                    const bool isChannel = sdkTag(leaf, QLatin1String("channelId"));
                    const bool isSleep = !isChannel && sdkTag(leaf, QLatin1String("sleep"));
                    if (!isChannel && !isSleep) {
                        r.skipCurrentElement();
                        continue;
                    }
                    int v = 0;
                    if (!readSdkInt(r, &v))
                        return {};
                    if (isChannel)
                        item.channel = v;
                    else
                        sleep = v;
                }
                item.sleep = sleep != 0;
                out.append(item);
            }
        } else if (out.size() < kMaxItems && sdkTag(name, QLatin1String("sleep"))) {
            int v = 0;
            if (!readSdkInt(r, &v))
                return {};
            out.append({0, v != 0});
        } else {
            r.skipCurrentElement();
        }
    }
    if (r.hasError())
        return {};
    if (ok)
        *ok = true;
    return out;
}

// Snap (cmd 109): <Snap version="1.1"> <channelId/><logicChannel/> (the
// channel), <time>0</time>, <fullFrame/>, <streamType> main (0) / sub (1) /
// ext (4).
QByteArray snapBody(int channel, bool subStream)
{
    return wrap("<Snap version=\"1.1\">" + el("channelId", channel) + el("logicChannel", channel) + el("time", 0)
                + el("fullFrame", 0) + el("streamType", QString::fromLatin1(subStream ? "sub" : "main"))
                + "</Snap>");
}

// <Snap> channelId, fileName, time, pictureSize (or size); the picture
// follows as binary.
qint64 snapPictureSize(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"Snap", &n))
        return -1;
    if (n.child(u"pictureSize"))
        return n.num(u"pictureSize", -1);
    return n.num(u"size", -1);
}

} // namespace rl::bcfeatures
