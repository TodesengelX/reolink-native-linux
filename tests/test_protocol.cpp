#include "media/BcMediaParser.h"
#include "media/ClipExporter.h"
#include "protocol/BcCrypto.h"
#include "protocol/BaichuanControl.h"
#include "protocol/BaichuanPtz.h"
#include "protocol/BaichuanSession.h"
#include "protocol/BaichuanSettings.h"
#include "protocol/BaichuanRecording.h"
#include "protocol/ReolinkApi.h"

#include <QtTest>

static void putLE32(QByteArray &b, quint32 v)
{
    b.append(char(v & 0xFF));
    b.append(char((v >> 8) & 0xFF));
    b.append(char((v >> 16) & 0xFF));
    b.append(char((v >> 24) & 0xFF));
}

using namespace rl;

class TestProtocol : public QObject
{
    Q_OBJECT

private slots:
    void loginBodyShape()
    {
        const Json body = api::loginBody(QStringLiteral("admin"), QStringLiteral("pw123"));
        QVERIFY(body.is_array());
        QCOMPARE(body.size(), std::size_t(1));
        const Json &cmd = body.front();
        QCOMPARE(cmd.value("cmd", std::string{}), std::string("Login"));
        QCOMPARE(cmd.value("action", -1), 0);
        const Json user = cmd["param"]["User"];
        QCOMPARE(user.value("userName", std::string{}), std::string("admin"));
        QCOMPARE(user.value("password", std::string{}), std::string("pw123"));
        QCOMPARE(user.value("Version", std::string{}), std::string("0"));
    }

    void baichuanDeviceInfoXml()
    {
        const QByteArray xml = R"(<body><DeviceInfo><name>Porch</name><type>E430</type>
            <channelNum>1</channelNum></DeviceInfo><encodeTable>
            <type>mainStream</type><width>2560</width><height>1440</height></encodeTable>
            <encodeTable><type>subStream</type><width>640</width><height>360</height></encodeTable></body>)";
        const BaichuanSession::DeviceInfo info = BaichuanSession::parseDeviceInfo(xml);
        QCOMPARE(info.name, QStringLiteral("Porch"));
        QCOMPARE(info.model, QStringLiteral("E430"));
        QCOMPARE(info.channelNum, 1);
        QCOMPARE(info.mainSize, QSize(2560, 1440));
        QCOMPARE(info.subSize, QSize(640, 360));
    }

    void baichuanDeviceInfoFirstStreamProfile()
    {
        // A Duo 3's login reply lists two HD profiles (issue #57): the first
        // is the camera's real size, the second a smaller alternative.
        const QByteArray xml = R"(<body><DeviceInfo><type>ipc</type><channelNum>1</channelNum></DeviceInfo>
            <StreamInfoList>
            <StreamInfo><encodeTable><type>mainStream</type><resolution><width>7680</width><height>2160</height></resolution></encodeTable>
              <encodeTable><type>subStream</type><resolution><width>1536</width><height>432</height></resolution></encodeTable></StreamInfo>
            <StreamInfo><encodeTable><type>mainStream</type><resolution><width>4096</width><height>1152</height></resolution></encodeTable>
              <encodeTable><type>subStream</type><resolution><width>1536</width><height>432</height></resolution></encodeTable></StreamInfo>
            </StreamInfoList></body>)";
        const BaichuanSession::DeviceInfo info = BaichuanSession::parseDeviceInfo(xml);
        QCOMPARE(info.mainSize, QSize(7680, 2160));
        QCOMPARE(info.subSize, QSize(1536, 432));
    }

    void baichuanDeviceInfoNvr()
    {
        // RLN8-410 v3.6.5 login reply (HTTP disabled): no <name>, type "nvr".
        const QByteArray xml = R"(<body><DeviceInfo version="1.1"><type>nvr</type>
            <channelNum>12</channelNum><analogChnNum>0</analogChnNum>
            <resolution><width>928</width><height>480</height></resolution>
            <typeInfo>NVR</typeInfo></DeviceInfo></body>)";
        const BaichuanSession::DeviceInfo info = BaichuanSession::parseDeviceInfo(xml);
        QVERIFY(info.isNvr);
        QCOMPARE(info.channelNum, 12);
        QVERIFY(!BaichuanSession::parseDeviceInfo(
                     R"(<body><DeviceInfo><type>ipc</type></DeviceInfo></body>)")
                     .isNvr);
    }

    void baichuanFloodlightManualXml()
    {
        const QByteArray on = BaichuanControl::floodlightManualXml(3, true);
        QVERIFY(on.contains("<FloodlightManual version=\"1.1\">"));
        QVERIFY(on.contains("<channelId>3</channelId>"));
        QVERIFY(on.contains("<status>1</status>"));
        QVERIFY(on.contains("<duration>180</duration>"));
        QVERIFY(BaichuanControl::floodlightManualXml(0, false).contains("<status>0</status>"));
        // State only: never rewrites the light's automation.
        QVERIFY(!on.contains("mode") && !on.contains("bright"));
    }

    void baichuanChannelInfoList()
    {
        // Shape of the cmd-145 push from an RLN8-410 (UIDs shortened).
        const QByteArray xml = R"(<?xml version="1.0" encoding="UTF-8" ?>
            <body><ChannelInfoList version="1.1">
            <ChannelInfo><channelId>0</channelId><state>connect</state><changed>0</changed>
              <uid>UID0</uid><fakeUid>FAKE_00</fakeUid>
              <streamSupport>mainStream,subStream,externStream</streamSupport></ChannelInfo>
            <ChannelInfo><channelId>4</channelId><state>connect</state><uid>UID4</uid></ChannelInfo>
            <ChannelInfo><channelId>5</channelId><state>none</state></ChannelInfo>
            </ChannelInfoList></body>)";
        const auto chanSlots = BaichuanControl::parseChannelInfoList(xml);
        QCOMPARE(chanSlots.size(), 3);
        QCOMPARE(chanSlots[0].channel, 0);
        QVERIFY(chanSlots[0].connected);
        QCOMPARE(chanSlots[0].uid, QStringLiteral("UID0"));
        QCOMPARE(chanSlots[1].channel, 4);
        QVERIFY(chanSlots[1].connected);
        QCOMPARE(chanSlots[2].channel, 5);
        QVERIFY(!chanSlots[2].connected);
        QVERIFY(chanSlots[2].uid.isEmpty());
        QVERIFY(BaichuanControl::parseChannelInfoList(QByteArray()).isEmpty());
    }

    void baichuanDeviceInfoAdminMarker()
    {
        const QByteArray xml = R"(<body><DeviceInfo><name>Porch</name><userLevel>admin</userLevel>
            </DeviceInfo></body>)";
        QVERIFY(BaichuanSession::parseDeviceInfo(xml).isAdmin);
    }

    void baichuanPasswordHashIs31Chars()
    {
        const QByteArray hash = bc::modernHash(QString(80, u'x'), QStringLiteral("nonce"));
        QCOMPARE(hash.size(), 31);
    }

    void baichuanSettingsSchemaParsesUnknownFields()
    {
        const auto *schema = rl::bcsettings::schemaFor(26);
        QVERIFY(schema);
        QCOMPARE(schema->setCommand, quint32(25));
        const auto result = rl::bcsettings::parse(
            R"(<body><Image><bright>120</bright><newFirmwareLeaf>x</newFirmwareLeaf></Image></body>)",
            200, *schema);
        QVERIFY(result.ok);
        QVERIFY(!result.transport);
        QVERIFY(!result.protocol);
        QCOMPARE(result.fields.value("bright").toString(), QStringLiteral("120"));
        QCOMPARE(result.unknownFields.value("newFirmwareLeaf").toString(), QStringLiteral("x"));
        // Corridor fields are kept (a Duo 3's reply, trimmed).
        const auto corridor = rl::bcsettings::parse(
            R"(<body><Image><corridorAbility>0</corridorAbility><corridorMode>close</corridorMode></Image></body>)",
            200, *schema);
        QCOMPARE(corridor.fields.value("corridorAbility").toString(), QStringLiteral("0"));
        QCOMPARE(corridor.fields.value("corridorMode").toString(), QStringLiteral("close"));
    }

    void baichuanSettingsSchemaRejectsMalformedReply()
    {
        const auto *schema = rl::bcsettings::schemaFor(54);
        QVERIFY(schema);
        const auto result = rl::bcsettings::parse("<body><Rec>", 200, *schema);
        QVERIFY(!result.ok);
        QVERIFY(result.protocol);
        QVERIFY(!result.error.isEmpty());
    }

    void baichuanSettingsValidateWrites()
    {
        QString error;
        QVERIFY(rl::bcsettings::validateChanges(26, {{"bright", 255}}, &error));
        QVERIFY(!rl::bcsettings::validateChanges(26, {{"bright", 256}}, &error));
        QVERIFY(error.contains(QStringLiteral("bright")));
        QVERIFY(rl::bcsettings::validateChanges(26, {{"corridorMode", QStringLiteral("open")}}, &error));
        QVERIFY(rl::bcsettings::validateChanges(26, {{"corridorMode", QStringLiteral("close")}}, &error));
        QVERIFY(!rl::bcsettings::validateChanges(26, {{"corridorMode", QStringLiteral("90")}}, &error));
        QVERIFY(!rl::bcsettings::validateChanges(26, {{"corridorAbility", 1}}, &error));
        QVERIFY(rl::bcsettings::validateChanges(
            46, {{"valueTable", QStringLiteral("AA==")}}, &error));
        QVERIFY(rl::bcsettings::validateChanges(
            46, {{"sensitivityInfoList//sensitivity", 50}}, &error));
        QVERIFY(!rl::bcsettings::validateChanges(342, {{"sensitivity", 101}}, &error));
    }

    void baichuanRecordingSearchParsesAndConverts()
    {
        const auto parsed = rl::bcrecording::parseSearch(
            R"(<body><FileInfo><startTime>2026-08-28 10:00:00</startTime>
                <endTime>2026-08-28 10:15:00</endTime><playbackTime>2026-08-28 09:59:30</playbackTime>
                <recordType>motion</recordType><cameraName>West</cameraName></FileInfo></body>)");
        QVERIFY(parsed.ok);
        QCOMPARE(parsed.segments.size(), 1);
        QCOMPARE(parsed.segments.first().type, QStringLiteral("motion"));
        QCOMPARE(rl::bcrecording::wallClockToEpoch(parsed.segments.first().start, 30),
                 QDateTime(QDate(2026, 8, 28), QTime(9, 59, 30)).toSecsSinceEpoch());
        QCOMPARE(rl::bcrecording::epochToCameraTime(
                     rl::bcrecording::wallClockToEpoch(parsed.segments.first().start, 30), 30),
                 parsed.segments.first().start);
    }

    void baichuanAlarmSearchParsesClipsAndKinds()
    {
        // Shape of an RLN8-410's cmd 273 reply (trimmed): one clip per detection.
        const auto page = rl::bcrecording::parseAlarmPage(
            R"(<?xml version="1.0" encoding="UTF-8" ?><body><alarmVideoInfo version="1.1">
               <channelId>6</channelId><fileHandle>5</fileHandle><bFinished>0</bFinished><alarmVideoList>
               <alarmVideo><fileName>0720261117055957</fileName><bHasRecFile>1</bHasRecFile>
                 <alarmType>vehicle</alarmType><fileId></fileId>
                 <startTime><year>2026</year><month>11</month><day>17</day><hour>6</hour><minute>25</minute><second>21</second></startTime>
                 <endTime><year>2026</year><month>11</month><day>17</day><hour>6</hour><minute>25</minute><second>38</second></endTime></alarmVideo>
               <alarmVideo><alarmType>md, people, dog_cat, other, visitor</alarmType>
                 <startTime><year>2026</year><month>11</month><day>17</day><hour>7</hour><minute>9</minute><second>50</second></startTime>
                 <endTime><year>2026</year><month>11</month><day>17</day><hour>7</hour><minute>10</minute><second>2</second></endTime></alarmVideo>
               <alarmVideo><alarmType>md</alarmType></alarmVideo>
               </alarmVideoList></alarmVideoInfo></body>)");
        QVERIFY(page.ok);
        QVERIFY(!page.finished);
        QCOMPARE(page.clips.size(), 2); // the one without a time is dropped
        QCOMPARE(page.clips[0].start, QDateTime(QDate(2026, 11, 17), QTime(6, 25, 21)));
        QCOMPARE(page.clips[0].end, QDateTime(QDate(2026, 11, 17), QTime(6, 25, 38)));
        QCOMPARE(page.clips[0].kinds, QStringList{QStringLiteral("vehicle")});
        // md and other both read as motion, listed once; visitor is "other".
        QCOMPARE(page.clips[1].kinds, (QStringList{QStringLiteral("motion"), QStringLiteral("person"),
                                                   QStringLiteral("animal"), QStringLiteral("other")}));

        QVERIFY(rl::bcrecording::parseAlarmPage(
                    "<body><alarmVideoInfo><bFinished>1</bFinished></alarmVideoInfo></body>").finished);
        // No info element: nothing (more) to page through.
        const auto none = rl::bcrecording::parseAlarmPage("<body><findAlarmVideo/></body>");
        QVERIFY(none.ok);
        QVERIFY(none.finished);
        QVERIFY(!rl::bcrecording::parseAlarmPage({}).ok);

        QCOMPARE(rl::bcrecording::alarmSearchHandle(
                     "<body><findAlarmVideo><channelId>6</channelId><fileHandle>5</fileHandle></findAlarmVideo></body>"),
                 QByteArray("5"));
        QVERIFY(rl::bcrecording::alarmSearchHandle("<body/>").isEmpty());
        const QByteArray open = rl::bcrecording::alarmSearchOpenXml(6, "9527000N0H8M1J58", QDate(2026, 11, 17));
        QVERIFY(open.contains("<uid>9527000N0H8M1J58</uid>"));
        QVERIFY(open.contains("<channelId>6</channelId>"));
        QVERIFY(open.contains("<startTime>\n<year>2026</year>\n<month>11</month>\n<day>17</day>\n<hour>0</hour>"));
        QVERIFY(open.contains("<hour>23</hour>\n<minute>59</minute>\n<second>59</second>\n</endTime>"));
    }

    void baichuanRecordingSearchToleratesEmptyAndMalformed()
    {
        QVERIFY(!rl::bcrecording::parseSearch({}).ok);
        QVERIFY(!rl::bcrecording::parseSearch("<body><FileInfo>").ok);
        const auto empty = rl::bcrecording::parseSearch(
            "<body><FileInfoList></FileInfoList></body>");
        QVERIFY(empty.ok);
        QVERIFY(empty.segments.isEmpty());
    }

    void baichuanRecordingSearchDirectReplyWithoutHandle()
    {
        const auto parsed = rl::bcrecording::parseSearch(
            R"(<body><FileInfoList version="1.1"><FileInfo><startTime>2026-08-28 10:00:00</startTime><endTime>2026-08-28 10:15:00</endTime><recordType>motion</recordType><cameraName>West</cameraName></FileInfo></FileInfoList></body>)");
        QVERIFY(parsed.ok);
        QCOMPARE(parsed.segments.size(), 1);
        QCOMPARE(parsed.segments.first().type, QStringLiteral("motion"));
    }

    void baichuanRecordingSearchParsesComponentTimes()
    {
        const auto parsed = rl::bcrecording::parseSearch(
            R"(<body><FileInfo><startTime><year>2026</year><month>8</month><day>28</day>
                <hour>10</hour><minute>0</minute><second>0</second></startTime>
                <endTime><year>2026</year><month>8</month><day>28</day>
                <hour>10</hour><minute>1</minute><second>0</second></endTime>
                <type>timer</type></FileInfo></body>)");
        QVERIFY(parsed.ok);
        QCOMPARE(parsed.segments.size(), 1);
        QCOMPARE(parsed.segments.first().start.time(), QTime(10, 0, 0));
        QCOMPARE(parsed.segments.first().end.time(), QTime(10, 1, 0));
    }

    void apiUrlBuilding()
    {
        QCOMPARE(api::apiUrl(QStringLiteral("192.168.1.10"), 443, true,
                             QStringLiteral("Login")),
                 QStringLiteral("https://192.168.1.10:443/cgi-bin/api.cgi?cmd=Login"));
        QCOMPARE(api::apiUrl(QStringLiteral("nvr.local"), 80, false,
                             QStringLiteral("GetDevInfo"), QStringLiteral("abc123")),
                 QStringLiteral(
                     "http://nvr.local:80/cgi-bin/api.cgi?cmd=GetDevInfo&token=abc123"));
    }

    void apiUrlEncodesToken()
    {
        const QString url = api::apiUrl(QStringLiteral("h"), 443, true, QStringLiteral("X"),
                                        QStringLiteral("a+b&c"));
        QVERIFY(!url.contains(QStringLiteral("a+b&c")));
        QVERIFY(url.contains(QStringLiteral("token=a%2Bb%26c")));
    }

    void parseLoginSuccess()
    {
        const QByteArray body = R"([{"cmd":"Login","code":0,)"
                                R"("value":{"Token":{"leaseTime":3600,"name":"deadbeef"}}}])";
        const api::LoginResult r = api::parseLogin(body);
        QVERIFY(r.ok);
        QCOMPARE(r.token, QStringLiteral("deadbeef"));
        QCOMPARE(r.leaseTimeSec, 3600);
    }

    void parseLoginRejected()
    {
        const QByteArray body = R"([{"cmd":"Login","code":1,)"
                                R"("error":{"rspCode":-7,"detail":"login failed"}}])";
        const api::LoginResult r = api::parseLogin(body);
        QVERIFY(!r.ok);
        QCOMPARE(r.error, QStringLiteral("login failed"));
    }

    void parseLoginWrongPassword()
    {
        // Exact response from real Reolink firmware (rspCode -502 + lockout counter).
        const QByteArray body =
            R"([{"cmd":"Login","code":1,"error":{"auth_warning_info":{"remain_times":10,)"
            R"("unlock_time":0},"detail":"password wrong","rspCode":-502}}])";
        const api::LoginResult r = api::parseLogin(body);
        QVERIFY(!r.ok);
        QVERIFY(r.wrongPassword);
        QCOMPARE(r.remainingAttempts, 10);
        QCOMPARE(r.error, QStringLiteral("password wrong"));
    }

    void parseBatchMixed()
    {
        const QByteArray body =
            R"([{"cmd":"GetDevInfo","code":0,"value":{"DevInfo":{"name":"Cam"}}},)"
            R"({"cmd":"GetAbility","code":1,"error":{"rspCode":-6,"detail":"please login first"}}])";
        const api::BatchResult r = api::parseBatch(body);
        QVERIFY(r.transportOk);
        QCOMPARE(r.results.size(), 2);
        QVERIFY(r.results[0].ok);
        QCOMPARE(QString::fromStdString(
                     r.results[0].value["DevInfo"].value("name", std::string{})),
                 QStringLiteral("Cam"));
        QVERIFY(!r.results[1].ok);
        QCOMPARE(r.results[1].rspCode, int(api::RspLoginRequired));
        QVERIFY(r.needsRelogin());
    }

    void parseBatchPreservesRanges()
    {
        const api::BatchResult r = api::parseBatch(
            R"([{"cmd":"GetWhiteLed","code":0,"value":{"WhiteLed":{"bright":55}},"range":{"WhiteLed":{"bright":{"min":1,"max":100}}}}])");
        QVERIFY(r.transportOk);
        QCOMPARE(r.results.size(), 1);
        QVERIFY(r.results[0].ok);
        QCOMPARE(r.results[0].range["WhiteLed"]["bright"].value("min", -1), 1);
        QCOMPARE(r.results[0].range["WhiteLed"]["bright"].value("max", -1), 100);
    }

    void parseBatchMalformed()
    {
        QVERIFY(!api::parseBatch("not json at all").transportOk);
        QVERIFY(!api::parseBatch(R"({"cmd":"x"})").transportOk); // object, not array
        QVERIFY(!api::parseBatch("").transportOk);
    }

    void rtspUrlFormat()
    {
        // Channel is 0-based in the API, 1-based zero-padded in the RTSP path
        // (docs/research/fact-check.md).
        QCOMPARE(api::rtspUrl(QStringLiteral("10.0.0.5"), QStringLiteral("admin"),
                              QStringLiteral("secret"), 0, true),
                 QStringLiteral("rtsp://admin:secret@10.0.0.5:554/h264Preview_01_main"));
        QCOMPARE(api::rtspUrl(QStringLiteral("10.0.0.5"), QStringLiteral("admin"),
                              QStringLiteral("secret"), 15, false),
                 QStringLiteral("rtsp://admin:secret@10.0.0.5:554/h264Preview_16_sub"));
    }

    void rtspUrlEscapesCredentials()
    {
        const QString url = api::rtspUrl(QStringLiteral("h"), QStringLiteral("user@x"),
                                         QStringLiteral("p:a/s"), 0, true);
        QCOMPARE(url, QStringLiteral("rtsp://user%40x:p%3Aa%2Fs@h:554/h264Preview_01_main"));
    }

    void ipv6HostsAreBracketed()
    {
        QVERIFY(api::apiUrl(QStringLiteral("fd00::12"), 443, true, QStringLiteral("Login"))
                    .startsWith(QStringLiteral("https://[fd00::12]:443/")));
        QVERIFY(api::rtspUrl(QStringLiteral("fd00::12"), QStringLiteral("a"), QStringLiteral("b"),
                             0, true)
                    .contains(QStringLiteral("@[fd00::12]:554/")));
    }

    void ptzCtrlBuild()
    {
        const Json move = api::ptzCtrl(2, QStringLiteral("Left"), 40);
        QCOMPARE(move.value("cmd", std::string{}), std::string("PtzCtrl"));
        QCOMPARE(move["param"].value("channel", -1), 2);
        QCOMPARE(move["param"].value("op", std::string{}), std::string("Left"));
        QCOMPARE(move["param"].value("speed", -1), 40);
        QVERIFY(!move["param"].contains("id"));

        // Stop carries no speed.
        const Json stop = api::ptzCtrl(0, QStringLiteral("Stop"));
        QVERIFY(!stop["param"].contains("speed"));

        // Speed is clamped to the device range.
        QCOMPARE(api::ptzCtrl(0, QStringLiteral("Up"), 999)["param"].value("speed", -1), 64);

        // ToPos includes the preset id.
        const Json preset = api::ptzCtrl(1, QStringLiteral("ToPos"), 32, 3);
        QCOMPARE(preset["param"].value("id", -1), 3);
    }

    void toJsonWritesWholeDoublesAsIntegers()
    {
        // Integers that went through QML come back as doubles; firmware rejects
        // "1.0" where it expects 1 (SetAiCfg trackType "param error").
        const Json j = api::toJson(QVariantMap{{QStringLiteral("trackType"),
                                                QVariantMap{{QStringLiteral("people"), 1.0},
                                                            {QStringLiteral("vehicle"), 0.0}}},
                                               {QStringLiteral("ratio"), 0.5}});
        QVERIFY(j["trackType"]["people"].is_number_integer());
        QCOMPARE(j["trackType"]["people"].get<int>(), 1);
        QVERIFY(j["trackType"]["vehicle"].is_number_integer());
        QCOMPARE(j.dump().find("1.0"), std::string::npos);
        QVERIFY(j["ratio"].is_number_float()); // real fractions stay fractions
    }

    void ptzCommandBuilders()
    {
        const Json zf = api::startZoomFocus(6, QStringLiteral("ZoomPos"), 12);
        QCOMPARE(zf.value("cmd", std::string{}), std::string("StartZoomFocus"));
        QCOMPARE(zf["param"]["ZoomFocus"].value("op", std::string{}), std::string("ZoomPos"));
        QCOMPARE(zf["param"]["ZoomFocus"].value("pos", -1), 12);

        // 3D positioning over Baichuan, byte-for-byte the shape the official app
        // sends through an NVR: frame fractions in "%e", top-left corner, a 0x0
        // box for click-to-centre. Out-of-frame values clamp; speed to 1..64.
        const QByteArray click = BaichuanControl::ptz3DLocationXml(0.8376311, 0.4731935, 0, 0, 32,
                                                                   QStringLiteral("subStream"));
        QVERIFY(click.contains("<Ptz3DLocation version=\"1.1\">\n<topLeftX>8.376311e-01</topLeftX>\n"
                               "<topLeftY>4.731935e-01</topLeftY>\n<width>0.000000e+00</width>\n"
                               "<height>0.000000e+00</height>\n<speed>32</speed>\n"
                               "<streamType>subStream</streamType>\n</Ptz3DLocation>"));
        QVERIFY(!click.contains("channelId")); // the channel travels in the extension
        const QByteArray box = BaichuanControl::ptz3DLocationXml(-0.2, 1.5, 0.3, 0.3, 99,
                                                                 QStringLiteral("mainStream"));
        QVERIFY(box.contains("<topLeftX>0.000000e+00</topLeftX>"));
        QVERIFY(box.contains("<topLeftY>1.000000e+00</topLeftY>"));
        QVERIFY(box.contains("<width>3.000000e-01</width>"));
        QVERIFY(box.contains("<speed>64</speed>") && box.contains("<streamType>mainStream</streamType>"));

        const Json save = api::setPtzPreset(6, 10, true, QStringLiteral("Gate"))["param"]["PtzPreset"];
        QCOMPARE(save.value("enable", -1), 1);
        QCOMPARE(save.value("name", std::string{}), std::string("Gate"));
        const Json del = api::setPtzPreset(6, 10, false)["param"]["PtzPreset"];
        QCOMPARE(del.value("enable", -1), 0);
        QVERIFY(!del.contains("name"));

        // Saving the guard point is explicit; changing its options never moves it.
        QCOMPARE(api::ptzGuardCommand(6, QStringLiteral("setPos"))["param"]["PtzGuard"]
                     .value("bSaveCurrentPos", 0), 1);
        QVERIFY(!api::ptzGuardCommand(6, QStringLiteral("toPos"))["param"]["PtzGuard"]
                     .contains("bSaveCurrentPos"));
        // Options over Baichuan 331 (reolink_aio's layout), never re-saving the point.
        const QByteArray opts = BaichuanControl::ptzGuardOptionsXml(6, false, 120);
        QVERIFY(opts.contains("<channelId>6</channelId>"));
        QVERIFY(opts.contains("<benable>0</benable>"));
        QVERIFY(opts.contains("<command>setGrd</command>"));
        QVERIFY(opts.contains("<timeout>120</timeout>"));
        QVERIFY(opts.contains("<needSetPos>0</needSetPos>"));
        QVERIFY(BaichuanControl::ptzGuardOptionsXml(6, true, 60).contains("<benable>1</benable>"));

        const Json ai = api::setAiCfg(6, Json{{"bSmartTrack", 0}});
        QCOMPARE(ai.value("cmd", std::string{}), std::string("SetAiCfg"));
        QCOMPARE(ai["param"].value("channel", -1), 6);
        QCOMPARE(ai["param"].value("bSmartTrack", -1), 0);
    }

    void parseAbilityPtzExtras()
    {
        // Flags as a real 360PTZ (behind an RLN8-410) reports them.
        const api::Capabilities caps = api::parseAbility(Json::parse(R"({"Ability":{"abilityChn":[{
            "ptzType":{"permit":6,"ver":2},"ptzCtrl":{"permit":6,"ver":29157},
            "supportPtz3DLocation":{"permit":6,"ver":1},"disableAutoFocus":{"permit":6,"ver":1},
            "supportPtzSpeed":{"permit":6,"ver":1},"supportZoomAndFocusSliderCfg":{"permit":6,"ver":1},
            "ptzPatrol":{"permit":6,"ver":1},"aiTrack":{"permit":6,"ver":1}},
            {"ptzType":{"permit":6,"ver":0}}]}})"));
        QCOMPARE(caps.channels.size(), 2);
        const api::ChannelCaps &ptz = caps.channels[0];
        QVERIFY(ptz.ptz3D && ptz.autoFocus && ptz.ptzSpeed && ptz.zoomFocusPos);
        QVERIFY(ptz.ptzPatrol && ptz.aiTrack);
        const api::ChannelCaps &fixed = caps.channels[1];
        QVERIFY(!fixed.ptz3D && !fixed.autoFocus && !fixed.ptzSpeed && !fixed.aiTrack);
    }

    void snapUrlBuild()
    {
        const QString url = api::snapUrl(QStringLiteral("10.0.0.5"), 443, true, 1,
                                         QStringLiteral("tok"));
        QCOMPARE(url, QStringLiteral("https://10.0.0.5:443/cgi-bin/api.cgi?cmd=Snap&channel=1"
                                     "&rs=reolink&token=tok"));
    }

    void parseAbilityCaps()
    {
        // talk is per-channel (verified on RLN8-410 firmware).
        const QByteArray body = R"({"Ability":{"p2p":{"ver":1,"permit":6},
            "abilityChn":[
              {"ptzCtrl":{"ver":4,"permit":6},"ptzPreset":{"ver":1,"permit":6},
               "talk":{"ver":1,"permit":0},
               "supportAiPeople":{"ver":1,"permit":6},"floodLight":{"ver":0,"permit":0}},
              {"ptzCtrl":{"ver":0,"permit":0},"talk":{"ver":0,"permit":0},
               "battery":{"ver":1,"permit":6}}
            ]}})";
        const Json value = Json::parse(body.constData(), body.constData() + body.size(),
                                       nullptr, false);
        const api::Capabilities caps = api::parseAbility(value);
        QVERIFY(caps.valid);
        QVERIFY(caps.talk); // any channel has talk
        QCOMPARE(caps.channels.size(), 2);
        QVERIFY(caps.channels[0].ptz);
        QVERIFY(caps.channels[0].ptzPreset);
        QVERIFY(caps.channels[0].talk);
        QVERIFY(caps.channels[0].aiPeople);
        QVERIFY(caps.channels[0].ai);
        QCOMPARE(caps.channels[0].lightSupport, api::LightSupport::Unsupported);
        QVERIFY(!caps.channels[1].ptz);
        QVERIFY(!caps.channels[1].talk);
        QVERIFY(caps.channels[1].battery);
    }

    void parseAbilitySpotlightAliases()
    {
        const Json value = Json::parse(R"({"Ability":{"abilityChn":[
            {"supportFLswitch":{"ver":1,"permit":6},"supportFLBrightness":{"ver":1,"permit":6}}
        ]}})");
        const api::Capabilities caps = api::parseAbility(value);
        QCOMPARE(caps.channels.size(), 1);
        QCOMPARE(caps.channels[0].lightSupport, api::LightSupport::Supported);
        QVERIFY(caps.channels[0].lightBrightness);
        QCOMPARE(caps.channels[0].lightType, api::LightType::Unknown);
    }

    void parseAbilityBrightnessAliasesDoNotImplyLightSupport()
    {
        const Json value = Json::parse(R"({"Ability":{"abilityChn":[
            {"supportFloodlightBrightnessCtrl":{"ver":1,"permit":6}}
        ]}})");
        const api::Capabilities caps = api::parseAbility(value);
        QCOMPARE(caps.channels.size(), 1);
        QVERIFY(caps.channels[0].lightBrightness);
        QCOMPARE(caps.channels[0].lightSupport, api::LightSupport::Unknown);
    }

    void resolvedLightTypeRequiresPositiveSupportAndExplicitType()
    {
        QCOMPARE(api::resolvedLightType(api::LightSupport::Unknown, api::LightType::Spotlight),
                 api::LightType::Unknown);
        QCOMPARE(api::resolvedLightType(api::LightSupport::Unsupported, api::LightType::Spotlight),
                 api::LightType::Unknown);
        QCOMPARE(api::resolvedLightType(api::LightSupport::Supported, api::LightType::Unknown),
                 api::LightType::Unknown);
        QCOMPARE(api::resolvedLightType(api::LightSupport::Supported, api::LightType::Spotlight),
                 api::LightType::Spotlight);
        QCOMPARE(api::resolvedLightType(api::LightSupport::Supported, api::LightType::Floodlight),
                 api::LightType::Floodlight);
    }

    void parseAbilityKeepsLightSupportAndTypeSeparate()
    {
        const Json value = Json::parse(R"({"Ability":{"abilityChn":[
            {"supportFLswitch":{"ver":1,"permit":6},"lightType":0},
            {"floodLight":{"ver":1,"permit":6},"lightType":1},
            {"floodLight":{"ver":1,"permit":6}}
        ]}})");
        const api::Capabilities caps = api::parseAbility(value);
        QCOMPARE(caps.channels.size(), 3);
        QCOMPARE(caps.channels[0].lightSupport, api::LightSupport::Supported);
        QCOMPARE(caps.channels[0].lightType, api::LightType::Spotlight);
        QCOMPARE(caps.channels[1].lightSupport, api::LightSupport::Supported);
        QCOMPARE(caps.channels[1].lightType, api::LightType::Floodlight);
        QCOMPARE(caps.channels[2].lightSupport, api::LightSupport::Supported);
        QCOMPARE(caps.channels[2].lightType, api::LightType::Unknown);
    }

    void visibleLightNormalizationMatchesRealRlc510aAndRlc1212aEvidence()
    {
        // Real RLC-510A firmware: floodLight is explicitly unsupported, yet
        // GetWhiteLed still returns generic brightness/schedule/state metadata.
        const api::Capabilities rlc510 = api::parseAbility(Json::parse(R"({"Ability":{"abilityChn":[{
            "floodLight":{"permit":0,"ver":0},
            "supportFLBrightness":{"permit":0,"ver":0},
            "ledControl":{"permit":6,"ver":1}
        }]}})"));
        QCOMPARE(rlc510.channels[0].lightSupport, api::LightSupport::Unsupported);
        const api::WhiteLedInfo genericWhiteLed = api::parseWhiteLed(
            Json{{"WhiteLed", {{"channel", 0}, {"state", 0}, {"bright", 85}}}},
            Json{{"WhiteLed", {{"bright", {{"min", 0}, {"max", 100}}}}}}, 0);
        QVERIFY(genericWhiteLed.supported);
        QVERIFY(genericWhiteLed.brightnessSupported);
        QCOMPARE(api::resolvedLightSupport(rlc510.channels[0].lightSupport,
                                           api::LightSupport::Unknown),
                 api::LightSupport::Unsupported);
        QVERIFY(!api::hasVisibleLight(rlc510.channels[0].lightSupport));

        // Real RLC-1212A HTTP is also floodLight ver=0. Native cmd 199 is the
        // differentiator: ledCtrl=38 has bits 1+2 set and positively proves lamp
        // hardware. Brightness remains metadata that is usable only after that.
        const api::Capabilities rlc1212 = api::parseAbility(Json::parse(R"({"Ability":{"abilityChn":[{
            "floodLight":{"permit":0,"ver":0},
            "supportFLBrightness":{"permit":6,"ver":1}
        }]}})"));
        QCOMPARE(rlc1212.channels[0].lightSupport, api::LightSupport::Unsupported);
        QVERIFY(rlc1212.channels[0].lightBrightness);
        const auto native = BaichuanControl::parseLightAbilities(
            QByteArrayLiteral("<body><Support><item><chnID>0</chnID><ledCtrl>38</ledCtrl></item></Support></body>"));
        QCOMPARE(native.value(0).support, api::LightSupport::Supported);
        const api::LightSupport resolved =
            api::resolvedLightSupport(rlc1212.channels[0].lightSupport, native.value(0).support);
        QCOMPARE(resolved, api::LightSupport::Supported);
        QVERIFY(api::hasVisibleLight(resolved));
    }

    void visibleLightStrongNativeNegativeBeatsHttpPositive()
    {
        const api::Capabilities http = api::parseAbility(Json::parse(R"({"Ability":{"abilityChn":[{
            "supportFLswitch":{"permit":6,"ver":1}
        }]}})"));
        QCOMPARE(http.channels[0].lightSupport, api::LightSupport::Supported);

        // A present ledCtrl=0 is an explicit physical-hardware negative. A type
        // value still present beside it must not resurrect the control.
        const auto native = BaichuanControl::parseLightAbilities(
            QByteArrayLiteral("<body><Support><item><chnID>0</chnID><ledCtrl>0</ledCtrl><lightType>0</lightType></item></Support></body>"));
        QCOMPARE(native.value(0).support, api::LightSupport::Unsupported);
        QCOMPARE(native.value(0).type, api::LightType::Spotlight);
        QCOMPARE(api::resolvedLightSupport(http.channels[0].lightSupport, native.value(0).support),
                 api::LightSupport::Unsupported);
        QCOMPARE(api::resolvedLightType(api::LightSupport::Unsupported, native.value(0).type),
                 api::LightType::Unknown);
    }

    void visibleLightUnknownAndIrStatusOnlyStayHidden()
    {
        const api::Capabilities unknown = api::parseAbility(Json::parse(
            R"({"Ability":{"abilityChn":[{"ledControl":{"permit":6,"ver":1},"powerLed":{"permit":6,"ver":1}}]}})"));
        QCOMPARE(unknown.channels[0].lightSupport, api::LightSupport::Unknown);
        QVERIFY(!api::hasVisibleLight(unknown.channels[0].lightSupport));

        const api::ChannelCaps defaults;
        QCOMPARE(defaults.lightSupport, api::LightSupport::Unknown);
        QCOMPARE(defaults.lightType, api::LightType::Unknown);
    }

    void whiteLedCommandsAndState()
    {
        const Json get = api::getWhiteLed(3);
        QCOMPARE(QString::fromStdString(get.value("cmd", std::string())), QStringLiteral("GetWhiteLed"));
        QCOMPARE(get.value("action", -1), 0);
        QCOMPARE(get["param"].value("channel", -1), 3);

        const Json set = api::setWhiteLedState(3, true);
        QCOMPARE(QString::fromStdString(set.value("cmd", std::string())), QStringLiteral("SetWhiteLed"));
        QCOMPARE(set.value("action", -1), 0);
        const Json wl = set["param"]["WhiteLed"];
        QCOMPARE(wl.value("channel", -1), 3);
        QCOMPARE(wl.value("state", -1), 1);
        QCOMPARE(static_cast<int>(wl.size()), 2); // do not rewrite mode/brightness/schedule

        const Json setBrightness = api::setWhiteLedBrightness(3, 64);
        QCOMPARE(QString::fromStdString(setBrightness.value("cmd", std::string())),
                 QStringLiteral("SetWhiteLed"));
        const Json bwl = setBrightness["param"]["WhiteLed"];
        QCOMPARE(bwl.value("channel", -1), 3);
        QCOMPARE(bwl.value("bright", -1), 64);
        QCOMPARE(static_cast<int>(bwl.size()), 2); // brightness-only; preserve all other config

        const api::WhiteLedInfo parsed = api::parseWhiteLed(
            Json{{"WhiteLed", {{"channel", 3}, {"state", 1}, {"bright", 75}}}}, 0);
        QVERIFY(parsed.supported);
        QVERIFY(parsed.stateKnown);
        QVERIFY(parsed.on);
        QCOMPARE(parsed.channel, 3);
        QVERIFY(parsed.brightnessSupported);
        QVERIFY(parsed.brightnessKnown);
        QCOMPARE(parsed.brightness, 75);

        const api::WhiteLedInfo ranged = api::parseWhiteLed(
            Json{{"WhiteLed", {{"channel", 3}, {"bright", 75}}}},
            Json{{"WhiteLed", {{"bright", {{"min", 5}, {"max", 95}}}}}}, 0);
        QVERIFY(ranged.brightnessSupported);
        QCOMPARE(ranged.brightnessMin, 5);
        QCOMPARE(ranged.brightnessMax, 95);

        const api::WhiteLedInfo typed = api::parseWhiteLed(
            Json{{"WhiteLed", {{"channel", 3}, {"state", 1}, {"lightType", 1}}}}, 0);
        QCOMPARE(typed.type, api::LightType::Floodlight);

        const api::WhiteLedInfo missing = api::parseWhiteLed(Json::object(), 2);
        QVERIFY(!missing.supported);
        QVERIFY(!missing.stateKnown);
    }

    void baichuanLightAbilitiesKeepSupportAndTypeSeparate()
    {
        // Native cmd 199: ledCtrl bits 1+2 advertise the controllable light;
        // lightType is independent (0 spotlight, 1 floodlight).
        const QByteArray xml = R"(<?xml version="1.0" encoding="UTF-8"?>
            <body><Support>
              <item><chnID>0</chnID><ledCtrl>6</ledCtrl><lightType>0</lightType></item>
              <item><chnID>1</chnID><ledCtrl>6</ledCtrl><lightType>1</lightType></item>
              <item><chnID>2</chnID><ledCtrl>1</ledCtrl><lightType>0</lightType></item>
              <item><chnID>3</chnID><ledCtrl>6</ledCtrl></item>
            </Support></body>)";
        const auto lights = BaichuanControl::parseLightAbilities(xml);
        QCOMPARE(lights.size(), 4);
        QCOMPARE(lights.value(0).support, api::LightSupport::Supported);
        QCOMPARE(lights.value(0).type, api::LightType::Spotlight);
        QCOMPARE(lights.value(1).support, api::LightSupport::Supported);
        QCOMPARE(lights.value(1).type, api::LightType::Floodlight);
        QCOMPARE(lights.value(2).support, api::LightSupport::Unsupported);
        QCOMPARE(lights.value(2).type, api::LightType::Spotlight);
        QCOMPARE(lights.value(3).support, api::LightSupport::Supported);
        QCOMPARE(lights.value(3).type, api::LightType::Unknown);
    }

    void baichuanLightAbilitiesHandleNestedCapabilityRecords()
    {
        const QByteArray xml = R"(<?xml version="1.0" encoding="UTF-8"?>
            <body><Support>
              <item><chnID>4</chnID>
                <subItem><ledCtrl>6</ledCtrl></subItem>
                <subItem><lightType>1</lightType></subItem>
              </item>
            </Support></body>)";
        const auto lights = BaichuanControl::parseLightAbilities(xml);
        QCOMPARE(lights.value(4).support, api::LightSupport::Supported);
        QCOMPARE(lights.value(4).type, api::LightType::Floodlight);
    }

    void parseAbilityAdmin()
    {
        const QByteArray adminBody = R"({"Ability":{"userManage":{"ver":1,"permit":6},
            "abilityChn":[{}]}})";
        Json v = Json::parse(adminBody.constData(), adminBody.constData() + adminBody.size(),
                             nullptr, false);
        QVERIFY(api::parseAbility(v).isAdmin);

        const QByteArray userBody = R"({"Ability":{"userManage":{"ver":1,"permit":0},
            "abilityChn":[{}]}})";
        v = Json::parse(userBody.constData(), userBody.constData() + userBody.size(), nullptr,
                        false);
        QVERIFY(!api::parseAbility(v).isAdmin);
    }

    void parseAbilityEmptyIsInvalid()
    {
        QVERIFY(!api::parseAbility(Json::object()).valid);
        QVERIFY(!api::parseAbility(Json::array()).valid);
    }

    void jsonVariantRoundTrip()
    {
        const QByteArray body = R"({"Enc":{"channel":0,"audio":1,"mainStream":{"size":"2560*1440",
            "bitRate":4096,"frameRate":25,"vType":"h265"},"flags":[1,2,3]}})";
        const Json j = Json::parse(body.constData(), body.constData() + body.size(), nullptr, false);
        const QVariant v = api::toVariant(j);
        const QVariantMap enc = v.toMap().value("Enc").toMap();
        QCOMPARE(enc.value("audio").toInt(), 1);
        QCOMPARE(enc.value("mainStream").toMap().value("bitRate").toInt(), 4096);
        QCOMPARE(enc.value("mainStream").toMap().value("vType").toString(), QStringLiteral("h265"));
        QCOMPARE(enc.value("flags").toList().size(), 3);

        // Round-trip back to JSON preserves types.
        const Json back = api::toJson(v);
        QCOMPARE(back["Enc"]["mainStream"]["bitRate"].get<int>(), 4096);
        QCOMPARE(QString::fromStdString(back["Enc"]["mainStream"]["vType"].get<std::string>()),
                 QStringLiteral("h265"));
        QVERIFY(back["Enc"]["flags"].is_array());
    }

    void parseChannelStatusNvr()
    {
        // Real RLN8-410 shape: value.status[] with per-channel online/name/uid.
        const QByteArray body = R"({"count":4,"status":[
            {"channel":0,"name":"Front","online":1,"sleep":0,"uid":"AAA"},
            {"channel":1,"name":"Side","online":1,"sleep":0,"uid":"BBB"},
            {"channel":2,"name":"","online":0,"sleep":0,"uid":""},
            {"channel":3,"name":"Rear","online":1,"sleep":0,"uid":"CCC"}]})";
        const Json v = Json::parse(body.constData(), body.constData() + body.size(), nullptr, false);
        const QVector<api::ChannelInfo> chans = api::parseChannelStatus(v);
        QCOMPARE(chans.size(), 4);
        int online = 0;
        for (const auto &c : chans)
            if (c.online)
                ++online;
        QCOMPARE(online, 3);
        QCOMPARE(chans[0].name, QStringLiteral("Front"));
        QCOMPARE(chans[3].channel, 3);
        QVERIFY(!chans[2].online);
    }

    void detectionStates()
    {
        auto parse = [](const char *s) {
            const QByteArray b(s);
            return Json::parse(b.constData(), b.constData() + b.size(), nullptr, false);
        };
        QVERIFY(api::parseMdState(parse(R"({"state":1})")));
        QVERIFY(!api::parseMdState(parse(R"({"state":0})")));
        QVERIFY(!api::parseMdState(parse(R"({})")));

        const api::DetectionState d = api::parseAiState(parse(
            R"({"people":{"alarm_state":1,"support":1},"vehicle":{"alarm_state":0,"support":1},)"
            R"("dog_cat":{"alarm_state":1,"support":1}})"));
        QVERIFY(d.person);
        QVERIFY(!d.vehicle);
        QVERIFY(d.pet);
    }

    void batteryInfo()
    {
        auto parse = [](const char *s) {
            const QByteArray b(s);
            return Json::parse(b.constData(), b.constData() + b.size(), nullptr, false);
        };
        const api::BatteryInfo b = api::parseBatteryInfo(
            parse(R"({"Battery":{"batteryPercent":73,"chargeStatus":1}})"));
        QVERIFY(b.present);
        QCOMPARE(b.percent, 73);
        QVERIFY(b.charging);

        // Mains device: no battery fields -> not present.
        QVERIFY(!api::parseBatteryInfo(parse(R"({"Enc":{}})")).present);
        // NVR garbage (verified on RLN8-410): code 0 but nonsense values -> not present.
        QVERIFY(!api::parseBatteryInfo(
                     parse(R"({"Battery":{"batteryPercent":2124718168,"chargeStatus":1990912008}})"))
                     .present);
        QVERIFY(!api::parseBatteryInfo(parse(R"({"batteryPercent":150})")).present);
    }

    void searchRoundTrip()
    {
        const QDateTime start(QDate(2026, 7, 9), QTime(0, 0));
        const QDateTime end(QDate(2026, 7, 9), QTime(23, 59, 59));
        const Json body = api::searchBody(0, start, end, QStringLiteral("main"));
        const Json s = body["param"]["Search"];
        QCOMPARE(s.value("streamType", std::string{}), std::string("main"));
        QCOMPARE(s["StartTime"].value("year", 0), 2026);
        QCOMPARE(s["EndTime"].value("hour", 0), 23);
        QCOMPARE(s.value("onlyStatus", -1), 0);
        // The calendar's month query asks for the day bitmap alone (issue #60).
        QCOMPARE(api::searchBody(0, start, end, QStringLiteral("sub"), true)["param"]["Search"]
                     .value("onlyStatus", -1), 1);
        // An onlyStatus reply has no File list; the days still parse.
        const QByteArray statusOnly =
            R"({"SearchResult":{"channel":0,"Status":[{"mon":11,"year":2026,"table":"0000000000111111111111111111110"}]}})";
        const api::SearchResult days = api::parseSearch(
            Json::parse(statusOnly.constData(), statusOnly.constData() + statusOnly.size(), nullptr, false));
        QVERIFY(days.ok);
        QVERIFY(days.files.isEmpty());
        QCOMPARE(days.recordingDays.size(), 20);
        QCOMPARE(days.recordingDays.first(), 11);

        // Real RLN8-410 firmware: File entries have NO "name", size is a STRING,
        // "type" is the stream ("sub"), and Status.table is the calendar bitmap.
        const QByteArray resp = R"({"SearchResult":{"channel":0,
            "Status":[{"mon":7,"year":2026,"table":"0000011110000000000000000000000"}],
            "File":[
            {"size":"10485760","type":"sub","frameRate":0,"width":0,"height":0,
             "StartTime":{"year":2026,"mon":7,"day":9,"hour":8,"min":30,"sec":0},
             "PlaybackTime":{"year":2026,"mon":7,"day":9,"hour":4,"min":59,"sec":58},
             "EndTime":{"year":2026,"mon":7,"day":9,"hour":8,"min":31,"sec":0}}]}})";
        const Json value = Json::parse(resp.constData(), resp.constData() + resp.size(),
                                       nullptr, false);
        const api::SearchResult sr = api::parseSearch(value);
        QVERIFY(sr.ok);
        QCOMPARE(sr.files.size(), 1);
        QVERIFY(sr.files[0].name.isEmpty()); // NVR firmware has no file handle
        QCOMPARE(sr.files[0].start, QDateTime(QDate(2026, 7, 9), QTime(8, 30)));
        // PlaybackTime is captured separately — it is the HTTP-FLV playback seek
        // reference (leads wall-clock StartTime by the NVR's UTC offset). The FLV
        // endpoint rejects a wall-clock start, so this field must survive parsing.
        QCOMPARE(sr.files[0].playbackTime, QDateTime(QDate(2026, 7, 9), QTime(4, 59, 58)));
        QCOMPARE(sr.files[0].size, qint64(10485760)); // string coerced to int
        QCOMPARE(sr.files[0].streamType, QStringLiteral("sub"));
        // Status bitmap -> days 6,7,8,9 have recordings.
        QCOMPARE(sr.recordingDays, QVector<int>({6, 7, 8, 9}));
    }

    void playbackFlvUrlFormat()
    {
        const QDateTime start(QDate(2026, 7, 9), QTime(0, 0, 0));
        const QString url = api::playbackFlvUrl(QStringLiteral("10.0.0.5"), 443, true,
                                                0, /*mainStream=*/true, start,
                                                QStringLiteral("admin"), QStringLiteral("pw"));
        QVERIFY(url.startsWith(
            QStringLiteral("https://10.0.0.5/flv?port=1935&app=bcs&stream=playback.bcs")));
        QVERIFY(url.contains(QStringLiteral("channel=0")));
        QVERIFY(url.contains(QStringLiteral("type=0")));           // main = type 0 (EnumRTMPStreamType[CLEAR])
        QVERIFY(url.contains(QStringLiteral("start=20260709000000")));
        QVERIFY(url.contains(QStringLiteral("user=admin")));
    }

    void nvrDownloadRoundTrip()
    {
        const QDateTime start(QDate(2026, 7, 9), QTime(1, 59, 58));
        const QDateTime end(QDate(2026, 7, 9), QTime(2, 0, 10));
        const Json cmd = api::nvrDownloadBody(0, start, end, QStringLiteral("main"));
        QCOMPARE(cmd.value("cmd", std::string{}), std::string("NvrDownload"));
        QCOMPARE(cmd.value("action", 0), 1);
        const Json nd = cmd["param"]["NvrDownload"];
        QCOMPARE(nd.value("channel", -1), 0);
        QCOMPARE(nd.value("streamType", std::string{}), std::string("main"));
        QCOMPARE(nd["StartTime"].value("hour", 0), 1);
        QCOMPARE(nd["EndTime"].value("min", 0), 0);

        // Real firmware: fileSize is a STRING; fileName carries the local start.
        const QByteArray resp = R"({"fileCount":2,"fileList":[
            {"fileName":"fragment_01_20260709015958.mp4","fileSize":"17914540"},
            {"fileName":"fragment_01_20260708205958.mp4","fileSize":"4783735"}]})";
        const Json value = Json::parse(resp.constData(), resp.constData() + resp.size(),
                                       nullptr, false);
        const QVector<api::DownloadFile> files = api::parseNvrDownload(value);
        QCOMPARE(files.size(), 2);
        QCOMPARE(files[0].fileName, QStringLiteral("fragment_01_20260709015958.mp4"));
        QCOMPARE(files[0].size, qint64(17914540)); // string coerced to int

        const QString url = api::downloadUrl(QStringLiteral("10.0.0.5"), 443, true,
                                             files[0].fileName, QStringLiteral("tok/en+1"));
        QVERIFY(url.startsWith(QStringLiteral("https://10.0.0.5/cgi-bin/api.cgi?cmd=Download")));
        QVERIFY(url.contains(QStringLiteral("source=fragment_01_20260709015958.mp4")));
        QVERIFY(url.contains(QStringLiteral("token=tok%2Fen%2B1"))); // percent-encoded
    }

    void baichuanCrypto()
    {
        // Modern-login hash: uppercase-hex MD5(value+nonce), first 31 chars.
        // Known-answer vector (admin + a sample nonce).
        QCOMPARE(bc::modernHash(QStringLiteral("admin"), QStringLiteral("9E6D1FCB9E69846D")),
                 QByteArray("9F07915E819A076E2E14169830769D6"));
        QCOMPARE(bc::modernHash(QStringLiteral("admin"), QStringLiteral("9E6D1FCB9E69846D")).size(),
                 31);

        // BCEncrypt XOR: encrypt == decrypt (round-trips), for several offsets.
        const QByteArray plain = QByteArrayLiteral("<?xml version=\"1.0\"?><body/>");
        for (quint8 off : {quint8(0), quint8(1), quint8(7), quint8(255)}) {
            const QByteArray enc = bc::xorCrypt(plain, off);
            QVERIFY(enc != plain);
            QCOMPARE(bc::xorCrypt(enc, off), plain); // involution
        }
        // Offset 0 is a plain repeating 8-byte key XOR: first byte 'A'(0x41)^0x1F.
        QCOMPARE(static_cast<quint8>(bc::xorCrypt(QByteArray("A"), 0).at(0)),
                 quint8(0x41 ^ 0x1F));

        // AES key derivation (nonce-first, dash separator, 16 ASCII chars).
        const QByteArray key = bc::aesKey(QStringLiteral("9E6D1FCB9E69846D"),
                                          QStringLiteral("123456"));
        QCOMPARE(key, QByteArray("0D119EB629684BDF"));

        // AES-128-CFB against an openssl-generated known-answer vector.
        const QByteArray pt = QByteArrayLiteral(
            "<?xml version=\"1.0\" encoding=\"UTF-8\" ?><body><Preview/></body>");
        const QByteArray ct = QByteArray::fromHex(
            "c640e9ad98c8769f3cdb1a55cfd4985710bee2e828f6d0d6cd7b76bc8c7cc3fe"
            "19a62165915a810dd1f9842104dbe1b4147050eee074ee5eb1228d9cd8e9");
        QCOMPARE(bc::aesCfb(pt, key, /*decrypt=*/false), ct);       // encrypt
        QCOMPARE(bc::aesCfb(ct, key, /*decrypt=*/true), pt);        // decrypt round-trips
    }

    void bcNegotiatedCipher()
    {
        // The nonce reply's status says which cipher the device picked. An
        // RLC-410S answers 0xDD01 (BCEncrypt), an RLC-420 0xDD02 (AES).
        QCOMPARE(bc::cipherFromNonceStatus(0xDD00), bc::Cipher::None);
        QCOMPARE(bc::cipherFromNonceStatus(0xDD01), bc::Cipher::Xor);
        QCOMPARE(bc::cipherFromNonceStatus(0xDD02), bc::Cipher::Aes);
        // Not a 0xDDxx status: no cipher choice, so AES as before.
        QCOMPARE(bc::cipherFromNonceStatus(0x0000), bc::Cipher::Aes);
        QCOMPARE(bc::cipherFromNonceStatus(0x0001), bc::Cipher::Aes);
        QCOMPARE(bc::cipherFromNonceStatus(200), bc::Cipher::Aes);

        const QByteArray key = bc::aesKey(QStringLiteral("9E6D1FCB9E69846D"),
                                          QStringLiteral("123456"));
        const QByteArray xml = QByteArrayLiteral("<?xml version=\"1.0\" ?><body><Preview/></body>");
        QCOMPARE(bc::seal(bc::Cipher::None, xml, key, 0), xml);
        QCOMPARE(bc::seal(bc::Cipher::Xor, xml, key, 3), bc::xorCrypt(xml, 3));
        QCOMPARE(bc::seal(bc::Cipher::Aes, xml, key, 3), bc::aesCfb(xml, key, false));
        for (bc::Cipher c : {bc::Cipher::None, bc::Cipher::Xor, bc::Cipher::Aes})
            QCOMPARE(bc::open(c, bc::seal(c, xml, key, 3), key, 3), xml);
    }

    void clipExportRotation()
    {
        // Duo 3 HD: declared 7680x2160, sent transposed as 2160x7680 -> the
        // app turns it 270 clockwise, so the export must too.
        QCOMPARE(ClipExporter::rotationCw({2160, 7680}, {7680, 2160}, 0), 270);
        // Upright stream, nothing to do.
        QCOMPARE(ClipExporter::rotationCw({7680, 2160}, {7680, 2160}, 0), 0);
        // Landscape stream whose declared size merely looks swapped (issue #3
        // doorbells): not rotated.
        QCOMPARE(ClipExporter::rotationCw({1920, 1080}, {1080, 1920}, 0), 0);
        // No declared size: extreme portrait counts as transposed.
        QCOMPARE(ClipExporter::rotationCw({2160, 7680}, {}, 0), 270);
        QCOMPARE(ClipExporter::rotationCw({1080, 1920}, {}, 0), 0);
        // A declared size matching neither orientation is ignored (issue #57):
        // a transposed Duo 3 HD frame against its smaller second profile.
        QCOMPARE(ClipExporter::rotationCw({2160, 7680}, {4096, 1152}, 0), 270);
        // ...but a landscape frame is never turned for it (issue #3 doorbells).
        QCOMPARE(ClipExporter::rotationCw({1920, 1080}, {1080, 1920}, 0), 0);
        // Manual rotation is clockwise (Qt 6 VideoOutput.orientation) and adds.
        QCOMPARE(ClipExporter::rotationCw({1920, 1080}, {1920, 1080}, 90), 90);
        QCOMPARE(ClipExporter::rotationCw({1920, 1080}, {1920, 1080}, 270), 270);
        QCOMPARE(ClipExporter::rotationCw({2160, 7680}, {7680, 2160}, 90), 0);
        QCOMPARE(ClipExporter::rotationCw({2160, 7680}, {7680, 2160}, 270), 180);
        QCOMPARE(ClipExporter::rotationCw({1920, 1080}, {1920, 1080}, 180), 180);
    }

    void bcMediaParser()
    {
        // Info V1 (32 bytes): sets declared size. Then an H.264 I-frame carrying a
        // 5-byte Annex-B payload. Frame spans the two appends to exercise buffering.
        QByteArray info;
        info.append("1001");            // magic
        putLE32(info, 32);              // header_size
        putLE32(info, 1536);            // width
        putLE32(info, 432);             // height
        info.append(QByteArray(16, 0)); // rest of the 32-byte header

        const QByteArray nal = QByteArrayLiteral("\x00\x00\x00\x01\x65"); // 5 bytes
        QByteArray iframe;
        iframe.append("00dc");          // I-frame magic (channel 0)
        iframe.append("H264");          // video_type
        putLE32(iframe, nal.size());    // payload_size = 5
        putLE32(iframe, 0);             // additional_header_size = 0 (NAL at 24)
        putLE32(iframe, 12345);         // microseconds
        putLE32(iframe, 0);             // unknown_b  -> base header = 24 bytes
        iframe.append(nal);             // payload
        iframe.append(QByteArray(3, 0)); // pad to 8: (8 - 5%8)%8 = 3

        rl::BcMediaParser mp;
        QList<rl::BcMediaParser::VideoFrame> frames;
        mp.onVideo = [&](const rl::BcMediaParser::VideoFrame &f) { frames.append(f); };

        mp.append(info);
        QCOMPARE(mp.declaredWidth(), 1536);
        QCOMPARE(mp.declaredHeight(), 432);
        QCOMPARE(frames.size(), 0);

        // Split the I-frame across two appends; no frame until it's complete.
        mp.append(iframe.left(10));
        QCOMPARE(frames.size(), 0);
        mp.append(iframe.mid(10));
        QCOMPARE(frames.size(), 1);
        QVERIFY(frames[0].keyFrame);
        QCOMPARE(int(frames[0].codec), int(rl::BcMediaParser::Codec::H264));
        QCOMPARE(frames[0].microseconds, quint32(12345));
        QCOMPARE(frames[0].annexB, nal);
    }

    void bcMediaParserAudio()
    {
        // Audio frame: magic, payload size twice (u16), payload, pad to 8.
        auto audioFrame = [](const char *magic, const QByteArray &payload) {
            QByteArray f(magic);
            f.append(char(payload.size() & 0xFF)).append(char(payload.size() >> 8));
            f.append(char(payload.size() & 0xFF)).append(char(payload.size() >> 8));
            f.append(payload);
            f.append(QByteArray((8 - payload.size() % 8) % 8, 0));
            return f;
        };
        const QByteArray adts = QByteArrayLiteral("\xff\xf1\x60\x40\x0d\x9f\xfc\x21\x2a"); // 9 bytes
        const QByteArray adpcm = QByteArray(6, '\x11');
        const QByteArray nal = QByteArrayLiteral("\x00\x00\x00\x01\x41");
        QByteArray pframe("01dcH264");
        putLE32(pframe, nal.size());
        putLE32(pframe, 0);
        putLE32(pframe, 1);
        putLE32(pframe, 0);
        pframe.append(nal).append(QByteArray(3, 0));

        rl::BcMediaParser mp;
        QList<QByteArray> audio;
        int video = 0;
        mp.onAudio = [&](const QByteArray &a) { audio.append(a); };
        mp.onVideo = [&](const rl::BcMediaParser::VideoFrame &) { ++video; };

        // AAC is delivered byte-exact (even split mid-frame); ADPCM is skipped
        // without losing sync with the video frame after it.
        const QByteArray stream = audioFrame("05wb", adts) + audioFrame("01wb", adpcm) + pframe;
        mp.append(stream.left(11));
        QCOMPARE(audio.size(), 0);
        mp.append(stream.mid(11));
        QCOMPARE(audio.size(), 1);
        QCOMPARE(audio[0], adts);
        QCOMPARE(video, 1);
    }
    // Native PTZ (issue #65): an E1 has no HTTP API, so its abilities and
    // replies come from the native protocol.
    void nativePtzAbilitiesFromCmd199()
    {
        const QByteArray xml =
            "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<Support version=\"1.1\">\n"
            "<netPort>1</netPort>\n"
            "<item>\n<chnID>0</chnID>\n<ptzType>3</ptzType>\n<ptzControl>2</ptzControl>\n"
            "<ptzPreset>1</ptzPreset>\n<ledCtrl>0</ledCtrl>\n"
            "<subItem>\n<chnID>1</chnID>\n<ptzType>1</ptzType>\n</subItem>\n</item>\n"
            "<item>\n<chnID>1</chnID>\n<ptzType>5</ptzType>\n<ptzControl>64</ptzControl>\n"
            "<ptzPreset>1</ptzPreset>\n<supportPtz3DLocation>1</supportPtz3DLocation>\n</item>\n"
            "<item>\n<chnID>2</chnID>\n<ptzType>0</ptzType>\n</item>\n"
            "</Support>\n</body>\n";
        const auto items = rl::bcptz::parseAbilityItems(xml);
        QCOMPARE(items.size(), 3);
        QCOMPARE(items.value(0).value(QStringLiteral("ptzType")), 3); // not the sub-item's 1

        // An E1-like pan/tilt camera: no zoom, no diagonal moves (bit 1).
        rl::api::ChannelCaps e1;
        rl::bcptz::applyPtzAbilities(items.value(0), e1);
        QVERIFY(e1.ptz);
        QVERIFY(e1.ptzPreset);
        QVERIFY(!e1.zoom);
        QVERIFY(!e1.ptzSpeed);
        QVERIFY(!e1.ptzDiagonal);
        QVERIFY(!e1.ptz3D);

        // Pan, tilt and zoom with speed and 3D positioning.
        rl::api::ChannelCaps ptz;
        rl::bcptz::applyPtzAbilities(items.value(1), ptz);
        QVERIFY(ptz.ptz && ptz.zoom && ptz.zoomFocusPos && ptz.ptzSpeed && ptz.ptz3D);
        QVERIFY(ptz.ptzDiagonal);

        rl::api::ChannelCaps none;
        rl::bcptz::applyPtzAbilities(items.value(2), none);
        QVERIFY(!none.ptz);
    }

    void nativePtzRequests()
    {
        const QByteArray move = rl::bcptz::controlXml(3, QStringLiteral("LeftUp"), 20);
        QVERIFY(move.contains("<PtzControl version=\"1.1\">"));
        QVERIFY(move.contains("<channelId>3</channelId>"));
        QVERIFY(move.contains("<command>LeftUp</command>"));
        QVERIFY(move.contains("<speed>20</speed>"));
        QVERIFY(!rl::bcptz::controlXml(0, QStringLiteral("Stop"), 0).contains("<speed>"));

        const QByteArray preset = rl::bcptz::presetGoXml(1, 4);
        QVERIFY(preset.contains("<preset>\n<id>4</id>\n<command>toPos</command>\n</preset>"));

        const QByteArray zoom = rl::bcptz::zoomFocusXml(0, false, 12);
        QVERIFY(zoom.contains("<command>zoomPos</command>\n<movePos>12</movePos>"));

        const QByteArray home = rl::bcptz::guardXml(0, QStringLiteral("setGrd"), true, 45, true);
        QVERIFY(home.contains("<benable>1</benable>\n<command>setGrd</command>\n<timeout>45</timeout>\n"
                              "<needSetPos>1</needSetPos>"));
    }

    void nativePtzReplies()
    {
        const QVariantMap presets = rl::bcptz::presetsState(
            "<body><PtzPreset version=\"1.1\"><channelId>0</channelId><presetList>"
            "<preset><id>0</id><name>Gate</name></preset>"
            "<preset><id>3</id><name>Drive &amp; path</name></preset>"
            "</presetList></PtzPreset></body>");
        const QVariantList list = presets.value(QStringLiteral("PtzPreset")).toList();
        QCOMPARE(list.size(), 2);
        QCOMPARE(list[1].toMap().value(QStringLiteral("id")).toInt(), 3);
        QCOMPARE(list[1].toMap().value(QStringLiteral("name")).toString(), QStringLiteral("Drive & path"));
        QCOMPARE(list[1].toMap().value(QStringLiteral("enable")).toInt(), 1);
        // An empty list is still an answer (no presets yet); junk isn't.
        QVERIFY(!rl::bcptz::presetsState("<body><PtzPreset><presetList/></PtzPreset></body>").isEmpty());
        QVERIFY(rl::bcptz::presetsState("<body><Other/></body>").isEmpty());

        const QVariantMap zf = rl::bcptz::zoomFocusState(
            "<body><PtzZoomFocus version=\"1.1\"><channelId>0</channelId>"
            "<zoom><minPos>0</minPos><maxPos>41</maxPos><curPos>7</curPos></zoom>"
            "<focus><minPos>0</minPos><maxPos>1038</maxPos><curPos>678</curPos></focus>"
            "</PtzZoomFocus></body>");
        QCOMPARE(zf.value(QStringLiteral("ZoomFocus")).toMap().value(QStringLiteral("zoom")).toMap()
                     .value(QStringLiteral("pos")).toInt(), 7);
        QCOMPARE(zf.value(QStringLiteral("ZoomFocus")).toMap().value(QStringLiteral("focus")).toMap()
                     .value(QStringLiteral("pos")).toInt(), 678);
        QCOMPARE(zf.value(QStringLiteral("_range")).toMap().value(QStringLiteral("ZoomFocus")).toMap()
                     .value(QStringLiteral("zoom")).toMap().value(QStringLiteral("pos")).toMap()
                     .value(QStringLiteral("max")).toInt(), 41);
        QVERIFY(rl::bcptz::zoomFocusState("<body><PtzZoomFocus/></body>").isEmpty());

        const QVariantMap guard = rl::bcptz::guardState(
            "<body><PtzGuard version=\"1.1\"><channelId>0</channelId><benable>1</benable>"
            "<timeout>60</timeout><bexistPos>1</bexistPos></PtzGuard></body>");
        const QVariantMap g = guard.value(QStringLiteral("PtzGuard")).toMap();
        QCOMPARE(g.value(QStringLiteral("benable")).toInt(), 1);
        QCOMPARE(g.value(QStringLiteral("timeout")).toInt(), 60);
        QCOMPARE(g.value(QStringLiteral("bexistPos")).toInt(), 1);
        QVERIFY(rl::bcptz::guardState("<body><Nothing/></body>").isEmpty());
    }
};

QTEST_GUILESS_MAIN(TestProtocol)
#include "test_protocol.moc"
