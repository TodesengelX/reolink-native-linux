#include "BaichuanFeaturesInternal.h"

#include <QVariantList>

#include <functional>

// The Sounds page's doorbell rows: the button tone, the auditions of the
// button sound and of the quick reply, and the audio file list / auto reply
// the reply audition picks its file from. Formats, cited per entry.

namespace rl::bcfeatures {

using namespace detail;

// Doorbell button tone (cmd 789 read / 790 write).
//   reply <DoorbellAudioCfg><id/><fileName/><format/><type>custom|default|
//           unknown</type><extId/><btnFormatSupport><format>pcm|adpcm|aac
//           </format>…</btnFormatSupport>.
//   request <DoorbellAudioCfg version="1.1"><id/><fileName/><type/>[<extId/>
//           When set]. Default = id -3, type default, extId "-3", fileName t
//           = "Default Reply".
QVariantMap parseDoorbellButtonAudio(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"DoorbellAudioCfg", &n))
        return {};
    QVariantMap m;
    m.insert(QStringLiteral("id"), n.num(u"id", -1));
    m.insert(QStringLiteral("fileName"), n.str(u"fileName"));
    m.insert(QStringLiteral("type"), n.str(u"type"));
    m.insert(QStringLiteral("extId"), n.str(u"extId"));
    QStringList formats;
    if (const Node *b = n.child(u"btnFormatSupport"))
        for (const Node &c : b->children)
            if (c.name.compare(QLatin1String("format"), Qt::CaseInsensitive) == 0)
                formats << c.text.trimmed();
    m.insert(QStringLiteral("btnFormatSupport"), formats);
    return m;
}

QByteArray buildDoorbellButtonAudio(int, const QVariantMap &v)
{
    QByteArray x = "<DoorbellAudioCfg version=\"1.1\">";
    x += el("id", v.value(QStringLiteral("id")).toLongLong());
    x += el("fileName", v.value(QStringLiteral("fileName")).toString());
    const QString type = v.value(QStringLiteral("type")).toString();
    x += el("type", type == QLatin1String("custom") || type == QLatin1String("default")
                        ? type : QStringLiteral("unknown"));
    const QString ext = v.value(QStringLiteral("extId")).toString();
    if (!ext.isEmpty())
        x += el("extId", ext);
    x += "</DoorbellAudioCfg>";
    return wrap(x);
}

// The device's audio files (cmd 347): <audioFileInfo> items (fileName,
// fileSize, audioLen, timeout, custom, type alarm|reply, extId, fileFormat)
// plus <maxFileNumber> and <remainFileTotalDuration>. custom = <custom>
// non-zero here. Its name range is fixed (black list \/:*?"<>|).
QVariantMap parseAudioFileList(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"body", &n))
        return {};
    QVariantList files;
    int maxFiles = 0;
    std::function<void(const Node &)> walk = [&](const Node &p) {
        for (const Node &c : p.children) {
            if (c.name.compare(QLatin1String("audioFileInfo"), Qt::CaseInsensitive) == 0) {
                files << QVariantMap{{QStringLiteral("id"), c.num(u"id", -1)},
                                     {QStringLiteral("fileName"), c.str(u"fileName")},
                                     {QStringLiteral("duration"), c.num(u"audioLen")},
                                     {QStringLiteral("fileSize"), c.num(u"fileSize")},
                                     {QStringLiteral("extId"), c.str(u"extId")},
                                     {QStringLiteral("custom"), c.num(u"custom") != 0},
                                     {QStringLiteral("use"), c.str(u"type")}};
            } else if (c.name.compare(QLatin1String("maxFileNumber"), Qt::CaseInsensitive) == 0) {
                maxFiles = c.text.trimmed().toInt();
            } else {
                walk(c);
            }
        }
    };
    walk(n);
    return {{QStringLiteral("files"), files}, {QStringLiteral("maxFiles"), maxFiles}};
}

// Rename: <audioFileInfoList version="1.1"> with an <audioFileInfo>
// <channelId/><id/><fileName/> per file. writes the whole list back with the
// one name changed.
QByteArray buildAudioFileList(int channel, const QVariantMap &v)
{
    QByteArray x = "<audioFileInfoList version=\"1.1\">";
    for (const QVariant &f : v.value(QStringLiteral("files")).toList()) {
        const QVariantMap m = f.toMap();
        x += "<audioFileInfo>";
        x += el("channelId", qint64(channel)) + el("id", m.value(QStringLiteral("id")).toLongLong())
             + el("fileName", m.value(QStringLiteral("fileName")).toString());
        x += "</audioFileInfo>";
    }
    x += "</audioFileInfoList>";
    return wrap(x);
}

QByteArray buildHubAudioFileList(int, const QVariantMap &v)
{
    return buildAudioFileList(-1, v);
}

// Delete: <audioFileInfo version="1.1"><channelId/><id/>.
QByteArray deleteAudioFileBody(int channel, int id)
{
    QByteArray x = "<audioFileInfo version=\"1.1\">";
    x += el("channelId", qint64(channel)) + el("id", qint64(id));
    x += "</audioFileInfo>";
    return wrap(x);
}

// Import: <audioFileInfo version="1.1"><channelId/><fileSize/>
// <fileFormat>adpcm|aac|pcm</fileFormat> (format 1..3). The file follows in
// binaryData messages (BaichuanControl::uploadBinary). A negative channel (a
// Home Hub's own sound library: the hub's main device has channel -1) leaves
// out both the step-0 Extension and the body's <channelId>. The app's JSON
// "id" (the next free id) lands in the request, which this step never reads:
// it isn't sent.
QByteArray importAudioFileBody(int channel, qint64 fileSize, const QString &format)
{
    QByteArray x = "<audioFileInfo version=\"1.1\">";
    if (channel >= 0)
        x += el("channelId", qint64(channel));
    x += el("fileSize", fileSize);
    // <fileFormat> only for a format 1..3;'s hub import passes none (the
    // request struct stays zeroed).
    if (!format.isEmpty())
        x += el("fileFormat", format);
    x += "</audioFileInfo>";
    return wrap(x);
}

// Save the imported file: <audioFileInfo version="1.1"><type/><fileName/>
// <channelId/>[<extId/>]<fileFormat/>[<audioTags>…]. The type is the index in
// (alarm, reply, default, festival, doorbell)
QByteArray saveAudioFileBody(int channel, const QString &type, const QString &fileName,
                             const QString &format)
{
    QByteArray x = "<audioFileInfo version=\"1.1\">";
    // <channelId> only for a channel >= 0.
    x += el("type", type) + el("fileName", fileName);
    if (channel >= 0)
        x += el("channelId", qint64(channel));
    x += el("fileFormat", format);
    x += "</audioFileInfo>";
    return wrap(x);
}

// Auto reply: <AutoReply><enable/><timeout/><audioId/><extId/><fileName/>.
// audioId -1 = none, -2 = a cloud asset. 2, 5, 10, 15, 20 seconds.
QVariantMap parseAutoReply(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"AutoReply", &n))
        return {};
    return {{QStringLiteral("enable"), n.num(u"enable") != 0},
            {QStringLiteral("timeout"), n.num(u"timeout")},
            {QStringLiteral("audioId"), n.num(u"audioId", -1)},
            {QStringLiteral("extId"), n.str(u"extId")},
            {QStringLiteral("fileName"), n.str(u"fileName")},
            {QStringLiteral("timeouts"), QVariantList{2, 5, 10, 15, 20}}};
}

// Set: <AutoReply version="1.1"><enable/><timeout/><audioId/>[<extId/> only
// when audioId is -2]<fileName/>. reads the config, merges the change and
// writes it all back; the page passes the merged map.
QByteArray buildAutoReply(int, const QVariantMap &v)
{
    const qint64 audioId = v.value(QStringLiteral("audioId"), -1).toLongLong();
    QByteArray x = "<AutoReply version=\"1.1\">";
    x += el("enable", qint64(v.value(QStringLiteral("enable")).toBool() ? 1 : 0))
         + el("timeout", v.value(QStringLiteral("timeout")).toLongLong()) + el("audioId", audioId);
    if (audioId == -2)
        x += el("extId", v.value(QStringLiteral("extId")).toString());
    x += el("fileName", v.value(QStringLiteral("fileName")).toString());
    x += "</AutoReply>";
    return wrap(x);
}

// <audioPlayInfo
// version="1.1"><channelId/><playMode/><playDuration/><playTimes/><onOff/>.
// Fields left out are 0. The JSON's duration / times / enable land in
// playDuration / playTimes / onOff.
QByteArray audioAlarmPlayBody(int channel, int playMode, int times, int duration, int onOff)
{
    QByteArray x = "<audioPlayInfo version=\"1.1\">";
    x += el("channelId", qint64(channel)) + el("playMode", qint64(playMode))
         + el("playDuration", qint64(duration)) + el("playTimes", qint64(times))
         + el("onOff", qint64(onOff));
    x += "</audioPlayInfo>";
    return wrap(x);
}

// Plays with timeout 10.
QByteArray playAudioFileBody(int channel, int id, int timeout)
{
    QByteArray x = "<audioFileInfo version=\"1.1\">";
    x += el("channelId", qint64(channel)) + el("id", qint64(id)) + el("timeout", qint64(timeout));
    x += "</audioFileInfo>";
    return wrap(x);
}

// alarmVolume, cuesVolume, musicIdList of
// <musicId><channel/><id/><alarmMusicId/></musicId>, alarmPauseTime. The
// write sends the firmware's own spelling <DeiveAudioCfg version="1.1"> with
// alarmVolume, cuesVolume, the whole musicIdList and alarmPauseTime; the
// whole value is written with one volume changed. Range: both volumes 0-100.
QVariantMap parseDeviceAudioCfg(const QByteArray &xml)
{
    Node body;
    if (!parseTree(xml, u"body", &body) || body.children.isEmpty())
        return {};
    const Node &c = body.children.first();
    if (!c.child(u"alarmVolume") && !c.child(u"cuesVolume"))
        return {};
    QVariantMap m;
    m.insert(QStringLiteral("alarmVolume"), int(c.num(u"alarmVolume")));
    m.insert(QStringLiteral("cuesVolume"), int(c.num(u"cuesVolume")));
    m.insert(QStringLiteral("alarmPauseTime"), int(c.num(u"alarmPauseTime")));
    QVariantList music;
    if (const Node *l = c.child(u"musicIdList"))
        for (const Node &e : l->children)
            if (e.name.compare(u"musicId", Qt::CaseInsensitive) == 0)
                music << QVariantMap{{QStringLiteral("channel"), int(e.num(u"channel"))},
                                     {QStringLiteral("id"), int(e.num(u"id"))},
                                     {QStringLiteral("alarmMusicId"), int(e.num(u"alarmMusicId"))}};
    m.insert(QStringLiteral("music"), music);
    return m;
}

// Range.supportAudioFileList: the host block's present flag and = the host's
// own <audioVersion> bit 6. Read the hub's file list only with it.
QVariantMap deviceAudioCfgRange(const QHash<QString, int> *a)
{
    bool listed = false;
    const quint32 av = a ? quint32(detail::leaf(a, QStringLiteral("audioVersion"), &listed)) : 0u;
    return {{QStringLiteral("supportAudioFileList"), listed && ((av >> 6) & 1u)}};
}

QByteArray buildDeviceAudioCfg(int, const QVariantMap &v)
{
    auto n = [&](const char *k) { return v.value(QString::fromLatin1(k)).toLongLong(); };
    QByteArray x = "<DeiveAudioCfg version=\"1.1\">";
    x += el("alarmVolume", n("alarmVolume")) + el("cuesVolume", n("cuesVolume")) + "<musicIdList>";
    for (const QVariant &e : v.value(QStringLiteral("music")).toList()) {
        const QVariantMap m = e.toMap();
        x += "<musicId>" + el("channel", m.value(QStringLiteral("channel")).toLongLong())
             + el("id", m.value(QStringLiteral("id")).toLongLong())
             + el("alarmMusicId", m.value(QStringLiteral("alarmMusicId")).toLongLong()) + "</musicId>";
    }
    x += "</musicIdList>" + el("alarmPauseTime", n("alarmPauseTime")) + "</DeiveAudioCfg>";
    return wrap(x);
}

} // namespace rl::bcfeatures
