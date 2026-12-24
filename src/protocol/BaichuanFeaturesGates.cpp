#include "BaichuanFeaturesInternal.h"

// Ability-only gates: which of a camera's settings are offered at all, from
// the cmd-199 Support item alone. The gates read the channel's record

namespace rl::bcfeatures {

namespace detail {
int audioVersion(const QHash<QString, int> *a, bool *listed)
{
    return leaf(a, QStringLiteral("audioVersion"), listed);
}

// <audioVersion> bit 0 (speaker) / bit 1 (siren) when listed; otherwise only
// an IPC whose host <audioAlarm> is above 0.
bool audioAlarmBit(const QHash<QString, int> *a, int bit)
{
    bool listed = false;
    const int v = audioVersion(a, &listed);
    if (listed)
        return v & bit;
    return isIpc(a) && leaf(a, QStringLiteral("host.audioAlarm")) > 0;
}

bool supportSpeaker(const QHash<QString, int> *a)
{
    return audioAlarmBit(a, 0x1);
}

// Motion detection, and <mdConfig> bit 0 when listed, else not an IPC.
bool supportMdTriggerAudio(const QHash<QString, int> *a)
{
    if (!supportMd(a))
        return false;
    bool listed = false;
    const int v = leaf(a, QStringLiteral("mdConfig"), &listed);
    return listed ? (v & 1) != 0 : !isIpc(a);
}
} // namespace detail

// The flags the camera settings pages show cards by.
// - whistle: <audioVersion> bit 3 when listed, the siren or a linked chime. -
// source: where the audio alarm switch lives: "self", "md", "pir" (RF alarm
// handle "audio") or none ("").
// - emailTask: host <emailVersion> bit 0 (range.supportEmailSchedule).
QVariantMap detectGatesRange(const QHash<QString, int> *a)
{
    if (!a)
        return {};
    bool avListed = false;
    const int av = audioVersion(a, &avListed);
    const bool ifttt = linkageIpcSupported(a);
    const bool whistle = (avListed && (av & 0x8)) || audioAlarmBit(a, 0x2) || ifttt;
    QString source;
    if (supportSpeaker(a))
        source = QStringLiteral("self");
    else if (supportMdTriggerAudio(a))
        source = QStringLiteral("md");
    else if (supportRf(a))
        source = QStringLiteral("pir");
    return {{QStringLiteral("ai"), (leaf(a, QStringLiteral("aitype")) & 0x1) != 0},
            {QStringLiteral("md"), supportMd(a)},
            {QStringLiteral("whistle"), whistle},
            {QStringLiteral("whistleSource"), source},
            {QStringLiteral("emailTask"), supportEmailTask(a)}};
}

// The playback Event Type filter's rows. Channel gates
// - <aitype>: people 1, vehicle 2, dogCat 4, other 6, package 17, tamper 25.
// - <smartAI>: crossline 1, intrusion 2, loitering 3, legacy 4, loss 5.
// The vehicle, other, visitor, animal and package rows also show whenever
// motion is supported; the visitor row needs a doorbell (channel type 4, or a
// doorbell device) or the visitor event, and no answer event; the
// answered/unanswered rows need the answer event. Non-motorised support
// retitles Vehicle "Motor Vehicles".
QVariantMap playbackEventGatesRange(const QHash<QString, int> *a)
{
    if (!a)
        return {};
    const quint32 ev = quint32(leaf(a, QStringLiteral("eventTypeVersion")));
    const quint32 ai = quint32(leaf(a, QStringLiteral("aitype")));
    const quint32 smart = quint32(leaf(a, QStringLiteral("smartAI")));
    bool avListed = false;
    const quint32 av = quint32(audioVersion(a, &avListed));
    const auto e = [ev](int bit) { return ((ev >> bit) & 1u) != 0; };
    const auto i = [ai](int bit) { return ((ai >> bit) & 1u) != 0; };
    const auto sm = [smart](int bit) { return ((smart >> bit) & 1u) != 0; };
    const bool answer = e(9);
    const bool md = supportMd(a) || e(0);
    const int animals = leaf(a, QStringLiteral("animalType"));
    const bool animal = i(4) || e(4) || md;
    return {{QStringLiteral("visitor"), ((isDoorbellDevice(a) || e(7)) && !answer) || md},
            {QStringLiteral("visitorAnswered"), answer},
            {QStringLiteral("visitorNotAnswered"), answer},
            {QStringLiteral("md"), md},
            {QStringLiteral("people"), i(1) || e(1)},
            {QStringLiteral("vehicle"), i(2) || e(2) || md},
            {QStringLiteral("nonmotor"), e(11)},
            {QStringLiteral("animal"), animal},
            {QStringLiteral("package"), i(17) || e(6) || md},
            {QStringLiteral("cry"), e(10)},
            {QStringLiteral("crossline"), sm(1)},
            {QStringLiteral("intrusion"), sm(2)},
            {QStringLiteral("loitering"), sm(3)},
            {QStringLiteral("legacy"), sm(4)},
            {QStringLiteral("loss"), sm(5)},
            {QStringLiteral("tamper"), i(25)},
            {QStringLiteral("unlock"), false},
            {QStringLiteral("lmsg"), avListed && ((av >> 14) & 1u)},
            {QStringLiteral("other"), i(6) || e(5) || md},
            {QStringLiteral("animalTypes"), animal ? animals : 0}};
}

// The Display page's ability gates.
// <newIspCfg> listed, not a BASE, then bit 16. Not listed: no. BASE (Home Hub
// base) isn't modelled.
// The stream (video quality) entry, has no gate;'s frameRate flag (<encCtrl>
// bits 0-3,5,6) has no reader.
bool dayNightThresholdSupported(const QHash<QString, int> *a)
{
    if (!a)
        return false;
    if (nightVisionModeSupported(a))
        return true;
    bool listed = false;
    const int nw = leaf(a, QStringLiteral("newIspCfg"), &listed);
    return listed && ((quint32(nw) >> 16) & 1u);
}

// BASE devices aren't modelled, as for the threshold.
static bool brightDarkSupported(const QHash<QString, int> *a)
{
    if (!a)
        return false;
    bool listed = false;
    const int nw = leaf(a, QStringLiteral("newIspCfg"), &listed);
    return listed && ((quint32(nw) >> 14) & 1u);
}

static bool firstFrameSupported(const QHash<QString, int> *a)
{
    bool listed = false;
    const int nw = leaf(a, QStringLiteral("newIspCfg"), &listed);
    return listed && ((quint32(nw) >> 15) & 1u) && a->value(kDeviceTypeKey) != 8;
}

QVariantMap displayGatesRange(const QHash<QString, int> *a)
{
    if (!a)
        return {};
    bool osdListed = false;
    const int osd = leaf(a, QStringLiteral("osdCfg"), &osdListed);
    return {{QStringLiteral("nvm"), nightVisionModeSupported(a)},
            {QStringLiteral("threshold"), dayNightThresholdSupported(a)},
            {QStringLiteral("waterMark"), osdListed && (osd & 0x1)},
            {QStringLiteral("brightDark"), brightDarkSupported(a)},
            {QStringLiteral("battery"), isIpc(a) && leaf(a, QStringLiteral("battery")) > 0},
            {QStringLiteral("firstFrame"), firstFrameSupported(a)},
            // Image Layout also needs channelAbility.fishEye.ver == 1.
            {QStringLiteral("fishEyeLayout"), isFisheyeIpc(a) && (leaf(a, QStringLiteral("fishEye")) & 1)}};
}

// The Sounds page's ability gates.
// <noAudio> (no listed flag) != 1, so absent means yes.
// <aitype> bit 15, no listed flag.
// <audioVersion> bit 4 when listed, else no. A doorbell also needs the reply
// to carry none of visitorVolume / talkAndReplyVolume / nonAlarmVolume
// (checked in the UI: each is in the reply, value and range 0-100, only when
// the device sends it).
// Writes the value only with bit 9. Its slider needs range.visitorVolume, its
// audition range.
// - buttonAudio: range, shown while visitorLoudspeaker is on (Default tone only).
// Its audition plays the custom audio file (needs supportAudioFileList, bit
// 6) or the auto reply's file.
// Shows the Auto-Reply row on any device with it.
// uploads AAC with it, else ADPCM.
QVariantMap soundGatesRange(const QHash<QString, int> *a)
{
    if (!a)
        return {};
    const bool doorbell = isDoorbellDevice(a);
    const bool audio = leaf(a, QStringLiteral("noAudio")) != 1;
    const bool denoise = (quint32(leaf(a, QStringLiteral("aitype"))) >> 15) & 1u;
    bool avListed = false;
    const quint32 av = quint32(audioVersion(a, &avListed));
    auto bit = [&](int b) { return avListed && ((av >> b) & 1u); };
    const bool volume = bit(4);
    const bool getAudioCfg = bit(3) || bit(4) || bit(5) || bit(9);
    return {{QStringLiteral("audio"), audio || denoise || doorbell},
            {QStringLiteral("denoise"), (audio || denoise || doorbell) && denoise && !doorbell},
            {QStringLiteral("volume"), getAudioCfg && volume},
            {QStringLiteral("doorbell"), doorbell},
            {QStringLiteral("buttonSound"), doorbell && getAudioCfg && (bit(9) || volume)},
            {QStringLiteral("doorbellAudio"), bit(13)},
            {QStringLiteral("replyVolume"), doorbell && getAudioCfg && volume},
            {QStringLiteral("audioFileList"), bit(6)},
            {QStringLiteral("autoReply"), bit(7)},
            {QStringLiteral("aac"), bit(12)},
            {QStringLiteral("powerOnAudio"), bit(16)},
            {QStringLiteral("siren"), audioAlarmBit(a, 2)},
            {QStringLiteral("audioFrameSep"), (leaf(a, QStringLiteral("encCtrl")) & 0x8) != 0},
            {QStringLiteral("exStream"), leaf(a, QStringLiteral("exStreamCfg")) == 1},
            {QStringLiteral("page"), audio || denoise || volume || doorbell}};
}

// The Light page's gates, by channel ability
// <lightType> 2 = floodlight (ver 2), other non-zero = spotlight (ver 1); 0
// -> login <binoType> 2 and <ledCtrl> bit 4 = floodlight, else spotlight.
// The channel's, set from the user's cmd-151 <AbilityInfo><image> subModule
// for that channel listing ledState (any of _ro/_rw).
// <newIspCfg> bit 22 when listed; the IR module wants it off.
// <ledCtrl> bit 21 (the button light's colour row). Also opens the page on
// any doorbell.
QVariantMap lightGatesRange(const QHash<QString, int> *a)
{
    if (!a)
        return {};
    const quint32 led = quint32(leaf(a, QStringLiteral("ledCtrl")));
    const int type = leaf(a, QStringLiteral("lightType"));
    int white = 0;
    if (led & 0x2) {
        const bool flood = type > 0 ? type == 2 : (a->value(kBinoTypeKey) == 2 && (led & 0x10));
        white = flood ? 2 : 1;
    }
    const bool irLed = a->contains(QStringLiteral("@user.chn.image.ledState"));
    const bool doorbell = isDoorbellDevice(a);
    const bool powerAbility = led & 0x1;
    const bool doorbellLight = doorbell && (led & (1u << 10));
    return {{QStringLiteral("white"), white},
            {QStringLiteral("ir"), irLed && !nightVisionModeSupported(a)},
            {QStringLiteral("irBrightness"), (led & 0x1000) != 0},
            {QStringLiteral("power"), !doorbell && powerAbility},
            {QStringLiteral("tip"), doorbell && powerAbility},
            {QStringLiteral("doorbellLight"), doorbellLight},
            {QStringLiteral("doorbellRgb"), doorbellLight && (led & (1u << 21))},
            {QStringLiteral("doorbell"), doorbell},
            {QStringLiteral("page"), white > 0 || irLed || powerAbility || doorbell}};
}

bool isDoorbellModel(const QString &model)
{
    static const char *const kModels[] = {
        "Reolink Video Doorbell PoE", "Reolink Video Doorbell PoE-W", "Reolink Video Doorbell WiFi-W",
        "Reolink Video Doorbell WiFi", "Reolink Doorbell Battery", "Reolink Video Doorbell", "D340B",
        "Reolink Video Doorbell SE", "D330B"};
    const QString m = model.trimmed();
    if (m.isEmpty())
        return false;
    for (const char *k : kModels)
        if (m.compare(QLatin1String(k), Qt::CaseInsensitive) == 0)
            return true;
    return false;
}

// Type is the login <type>. The P2P-type check (UID prefixes) has no LAN
// source.
bool isDoorbellDevice(const QHash<QString, int> *a)
{
    if (!a)
        return false;
    if (a->contains(QStringLiteral("@channelType")))
        return a->value(QStringLiteral("@channelType")) == 4;
    return a->value(kDeviceTypeKey) == 10 || a->value(kDoorbellModelKey) == 1;
}

bool whistleMdSupported(const QHash<QString, int> *a)
{
    return a && !supportSpeaker(a) && supportMdTriggerAudio(a);
}

// The PIR route: RF alarm item 0's "audio" handle.
bool whistleRfSupported(const QHash<QString, int> *a)
{
    return a && !supportSpeaker(a) && !supportMdTriggerAudio(a) && supportRf(a);
}

QVariantMap parseRfAlarmAudio(const QByteArray &xml)
{
    return parseRfAlarmHandle(xml, QStringLiteral("audio"), 0x400);
}

QByteArray buildRfAlarmAudio(int, const QVariantMap &v)
{
    return buildRfAlarmHandle(v, QStringLiteral("audio"), 0x400);
}
// The camera list entries (*.entry.ipc: each shown while its store feature's
// support is true, set by the material's prepare fetch).
// Md || ai.
// - record: an NVR's Record page is always supported. A standalone camera's
//   and a hub camera's = record.ver || recordSchedule.ver || recordCfg.ver,
//   on ability.value (camera) or channelAbility[ch] (hub/base):
//   recordSchedule and recordCfg: the record gate, then <recordCfg> bit 5 /
//   low byte when listed, else not on a battery block
// Else the section title. "ir" | "spot" | "flood" | "power" | "tip" |
// "button" | "".
QVariantMap entryGatesRange(const QHash<QString, int> *a)
{
    if (!a)
        return {};
    const int type = a->value(kDeviceTypeKey);
    bool record = true;
    if (type != 1 && type != 3 && type != 5) {
        const QString p = (type == 8 || type == 13) ? QString() : QStringLiteral("host.");
        bool listed = false;
        const int v = leaf(a, p + QStringLiteral("recordCfg"), &listed);
        const bool camera = type == 2 || type == 4 || type == 6 || type == 7 || type == 10 || type == 12;
        const bool battery = leaf(a, p + QStringLiteral("battery")) > 0;
        record = recordBlockGate(a)
                 && (listed ? ((v & 0xff) != 0 || (v & 0x20) || (camera && (v & 0x40))) : !battery);
        if (!record && camera)
            record = supportRf(a) && !supportEmailTask(a);
    }
    const QVariantMap det = detectGatesRange(a);
    const QVariantMap light = lightGatesRange(a);
    QStringList lights;
    if (a->contains(QStringLiteral("@user.chn.image.ledState")))
        lights << QStringLiteral("ir");
    if (light.value(QStringLiteral("white")).toInt() == 1)
        lights << QStringLiteral("spot");
    else if (light.value(QStringLiteral("white")).toInt() == 2)
        lights << QStringLiteral("flood");
    if (light.value(QStringLiteral("power")).toBool())
        lights << QStringLiteral("power");
    if (light.value(QStringLiteral("tip")).toBool())
        lights << QStringLiteral("tip");
    if (light.value(QStringLiteral("doorbellLight")).toBool())
        lights << QStringLiteral("button");
    return {{QStringLiteral("detection"), det.value(QStringLiteral("ai")).toBool() || det.value(QStringLiteral("md")).toBool()},
            {QStringLiteral("sounds"), soundGatesRange(a).value(QStringLiteral("page")).toBool()},
            {QStringLiteral("light"), light.value(QStringLiteral("page")).toBool()},
            // the Chime page is a doorbell's (dingDong.support).
            {QStringLiteral("chime"), isDoorbellDevice(a)},
            {QStringLiteral("battery"), batteryDeviceSupported(a)},
            // Pir.support = pir.ver > 0 (the page also hides it on mains
            // power: batteryInfo powerSupplyStatus).
            {QStringLiteral("pir"), supportRf(a)},
            {QStringLiteral("hubIpcWifi"), hubIpcWifiSupported(a)},
            // Heads the ipc template only (psd-super, psd-admin, auth-admin,
            // cloud-high), so a lone camera
            {QStringLiteral("scenes"), isIpc(a)
                                           && ((leaf(a, QStringLiteral("host.sceneModeCfg"))
                                                | leaf(a, QStringLiteral("sceneModeCfg"))) & 1)},
            {QStringLiteral("rules"), iftttSupported(a)},
            {QStringLiteral("ptz"), aiTrackSupported(a) || featureTrackSupported(a)},
            // The entry's name and page.
            {QStringLiteral("autoFraming"), !aiTrackSupported(a) && featureTrackSupported(a)},
            // Decides between the polygon and the rectangle mask editor, so a
            // failed read of the masks doesn't pick the wrong one.
            {QStringLiteral("polygonMask"), polygonMaskSupported(a)},
            {QStringLiteral("lightTitle"), lights.size() == 1 ? lights.first() : QString()},
            {QStringLiteral("recording"), record}};
}

} // namespace rl::bcfeatures
