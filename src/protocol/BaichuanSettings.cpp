#include "BaichuanSettings.h"

#include <QHash>
#include <QList>
#include <QXmlStreamReader>

namespace rl::bcsettings {
namespace {

// Command ids and XML leaves are from the existing native settings path and
// observed Baichuan replies. No AGPL neolink implementation is used here.
const QList<Schema> kSchemas = {
    {26, 25, QStringLiteral("image"), {}, ChannelScope::Channel,
     {QStringLiteral("bright"), QStringLiteral("contrast"), QStringLiteral("saturation"),
      QStringLiteral("sharpen"), QStringLiteral("mirror"), QStringLiteral("flip"),
      QStringLiteral("DayNight/mode"), QStringLiteral("DayNight/Threshold"),
      // Corridor mode: the camera turns its own picture 90° (open/close).
      // corridorAbility 0 = the model can't (a Duo 3 reports 0).
      QStringLiteral("corridorAbility"), QStringLiteral("corridorMode"),
      QStringLiteral("firstFrameStrategy"),
      // Display -> More: tint, anti-flicker, exposure, white balance
      // (<Scene>), backlight (<BLC>), 3D DNR, HDR, sync brightness, binning,
      // EIS, face priority exposure, colour style, backlight compensation.
      QStringLiteral("hue"), QStringLiteral("PowerLineFrequency/mode"),
      QStringLiteral("PowerLineFrequency/enable"), QStringLiteral("Exposure/mode"),
      QStringLiteral("Gainctl/defMin"), QStringLiteral("Gainctl/defMax"),
      QStringLiteral("Gainctl/curMin"), QStringLiteral("Gainctl/curMax"),
      QStringLiteral("Shutterctl/defMin"), QStringLiteral("Shutterctl/defMax"),
      QStringLiteral("Shutterctl/curMin"), QStringLiteral("Shutterctl/curMax"),
      QStringLiteral("Exposure/shutterLevel"), QStringLiteral("Scene/mode"),
      QStringLiteral("Redgain/min"), QStringLiteral("Redgain/max"), QStringLiteral("Redgain/cur"),
      QStringLiteral("Bluegain/min"), QStringLiteral("Bluegain/max"), QStringLiteral("Bluegain/cur"),
      QStringLiteral("BLC/enable"), QStringLiteral("BLC/mode"), QStringLiteral("backlight/min"),
      QStringLiteral("backlight/max"), QStringLiteral("backlight/cur"),
      QStringLiteral("dynamicrange/min"), QStringLiteral("dynamicrange/max"),
      QStringLiteral("dynamicrange/cur"), QStringLiteral("nr3d/value"), QStringLiteral("nr3d/enable"),
      QStringLiteral("hdrSwitch"), QStringLiteral("hdrAbility"), QStringLiteral("brightSync"),
      QStringLiteral("binning_mode"), QStringLiteral("antiShakeCfg/digitalEnable"),
      QStringLiteral("faceExposureCfg/mode"), QStringLiteral("faceExposureCfg/supportModes"),
      QStringLiteral("colorStyle/mode"), QStringLiteral("colorStyle/supportModes"),
      QStringLiteral("backlightCompensation/mode"),
      QStringLiteral("backlightCompensation/supportModes"),
      // Stream page: bitrate mode and frame rate mode, the direct children of
      // <InputAdvanceCfg> (the same tags in <separateCfg> are the per-lens
      // flags), with their ability masks.
      QStringLiteral("InputAdvanceCfg/encType"), QStringLiteral("encTypeAbility"),
      QStringLiteral("InputAdvanceCfg/constantFrameRate"),
      QStringLiteral("constantFrameRateAbility"),
      // <videoParamSet>: the scene the reply is for.
      QStringLiteral("bdDayColor/mode"), QStringLiteral("bdDayColor/bright/cur"),
      QStringLiteral("bdDayColor/bright/min"), QStringLiteral("bdDayColor/bright/max"),
      QStringLiteral("bdDayColor/dark/cur"), QStringLiteral("bdDayColor/dark/min"),
      QStringLiteral("bdDayColor/dark/max"), QStringLiteral("bdNight/mode"),
      QStringLiteral("bdNight/bright/cur"), QStringLiteral("bdNight/bright/min"),
      QStringLiteral("bdNight/bright/max"), QStringLiteral("bdNight/dark/cur"),
      QStringLiteral("bdNight/dark/min"), QStringLiteral("bdNight/dark/max"),
      QStringLiteral("bdNightColor/mode"), QStringLiteral("bdNightColor/bright/cur"),
      QStringLiteral("bdNightColor/bright/min"), QStringLiteral("bdNightColor/bright/max"),
      QStringLiteral("bdNightColor/dark/cur"), QStringLiteral("bdNightColor/dark/min"),
      QStringLiteral("bdNightColor/dark/max"), QStringLiteral("videoParamSet"),
      QStringLiteral("VideoInput/videoParamSet")}, true},
    {46, 47, QStringLiteral("motion"), {}, ChannelScope::Channel,
     {QStringLiteral("enable"), QStringLiteral("sensitivity"), QStringLiteral("valueTable")},
     true},
    {54, 55, QStringLiteral("recording"), {}, ChannelScope::Channel,
     {QStringLiteral("cycle"), QStringLiteral("preRecordTime"),
      QStringLiteral("recordDelayTime")}, true},
    {81, 82, QStringLiteral("recordingSchedule"), {}, ChannelScope::Channel,
     {QStringLiteral("enable"), QStringLiteral("type"), QStringLiteral("valueTable")}, true},
    {342, 343, QStringLiteral("aiDetection"), {}, ChannelScope::Channel,
     // A flat <AiDetectCfg> plus <separateCfg><targetSize>/<nonDetectArea> (1
     // = kept per lens).
     {QStringLiteral("enable"), QStringLiteral("sensitivity"), QStringLiteral("stayTime"),
      QStringLiteral("chn"), QStringLiteral("type"), QStringLiteral("minTargetWidth"),
      QStringLiteral("minTargetHeight"), QStringLiteral("maxTargetWidth"),
      QStringLiteral("maxTargetHeight"), QStringLiteral("width"), QStringLiteral("height"),
      QStringLiteral("area"), QStringLiteral("separateCfg/targetSize"),
      QStringLiteral("separateCfg/nonDetectArea"), QStringLiteral("AiDetectCfg/chn"),
      QStringLiteral("AiDetectCfg/type")}, true},
    // Read with cmd N, written back whole with cmd M, as reolink_aio (MIT)
    // does; fields as seen in a capture (issue #67). IR lights:
    // <LedState><state> auto | close, or baby when <supportBaby> (209 writes
    // it); the status LED <lightState> close | open; IR brightness
    // <IRLedBrightness> 0-100, offered when <IRLedAbility> bit 0; a
    // doorbell's button light <doorbellLightState> close | open | keepOff |
    // keepOn, offered per <doorbellAbility> bit 0 / 3 / 1 / 2.
    {208, 209, QStringLiteral("irLights"), {}, ChannelScope::Channel,
     {QStringLiteral("state"), QStringLiteral("lightState"), QStringLiteral("IRLedBrightness"),
      QStringLiteral("IRLedAbility"), QStringLiteral("supportBaby"),
      QStringLiteral("doorbellLightState"), QStringLiteral("doorbellAbility")}, true},
    // Speaker volume for the siren and two-way audio, 0-100. talkVolume: the
    // volume the Device Volume row sets instead on a camera with
    // <audioVersion> bit 4 that sends it (writing volume too). Doorbells:
    // <visitorLoudspeaker> 0/1 (the button sound), <visitorVolume> its
    // volume, <talkAndReplyVolume> the talk and quick reply volume, and
    // <nonAlarmVolume> (read: hides Device Volume), each 0-100. IoT lights:
    // <linkageCtrlEnable> 0/1, the Linked Alarm switch.
    {264, 265, QStringLiteral("speaker"), {}, ChannelScope::Channel,
     {QStringLiteral("volume"), QStringLiteral("talkVolume"), QStringLiteral("visitorLoudspeaker"),
      QStringLiteral("visitorVolume"), QStringLiteral("talkAndReplyVolume"),
      QStringLiteral("nonAlarmVolume"), QStringLiteral("linkageCtrlEnable")}, true},
    // Microphone noise reduction: <aiDenoise><enable>, <level>.
    {439, 440, QStringLiteral("noiseReduction"), {}, ChannelScope::Channel,
     {QStringLiteral("enable"), QStringLiteral("level")}, true},
    // Siren on detection: <AudioTask><enable> (231 writes it).
    {232, 231, QStringLiteral("siren"), {}, ChannelScope::Channel,
     {QStringLiteral("enable")}, true},
    {80, 0, QStringLiteral("deviceInfo"), {}, ChannelScope::Host,
     {QStringLiteral("name"), QStringLiteral("type"), QStringLiteral("channelNum"),
      QStringLiteral("firmVer"), QStringLiteral("hardVer")}, true},
};

} // namespace

const Schema *schemaFor(quint32 getCommand)
{
    for (const Schema &schema : kSchemas)
        if (schema.getCommand == getCommand)
            return &schema;
    return nullptr;
}

Result parse(const QByteArray &xml, quint16 status, const Schema &schema)
{
    Result result;
    result.status = status;
    if (xml.isEmpty()) {
        result.error = QStringLiteral("empty Baichuan reply");
        result.transport = true;
        return result;
    }

    QXmlStreamReader reader(xml);
    QStringList stack;
    while (!reader.atEnd()) {
        const auto token = reader.readNext();
        if (token == QXmlStreamReader::StartElement) {
            stack.append(reader.name().toString());
        } else if (token == QXmlStreamReader::EndElement) {
            if (!stack.isEmpty())
                stack.removeLast();
        } else if (token == QXmlStreamReader::Characters && !reader.isWhitespace()
                   && !stack.isEmpty()) {
            const QString leaf = stack.last();
            const QString value = reader.text().toString();
            if (!result.fields.contains(leaf))
                result.fields.insert(leaf, value);
            if (stack.size() >= 2) {
                const QString path = stack.at(stack.size() - 2) + QLatin1Char('/') + leaf;
                if (!result.fields.contains(path))
                    result.fields.insert(path, value);
            }
            // "grandparent/parent/leaf" for leaves whose parent repeats
            // (cmd 26's <bdDayColor><bright><cur> vs <bdNight><bright><cur>).
            if (stack.size() >= 3) {
                const QString path = stack.at(stack.size() - 3) + QLatin1Char('/')
                                     + stack.at(stack.size() - 2) + QLatin1Char('/') + leaf;
                if (!result.fields.contains(path))
                    result.fields.insert(path, value);
            }
        }
    }
    if (reader.hasError()) {
        result.protocol = true;
        result.error = reader.errorString();
        return result;
    }
    for (auto it = result.fields.cbegin(); it != result.fields.cend(); ++it) {
        if (!schema.responseTags.contains(it.key()))
            result.unknownFields.insert(it.key(), it.value());
    }
    result.ok = status == 200 || status == 201 || status == 300;
    result.protocol = !result.ok;
    if (!result.ok)
        result.error = QStringLiteral("device rejected command (status %1)").arg(status);
    return result;
}

namespace {
// PowerLineFrequency mode outdoor/50hz/60hz (enable 0 = off), Exposure mode
// auto/shutterFirst/gainFist/manual, the 19 shutter levels, Scene
// auto/indoor/outdoor/manual, BLC backLight/dynamicRange, nr3d
// high/medium/low/off, colorStyle and backlightCompensation modes
// (strcasestr'd supportModes) and faceExposureCfg off/on/auto.
const QStringList *ispChoices(const QString &key)
{
    static const QHash<QString, QStringList> kChoices = {
        {QStringLiteral("PowerLineFrequency/mode"),
         {QStringLiteral("50hz"), QStringLiteral("60hz"), QStringLiteral("outdoor")}},
        {QStringLiteral("Exposure/mode"),
         {QStringLiteral("auto"), QStringLiteral("shutterFirst"), QStringLiteral("gainFist"),
          QStringLiteral("manual")}},
        {QStringLiteral("Exposure/shutterLevel"),
         {QStringLiteral("1/3"), QStringLiteral("1/4"), QStringLiteral("1/5"), QStringLiteral("1/6"),
          QStringLiteral("1/8"), QStringLiteral("1/12"), QStringLiteral("1/15"),
          QStringLiteral("1/25"), QStringLiteral("1/30"), QStringLiteral("1/50"),
          QStringLiteral("1/60"), QStringLiteral("1/100"), QStringLiteral("1/120"),
          QStringLiteral("1/250"), QStringLiteral("1/500"), QStringLiteral("1/1000"),
          QStringLiteral("1/2000"), QStringLiteral("1/4000"), QStringLiteral("1/10000")}},
        {QStringLiteral("Scene/mode"),
         {QStringLiteral("auto"), QStringLiteral("indoor"), QStringLiteral("outdoor"),
          QStringLiteral("manual")}},
        {QStringLiteral("BLC/mode"), {QStringLiteral("backLight"), QStringLiteral("dynamicRange")}},
        {QStringLiteral("nr3d/value"),
         {QStringLiteral("high"), QStringLiteral("medium"), QStringLiteral("low"), QStringLiteral("off")}},
        {QStringLiteral("colorStyle/mode"),
         {QStringLiteral("default"), QStringLiteral("soft"), QStringLiteral("vivid")}},
        {QStringLiteral("backlightCompensation/mode"),
         {QStringLiteral("auto"), QStringLiteral("brightFirst"), QStringLiteral("darkFirst")}},
        {QStringLiteral("faceExposureCfg/mode"),
         {QStringLiteral("off"), QStringLiteral("on"), QStringLiteral("auto")}},
    };
    const auto it = kChoices.constFind(key);
    return it == kChoices.constEnd() ? nullptr : &it.value();
}
} // namespace

bool validateChanges(quint32 getCommand, const QVariantMap &changes, QString *error)
{
    auto fail = [&](const QString &message) {
        if (error)
            *error = message;
        return false;
    };
    for (auto it = changes.cbegin(); it != changes.cend(); ++it) {
        const QString key = it.key();
        const QVariant value = it.value();
        if (value.userType() == QMetaType::QString && value.toString().isEmpty())
            return fail(QStringLiteral("%1 cannot be empty").arg(key));

        bool numeric = false;
        const int number = value.toInt(&numeric);
        if (getCommand == 26) {
            if (key == QLatin1String("DayNight/mode")) {
                if (value.toString() != QLatin1String("auto")
                    && value.toString() != QLatin1String("color")
                    && value.toString() != QLatin1String("blackAndWhite"))
                    return fail(QStringLiteral("invalid day/night mode"));
            } else if (key == QLatin1String("bdDayColor/mode") || key == QLatin1String("bdNight/mode")
                       || key == QLatin1String("bdNightColor/mode")) {
                if (value.toString() != QLatin1String("auto")
                    && value.toString() != QLatin1String("manual"))
                    return fail(QStringLiteral("invalid light and shadow mode"));
            } else if (key == QLatin1String("videoParamSet")
                       || key == QLatin1String("VideoInput/videoParamSet")
                       || key.endsWith(QLatin1String("/min")) || key.endsWith(QLatin1String("/max"))) {
                return fail(QStringLiteral("%1 is read-only").arg(key));
            } else if (key == QLatin1String("corridorMode")) {
                if (value.toString() != QLatin1String("open")
                    && value.toString() != QLatin1String("close"))
                    return fail(QStringLiteral("invalid corridor mode"));
            } else if (key == QLatin1String("firstFrameStrategy")) {
                if (!numeric || (number != 0 && number != 1))
                    return fail(QStringLiteral("firstFrameStrategy must be 0 or 1"));
            } else if (key == QLatin1String("corridorAbility")) {
                return fail(QStringLiteral("corridorAbility is read-only"));
            } else if (const QStringList *allowed = ispChoices(key)) {
                // The strings the native XML parsers accept.
                if (!allowed->contains(value.toString()))
                    return fail(QStringLiteral("invalid %1").arg(key));
            } else if (key == QLatin1String("PowerLineFrequency/enable")
                       || key == QLatin1String("BLC/enable") || key == QLatin1String("nr3d/enable")
                       || key == QLatin1String("brightSync") || key == QLatin1String("binning_mode")
                       || key == QLatin1String("antiShakeCfg/digitalEnable")) {
                if (!numeric || (number != 0 && number != 1))
                    return fail(QStringLiteral("%1 must be 0 or 1").arg(key));
            } else if (key == QLatin1String("InputAdvanceCfg/encType")) {
                // 1 = cbr, else vbr.
                if (!numeric || (number != 0 && number != 1))
                    return fail(QStringLiteral("encType must be 0 or 1"));
            } else if (key == QLatin1String("InputAdvanceCfg/constantFrameRate")) {
                // 0 auto, 1 fixed, 2 step.
                if (!numeric || number < 0 || number > 2)
                    return fail(QStringLiteral("constantFrameRate must be 0, 1 or 2"));
            } else if (key == QLatin1String("encTypeAbility")
                       || key == QLatin1String("constantFrameRateAbility")) {
                return fail(QStringLiteral("%1 is read-only").arg(key));
            } else if (key == QLatin1String("hdrSwitch")) {
                // 0 off, 1 auto, 2 on.
                if (!numeric || number < 0 || number > 2)
                    return fail(QStringLiteral("hdrSwitch must be 0, 1 or 2"));
            } else if (key.startsWith(QLatin1String("Gainctl/"))
                       || key.startsWith(QLatin1String("Shutterctl/"))) {
                // Bounded by the reply's own defMin/defMax (checked in the UI).
                if (!numeric || number < 0 || number > 100000)
                    return fail(QStringLiteral("%1 is out of range").arg(key));
            } else if (key == QLatin1String("DayNight/Threshold")) {
                if (value.toString() != QLatin1String("low")
                    && value.toString() != QLatin1String("medium")
                    && value.toString() != QLatin1String("high"))
                    return fail(QStringLiteral("invalid day/night threshold"));
            } else if (!numeric || number < 0 || number > 255) {
                return fail(QStringLiteral("%1 must be between 0 and 255").arg(key));
            }
        } else if (getCommand == 46) {
            if (key == QLatin1String("valueTable"))
                continue;
            if (key.endsWith(QLatin1String("//sensitivity"))) {
                if (!numeric || number < 1 || number > 50)
                    return fail(QStringLiteral("%1 must be between 1 and 50").arg(key));
                continue;
            }
            if (!numeric || number < 1 || number > 50)
                return fail(QStringLiteral("%1 must be between 1 and 50").arg(key));
        } else if (getCommand == 342) {
            // Target size: fractions of the picture's width and height, 0 =
            // no limit.
            if (key == QLatin1String("minTargetWidth") || key == QLatin1String("minTargetHeight")
                || key == QLatin1String("maxTargetWidth")
                || key == QLatin1String("maxTargetHeight")) {
                bool isReal = false;
                const double f = value.toDouble(&isReal);
                if (!isReal || f < 0.0 || f > 1.0)
                    return fail(QStringLiteral("%1 must be between 0 and 1").arg(key));
                continue;
            }
            if (!numeric || number < 0 || number > 100)
                return fail(QStringLiteral("%1 must be between 0 and 100").arg(key));
        } else if (getCommand == 54) {
            if (key == QLatin1String("cycle")) {
                if (!numeric || (number != 0 && number != 1))
                    return fail(QStringLiteral("cycle must be 0 or 1"));
            } else if (!numeric || number < 0 || number > 300) {
                return fail(QStringLiteral("%1 must be between 0 and 300").arg(key));
            }
        } else if (getCommand == 208) {
            if (key == QLatin1String("state")) {
                if (value.toString() != QLatin1String("auto") && value.toString() != QLatin1String("close")
                    && value.toString() != QLatin1String("baby"))
                    return fail(QStringLiteral("IR lights take auto, close or baby"));
            } else if (key == QLatin1String("lightState")) {
                if (value.toString() != QLatin1String("open") && value.toString() != QLatin1String("close"))
                    return fail(QStringLiteral("the status LED takes open or close"));
            } else if (key == QLatin1String("doorbellLightState")) {
                const QString st = value.toString();
                if (st != QLatin1String("close") && st != QLatin1String("open")
                    && st != QLatin1String("keepOff") && st != QLatin1String("keepOn"))
                    return fail(QStringLiteral("the button light takes close, open, keepOff or keepOn"));
            } else if (key == QLatin1String("IRLedBrightness")) {
                if (!numeric || number < 0 || number > 100)
                    return fail(QStringLiteral("IR brightness must be between 0 and 100"));
            } else {
                return fail(QStringLiteral("IR lights take auto or close"));
            }
        } else if (getCommand == 264) {
            // 0-100 for each volume; visitorLoudspeaker is a bool.
            if (key == QLatin1String("visitorLoudspeaker") || key == QLatin1String("linkageCtrlEnable")) {
                if (!numeric || (number != 0 && number != 1))
                    return fail(QStringLiteral("%1 must be 0 or 1").arg(key));
            } else if ((key != QLatin1String("volume") && key != QLatin1String("talkVolume")
                        && key != QLatin1String("visitorVolume")
                        && key != QLatin1String("talkAndReplyVolume"))
                       || !numeric || number < 0 || number > 100) {
                return fail(QStringLiteral("volume must be between 0 and 100"));
            }
        } else if (getCommand == 439) {
            if (key == QLatin1String("enable")) {
                if (!numeric || (number != 0 && number != 1))
                    return fail(QStringLiteral("enable must be 0 or 1"));
            } else if (key != QLatin1String("level") || !numeric || number < 1 || number > 10) {
                return fail(QStringLiteral("noise reduction level must be between 1 and 10"));
            }
        } else if (getCommand == 232) {
            if (key != QLatin1String("enable") || !numeric || (number != 0 && number != 1))
                return fail(QStringLiteral("enable must be 0 or 1"));
        } else {
            return fail(QStringLiteral("unsupported Baichuan settings command %1").arg(getCommand));
        }
    }
    return true;
}

QByteArray alarmAreasXml(int channel, int detectTypes, int width, int height,
                         const QString &bits)
{
    static const struct { int bit; const char *tag; } kAreas[] = {
        {1, "mdArea"},       {2, "personArea"}, {4, "vehicleArea"},  {8, "faceArea"},
        {16, "dogCatArea"},  {32, "otherArea"}, {64, "packageArea"},
    };
    const int cells = width * height;
    if (width <= 0 || height <= 0 || cells >= 18000 || (detectTypes & 0x7f) == 0)
        return {};
    QByteArray packed((cells + 7) / 8, '\0');
    for (int i = 0; i < cells; ++i)
        if (i < bits.size() && bits.at(i) == QLatin1Char('1'))
            packed[i / 8] = static_cast<char>(static_cast<quint8>(packed[i / 8])
                                              | (1 << (7 - (i % 8))));
    const QByteArray area = packed.toBase64();
    QByteArray xml = QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n"
                                       "<AlarmArea version=\"1.1\">\n<chn>")
                     + QByteArray::number(channel) + QByteArrayLiteral("</chn>\n");
    for (const auto &a : kAreas) {
        if (!(detectTypes & a.bit))
            continue;
        xml += QByteArray("<") + a.tag + ">\n<width>" + QByteArray::number(width)
               + "</width>\n<height>" + QByteArray::number(height) + "</height>\n<area>" + area
               + "</area>\n</" + a.tag + ">\n";
    }
    return xml + QByteArrayLiteral("</AlarmArea>\n</body>\n");
}

} // namespace rl::bcsettings