#include "BaichuanFeaturesInternal.h"

#include <QCryptographicHash>
#include <QDate>
#include <QDateTime>
#include <QList>
#include <QMap>
#include <QTimeZone>
#include <QVariantList>
#include <QXmlStreamReader>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <QVector>

namespace rl::bcfeatures {

// ---- Services / ports (cmd 37 read, 36 write) -----------------------------
// (context 2042) then, if that worked, both to cmd 36
//   <ServerPort><serverPort/><enable/></ServerPort> always
//   <HttpPort><httpPort/><enable/></HttpPort> when its port >= 1
//   <HttpsPort><httpsPort/><enable/></HttpsPort> when its port >= 1 and
//   RtspPort, OnvifPort, RtmpPort the same way (port >= 1). The value carries
//   only the services the device supports; a supported service's current port
//   and enable are sent; a missing one goes as 0. Replies may add
//   <enableValid> and <reason> in each element; A service with enableValid 0
//   is off: it isn't available on battery power.
// Their switches bit 1. Port range 1-65535.
namespace detail {
int abilityValue(const QHash<QString, int> *a, QLatin1String key);
const char *const kPortServices[] = {"server", "http", "https", "rtsp", "onvif", "rtmp"};
const char *const kPortElements[] = {"ServerPort", "HttpPort", "HttpsPort", "RtspPort", "OnvifPort", "RtmpPort"};

QByteArray portElement(const QVariantMap &v, int i)
{
    const QVariantMap m = v.value(QString::fromLatin1(kPortServices[i])).toMap();
    const QByteArray el = kPortElements[i];
    const QByteArray portTag = QByteArray(kPortServices[i]) + "Port";
    return "<" + el + " version=\"1.1\">" + ::rl::bcfeatures::el(portTag.constData(), m.value(QStringLiteral("port")).toInt())
           + ::rl::bcfeatures::el("enable", m.value(QStringLiteral("enable")).toBool() ? 1 : 0) + "</" + el + ">";
}
} // namespace detail

QVariantMap parseNetPort(const QByteArray &xml)
{
    QVariantMap out;
    for (int i = 0; i < 6; ++i) {
        Node n;
        if (!parseTree(xml, QString::fromLatin1(kPortElements[i]), &n))
            continue;
        out.insert(QString::fromLatin1(kPortServices[i]),
                   QVariantMap{{QStringLiteral("port"), int(n.num(QString::fromLatin1(kPortServices[i]) + QStringLiteral("Port")))},
                               {QStringLiteral("enable"), n.num(u"enable") != 0},
                               {QStringLiteral("enableValid"), n.num(u"enableValid", 1) != 0}});
    }
    return out;
}

QList<QByteArray> buildNetPortParts(int, const QVariantMap &v)
{
    QByteArray normal = portElement(v, 0), advanced;
    for (int i = 1; i < 3; ++i)
        if (v.value(QString::fromLatin1(kPortServices[i])).toMap().value(QStringLiteral("port")).toInt() >= 1)
            normal += portElement(v, i);
    for (int i = 3; i < 6; ++i)
        if (v.value(QString::fromLatin1(kPortServices[i])).toMap().value(QStringLiteral("port")).toInt() >= 1)
            advanced += portElement(v, i);
    return {wrap(normal), wrap(advanced)};
}

QByteArray buildNetPort(int ch, const QVariantMap &v)
{
    return buildNetPortParts(ch, v).value(0);
}

QVariantMap netPortRange(const QHash<QString, int> *a)
{
    const bool listed = hostHas(a, "netPort");
    const int np = hostVal(a, "netPort");
    const int type = a ? a->value(kDeviceTypeKey) : 0;
    const bool fallback = type != 8 && type != 126;
    auto bit = [](int v, int b) { return ((v >> b) & 1) != 0; };
    // RTSP and ONVIF are not.
    const bool force = bit(np, 6);
    const bool server = (listed ? bit(np, 0) : fallback) && !force;
    const bool http = (listed ? bit(np, 1) : fallback) && !force;
    const bool https = (listed ? bit(np, 2) : fallback) && !force;
    const bool rtsp = bit(hostVal(a, "rtsp"), 0);
    const bool onvif = bit(hostVal(a, "onvif"), 0);
    const bool rtmp = bit(hostVal(a, "rtmp"), 0) && !force;
    const bool battery = hostVal(a, "battery") > 0;
    const bool page = (server || http || https || rtsp || rtmp) && type != 11 && (!battery || force);
    return {{QStringLiteral("pageSupported"), page},
            {QStringLiteral("showServer"), server},
            {QStringLiteral("showHttp"), http},
            {QStringLiteral("showHttps"), https},
            {QStringLiteral("showRtmp"), rtmp},
            // ability httpsCert.ver: host <netSecurity> bit 0 (the HTTPS
            // group's Certificate Setup row).
            {QStringLiteral("httpsCert"), bit(hostVal(a, "netSecurity"), 0)},
            {QStringLiteral("supportServer"), listed ? bit(np, 0) : fallback},
            {QStringLiteral("supportHttp"), listed ? bit(np, 1) : fallback},
            {QStringLiteral("supportHttps"), listed ? bit(np, 2) : fallback},
            {QStringLiteral("supportHttpEnable"), bit(np, 4)},
            {QStringLiteral("supportHttpsEnable"), bit(np, 5)},
            {QStringLiteral("force"), bit(np, 6)},
            {QStringLiteral("supportRtsp"), bit(hostVal(a, "rtsp"), 0)},
            {QStringLiteral("supportRtspEnable"), bit(hostVal(a, "rtsp"), 1)},
            {QStringLiteral("supportOnvif"), bit(hostVal(a, "onvif"), 0)},
            {QStringLiteral("supportOnvifEnable"), bit(hostVal(a, "onvif"), 1)},
            {QStringLiteral("supportRtmp"), bit(hostVal(a, "rtmp"), 0)},
            {QStringLiteral("supportRtmpEnable"), bit(hostVal(a, "rtmp"), 1)},
            {QStringLiteral("portMin"), 1},
            {QStringLiteral("portMax"), 65535}};
}

// The device list entries (shown()): Storage = storageRange supported;
// netPortRange pageSupported, the super admin's only, checked in QML. Not
// ability gates. Lists the hub's Audio page on it.
QVariantMap hostEntryGatesRange(const QHash<QString, int> *a)
{
    if (!a)
        return {};
    return {{QStringLiteral("hubAudio"), a->value(kDeviceTypeKey) == 13},
            {QStringLiteral("deviceType"), a->value(kDeviceTypeKey)},
            // adding / removing cameras and the Auto Add switch.
            {QStringLiteral("cameraManage"), deviceManagementSupported(a)},
            {QStringLiteral("autoAdd"), uiCfgSupported(a)},
            {QStringLiteral("storage"), storageRange(a).value(QStringLiteral("supported")).toBool()},
            {QStringLiteral("netLocal"), localLinkSupported(a)},
            {QStringLiteral("netAdvance"), netPortRange(a).value(QStringLiteral("pageSupported")).toBool()},
            {QStringLiteral("crossCamera"), crossCameraTrackSupported(a)},
            {QStringLiteral("aiAlarmSample"), aiAlarmSampleSupported(a)},
            // The host <wifi>, never on a wifi_nvr (5) or behind a hub.
            {QStringLiteral("wifi"), a->value(kDeviceTypeKey) != 5 && a->value(kDeviceTypeKey) != 13
                                         && detail::abilityValue(a, QLatin1String("wifi")) != 0},
            {QStringLiteral("eventLog"),
             a->value(kDeviceTypeKey) == 13
                 || (eventLogSupported(a) && (detail::abilityValue(a, QLatin1String("replayVersion")) & 0x10) != 0)},
            {QStringLiteral("eventLogTypes"), eventLogAlarmTypes(a)},
            {QStringLiteral("eventTypeList"), eventTypeListSupported(a)},
            // Iot.ver = host <IOTLink> bit 0.
            {QStringLiteral("iotLink"), (detail::abilityValue(a, QLatin1String("IOTLink")) & 1) != 0},
            // The login DeviceInfo <authMode> is authCode (2): the role can
            // be 'auth-normal', whose playback permission is the wire 511
            // access user's ability bit 1.
            {QStringLiteral("authCode"), accessUserCfgSupported(a)},
            {QStringLiteral("aiBoost"), aiBoostSupported(a)},
            {QStringLiteral("eventBriefChannelAlarmCount"),
             ((detail::leaf(a, QStringLiteral("logVersion")) >> 3) & 1) != 0}};
}

// The channel's <shelter> when listed, else supported (unless the device is a
// BASE, which we don't model).
bool shelterSupported(const QHash<QString, int> *a)
{
    if (a && a->contains(QStringLiteral("shelter")))
        return a->value(QStringLiteral("shelter")) != 0;
    return true;
}

// bit 22 of the channel block's word, <newIspCfg>; not listed means not
// supported.
bool nightVisionModeSupported(const QHash<QString, int> *a)
{
    return a && a->contains(QStringLiteral("newIspCfg"))
           && (quint32(a->value(QStringLiteral("newIspCfg"))) >> 22) & 1u;
}

bool encodeResized(const QVariantMap &wanted)
{
    for (auto it = wanted.constBegin(); it != wanted.constEnd(); ++it)
        if (it.key().endsWith(QLatin1String("/width")))
            return true;
    return false;
}

QVariantMap encodeReadBack(const QVariantMap &wanted, const QVariantMap &sent, const QVariantMap &after)
{
    if (after.value(QStringLiteral("mainStream/present")).toBool())
        return after;
    bool restarts = encodeResized(wanted);
    if (sent.value(QStringLiteral("restartWhenResChanged")).toBool())
        for (auto it = wanted.constBegin(); it != wanted.constEnd(); ++it)
            restarts = restarts || it.key().endsWith(QLatin1String("/videoEncType"))
                       || it.key().endsWith(QLatin1String("/smartH265Enable"));
    return restarts ? sent : QVariantMap();
}

bool encodeSizeIgnored(const QVariantMap &wanted, const QVariantMap &before, const QVariantMap &after)
{
    for (auto it = wanted.constBegin(); it != wanted.constEnd(); ++it) {
        if (!it.key().endsWith(QLatin1String("/width")))
            continue;
        const QString height = it.key().chopped(5) + QLatin1String("height");
        const auto size = [&](const QVariantMap &m) {
            return std::pair(m.value(it.key()).toLongLong(), m.value(height).toLongLong());
        };
        if (size(after) == size(before) && size(after) != size(wanted))
            return true;
    }
    return false;
}

bool readBackMatches(const QString &feature, const QVariantMap &wanted, const QVariantMap &after)
{
    if (after.isEmpty())
        return false;
    if (feature == QLatin1String("ioIn") || feature == QLatin1String("ioOut"))
        return ioReadBackMatches(wanted, after);
    if (feature == QLatin1String("polygonMask"))
        return polygonMaskReadBackMatches(wanted, after);
    if (feature == QLatin1String("uiCfg"))
        return !wanted.contains(QStringLiteral("enableAutoAddDev"))
               || wanted.value(QStringLiteral("enableAutoAddDev")).toBool()
                      == after.value(QStringLiteral("enableAutoAddDev")).toBool();
    if (feature == QLatin1String("snapTlpsEnable"))
        return wanted.value(QStringLiteral("enable")).toBool() == after.value(QStringLiteral("enable")).toBool();
    if (feature == QLatin1String("snmp"))
        return snmpReadBackMatches(wanted, after);
    if (feature == QLatin1String("whiteLed"))
        return whiteLedReadBackMatches(wanted, after);
    if (feature == QLatin1String("sportRecord"))
        return sportRecordReadBackMatches(wanted, after);
    if (feature == QLatin1String("powerMode"))
        return powerModeReadBackMatches(wanted, after);
    if (feature == QLatin1String("preRecord"))
        return preRecordReadBackMatches(wanted, after);
    if (feature == QLatin1String("batteryMode"))
        return batteryModeReadBackMatches(wanted, after);
    if (feature == QLatin1String("photoRecord"))
        return photoRecordReadBackMatches(wanted, after);
    if (feature == QLatin1String("mdTriggerRecord") || feature == QLatin1String("mdRecordSelf"))
        return mdTriggerRecordReadBackMatches(wanted, after);
    if (feature == QLatin1String("sceneAlarm"))
        return sceneAlarmReadBackMatches(wanted, after);
    if (feature == QLatin1String("recEncCfg"))
        return recEncReadBackMatches(wanted, after);
    if (feature == QLatin1String("apCfg"))
        return apCfgReadBackMatches(wanted, after);
    if (feature == QLatin1String("webhook") || feature == QLatin1String("webhookCh"))
        return webhookReadBackMatches(wanted, after);
    if (feature == QLatin1String("webhookNotify") || feature == QLatin1String("webhookNotifyCh"))
        return webhookNotifyReadBackMatches(wanted, after);
    if (feature == QLatin1String("timeLapse")) {
        for (const char *k : {"overwrite", "enable", "id", "properties", "neverEnd", "interval", "frameRate",
                              "streamType", "taskType"})
            if (wanted.contains(QString::fromLatin1(k))
                && wanted.value(QString::fromLatin1(k)) != after.value(QString::fromLatin1(k)))
                return false;
        return true;
    }
    // The pair screen re-reads without comparing.
    if (feature == QLatin1String("largeBatteryInfo"))
        return true;
    // Keep the value sent once the set succeeds (an image-layout switch
    // restarts the camera); re-reads the cross-camera cfg without comparing.
    if (feature == QLatin1String("fishEyeCfg") || feature == QLatin1String("binoStitchCfg")
        || feature == QLatin1String("crossCameraTrack"))
        return true;
    if (feature == QLatin1String("recordEnable"))
        return !wanted.contains(QStringLiteral("mainSwitch"))
               || wanted.value(QStringLiteral("mainSwitch")).toBool() == after.value(QStringLiteral("mainSwitch")).toBool();
    if (feature == QLatin1String("nvrRecordCfg")) {
        for (const char *k : {"recordDelayTime", "packageTime", "batteryRecordTime"})
            if (wanted.contains(QString::fromLatin1(k))
                && wanted.value(QString::fromLatin1(k)).toLongLong() != after.value(QString::fromLatin1(k)).toLongLong())
                return false;
        return true;
    }
    if (feature == QLatin1String("aiSnapTlps")) {
        for (const char *k : {"enable", "osdEnable"})
            if (wanted.contains(QString::fromLatin1(k))
                && wanted.value(QString::fromLatin1(k)).toBool() != after.value(QString::fromLatin1(k)).toBool())
                return false;
        return true;
    }
    if (feature == QLatin1String("autoReply")) {
        for (const char *k : {"enable", "timeout", "audioId"})
            if (wanted.contains(QString::fromLatin1(k))
                && wanted.value(QString::fromLatin1(k)).toLongLong() != after.value(QString::fromLatin1(k)).toLongLong())
                return false;
        return true;
    }
    if (feature == QLatin1String("audioFileList") || feature == QLatin1String("hubAudioFileList")) {
        // A rename: every file asked for is listed under its id with that name.
        QHash<qint64, QString> names;
        for (const QVariant &v : after.value(QStringLiteral("files")).toList())
            names.insert(v.toMap().value(QStringLiteral("id")).toLongLong(),
                         v.toMap().value(QStringLiteral("fileName")).toString());
        for (const QVariant &v : wanted.value(QStringLiteral("files")).toList()) {
            const QVariantMap m = v.toMap();
            const qint64 id = m.value(QStringLiteral("id")).toLongLong();
            if (!names.contains(id) || names.value(id) != m.value(QStringLiteral("fileName")).toString())
                return false;
        }
        return true;
    }
    if (feature == QLatin1String("mdSens")) {
        // Numbers come back as qint64 from the parser and as doubles from QML.
        auto same = [](const QVariant &a, const QVariant &b) {
            if (a.typeId() == QMetaType::QVariantList || b.typeId() == QMetaType::QVariantList) {
                const QVariantList x = a.toList(), y = b.toList();
                if (x.size() != y.size())
                    return false;
                for (int i = 0; i < x.size(); ++i) {
                    const QVariantMap m = x.at(i).toMap(), n = y.at(i).toMap();
                    for (auto it = m.constBegin(); it != m.constEnd(); ++it)
                        if (it.value().toLongLong() != n.value(it.key()).toLongLong())
                            return false;
                }
                return true;
            }
            return a.toString() == b.toString();
        };
        for (const char *k : {"enable", "sensDef", "sens", "segments", "timeTable"}) {
            const QString key = QString::fromLatin1(k);
            if (!wanted.contains(key))
                continue;
            if (key == QLatin1String("enable")) {
                if (wanted.value(key).toBool() != after.value(key).toBool())
                    return false;
            } else if (key == QLatin1String("sensDef")) {
                if (wanted.value(key).toLongLong() != after.value(key).toLongLong())
                    return false;
            } else if (!same(wanted.value(key), after.value(key))) {
                return false;
            }
        }
        return true;
    }
    if (feature == QLatin1String("imageDetect"))
        return after.value(QStringLiteral("imageDetectEnable")).toBool()
               == wanted.value(QStringLiteral("imageDetectEnable")).toBool();
    if (feature == QLatin1String("deviceAudioCfg")) {
        if (after.value(QStringLiteral("alarmVolume")).toInt() != wanted.value(QStringLiteral("alarmVolume")).toInt()
            || after.value(QStringLiteral("cuesVolume")).toInt() != wanted.value(QStringLiteral("cuesVolume")).toInt())
            return false;
        // A ringtone change: each channel's ids as written.
        if (!wanted.contains(QStringLiteral("music")))
            return true;
        QHash<int, QPair<int, int>> got;
        for (const QVariant &e : after.value(QStringLiteral("music")).toList()) {
            const QVariantMap m = e.toMap();
            got.insert(m.value(QStringLiteral("channel")).toInt(),
                       {m.value(QStringLiteral("id")).toInt(), m.value(QStringLiteral("alarmMusicId")).toInt()});
        }
        for (const QVariant &e : wanted.value(QStringLiteral("music")).toList()) {
            const QVariantMap m = e.toMap();
            const auto it = got.constFind(m.value(QStringLiteral("channel")).toInt());
            if (it == got.cend() || it->first != m.value(QStringLiteral("id")).toInt()
                || it->second != m.value(QStringLiteral("alarmMusicId")).toInt())
                return false;
        }
        return true;
    }
    if (feature == QLatin1String("yoloWorld")) {
        // Every patched field reads back on its type.
        const QVariantList items = after.value(QStringLiteral("items")).toList();
        for (const QVariant &pv : wanted.value(QStringLiteral("patch")).toList()) {
            const QVariantMap p = pv.toMap();
            const QString type = p.value(QStringLiteral("type")).toString();
            QVariantMap got;
            for (const QVariant &iv : items)
                if (iv.toMap().value(QStringLiteral("type")).toString() == type)
                    got = iv.toMap();
            if (got.isEmpty())
                continue; // a type the camera doesn't list isn't written
            for (auto k = p.constBegin(); k != p.constEnd(); ++k) {
                if (k.key() == QLatin1String("type"))
                    continue;
                if (qAbs(got.value(k.key()).toDouble() - k.value().toDouble()) > 1e-4)
                    return false;
            }
        }
        return true;
    }
    if (feature == QLatin1String("aiTrack")) {
        if (after.value(QStringLiteral("enable")).toBool() != wanted.value(QStringLiteral("enable")).toBool())
            return false;
        auto sorted = [](QStringList l) { l.sort(); return l; };
        if (wanted.value(QStringLiteral("hasTypes")).toBool()
            && sorted(after.value(QStringLiteral("types")).toStringList())
                   != sorted(wanted.value(QStringLiteral("types")).toStringList()))
            return false;
        if (wanted.value(QStringLiteral("modeAbility")).toInt() != 0
            && after.value(QStringLiteral("mode")) != wanted.value(QStringLiteral("mode")))
            return false;
        for (const char *k : {"disappearDelay", "stopDelay"}) {
            const int w = wanted.value(QString::fromLatin1(k), -1).toInt();
            if (w != -1 && after.value(QString::fromLatin1(k)).toInt() != w)
                return false;
        }
        return true;
    }
    if (feature == QLatin1String("featureTrack")) {
        if (after.value(QStringLiteral("enable")).toBool() != wanted.value(QStringLiteral("enable")).toBool())
            return false;
        if (wanted.value(QStringLiteral("supportType")).toBool()
            && after.value(QStringLiteral("types")).toStringList() != wanted.value(QStringLiteral("types")).toStringList())
            return false;
        return !wanted.value(QStringLiteral("supportPriority")).toBool()
               || after.value(QStringLiteral("priorities")).toStringList()
                      == wanted.value(QStringLiteral("priorities")).toStringList();
    }
    if (feature == QLatin1String("aiTrackSchedule"))
        return after.value(QStringLiteral("timeTable")) == wanted.value(QStringLiteral("timeTable"));
    if (feature == QLatin1String("soundDetect"))
        return after.value(QStringLiteral("level")).toInt() == wanted.value(QStringLiteral("level")).toInt();
    if (feature == QLatin1String("aiExtRec"))
        return after.value(QStringLiteral("enable")).toBool() == wanted.value(QStringLiteral("enable")).toBool();
    if (feature == QLatin1String("aiEnhanceDetect"))
        return after.value(QStringLiteral("mode")) == wanted.value(QStringLiteral("mode"));
    if (feature == QLatin1String("tamperAlarm"))
        return after.value(QStringLiteral("enable")).toBool() == wanted.value(QStringLiteral("enable")).toBool();
    if (feature == QLatin1String("heatmapCfg") || feature.startsWith(QLatin1String("flowCross"))
        || feature.startsWith(QLatin1String("flowRegion")))
        return flowReadBackMatches(feature, wanted, after);
    if (feature == QLatin1String("recTaskStatus"))
        return after.value(QStringLiteral("status")) == wanted.value(QStringLiteral("status"));
    if (feature == QLatin1String("storage")) {
        // A format isn't a setting to read back: it counts as done once the
        // request succeeds and the disk list reads again.
        return after.contains(QStringLiteral("hardDisk"));
    }
    if (feature.startsWith(QLatin1String("smartAi"))) {
        // One rule per write: an added or changed rule must be listed under
        // its index with the name asked for, a deleted one gone.
        const QVariantMap want = wanted.value(QStringLiteral("item")).toMap();
        const qint64 index = want.value(QStringLiteral("index")).toLongLong();
        const QString op = wanted.value(QStringLiteral("op")).toString();
        for (const QVariant &v : after.value(QStringLiteral("items")).toList()) {
            const QVariantMap it = v.toMap();
            if (it.value(QStringLiteral("index")).toLongLong() != index)
                continue;
            return op != QLatin1String("delete")
                   && it.value(QStringLiteral("name")).toString() == want.value(QStringLiteral("name")).toString();
        }
        return op == QLatin1String("delete") && after.contains(QStringLiteral("items"));
    }
    if (feature == QLatin1String("userCfg")) {
        // An added or changed user must be listed (with the level asked for
        // when added), a deleted one gone. Passwords never read back.
        QHash<QString, QString> now;
        for (const QVariant &it : after.value(QStringLiteral("user")).toList()) {
            const QVariantMap u = it.toMap();
            now.insert(u.value(QStringLiteral("userName")).toString(), u.value(QStringLiteral("userLevel")).toString());
        }
        for (const QVariant &it : wanted.value(QStringLiteral("user")).toList()) {
            const QVariantMap u = it.toMap();
            const QString name = u.value(QStringLiteral("userName")).toString();
            const QString action = u.value(QStringLiteral("action")).toString();
            if (action == QLatin1String("delete") && now.contains(name))
                return false;
            if (action == QLatin1String("modify") && !now.contains(name))
                return false;
            if (action == QLatin1String("add")
                && now.value(name, QStringLiteral("?")) != u.value(QStringLiteral("userLevel")).toString())
                return false;
        }
        return true;
    }
    if (feature == QLatin1String("httpsCert")) {
        // An import must read back with its names; a clear has no name to
        // check.
        if (wanted.value(QStringLiteral("action")).toString() != QLatin1String("import"))
            return true;
        return after.value(QStringLiteral("certName")) == wanted.value(QStringLiteral("certName"))
               && after.value(QStringLiteral("keyName")) == wanted.value(QStringLiteral("keyName"));
    }
    if (feature == QLatin1String("dayNightThreshold")) {
        if (wanted.contains(QStringLiteral("mode"))
            && wanted.value(QStringLiteral("mode")).toString() != after.value(QStringLiteral("mode")).toString())
            return false;
        if (wanted.contains(QStringLiteral("cur"))
            && wanted.value(QStringLiteral("cur")).toInt() != after.value(QStringLiteral("cur")).toInt())
            return false;
        const QVariantMap ws = wanted.value(QStringLiteral("schedule")).toMap();
        const QVariantMap as = after.value(QStringLiteral("schedule")).toMap();
        for (auto it = ws.constBegin(); it != ws.constEnd(); ++it)
            if (it.value().toInt() != as.value(it.key()).toInt())
                return false;
        return true;
    }
    if (feature == QLatin1String("ftp")) {
        QVariantMap w = wanted;
        w.remove(QStringLiteral("password"));
        for (auto it = w.constBegin(); it != w.constEnd(); ++it)
            if (after.contains(it.key()) && it.value() != after.value(it.key()))
                return false;
        return true;
    }
    if (feature == QLatin1String("email")) {
        QVariantMap w = wanted;
        const QString content = w.take(QStringLiteral("content")).toString();
        if (!content.isEmpty() && content != after.value(QStringLiteral("content")).toString())
            return false;
        w.remove(QStringLiteral("password")); // not necessarily echoed as written
        // The device masks the sender and recipient addresses in its reply
        // (test@test.com reads back as t**t@test.com): a '*' matches any
        // character of the address written.
        auto maskedEqual = [](const QString &written, const QString &read) {
            if (!read.contains(QLatin1Char('*')))
                return written == read;
            if (written.size() != read.size())
                return false;
            for (qsizetype i = 0; i < read.size(); ++i)
                if (read.at(i) != QLatin1Char('*') && read.at(i) != written.at(i))
                    return false;
            return true;
        };
        for (auto it = w.constBegin(); it != w.constEnd(); ++it) {
            if (!after.contains(it.key()))
                continue;
            const bool address = it.key() == QLatin1String("userName") || it.key().startsWith(QLatin1String("address"));
            if (address ? !maskedEqual(it.value().toString(), after.value(it.key()).toString())
                        : it.value() != after.value(it.key()))
                return false;
        }
        return true;
    }
    if (feature == QLatin1String("buzzerEnable") || feature == QLatin1String("mdAlarmAudio")
        || feature == QLatin1String("emailEnable") || feature == QLatin1String("ftpEnable")
        || feature == QLatin1String("mdAlarmEmail") || feature == QLatin1String("rfAlarmEmail")
        || feature == QLatin1String("rfAlarmRec")) {
        for (auto it = wanted.constBegin(); it != wanted.constEnd(); ++it)
            if (it.key() != QLatin1String("raw") && it.key() != QLatin1String("rfID") && after.contains(it.key())
                && it.value() != after.value(it.key()))
                return false;
        return true;
    }
    if (feature == QLatin1String("buzzerTask") || feature == QLatin1String("emailTask")
        || feature == QLatin1String("ftpTask") || feature == QLatin1String("recordSchedule")) {
        if (wanted.contains(QStringLiteral("enable"))
            && wanted.value(QStringLiteral("enable")).toBool() != after.value(QStringLiteral("enable")).toBool())
            return false;
        // Each type written must read back with its table.
        QHash<QString, QString> got;
        for (const QVariant &r : after.value(QStringLiteral("timeTable")).toList())
            got.insert(r.toMap().value(QStringLiteral("type")).toString(),
                       r.toMap().value(QStringLiteral("valueTable")).toString());
        for (const QVariant &r : wanted.value(QStringLiteral("timeTable")).toList()) {
            const QString t = r.toMap().value(QStringLiteral("type")).toString();
            if (got.contains(t) && got.value(t) != r.toMap().value(QStringLiteral("valueTable")).toString())
                return false;
        }
        return true;
    }
    if (feature == QLatin1String("systemTime")) {
        for (const char *k : {"timeZone", "timeFormat"})
            if (wanted.contains(QString::fromLatin1(k))
                && wanted.value(QString::fromLatin1(k)).toInt() != after.value(QString::fromLatin1(k)).toInt())
                return false;
        if (wanted.contains(QStringLiteral("osdFormat"))
            && wanted.value(QStringLiteral("osdFormat")).toString() != after.value(QStringLiteral("osdFormat")).toString())
            return false;
        if (wanted.value(QStringLiteral("year")).toInt() == 0)
            return true;
        // The device clock runs on; within 20 s counts as in sync.
        auto wall = [](const QVariantMap &m) {
            return QDateTime(QDate(m.value(QStringLiteral("year")).toInt(), m.value(QStringLiteral("month")).toInt(),
                                   m.value(QStringLiteral("day")).toInt()),
                             QTime(m.value(QStringLiteral("hour")).toInt(), m.value(QStringLiteral("minute")).toInt(),
                                   m.value(QStringLiteral("second")).toInt()),
                             QTimeZone::UTC);
        };
        const QDateTime w = wall(wanted), a = wall(after);
        return w.isValid() && a.isValid() && std::abs(w.secsTo(a)) <= 20;
    }
    if (feature == QLatin1String("autoUpdate"))
        return !after.isEmpty() && wanted.value(QStringLiteral("enable")).toBool() == after.value(QStringLiteral("enable")).toBool();
    if (feature == QLatin1String("autoReboot")) {
        for (const char *k : {"enable", "weekDay", "hour", "minute", "second"})
            if (wanted.contains(QLatin1String(k)) && wanted.value(QLatin1String(k)) != after.value(QLatin1String(k)))
                return false;
        return !after.isEmpty();
    }
    if (feature == QLatin1String("loginLock"))
        return wanted.value(QStringLiteral("loginLock")).toInt() == after.value(QStringLiteral("loginLock")).toInt();
    if (feature == QLatin1String("deviceName"))
        return wanted.value(QStringLiteral("deviceName")).toString() == after.value(QStringLiteral("deviceName")).toString();
    if (feature == QLatin1String("netPort")) {
        for (auto it = wanted.constBegin(); it != wanted.constEnd(); ++it) {
            const QVariantMap w = it.value().toMap(), a = after.value(it.key()).toMap();
            if (w.value(QStringLiteral("port")) != a.value(QStringLiteral("port"))
                || w.value(QStringLiteral("enable")).toBool() != a.value(QStringLiteral("enable")).toBool())
                return false;
        }
        return true;
    }
    if (feature == QLatin1String("ddns")) {
        QVariantMap w = wanted;
        w.remove(QStringLiteral("password")); // not necessarily echoed as written
        for (auto it = w.constBegin(); it != w.constEnd(); ++it)
            if (after.contains(it.key()) && it.value() != after.value(it.key()))
                return false;
        return true;
    }
    if (feature == QLatin1String("dst") || feature == QLatin1String("ntp") || feature == QLatin1String("localLink")
        || feature == QLatin1String("upnp") || feature == QLatin1String("p2p") || feature == QLatin1String("hybridge")) {
        for (auto it = wanted.constBegin(); it != wanted.constEnd(); ++it)
            if (after.contains(it.key()) && it.value() != after.value(it.key()))
                return false;
        return true;
    }
    if (feature == QLatin1String("encodeCfg")) {
        // A new resolution may come back adjusted; check the fields the
        // camera keeps as sent. It picks the video format for a new
        // resolution itself: an 8 MP camera goes from H.265 to H.264 at
        // 2560x1440 whatever was asked.
        const bool resized = encodeResized(wanted);
        for (auto it = wanted.constBegin(); it != wanted.constEnd(); ++it)
            if (it.key().endsWith(QLatin1String("/frameRate")) || it.key().endsWith(QLatin1String("/bitRate"))
                || (!resized
                    && (it.key().endsWith(QLatin1String("/videoEncType"))
                        || it.key().endsWith(QLatin1String("/smartH265Enable")))))
                if (after.contains(it.key()) && it.value().toString() != after.value(it.key()).toString())
                    return false;
        return true;
    }
    if (feature == QLatin1String("osd")) {
        for (auto it = wanted.constBegin(); it != wanted.constEnd(); ++it)
            if (after.contains(it.key()) && it.value().toString() != after.value(it.key()).toString())
                return false;
        return true;
    }
    if (feature == QLatin1String("ledState")) {
        // <mode> isn't in the reply.
        for (auto it = wanted.constBegin(); it != wanted.constEnd(); ++it)
            if (it.key() != QLatin1String("mode") && after.contains(it.key())
                && it.value().toString() != after.value(it.key()).toString())
                return false;
        return true;
    }
    if (feature == QLatin1String("doorbellLedRgb")) {
        const QVariantList w = wanted.value(QStringLiteral("rgbArray")).toList();
        const QVariantList a = after.value(QStringLiteral("rgbArray")).toList();
        for (int i = 0; i < w.size() && i < 19; ++i)
            if (i >= a.size() || (w.at(i).toLongLong() & 0xffffff) != a.at(i).toLongLong())
                return false;
        return true;
    }
    if (feature == QLatin1String("humanBlur")) {
        for (const char *k : {"width", "height"})
            if (wanted.contains(QString::fromLatin1(k))
                && wanted.value(QString::fromLatin1(k)).toLongLong() != after.value(QString::fromLatin1(k)).toLongLong())
                return false;
        return !wanted.contains(QStringLiteral("enable"))
               || wanted.value(QStringLiteral("enable")).toBool() == after.value(QStringLiteral("enable")).toBool();
    }
    if (feature == QLatin1String("ispScene")) {
        if (wanted.value(QStringLiteral("videoParamSet")) != after.value(QStringLiteral("videoParamSet")))
            return false;
        for (const char *k : {"bright", "contrast", "saturation", "hue", "sharpen"})
            if (wanted.contains(QString::fromLatin1(k))
                && wanted.value(QString::fromLatin1(k)).toInt() != after.value(QString::fromLatin1(k)).toInt())
                return false;
        return true;
    }
    if (feature == QLatin1String("nightVisionMode"))
        return wanted.value(QStringLiteral("mode")).toString() == after.value(QStringLiteral("mode")).toString();
    if (feature == QLatin1String("nightVisionScene")) {
        if (wanted.value(QStringLiteral("mode")).toString() != after.value(QStringLiteral("mode")).toString())
            return false;
        for (const char *k : kScenes) {
            const QString key = QString::fromLatin1(k);
            const QVariantMap w = wanted.value(key).toMap(), a = after.value(key).toMap();
            if (w.contains(QStringLiteral("lightBrightness"))
                && w.value(QStringLiteral("lightBrightness")).toInt() != a.value(QStringLiteral("lightBrightness")).toInt())
                return false;
            if (wanted.value(QStringLiteral("mode")).toString() == QLatin1String("custom")
                && !w.value(QStringLiteral("videoParamSet")).toString().isEmpty()
                && w.value(QStringLiteral("videoParamSet")).toString() != a.value(QStringLiteral("videoParamSet")).toString())
                return false;
        }
        return true;
    }
    if (feature == QLatin1String("privacyMask")) {
        const QString wm = wanted.value(QStringLiteral("mode")).toString();
        if (!wm.isEmpty() && wm != after.value(QStringLiteral("mode")).toString())
            return false;
        if (wanted.contains(QStringLiteral("trackMasks"))) {
            // Enabled, valid, in order; compare names and how many (the
            // camera may rescale the rect).
            auto names = [](const QVariantList &l, int cap) {
                QStringList out;
                for (const QVariant &tv : l) {
                    const QVariantMap t = tv.toMap();
                    if (!t.value(QStringLiteral("enable")).toLongLong())
                        continue;
                    if (t.contains(QStringLiteral("valid")) && !t.value(QStringLiteral("valid")).toBool())
                        continue;
                    out << t.value(QStringLiteral("name")).toString();
                }
                return out.mid(0, cap);
            };
            const int cap = qMin(after.value(QStringLiteral("maxTrackNum"), 0).toInt(), kWriterSlotCap);
            if (names(wanted.value(QStringLiteral("trackMasks")).toList(), cap)
                != names(after.value(QStringLiteral("trackMasks")).toList(), cap))
                return false;
        }
        if (!wanted.contains(QStringLiteral("masks")))
            return true;
        const QVariantList a = after.value(QStringLiteral("masks")).toList();
        QVariantList w;
        for (const QVariant &mv : wanted.value(QStringLiteral("masks")).toList()) {
            const QVariantMap r = mv.toMap();
            if (r.value(QStringLiteral("w")).toDouble() > 0 && r.value(QStringLiteral("h")).toDouble() > 0)
                w << r;
        }
        const int cap = qMin(after.value(QStringLiteral("maxNum"), 0).toInt(), kWriterSlotCap);
        if (w.size() > cap)
            w = w.mid(0, cap);
        if (a.size() != w.size())
            return false;
        // The camera rescales to its own resolution: allow 1% of the frame.
        for (int i = 0; i < w.size(); ++i) {
            const QVariantMap wr = w.at(i).toMap(), ar = a.at(i).toMap();
            for (const char *k : {"x", "y", "w", "h"}) {
                const QString key = QString::fromLatin1(k);
                double want = wr.value(key).toDouble();
                if (key == QLatin1String("w"))
                    want = qMin(want, 1.0 - wr.value(QStringLiteral("x")).toDouble());
                if (key == QLatin1String("h"))
                    want = qMin(want, 1.0 - wr.value(QStringLiteral("y")).toDouble());
                if (std::abs(want - ar.value(key).toDouble()) > 0.01)
                    return false;
            }
        }
        return true;
    }
    return true;
}

namespace detail {
const Feature kFeatures[] = {
    // Reads it only when Ne (dayNightThresholdSupported).
    {"dayNightThreshold", 296, 297, false, &parseDayNightThreshold, &buildDayNightThreshold,
     &dayNightThresholdSupported, nullptr},
    {"polygonMask", 820, 821, false, &parsePolygonMask, &buildPolygonMask, &polygonMaskSupported, nullptr},
    // The cameras on an NVR / hub (BaichuanFeaturesChannels.cpp).
    {"uiCfg", 861, 862, true, &parseUiCfg, &buildUiCfg, &uiCfgSupported, nullptr},
    {"snapTlpsEnable", 576, 577, false, &parseSnapTlpsEnable, &buildSnapTlpsEnable, &snapTlpsEnableSupported, nullptr},
    {"privacyMask", 52, 53, false, &parseShelter, &buildShelter, &shelterSupported, nullptr},
    {"nightVisionMode", 863, 864, false, &parseNightVisionMode, &buildNightVisionMode,
     &nightVisionModeSupported, nullptr},
    // The scene is read only where the mode is read (same check).
    {"nightVisionScene", 865, 866, false, &parseNightVisionScene, &buildNightVisionScene,
     &nightVisionModeSupported, &queryNightVisionScene},
    // The scene's picture, read only when the plain cmd-26 reply names a
    // <videoParamSet> (checked in the UI).
    {"ispScene", 26, 25, false, &parseIspScene, &buildIspScene, nullptr, &queryIspScene},
    // no ability check; it is always read and shown when the reply lists
    // mosaic sizes.
    {"humanBlur", 818, 819, false, &parseHumanBlur, &buildHumanBlur, nullptr, nullptr},
    // Detection page motion sensitivity / switch / schedule
    // (BaichuanFeaturesDetect.cpp). The page shows it under the channel's md
    // gate (detectGates).
    {"mdSens", 46, 47, false, &parseMdSens, &buildMdSens, nullptr, nullptr},
    // Display -> Health & Alerts: Image Error Alert.
    {"imageDetect", 299, 300, false, &parseImageDetect, &buildImageDetect, &imageDetectSupported,
     nullptr, &imageDetectRange},
    // Detection page Sound / Crying Sound; gated on the reply itself
    // (BaichuanFeaturesDetect.cpp).
    {"soundDetect", 299, 300, false, &parseSoundDetect, &buildSoundDetect, nullptr, nullptr},
    {"yoloWorld", 628, 629, false, &parseYoloWorld, &buildYoloWorld, &yoloWorldSupported, nullptr},
    // AiCfg's tracking fields and the tracking schedule
    // (BaichuanFeaturesTrack.cpp).
    {"aiTrack", 299, 300, false, &parseAiTrack, &buildAiTrack, &aiTrackSupported, nullptr, &aiTrackRange},
    {"aiTrackSchedule", 436, 437, false, &parseTrackSchedule, &buildTrackSchedule, &trackScheduleSupported,
     nullptr},
    // Auto Framing, sent on the tracking lens (args.lens).
    {"featureTrack", 803, 804, false, &parseFeatureTrack, &buildFeatureTrack, &featureTrackSupported, nullptr,
     &featureTrackRange},
    // Sounds page (BaichuanFeaturesAudio.cpp): the doorbell button tone; the
    // audio files (rename = the list written back) and the auto reply.
    {"doorbellButtonAudio", 789, 790, false, &parseDoorbellButtonAudio, &buildDoorbellButtonAudio,
     nullptr, nullptr},
    {"audioFileList", 347, 368, false, &parseAudioFileList, &buildAudioFileList, nullptr, nullptr},
    {"autoReply", 427, 428, false, &parseAutoReply, &buildAutoReply, nullptr, nullptr},
    // A Home Hub's own Audio page; listed by hostEntryGates hubAudio.
    {"deviceAudioCfg", 504, 505, true, &parseDeviceAudioCfg, &buildDeviceAudioCfg, nullptr, nullptr,
     &deviceAudioCfgRange},
    // A Home Hub's own sound library: the same 347/368 on the hub's channel
    // -1.
    {"hubAudioFileList", 347, 368, true, &parseAudioFileList, &buildHubAudioFileList, nullptr, nullptr},
    // Read only here (the IR light's baby lock); host scope: a lone camera's
    // own scene mode, or the hub's for a hub camera.
    {"ledState", 208, 209, false, &parseLedState, &buildLedState, nullptr, nullptr},
    {"sceneMode", 601, 602, true, &parseSceneMode, &buildSceneModeCfg, &sceneModeSupported, nullptr, &sceneModeRange},
    // Scene Mode page (BaichuanFeaturesSceneMode.cpp).
    {"sceneIdList", 603, 0, true, &parseSceneIdList, &buildNothing, &sceneModeSupported, nullptr},
    {"sceneById", 604, 0, true, &parseScene, &buildNothing, &sceneModeSupported, &querySceneId},
    {"sceneDefById", 847, 0, true, &parseScene, &buildNothing, &sceneModeSupported, &querySceneId},
    {"sceneSet", 0, 605, true, &parseScene, &buildScene, &sceneModeSupported, nullptr},
    {"sceneScheduleV1", 688, 0, true, &parseSceneScheduleV1, &buildNothing, &sceneModeSupported, nullptr},
    {"sceneScheduleV2", 836, 837, true, &parseSceneScheduleV2, &buildSceneScheduleV2, &sceneScheduleV2Supported, nullptr},
    {"sceneStatus", 621, 0, true, &parseSceneStatus, &buildNothing, &sceneModeSupported, nullptr},
    // Timed Sleep / Privacy Mode (BaichuanFeaturesSleep.cpp).
    {"powerSavingSchedule", 423, 424, true, &parsePowerSaving, &buildPowerSaving, &powerSavingSupported, nullptr},
    {"privacyMode", 574, 575, false, &parseSleepCfg, &buildSleepState, &sleepModeSupported, nullptr, &sleepModeRange},
    {"privacyModePosition", 0, 575, false, &parseSleepCfg, &buildSleepPosition, &sleepModeSupported, nullptr},
    // Arming Rules (BaichuanFeaturesIfttt.cpp): 685 id list + options, 668
    // rules by id (2 per read), 665 add, 667 update, 666 delete.
    {"iftttIds", 685, 0, false, &parseIftttIdList, &buildNothing, &iftttSupported, nullptr, &iftttRange},
    {"iftttRules", 668, 0, false, &parseIftttRules, &buildNothing, &iftttSupported, &queryIftttRules},
    {"iftttAdd", 0, 665, false, &parseIftttRules, &buildIftttAdd, &iftttSupported, nullptr},
    {"iftttUpdate", 0, 667, false, &parseIftttRules, &buildIftttUpdate, &iftttSupported, nullptr},
    {"iftttDelete", 0, 666, false, &parseIftttRules, &buildIftttDelete, &iftttSupported, nullptr},
    {"fishEyeCfg", 443, 444, false, &parseFishEyeCfg, &buildFishEyeCfg, &fishEyeCfgSupported, nullptr},
    {"binoStitchCfg", 417, 418, false, &parseBinoStitchCfg, &buildBinoStitchCfg, &binoStitchSupported, nullptr},
    {"crossCameraTrack", 795, 796, true, &parseCrossCameraTrack, &buildCrossCameraTrack, &crossCameraTrackSupported,
     nullptr},
    // Wire 511, read only (BaichuanFeaturesAccessUser.cpp): an authCode
    // login's playback permission.
    {"accessUserCfg", 511, 0, true, &parseAccessUserCfg, &buildNothing, &accessUserCfgSupported, nullptr},
    // Smart Security Summary support (BaichuanFeaturesAiSummary.cpp): 757 is
    // asked only when 750's boostAbility lists summaryReport
    // (DeviceManagerAiSummary.cpp).
    {"aiBoostInfo", 750, 0, true, &parseAiBoostInfo, &buildNothing, &aiBoostSupported, nullptr},
    {"summaryReportInfo", 757, 0, true, &parseSummaryReportInfo, &buildNothing, &aiBoostSupported, nullptr},
    // Alert Training overview (BaichuanFeaturesAiSample.cpp); the samples go
    // through DeviceManagerAiSample.cpp. A write-only twin.
    {"aiAlarmSample", 854, 0, true, &parseAiSampleOverview, &buildNothing, &aiAlarmSampleSupported, nullptr},
    {"aiAlarmSampleSet", 0, 855, true, &parseAiSampleOverview, &buildAiSampleOverview, &aiAlarmSampleSupported,
     nullptr},
    // Event History counts (BaichuanFeaturesEventLog.cpp); the list goes
    // through DeviceManagerEventLog.cpp.
    {"eventLogBrief", 519, 0, true, &parseEventLogBrief, &buildNothing, &eventLogBriefSupported, &queryEventLogBrief},
    // A hub camera's own scene state, read at its channel.
    {"doorbellLedRgb", 792, 793, false, &parseDoorbellLedRgb, &buildDoorbellLedRgb, &doorbellLedRgbSupported, nullptr},
    // Camera Name / Time OSD support: true, no ability check.
    {"osd", 44, 45, false, &parseOsd, &buildOsd, nullptr, nullptr},
    // Stream: encodeCfg = cmd 56/57, its defaults (cmd 112, ensures
    // "initial") and the channel's encode table (cmd 730). See
    // BaichuanFeaturesStreams.cpp.
    {"encodeCfg", 56, 57, false, &parseEncodeCfg, &buildEncodeCfg, nullptr, nullptr, &encodeCfgRange},
    {"encodeDefaults", 112, 0, false, &parseEncodeCfg, &buildNothing, nullptr, nullptr},
    {"encodeTable", 730, 0, false, &parseEncodeTable, &buildNothing, nullptr, nullptr},
    // Read-only: the picture's defaults (cmd 132) and the Display -> More
    // ability flags; values are written through cmd 25 (writeBcConfig).
    {"ispDefaults", 132, 0, false, &parseIspDefaults, &buildNothing, nullptr, nullptr,
     &ispDefaultsRange},
    {"email", 42, 43, true, &parseEmail, &buildEmail, &emailSupported, nullptr, &emailRange},
    {"ftp", 68, 69, true, &parseFtp, &buildFtp, &ftpSupported, nullptr, &ftpRange},
    {"buzzerEnable", 316, 317, true, &parseBuzzerEnable, &buildBuzzerEnable, &buzzerEnableSupported, nullptr},
    {"buzzerTask", 306, 307, false, &parseBuzzerTask, &buildBuzzerTask, &buzzerTaskSupported, nullptr,
     &buzzerTaskRange},
    // Home Hub Siren / Ring via Home Hub: the camera's buzzer task read with
    // no ability gate.
    {"hubRingTask", 306, 307, false, &parseBuzzerTask, &buildBuzzerTask, nullptr, nullptr, &buzzerTaskRange},
    {"mdAlarmAudio", 46, 47, false, &parseMdAlarmAudio, &buildMdAlarmAudio, &mdAlarmAudioSupported, nullptr},
    {"emailEnable", 310, 311, true, &parseEmailEnable, &buildEmailEnable, &nvrMainSwitchSupported, nullptr},
    {"ftpEnable", 312, 313, true, &parseFtpEnable, &buildFtpEnable, &nvrMainSwitchSupported, nullptr},
    {"aiSnapTlps", 520, 521, false, &parseAiSnapTlps, &buildAiSnapTlps, &aiSnapTlpsSupported, nullptr},
    {"emailTask", 217, 216, false, &parseEmailTask, &buildEmailTask, &emailTaskSupported, nullptr,
     &emailTaskRange},
    {"ftpTask", 70, 71, false, &parseFtpTask, &buildFtpTask, nullptr, nullptr, &emailTaskRange},
    {"recordSchedule", 81, 82, false, &parseRecordSchedule, &buildRecordSchedule, nullptr, nullptr,
     &recordScheduleRange},
    // Recording page extras; BaichuanFeaturesRecord.cpp.
    {"aiExtRec", 655, 656, false, &parseAiExtRec, &buildAiExtRec, &aiExtRecSupported, nullptr},
    {"aiEnhanceDetect", 739, 740, false, &parseAiEnhanceDetect, &buildAiEnhanceDetect,
     &aiEnhanceDetectSupported, nullptr},
    // Read-only battery state for those rows; BaichuanFeaturesBattery.cpp.
    {"batteryInfo", 253, 0, false, &parseBatteryInfo, &buildNothing, &batteryDeviceSupported, nullptr,
     &batteryInfoRange},
    // Live view online-time tip.
    {"previewReplayLimit", 469, 0, true, &parsePreviewReplayLimit, &buildNothing, &previewReplayLimitSupported,
     nullptr},
    {"batteryMode", 626, 627, false, &parseBatteryMode, &buildBatteryMode, &batteryModeSupported, nullptr},
    {"adapterWorkMode", 771, 772, false, &parseAdapterWorkMode, &buildAdapterWorkMode, &adapterWorkModeSupported, nullptr},
    {"adapterWorkModeDiy", 779, 780, false, &parseAdapterWorkModeDiy, &buildAdapterWorkModeDiy,
     &adapterWorkModeSupported, nullptr},
    // Battery type and the electric strike link (797 / 798, read and turned
    // off by the doorbell power switch); BaichuanFeaturesBatteryPower.cpp.
    {"batteryType", 767, 768, false, &parseBatteryType, &buildBatteryType, &batteryTypeSupported, nullptr},
    {"doorLock", 797, 798, false, &parseDoorLock, &buildDoorLock, &doorLockSupported, nullptr},
    // Tamper Alert (camera General page); BaichuanFeaturesTamper.cpp.
    {"tamperAlarm", 763, 764, false, &parseTamperAlarm, &buildTamperAlarm, &tamperAlarmSupported, nullptr},
    // HomeKit pairing (Email and FTP pages); BaichuanFeaturesHomeKit.cpp.
    {"homeKitInfo", 700, 0, true, &parseHomeKitInfo, &buildNothing, &homeKitInfoSupported, nullptr},
    // Customer Flow Analysis; BaichuanFeaturesFlow.cpp.
    {"flowCross", 716, 717, false, &parseFlowCross, &buildFlowCross, &flowCrossSupported, nullptr},
    {"flowRegion", 718, 719, false, &parseFlowRegion, &buildFlowRegion, &flowRegionSupported, nullptr},
    {"flowCrossHost", 716, 717, true, &parseFlowCross, &buildFlowCrossHost, &flowCrossSupported, nullptr},
    {"flowRegionHost", 718, 719, true, &parseFlowRegion, &buildFlowRegionHost, &flowRegionSupported, nullptr},
    {"heatmapCfg", 721, 722, true, &parseHeatmapCfg, &buildHeatmapCfg, &heatmapSupported, nullptr, &heatmapRange},
    {"flowDataDelete", 0, 725, false, &parseNothingFlow, &buildFlowDataDelete, nullptr, nullptr},
    {"flowDataDeleteHost", 0, 725, true, &parseNothingFlow, &buildFlowDataDeleteHost, nullptr, nullptr},
    // Read-only: the value is written through cmd 55 (writeBcConfig).
    {"postRecordTime", 54, 0, false, &parsePostRecordTime, &buildNothing, &postRecordTimeSupported, nullptr,
     &postRecordTimeRange},
    // The NVR's Record page (BaichuanFeaturesRecord.cpp): main switch and
    // the device-level record cfg (cmd 54/55 at channel -1).
    {"recordEnable", 308, 309, true, &parseRecordEnable, &buildRecordEnable, &nvrMainSwitchSupported, nullptr},
    {"nvrRecordCfg", 54, 55, true, &parseNvrRecordCfg, &buildNvrRecordCfg, &nvrRecordSupported, nullptr,
     &nvrRecordRange},
    {"mdAlarmEmail", 46, 47, false, &parseMdAlarmAudio, &buildMdAlarmAudio, &mdAlarmEmailSupported, nullptr},
    {"rfAlarmEmail", 212, 213, false, &parseRfAlarmEmail, &buildRfAlarmEmail, &rfAlarmEmailSupported,
     nullptr, nullptr, &rfAlarmExtension},
    // Ability only (getCommand 0: fetchFeature reads cmd 199 and nothing
    // else); BaichuanFeaturesGates.cpp.
    {"detectGates", 0, 0, false, [](const QByteArray &) { return QVariantMap(); }, &buildNothing, nullptr,
     nullptr, &detectGatesRange},
    {"displayGates", 0, 0, false, [](const QByteArray &) { return QVariantMap(); }, &buildNothing, nullptr,
     nullptr, &displayGatesRange},
    {"playbackEventGates", 0, 0, false, [](const QByteArray &) { return QVariantMap(); }, &buildNothing, nullptr,
     nullptr, &playbackEventGatesRange},
    {"soundGates", 0, 0, false, [](const QByteArray &) { return QVariantMap(); }, &buildNothing, nullptr,
     nullptr, &soundGatesRange},
    {"chimeGates", 0, 0, false, [](const QByteArray &) { return QVariantMap(); }, &buildNothing, nullptr,
     nullptr, &chimeGatesRange},
    // The Light page's gates need the user's cmd-151 <image> ledState too.
    {"lightGates", 0, 0, false, [](const QByteArray &) { return QVariantMap(); }, &buildNothing, nullptr,
     nullptr, &lightGatesRange, nullptr, true},
    {"hostEntryGates", 0, 0, true, [](const QByteArray &) { return QVariantMap(); }, &buildNothing, nullptr,
     nullptr, &hostEntryGatesRange},
    // The camera list entries (shown()): Smart detection, Sounds, Light, Recording.
    {"entryGates", 0, 0, false, [](const QByteArray &) { return QVariantMap(); }, &buildNothing, nullptr,
     nullptr, &entryGatesRange, nullptr, true},
    // The siren switch's MD and PIR routes.
    {"whistleMd", 46, 47, false, &parseMdAlarmAudio, &buildMdAlarmAudio, &whistleMdSupported, nullptr},
    {"whistleRf", 212, 213, false, &parseRfAlarmAudio, &buildRfAlarmAudio, &whistleRfSupported,
     nullptr, nullptr, &rfAlarmExtension},
    // The PIR page and Out-of-View Detection.
    {"rfAlarmCfg", 212, 213, false, &parseRfAlarmCfg, &buildRfAlarmCfg, &rfAlarmCfgSupported,
     nullptr, &rfAlarmCfgRange, &rfAlarmExtension},
    // The IoT light's Motion Detection page: the same RF alarm, fetched
    // without a gate (the iot material has no store visibility); its write
    // drops the schedule (value "noSchedule").
    {"rfAlarmIot", 212, 213, false, &parseRfAlarmCfg, &buildRfAlarmCfg, nullptr,
     nullptr, &rfAlarmCfgRange, &rfAlarmExtension},
    // The IoT light's DC Output switch. Smart Linking: the camera's actions,
    // host-level; the alarm types come from the channel's <IOTLinkAbility>;
    // the bind list is read on the IoT device.
    {"iotAction", 394, 0, true, &parseIotAction, &buildNothing, &iotActionSupported, nullptr, &iotActionRange},
    {"iotActionSet", 0, 395, true, [](const QByteArray &) { return QVariantMap(); }, &buildIotActionSet,
     &iotActionSupported, nullptr},
    {"iotLinkGates", 0, 0, false, [](const QByteArray &) { return QVariantMap(); }, &buildNothing, nullptr,
     nullptr, &iotLinkGatesRange},
    {"iotBindInfo", 393, 0, true, &parseIotBindInfo, &buildNothing, nullptr, nullptr, &iotBindInfoRange},
    {"dcOutPut", 617, 618, false, &parseDcOutput, &buildDcOutput, &dcOutputSupported, nullptr},
    {"pirMotion", 694, 695, false, &parsePirMotion, &buildPirMotion, &pirMotionSupported, nullptr},
    {"whiteLed", 289, 290, false, &parseWhiteLed, &buildWhiteLed, &whiteLedSupported, nullptr, &whiteLedRange},
    // The IoT light's mode schedule; one item per 608 write, then 607 is read
    // again.
    {"floodlightTaskV2", 607, 0, false, &parseFloodlightTaskV2, &buildNothing, &floodlightTaskV2Supported, nullptr},
    {"floodlightTaskV2Set", 0, 608, false, &parseFloodlightTaskV2, &buildFloodlightTaskV2,
     &floodlightTaskV2Supported, nullptr},
    // One reply, three app write forms (see parseSysGeneral).
    {"systemTime", 104, 105, true, &parseSysGeneral, &buildSystemTime, nullptr, nullptr, &systemTimeRange},
    {"loginLock", 104, 105, true, &parseSysGeneral, &buildLoginLock, nullptr, nullptr},
    {"deviceName", 104, 105, true, &parseSysGeneral, &buildDeviceName, nullptr, nullptr},
    // Write-only here.
    {"hubCamDeviceName", 0, 105, false, &parseSysGeneral, &buildDeviceName, nullptr, nullptr},
    {"dst", 106, 107, true, &parseDst, &buildDst, nullptr, nullptr},
    {"ntp", 38, 39, true, &parseNtp, &buildNtp, nullptr, nullptr, &ntpRange},
    {"localLink", 76, 77, true, &parseLocalLink, &buildLocalLink, &localLinkSupported, nullptr, &localLinkRange},
    {"upnp", 97, 98, true, &parseUpnp, &buildUpnp, &upnpSupported, nullptr},
    {"ddns", 40, 41, true, &parseDdns, &buildDdns, &ddnsSupported, nullptr, &ddnsRange},
    // Always read; the switch shows on range.supportEnable.
    {"p2p", 210, 211, true, &parseP2p, &buildP2p, nullptr, nullptr, &p2pRange, nullptr, true},
    {"httpsCert", 455, 456, true, &parseHttpsCert, &buildHttpsCert, &httpsCertSupported, nullptr, &httpsCertRange},
    {"userCfg", 58, 59, true, &parseUserCfg, &buildUserCfg, nullptr, nullptr, &userCfgRange, &userCfgExtension},
    // Write-only: a camera's own password through its NVR / hub.
    {"chPassword", 0, 59, false, &parseUserCfg, &buildUserCfg, &chPasswordSupported, nullptr, &chPasswordRange,
     &chPasswordExtension},
    // Read-only.
    {"onlineUsers", 120, 0, true, &parseOnlineUsers, &buildNothing, nullptr, nullptr},
    // Shown when the read answers.
    {"autoReboot", 101, 100, true, &parseAutoReboot, &buildAutoReboot, nullptr, nullptr},
    // Ability only: the Restore screen reads nothing but cmd 199.
    {"maintenance", 0, 0, true, &parseMaintenance, &buildNothing, nullptr, nullptr, &maintenanceRange},
    {"firmware", 80, 0, true, &parseFirmwareInfo, &buildNothing, nullptr, nullptr, &firmwareRange},
    // Device Info: a camera's own versions on an NVR / hub (318), and
    // Diagnostics' log switch (848/849) for the host or a channel.
    {"chVersion", 318, 0, false, &parseFirmwareInfo, &buildNothing, nullptr, nullptr, &channelVersionRange},
    {"logFileCfg", 848, 849, true, &parseLogFileCfg, &buildLogFileCfg, &logFileCfgSupported, nullptr, &logFileCfgRange},
    {"chLogFileCfg", 848, 849, false, &parseLogFileCfg, &buildLogFileCfg, &logFileCfgSupported, nullptr,
     &logFileCfgRange},
    {"wifiInfo", 116, 0, true, &parseWifiInfo, &buildNothing, &wifiInfoSupported, nullptr},
    {"wifiSignal", 115, 0, true, &parseWifiSignal, &buildNothing, &wifiInfoSupported, nullptr},
    {"simInfo", 257, 0, true, &parseSimInfo, &buildNothing, &simInfoSupported, nullptr},
    {"autoUpdate", 195, 196, true, &parseAutoUpdate, &buildAutoUpdate, &autoUpdateSupported, nullptr},
    // IO alarms; BaichuanFeaturesIo.cpp.
    {"ioIn", 401, 402, true, &parseIoInCfg, &buildIoInCfg, &ioInSupported, nullptr, &ioRange},
    {"ioOut", 403, 404, true, &parseIoOutCfg, &buildIoOutCfg, &ioOutSupported, nullptr, &ioRange},
    // SNMP; BaichuanFeaturesSnmp.cpp.
    {"snmp", 680, 681, true, &parseSnmpCfg, &buildSnmpCfg, &snmpSupported, nullptr, &snmpRange},
    // File encryption (Privacy Settings); BaichuanFeaturesRecEnc.cpp.
    {"recEncCfg", 507, 506, true, &parseRecEncCfg, &buildRecEncCfg, &recEncSupported, nullptr, &recEncRange},
    // NVR / Home Hub Wi-Fi access point; BaichuanFeaturesWifiAp.cpp.
    {"apCfg", 481, 482, true, &parseApCfg, &buildApCfg, &apCfgSupported, nullptr, &apCfgRange},
    // A Home Hub camera's Wi-Fi; BaichuanFeaturesHubIpcWifi.cpp. The writes
    // are write-only here: the camera may leave the hub's network while
    // switching, and the page re-reads on its own schedule.
    {"hubIpcWifi", 116, 0, false, &parseHubIpcWifi, &buildNothing, &hubIpcWifiSupported, &hubIpcWifiQuery,
     &hubIpcWifiRange},
    {"hubIpcWifiSet", 0, 117, false, [](const QByteArray &) { return QVariantMap(); }, &buildHubIpcWifiSet,
     &hubIpcWifiSupported, nullptr},
    {"hubIpcWifiTest", 0, 200, false, [](const QByteArray &) { return QVariantMap(); }, &buildHubIpcWifiTest,
     &hubIpcWifiSupported, nullptr},
    // A standalone camera's Wi-Fi: the same commands as the hub camera's,
    // gated on the host <wifi>; 429 for RTOS IoT devices.
    {"wifiCfg", 116, 0, false, &parseHubIpcWifi, &buildNothing, &cameraWifiSupported, &hubIpcWifiQuery,
     &hubIpcWifiRange},
    {"wifiCfgSet", 0, 117, false, [](const QByteArray &) { return QVariantMap(); }, &buildHubIpcWifiSet,
     &cameraWifiSupported, nullptr},
    {"wifiTest", 0, 200, false, [](const QByteArray &) { return QVariantMap(); }, &buildHubIpcWifiTest,
     &cameraWifiSupported, nullptr},
    {"scanApList", 429, 0, true, &parseScanApList, &buildNothing, &scanApListSupported, nullptr},
    {"hubIpcWifiSdb", 537, 0, false, &parseHubIpcWifiSdb, &buildNothing, &hubIpcWifiSupported, nullptr},
    {"hubIpcWifiSdbSet", 0, 538, false, [](const QByteArray &) { return QVariantMap(); }, &buildHubIpcWifiSdbSet,
     &hubIpcWifiSupported, nullptr},
    {"hubIpcWifiSignal", 115, 0, false, &parseHubIpcWifiSignal, &buildNothing, &hubIpcWifiSupported, nullptr},
    // Wi-Fi repeater; BaichuanFeaturesRepeater.cpp. The write is write-only:
    // the repeater drops its network to apply it.
    {"expandWifi", 537, 0, false, &parseExpandWifi, &buildNothing, &repeaterSupported, nullptr},
    {"expandWifiSet", 0, 538, false, [](const QByteArray &) { return QVariantMap(); }, &buildExpandWifi,
     &repeaterSupported, nullptr},
    {"rptWifiScan", 116, 0, false, &parseHubIpcWifi, &buildNothing, &repeaterSupported, &hubIpcWifiQuery},
    {"rptWifiSignal", 115, 0, false, &parseHubIpcWifiSignal, &buildNothing, &repeaterSupported, nullptr},
    {"rptStations", 563, 0, false, &parseRptStations, &buildNothing, &repeaterSupported, nullptr},
    {"rptWifiTestRet", 553, 0, false, &parseWifiTestRet, &buildNothing, &repeaterSupported, nullptr},
    // Webhook (General page); BaichuanFeaturesWebhook.cpp. Host scope for the
    // device's own page, "...Ch" for a camera behind an NVR / hub.
    {"webhook", 787, 788, true, &parseWebhookCfg, &buildWebhookCfg, &webhookSupported, nullptr},
    {"webhookCh", 787, 788, false, &parseWebhookCfg, &buildWebhookCfg, &webhookSupported, nullptr},
    {"webhookTrigger", 0, 791, true, [](const QByteArray &) { return QVariantMap(); }, &buildWebhookTrigger,
     &webhookSupported, nullptr},
    {"webhookTriggerCh", 0, 791, false, [](const QByteArray &) { return QVariantMap(); }, &buildWebhookTrigger,
     &webhookSupported, nullptr},
    {"webhookNotify", 838, 839, true, &parseWebhookNotifyCfg, &buildWebhookNotifyCfg, &webhookNotifySupported,
     nullptr, &webhookNotifyRange},
    {"webhookNotifyCh", 838, 839, false, &parseWebhookNotifyCfg, &buildWebhookNotifyCfg, &webhookNotifySupported,
     nullptr, &webhookNotifyRange},
    {"webhookTest", 0, 840, true, [](const QByteArray &) { return QVariantMap(); }, &buildWebhookTest,
     &webhookNotifySupported, nullptr},
    {"webhookTestCh", 0, 840, false, [](const QByteArray &) { return QVariantMap(); }, &buildWebhookTest,
     &webhookNotifySupported, nullptr},
    // Sports Mode (General page); BaichuanFeaturesSport.cpp.
    {"sportRecord", 852, 853, false, &parseSportRecordCfg, &buildSportRecordCfg, &sportRecordSupported, nullptr},
    // Smart battery mode (Record page timer group) and Trigger Recording;
    // BaichuanFeaturesPowerMode.cpp.
    {"powerMode", 451, 452, false, &parsePowerMode, &buildPowerMode, &powerModeSupported, nullptr,
     &powerModeRange},
    // Long-run pre-record; BaichuanFeaturesPreRecord.cpp.
    {"preRecord", 594, 595, false, &parsePreRecord, &buildPreRecord, &preRecordSupported, nullptr},
    // Photo record (camera page); BaichuanFeaturesPhoto.cpp.
    {"photoRecord", 479, 480, false, &parsePhotoRecord, &buildPhotoRecord, &photoRecordSupported, nullptr},
    // Delete recordings (playback page); BaichuanFeaturesRecDelete.cpp.
    {"recordDelete", 0, 650, false, &parseNothingFlow, &buildRecordDelete, nullptr, nullptr},
    {"mdTriggerRecord", 46, 47, false, &parseMdTriggerRecord, &buildMdTriggerRecord, &mdTriggerRecordSupported,
     nullptr},
    // The camera Record switch: MD and PIR routes, the scene-mode alarm types
    // (733/734) and the battery-pack check (449).
    {"mdRecordSelf", 46, 47, false, &parseMdTriggerRecord, &buildMdTriggerRecord, &mdRecordSelfSupported,
     nullptr},
    {"rfAlarmRec", 212, 213, false, &parseRfAlarmRec, &buildRfAlarmRec, &rfAlarmRecSupported,
     nullptr, nullptr, &rfAlarmExtension},
    {"sceneAlarm", 733, 734, false, &parseSceneAlarm, &buildSceneAlarm, &sceneAlarmSupported, nullptr,
     &sceneAlarmRange},
    {"batteryAnalysis", 259, 0, false, &parseBatteryAnalysis, &buildNothing, &batteryAnalysisSupported, nullptr},
    {"largeBatteryInfo", 449, 450, false, &parseLargeBattery, &buildLargeBattery, &largeBatterySupported,
     nullptr, &largeBatteryRange, nullptr, false, nullptr, 0},
    // Read is the disk list; the write formats the disks in value["init"].
    {"storage", 102, 103, true, &parseStorage, &buildStorageInit, nullptr, nullptr, &storageRange},
    // Read only here: the Storage page writes <cycle> through the RecordCfg
    // settings path (cmd 55), which keeps every other field as the camera has it.
    {"recTaskStatus", 827, 828, true, &parseRecTaskStatus, &buildRecTaskStatus, &recTaskStatusSupported, nullptr},
    {"timeLapse", 319, 320, false, &parseTimelapseCfg, &buildTimelapseCfg, &timelapseSupported, nullptr,
     &timelapseRange, nullptr, false, nullptr, 0},
    {"recordOverwrite", 54, 0, false, &parseRecordOverwrite, &buildNothing, &recordOverwriteSupported, nullptr},
    {"hybridge", 682, 683, true, &parseHybridge, &buildHybridge, &hybridgeSupported, nullptr},
    // Smart AI rules: per channel, gated on the cmd-199 <smartAI> bits.
    {"smartAiCrossline", 527, 528, false, &parseSmartAiCrossline, &buildSmartAiCrossline,
     &smartAiCrosslineSupported, nullptr, &smartAiCrosslineRange},
    {"smartAiIntrusion", 529, 530, false, &parseSmartAiIntrusion, &buildSmartAiIntrusion,
     &smartAiIntrusionSupported, nullptr, &smartAiIntrusionRange},
    {"smartAiLoitering", 531, 532, false, &parseSmartAiLoitering, &buildSmartAiLoitering,
     &smartAiLoiteringSupported, nullptr, &smartAiLoiteringRange},
    {"smartAiLegacy", 549, 550, false, &parseSmartAiLegacy, &buildSmartAiLegacy, &smartAiLegacySupported,
     nullptr, &smartAiLegacyRange},
    {"smartAiLoss", 551, 552, false, &parseSmartAiLoss, &buildSmartAiLoss, &smartAiLossSupported, nullptr,
     &smartAiLossRange},
    {"netPort", 37, 36, true, &parseNetPort, &buildNetPort, nullptr, nullptr, &netPortRange, nullptr, false,
     &buildNetPortParts},
};
} // namespace detail

const Feature *find(const QString &name)
{
    for (const Feature &f : kFeatures)
        if (name == QLatin1String(f.name))
            return &f;
    return nullptr;
}

} // namespace rl::bcfeatures
