#include "device/DeviceDiscovery.h"
#include "media/AiTlv.h"
#include "media/BcMediaParser.h"
#include "media/MotionTrack.h"
#include "media/ClipExporter.h"
#include "protocol/BcCrypto.h"
#include "protocol/BaichuanControl.h"
#include "protocol/BaichuanPtz.h"
#include "protocol/BaichuanSession.h"
#include "protocol/BaichuanSettings.h"
#include "protocol/BaichuanRecording.h"
#include "protocol/BaichuanReplayV2.h"
#include "protocol/ReolinkApi.h"

#include <QtTest>

#include <lz4.h>
#include <lz4frame.h>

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
    void discoverySubnets()
    {
        QStringList invalid;
        QCOMPARE(DeviceDiscovery::parseSubnets(
                     QStringLiteral(" 192.168.20, 10.0.5.0/24;172.16.1.0 192.168.20.0 "), &invalid),
                 QStringList({QStringLiteral("192.168.20"), QStringLiteral("10.0.5"),
                              QStringLiteral("172.16.1")}));
        QVERIFY(invalid.isEmpty());
        QVERIFY(DeviceDiscovery::parseSubnets(QString(), &invalid).isEmpty());
        QVERIFY(invalid.isEmpty());

        // Public, out of range, incomplete, a single host, another mask, junk.
        const QStringList bad{QStringLiteral("8.8.8"),          QStringLiteral("192.168.256"),
                              QStringLiteral("192.168"),        QStringLiteral("192.168.20.5"),
                              QStringLiteral("192.168.0.0/16"), QStringLiteral("172.32.0"),
                              QStringLiteral("cameras")};
        QVERIFY(DeviceDiscovery::parseSubnets(bad.join(u','), &invalid).isEmpty());
        QCOMPARE(invalid, bad);
    }

    void discoveryArpTable()
    {
        const QByteArray table =
            "IP address       HW type     Flags       HW address            Mask     Device\n"
            "192.168.1.20     0x1         0x2         ec:71:db:00:11:22     *        eth0\n"
            "192.168.1.99     0x1         0x0         00:00:00:00:00:00     *        eth0\n"
            "172.20.0.5       0x1         0x2         ec:71:db:33:44:55     *        eth0\n"
            "203.0.113.9      0x1         0x2         aa:bb:cc:dd:ee:ff     *        eth1\n"
            "172.17.0.2       0x1         0x2         02:42:ac:11:00:02     *        docker0\n"
            "garbage\n"
            "\n";
        QCOMPARE(detail::parseProcNetArp(table),
                 (QStringList{QStringLiteral("192.168.1.20"), QStringLiteral("172.20.0.5")}));
        QVERIFY(detail::parseProcNetArp({}).isEmpty());
        const QByteArray headerOnly = table.left(table.indexOf('\n') + 1);
        QVERIFY(detail::parseProcNetArp(headerOnly).isEmpty());
    }

    void discoveryLikelyAddressesFirst()
    {
        const QString a = QStringLiteral("10.0.0.1"), b = QStringLiteral("10.0.0.2"),
                      c = QStringLiteral("10.0.0.3"), out1 = QStringLiteral("10.0.9.1"),
                      out2 = QStringLiteral("10.0.9.2");
        detail::ProbeQueue q;
        for (const QString &ip : {a, b, c, a})
            q.append(ip);
        QVERIFY(!q.prioritize(c)); // was waiting: moves up
        QVERIFY(q.prioritize(out1));
        QVERIFY(!q.prioritize(c)); // twice changes nothing
        QCOMPARE(q.take(), c);
        QCOMPARE(q.take(), out1);
        QCOMPARE(q.take(), a);
        QVERIFY(!q.prioritize(a)); // already checked: not again
        QVERIFY(q.prioritize(out2)); // an answer during the scan
        q.append(out2);
        QCOMPARE(q.take(), out2);
        QCOMPARE(q.take(), b);
        QVERIFY(q.take().isEmpty());
        QVERIFY(q.prioritize(QStringLiteral("10.0.9.3"))); // usable after running dry
        QCOMPARE(q.take(), QStringLiteral("10.0.9.3"));
        QVERIFY(q.take().isEmpty());
    }

    // Playback by time V2 (381/383): the request body, the spans from the
    // playhead clipped to the day, the speed rule.
    void replayV2Bodies()
    {
        auto at = [](int d, int h, int m, int sec) {
            return QDateTime(QDate(2026, 12, d), QTime(h, m, sec)).toSecsSinceEpoch();
        };
        // Out of order, one before the playhead, two overlapping, one over midnight.
        const QList<bcreplay::Span> files = {
            {at(19, 23, 50, 0), at(20, 0, 10, 0)},
            {at(19, 8, 0, 0), at(19, 8, 5, 0)},
            {at(19, 10, 0, 0), at(19, 10, 7, 0)},
            {at(19, 10, 5, 0), at(19, 10, 9, 30)},
        };
        const bcreplay::Channel ch{2, QByteArray(), "mainStream"};
        const QByteArray open = bcreplay::openXml(1700, at(19, 10, 1, 2), 4.0, ch, files);
        QCOMPARE(open, QByteArray(
            "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<ReplayByTimeV2 version=\"1.1\">\n"
            "<seq>1700</seq>\n"
            "<startTime>\n<year>2026</year>\n<month>12</month>\n<day>19</day>\n<hour>10</hour>\n<minute>1</minute>\n<second>2</second>\n</startTime>\n"
            "<endTime>\n<year>2026</year>\n<month>12</month>\n<day>19</day>\n<hour>23</hour>\n<minute>59</minute>\n<second>59</second>\n</endTime>\n"
            "<playSpeed>4</playSpeed>\n<streamType>mainStream</streamType>\n"
            "<durationList>\n<year>2026</year>\n<month>12</month>\n<day>19</day>\n"
            "<duration>\n<channelId>2</channelId>\n<streamType>mainStream</streamType>\n<times>\n"
            "<i>\n<s>36000</s>\n<e>36300</e>\n</i>\n"
            "<i>\n<s>36300</s>\n<e>36570</e>\n</i>\n"
            "<i>\n<s>85800</s>\n<e>86399</e>\n</i>\n"
            "</times>\n</duration>\n</durationList>\n</ReplayByTimeV2>\n</body>\n"));
        QVERIFY(bcreplay::openXml(1, at(19, 10, 1, 2), 0.5, ch, files).contains("<playSpeed>1</playSpeed>"));
        QCOMPARE(bcreplay::v1PlaySpeed(0.5), 0);
        QCOMPARE(bcreplay::v1PlaySpeed(16), 16);
        QCOMPARE(bcreplay::v2PlaySpeed(64), 1);

        const bcreplay::Channel hub{0, "95270000ABCDEFGH", "subStream"};
        const QByteArray seek = bcreplay::seekXml(1701, at(19, 23, 55, 0), hub, files);
        QCOMPARE(seek, QByteArray(
            "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<ReplaySeekV2 version=\"1.1\">\n"
            "<seq>1701</seq>\n"
            "<seekTime>\n<year>2026</year>\n<month>12</month>\n<day>19</day>\n<hour>23</hour>\n<minute>55</minute>\n<second>0</second>\n</seekTime>\n"
            "<durationList>\n<year>2026</year>\n<month>12</month>\n<day>19</day>\n"
            "<duration>\n<channelId>0</channelId>\n<uid>95270000ABCDEFGH</uid>\n<streamType>subStream</streamType>\n<times>\n"
            "<i>\n<s>85800</s>\n<e>86399</e>\n</i>\n"
            "</times>\n</duration>\n</durationList>\n</ReplaySeekV2>\n</body>\n"));
        // Nothing left to play: no seek.
        QVERIFY(bcreplay::seekXml(1, at(20, 1, 0, 0), ch, files).isEmpty());
        // And no open.
        QVERIFY(bcreplay::openXml(1, at(20, 1, 0, 0), 1.0, ch, files).isEmpty());

        // Binocular: one <duration> per lens group with files, the top
        // <streamType> the first emitted one's; a group with none is left out.
        const QList<bcreplay::Span> tele = {{at(19, 10, 2, 0), at(19, 10, 4, 0)}};
        const bcreplay::Channel wide{6, QByteArray(), "mainStream"};
        const bcreplay::Channel lens2{6, QByteArray(), "externStream"};
        const QByteArray both = bcreplay::openXml(5, at(19, 10, 1, 2), 1.0, {{wide, files}, {lens2, tele}});
        QVERIFY(both.contains("<playSpeed>1</playSpeed>\n<streamType>mainStream</streamType>\n"));
        QVERIFY(both.contains(
            "</times>\n</duration>\n"
            "<duration>\n<channelId>6</channelId>\n<streamType>externStream</streamType>\n<times>\n"
            "<i>\n<s>36120</s>\n<e>36240</e>\n</i>\n</times>\n</duration>\n</durationList>\n"));
        QCOMPARE(both.count("<duration>"), 2);
        const QByteArray onlyTele = bcreplay::openXml(5, at(19, 10, 1, 2), 1.0, {{wide, {}}, {lens2, tele}});
        QCOMPARE(onlyTele.count("<duration>"), 1);
        QVERIFY(onlyTele.contains("<playSpeed>1</playSpeed>\n<streamType>externStream</streamType>\n"));
        QCOMPARE(bcreplay::seekXml(6, at(19, 10, 3, 0), {{wide, files}, {lens2, tele}}).count("<duration>"), 2);
        QCOMPARE(bcreplay::streamTypeOf("externStream"), 4);

        // Event History player: one event item, not clipped to the day, with
        // <logicChnBitmap> and <offsetOfEnd> past midnight.
        const bcreplay::Channel evCh{3, QByteArray(), "subStream", quint64(1) << 1};
        const bcreplay::Clip ev{at(19, 23, 59, 50), at(20, 0, 0, 20)};
        QCOMPARE(bcreplay::clipOpenXml(9, at(19, 23, 59, 50), 1.0, evCh, ev), QByteArray(
            "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<ReplayByTimeV2 version=\"1.1\">\n"
            "<seq>9</seq>\n"
            "<startTime>\n<year>2026</year>\n<month>12</month>\n<day>19</day>\n<hour>23</hour>\n<minute>59</minute>\n<second>50</second>\n</startTime>\n"
            "<eOffset>21</eOffset>\n"
            "<endTime>\n<year>2026</year>\n<month>12</month>\n<day>19</day>\n<hour>23</hour>\n<minute>59</minute>\n<second>59</second>\n</endTime>\n"
            "<playSpeed>1</playSpeed>\n<streamType>subStream</streamType>\n"
            "<durationList>\n<year>2026</year>\n<month>12</month>\n<day>19</day>\n"
            "<duration>\n<channelId>3</channelId>\n<logicChnBitmap>2</logicChnBitmap>\n<streamType>subStream</streamType>\n<times>\n"
            "<i>\n<s>86390</s>\n<e>20</e>\n<offsetOfEnd>1</offsetOfEnd>\n</i>\n"
            "</times>\n</duration>\n</durationList>\n</ReplayByTimeV2>\n</body>\n"));
        const QByteArray evSeek = bcreplay::clipSeekXml(10, at(20, 0, 0, 5), evCh, ev);
        QVERIFY(evSeek.startsWith("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<ReplaySeekV2 version=\"1.1\">\n<seq>10</seq>\n<seekTime>\n<year>2026</year>\n<month>12</month>\n<day>20</day>\n"));
        QVERIFY(evSeek.contains("<durationList>\n<year>2026</year>\n<month>12</month>\n<day>19</day>\n"));
        QVERIFY(evSeek.contains("<channelId>3</channelId>\n<streamType>subStream</streamType>\n<logicChnBitmap>2</logicChnBitmap>\n<times>\n"));
        QVERIFY(!evSeek.contains("eOffset"));
        QVERIFY(!bcreplay::clipOpenXml(1, at(19, 10, 0, 0), 1.0, ch, {at(19, 10, 0, 0), at(19, 10, 0, 30)}).contains("eOffset"));
        const bcreplay::Clip sameDay{at(19, 10, 0, 0), at(19, 10, 0, 30)};
        QVERIFY(!bcreplay::clipOpenXml(1, at(19, 10, 0, 0), 1.0, ch, sameDay).contains("offsetOfEnd"));
        QVERIFY(!bcreplay::clipOpenXml(1, at(19, 10, 0, 0), 1.0, ch, sameDay).contains("logicChnBitmap"));
        QVERIFY(bcreplay::clipOpenXml(1, at(19, 10, 0, 0), 1.0, ch, {}).isEmpty());
    }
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

    void baichuanDeviceInfoPtzMode()
    {
        const auto mode = [](const char *m) {
            return BaichuanSession::parseDeviceInfo(QByteArray("<body><DeviceInfo><type>ipc</type><ptzMode>")
                                                    + m + "</ptzMode></DeviceInfo></body>").ptzMode;
        };
        QCOMPARE(mode("none"), 0);
        QCOMPARE(mode("af"), 1);
        QCOMPARE(mode("ptz"), 2);
        QCOMPARE(mode("pt"), 3);
        QCOMPARE(mode("p"), 4);
        QCOMPARE(BaichuanSession::parseDeviceInfo("<body><DeviceInfo/></body>").ptzMode, -1);
        // <authMode> (1 signature, 2 authCode).
        QCOMPARE(BaichuanSession::parseDeviceInfo("<body><DeviceInfo><authMode>2</authMode></DeviceInfo></body>").authMode, 2);
        QCOMPARE(BaichuanSession::parseDeviceInfo("<body><DeviceInfo/></body>").authMode, 0);
        // DeviceInfo <sleep>: a direct child only.
        QCOMPARE(BaichuanSession::parseDeviceInfo("<body><DeviceInfo><sleep>1</sleep></DeviceInfo></body>").sleep, 1);
        QCOMPARE(BaichuanSession::parseDeviceInfo("<body><DeviceInfo/></body>").sleep, 0);
        // "sl" is <sleep>, "s" is <sdCard> (earlier), case ignored.
        QCOMPARE(BaichuanSession::parseDeviceInfo("<body><DeviceInfo><sl>1</sl></DeviceInfo></body>").sleep, 1);
        QCOMPARE(BaichuanSession::parseDeviceInfo("<body><DeviceInfo><SLEEP>1</SLEEP></DeviceInfo></body>").sleep, 1);
        QCOMPARE(BaichuanSession::parseDeviceInfo("<body><DeviceInfo><s>1</s></DeviceInfo></body>").sleep, 0);
        QCOMPARE(BaichuanSession::parseDeviceInfo("<body><DeviceInfo><sleepy>1</sleepy></DeviceInfo></body>").sleep, 0);
        // null (first child not text) or a non-digit fails the read; atoi
        // keeps the low 32 bits.
        QCOMPARE(BaichuanSession::parseDeviceInfo("<body><DeviceInfo><sleep><a/>1</sleep></DeviceInfo></body>").sleep, 0);
        QCOMPARE(BaichuanSession::parseDeviceInfo("<body><DeviceInfo><sleep>1x</sleep></DeviceInfo></body>").sleep, 0);
        QCOMPARE(BaichuanSession::parseDeviceInfo("<body><DeviceInfo><sleep>4294967297</sleep></DeviceInfo></body>").sleep, 1);
        // <rfNumber>, by the same walk.
        QCOMPARE(BaichuanSession::parseDeviceInfo("<body><DeviceInfo><rfNumber>3</rfNumber></DeviceInfo></body>").rfNumber, 3);
        QCOMPARE(BaichuanSession::parseDeviceInfo("<body><DeviceInfo><rf>1</rf></DeviceInfo></body>").rfNumber, 1);
        QCOMPARE(BaichuanSession::parseDeviceInfo("<body><DeviceInfo><channelNum>1</channelNum></DeviceInfo></body>").rfNumber, 0);
        QCOMPARE(BaichuanSession::parseDeviceInfo(
                     "<body><DeviceInfo><x><sleep>1</sleep></x></DeviceInfo></body>").sleep, 0);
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
        QCOMPARE(chanSlots[2].state, QStringLiteral("none"));
        QVERIFY(BaichuanControl::parseChannelInfoList(QByteArray()).isEmpty());

        // A hub lists its IoT devices as <IOTInfo> rows; camera parsing
        // ignores them and vice versa.
        const QByteArray hub = R"(<body><ChannelInfoList version="1.1">
            <ChannelInfo><channelId>0</channelId><state>none</state></ChannelInfo>
            <IOTInfo><channelId>0</channelId><state>disconnect</state><uid>IOT0</uid></IOTInfo>
            <IOTInfo><channelId>1</channelId><state>none</state></IOTInfo>
            </ChannelInfoList></body>)";
        QCOMPARE(BaichuanControl::parseChannelInfoList(hub).size(), 1);
        const auto iot = BaichuanControl::parseChannelInfoList(hub, QLatin1String("IOTInfo"));
        QCOMPARE(iot.size(), 2);
        QCOMPARE(iot[0].state, QStringLiteral("disconnect"));
        QCOMPARE(iot[0].uid, QStringLiteral("IOT0"));
        QCOMPARE(iot[1].state, QStringLiteral("none"));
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
        // Light and shadow blocks repeat <bright>/<dark>: keyed by all three levels.
        const auto bd = rl::bcsettings::parse(
            R"(<body><InputAdvanceCfg><bdDayColor><mode>auto</mode><bright><min>0</min><max>255</max><cur>128</cur></bright><dark><cur>120</cur></dark></bdDayColor>)"
            R"(<bdNight><mode>manual</mode><bright><cur>90</cur></bright><dark><cur>80</cur></dark></bdNight></InputAdvanceCfg></body>)",
            200, *schema);
        QCOMPARE(bd.fields.value("bdNight/mode").toString(), QStringLiteral("manual"));
        QCOMPARE(bd.fields.value("bdDayColor/bright/cur").toString(), QStringLiteral("128"));
        QCOMPARE(bd.fields.value("bdNight/bright/cur").toString(), QStringLiteral("90"));
        QCOMPARE(bd.fields.value("bdNight/dark/cur").toString(), QStringLiteral("80"));
        QVERIFY(!bd.unknownFields.contains("bdNight/dark/cur"));
        QString err;
        QVERIFY(rl::bcsettings::validateChanges(26, {{"bdNight/mode", "manual"}, {"bdNight/bright/cur", 200}}, &err));
        QVERIFY(!rl::bcsettings::validateChanges(26, {{"bdNight/mode", "on"}}, &err));
        QVERIFY(!rl::bcsettings::validateChanges(26, {{"bdNight/bright/max", 10}}, &err));
        QVERIFY(!rl::bcsettings::validateChanges(26, {{"bdNight/dark/cur", 300}}, &err));
    }

    void alarmAreasXmlCopiesOneGridToEachType()
    {
        // 3x3 grid, top row and centre on: 111 010 000 -> 0xE8 0x00.
        const QByteArray xml = rl::bcsettings::alarmAreasXml(6, 2 | 4 | 16, 3, 3, "111010000");
        QVERIFY(xml.contains("<AlarmArea version=\"1.1\">\n<chn>6</chn>"));
        QVERIFY(xml.indexOf("<personArea>") < xml.indexOf("<vehicleArea>"));
        QVERIFY(xml.indexOf("<vehicleArea>") < xml.indexOf("<dogCatArea>"));
        QVERIFY(!xml.contains("mdArea"));
        QVERIFY(!xml.contains("packageArea"));
        const QByteArray area = "<area>" + QByteArray("\xE8\x00", 2).toBase64() + "</area>";
        QCOMPARE(xml.count(area), 3);
        QVERIFY(xml.contains("<width>3</width>\n<height>3</height>"));
        QVERIFY(rl::bcsettings::alarmAreasXml(6, 0, 3, 3, "1").isEmpty());
        QVERIFY(rl::bcsettings::alarmAreasXml(6, 2, 150, 120, "1").isEmpty());
    }

    void ispAdvancedValidation()
    {
        QString err;
        using rl::bcsettings::validateChanges;
        QVERIFY(validateChanges(26, {{"PowerLineFrequency/mode", "outdoor"}, {"PowerLineFrequency/enable", 1}}, &err));
        QVERIFY(!validateChanges(26, {{"PowerLineFrequency/mode", "50HZ"}}, &err));
        QVERIFY(validateChanges(26, {{"Exposure/mode", "gainFist"}}, &err));
        QVERIFY(!validateChanges(26, {{"Exposure/mode", "lowNoise"}}, &err));
        QVERIFY(validateChanges(26, {{"Exposure/shutterLevel", "1/10000"}}, &err));
        QVERIFY(!validateChanges(26, {{"Exposure/shutterLevel", "1/7"}}, &err));
        QVERIFY(validateChanges(26, {{"Gainctl/curMin", 1}, {"Gainctl/curMax", 62}}, &err));
        QVERIFY(validateChanges(26, {{"Scene/mode", "manual"}, {"Redgain/cur", 200}}, &err));
        QVERIFY(!validateChanges(26, {{"Redgain/cur", 300}}, &err));
        QVERIFY(validateChanges(26, {{"BLC/enable", 1}, {"BLC/mode", "dynamicRange"}}, &err));
        QVERIFY(!validateChanges(26, {{"BLC/enable", 2}}, &err));
        QVERIFY(validateChanges(26, {{"nr3d/value", "off"}, {"nr3d/enable", 0}}, &err));
        QVERIFY(validateChanges(26, {{"hdrSwitch", 2}}, &err));
        QVERIFY(!validateChanges(26, {{"hdrSwitch", 3}}, &err));
        QVERIFY(validateChanges(26, {{"colorStyle/mode", "vivid"}, {"backlightCompensation/mode", "darkFirst"},
                                     {"faceExposureCfg/mode", "auto"}, {"brightSync", 1}, {"binning_mode", 0},
                                     {"antiShakeCfg/digitalEnable", 1}, {"hue", 128}}, &err));
        QVERIFY(!validateChanges(26, {{"colorStyle/mode", "loud"}}, &err));
    }

    void aiTargetSizeValidation()
    {
        QString err;
        QVERIFY(rl::bcsettings::validateChanges(342, {{"minTargetWidth", 0.25}}, &err));
        QVERIFY(rl::bcsettings::validateChanges(342, {{"maxTargetHeight", 0}}, &err));
        QVERIFY(!rl::bcsettings::validateChanges(342, {{"maxTargetWidth", 1.5}}, &err));
        QVERIFY(rl::bcsettings::validateChanges(342, {{"sensitivity", 60}}, &err));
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
        QVERIFY(rl::bcsettings::validateChanges(342, {{"stayTime", 8}}, &error));
        // IR lights, speaker, noise reduction, siren (issue #67).
        QVERIFY(rl::bcsettings::validateChanges(208, {{"state", QStringLiteral("auto")}}, &error));
        QVERIFY(rl::bcsettings::validateChanges(208, {{"state", QStringLiteral("close")}}, &error));
        QVERIFY(rl::bcsettings::validateChanges(208, {{"state", QStringLiteral("baby")}}, &error));
        QVERIFY(rl::bcsettings::validateChanges(208, {{"doorbellLightState", QStringLiteral("keepOn")}}, &error));
        QVERIFY(!rl::bcsettings::validateChanges(208, {{"doorbellLightState", QStringLiteral("auto")}}, &error));
        QVERIFY(!rl::bcsettings::validateChanges(208, {{"state", QStringLiteral("on")}}, &error));
        QVERIFY(rl::bcsettings::validateChanges(208, {{"lightState", QStringLiteral("open")}}, &error));
        QVERIFY(!rl::bcsettings::validateChanges(208, {{"lightState", QStringLiteral("auto")}}, &error));
        QVERIFY(rl::bcsettings::validateChanges(208, {{"IRLedBrightness", 100}}, &error));
        QVERIFY(!rl::bcsettings::validateChanges(208, {{"IRLedBrightness", 101}}, &error));
        QVERIFY(rl::bcsettings::validateChanges(264, {{"volume", 100}}, &error));
        QVERIFY(!rl::bcsettings::validateChanges(264, {{"volume", 101}}, &error));
        QVERIFY(rl::bcsettings::validateChanges(264, {{"talkVolume", 0}, {"volume", 0}}, &error));
        QVERIFY(!rl::bcsettings::validateChanges(264, {{"talkVolume", 101}}, &error));
        QVERIFY(rl::bcsettings::validateChanges(439, {{"enable", 1}, {"level", 4}}, &error));
        QVERIFY(!rl::bcsettings::validateChanges(439, {{"level", 0}}, &error));
        QVERIFY(rl::bcsettings::validateChanges(232, {{"enable", 0}}, &error));
        QVERIFY(!rl::bcsettings::validateChanges(232, {{"enable", 2}}, &error));
        for (quint32 get : {208u, 264u, 439u, 232u})
            QVERIFY(rl::bcsettings::schemaFor(get) != nullptr);
        QCOMPARE(rl::bcsettings::schemaFor(232)->setCommand, 231u);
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

    void baichuanSearchEncryptedFlags()
    {
        const auto parsed = rl::bcrecording::parseSearch(
            R"(<body><FileInfo><startTime>2026-08-28 10:00:00</startTime>
                <endTime>2026-08-28 10:15:00</endTime><name>a.mp4</name><encrypt>1</encrypt></FileInfo>
                <FileInfo><startTime>2026-08-28 11:00:00</startTime>
                <endTime>2026-08-28 11:15:00</endTime><name>b.mp4</name></FileInfo></body>)");
        QCOMPARE(parsed.segments.size(), 2);
        QVERIFY(parsed.segments[0].encrypted);
        QVERIFY(!parsed.segments[1].encrypted);
        const auto page = rl::bcrecording::parseAlarmPage(
            R"(<body><alarmVideoInfo><bFinished>1</bFinished><alarmVideoList>
               <alarmVideo><alarmType>md</alarmType><bEncrypted>1</bEncrypted>
                 <startTime><year>2026</year><month>11</month><day>17</day><hour>6</hour><minute>25</minute><second>21</second></startTime>
                 <endTime><year>2026</year><month>11</month><day>17</day><hour>6</hour><minute>25</minute><second>38</second></endTime></alarmVideo>
               </alarmVideoList></alarmVideoInfo></body>)");
        QCOMPARE(page.clips.size(), 1);
        QVERIFY(page.clips[0].encrypted);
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
        // The filter types.
        QCOMPARE(page.clips[1].kinds, (QStringList{QStringLiteral("md"), QStringLiteral("people"),
                                                   QStringLiteral("animal"), QStringLiteral("other"),
                                                   QStringLiteral("visitor")}));
        // Rowless words (pir, face) are "extra"; a visitor clip's
        // typeExtension 1 / 2 replaces its type.
        const auto more = rl::bcrecording::parseAlarmPage(
            R"(<body><alarmVideoInfo><bFinished>1</bFinished><alarmVideoList>
               <alarmVideo><alarmType>intrude, pir, face, nonmotorveh</alarmType>
                 <startTime><year>2026</year><month>11</month><day>17</day><hour>8</hour><minute>0</minute><second>0</second></startTime>
                 <endTime><year>2026</year><month>11</month><day>17</day><hour>8</hour><minute>0</minute><second>9</second></endTime></alarmVideo>
               <alarmVideo><alarmType>visitor</alarmType><typeExtension>2</typeExtension>
                 <startTime><year>2026</year><month>11</month><day>17</day><hour>9</hour><minute>0</minute><second>0</second></startTime>
                 <endTime><year>2026</year><month>11</month><day>17</day><hour>9</hour><minute>0</minute><second>9</second></endTime></alarmVideo>
               </alarmVideoList></alarmVideoInfo></body>)");
        QCOMPARE(more.clips.size(), 2);
        QCOMPARE(more.clips[0].kinds, (QStringList{QStringLiteral("intrusion"), QStringLiteral("extra"),
                                                   QStringLiteral("nonmotor")}));
        QCOMPARE(more.clips[1].kinds, QStringList{QStringLiteral("visitorAnswered")});
        QCOMPARE(rl::bcrecording::animalTypeBits(QStringLiteral("bear, female_deer,wolf")), 0x4 | 0x20 | 0x100);
        QCOMPARE(rl::bcrecording::animalTypeBits(QString()), 0);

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
        const QByteArray open = rl::bcrecording::alarmSearchOpenXml(6, "95270000ABCDEFGH", QDate(2026, 11, 17));
        QVERIFY(open.contains("<uid>95270000ABCDEFGH</uid>"));
        QVERIFY(open.contains("<channelId>6</channelId>"));
        QVERIFY(open.contains("<startTime>\n<year>2026</year>\n<month>11</month>\n<day>17</day>\n<hour>0</hour>"));
        QVERIFY(open.contains("<hour>23</hour>\n<minute>59</minute>\n<second>59</second>\n</endTime>"));
        // The comma list (package only there, "intrude"), then one <i> per
        // type (nonmotorveh/tamper/lmsg only there). The list ends "loss, ".
        QVERIFY(open.contains("<alarmType>md, pir, other, package, io, people, face, vehicle, dog_cat, visitor, "
                              "cry, sound, crossline, intrude, loitering, legacy, loss, </alarmType>"));
        QVERIFY(open.contains("<eventAlarmType>\n<i>md</i>\n<i>pir</i>\n"));
        QVERIFY(open.contains("<i>unlock</i>\n<i>nonmotorveh</i>\n<i>tamper</i>\n<i>lmsg</i>\n</eventAlarmType>"));
        QVERIFY(!open.contains("<i>package</i>"));
        QVERIFY(open.indexOf("</alarmType>") < open.indexOf("<eventAlarmType>"));
        QVERIFY(!open.contains("<destination>"));
        // The camera's SD card behind a hub: <destination> right after
        // <channelId>, as s2x writes it.
        const QByteArray sd = rl::bcrecording::alarmSearchOpenXml(6, "95270000ABCDEFGH", QDate(2026, 11, 17), 6);
        QVERIFY(sd.contains("<channelId>6</channelId>\n<destination>6</destination>\n<uid>"));
        QVERIFY(!rl::bcrecording::alarmSearchOpenXml(6, "", QDate(2026, 11, 17)).contains("<uid>"));
        // logicChnBitmap is 0, which is left out.
        QVERIFY(!open.contains("logicChnBitmap"));
        // 273/274 echo the 272 reply's handle and any <destination>.
        QCOMPARE(rl::bcrecording::alarmSearchFetchXml(6,
                     "<body><findAlarmVideo><channelId>6</channelId><destination>2</destination>"
                     "<fileHandle>5</fileHandle></findAlarmVideo></body>"),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<findAlarmVideo version=\"1.1\">\n"
                            "<channelId>6</channelId>\n<destination>2</destination>\n<fileHandle>5</fileHandle>\n"
                            "</findAlarmVideo>\n</body>\n"));
        QVERIFY(!rl::bcrecording::alarmSearchFetchXml(6, "<body><fileHandle>5</fileHandle></body>")
                     .contains("destination"));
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
        QCOMPARE(parsed.segments.first().animalTypes, 0);
        // <detectedAnimalTypes> names.
        const auto animals = rl::bcrecording::parseSearch(
            R"(<body><FileInfoList version="1.1"><FileInfo><startTime>2026-08-28 10:00:00</startTime><endTime>2026-08-28 10:15:00</endTime><recordType>md, dog_cat</recordType><detectedAnimalTypes>buck,fox</detectedAnimalTypes><name>01_20260828100000</name></FileInfo></FileInfoList></body>)");
        QCOMPARE(animals.segments.size(), 1);
        QCOMPARE(animals.segments.first().animalTypes, 0x2 | 0x10);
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

        // Frame fractions in "%e", top-left corner, a 0x0 box for
        // click-to-centre. Out-of-frame values clamp; speed to 1..64.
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

        // Pinpoint (cmd 724): only these are written.
        const QByteArray pin = BaichuanControl::coordinatePointXml(0.25, 1.4, 32);
        QVERIFY(pin.contains("<body>\n<coordinatePointList version=\"1.1\">\n<coordinatePoint>\n"
                             "<xpos>2.500000e-01</xpos>\n<ypos>1.000000e+00</ypos>\n"
                             "<speed>32</speed>\n</coordinatePoint>\n</coordinatePointList>\n</body>"));
        QVERIFY(!pin.contains("channelId") && !pin.contains("subChannel")); // in the extension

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
        // The record's picture name and focus area go back as read.
        rl::bcptz::FocusArea homeArea;
        homeArea.mode = 2;
        homeArea.x = 0.25;
        homeArea.width = 0.5;
        const QByteArray opts = rl::bcptz::guardXml(6, QStringLiteral("setGrd"), false, 120, false,
                                                    QStringLiteral("guard"), homeArea);
        QVERIFY(opts.contains("<channelId>6</channelId>"));
        QVERIFY(opts.contains("<benable>0</benable>"));
        QVERIFY(opts.contains("<command>setGrd</command>"));
        QVERIFY(opts.contains("<timeout>120</timeout>"));
        QVERIFY(opts.contains("<needSetPos>0</needSetPos>\n<imageName>guard</imageName>\n"
                              "<xpos>2.500000e-01</xpos>\n<ypos>0.000000e+00</ypos>\n"
                              "<height>0.000000e+00</height>\n<width>5.000000e-01</width>\n"
                              "<mode>area</mode>\n</PtzGuard>"));
        QVERIFY(rl::bcptz::guardXml(6, QStringLiteral("setGrd"), true, 60, false)
                    .contains("<benable>1</benable>"));
        QVERIFY(rl::bcptz::guardXml(6, QStringLiteral("setGrd"), true, 60, false)
                    .contains("<mode>global</mode>"));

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

    void nativeLightTypeFollowsTheSdk()
    {
        // lightType 2 floodlight, 1 spotlight; 0 -> ledCtrl bit 4 on a
        // binoType 2 device. Support is ledCtrl bit 1 alone.
        auto one = [](const char *xml, int bino = -1) {
            return BaichuanControl::parseLightAbilities(QByteArray(xml), bino).value(0);
        };
        auto a = one("<body><Support><item><chnID>0</chnID><ledCtrl>2</ledCtrl><lightType>1</lightType></item></Support></body>");
        QCOMPARE(a.support, api::LightSupport::Supported);
        QCOMPARE(a.type, api::LightType::Spotlight);
        a = one("<body><Support><item><chnID>0</chnID><ledCtrl>2</ledCtrl><lightType>2</lightType></item></Support></body>");
        QCOMPARE(a.type, api::LightType::Floodlight);
        a = one("<body><Support><item><chnID>0</chnID><ledCtrl>18</ledCtrl><lightType>0</lightType></item></Support></body>", 2);
        QCOMPARE(a.type, api::LightType::Floodlight);
        a = one("<body><Support><item><chnID>0</chnID><ledCtrl>18</ledCtrl><lightType>0</lightType></item></Support></body>", 0);
        QCOMPARE(a.type, api::LightType::Spotlight);
        a = one("<body><Support><item><chnID>0</chnID><ledCtrl>4</ledCtrl></item></Support></body>");
        QCOMPARE(a.support, api::LightSupport::Unsupported);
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
        // ledCtrl bit 1 advertises the controllable light; lightType 2 is a
        // floodlight, anything else (or none) a spotlight.
        const QByteArray xml = R"(<?xml version="1.0" encoding="UTF-8"?>
            <body><Support>
              <item><chnID>0</chnID><ledCtrl>6</ledCtrl><lightType>0</lightType></item>
              <item><chnID>1</chnID><ledCtrl>6</ledCtrl><lightType>2</lightType></item>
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
        QCOMPARE(lights.value(3).type, api::LightType::Spotlight);
    }

    void baichuanLightAbilitiesHandleNestedCapabilityRecords()
    {
        const QByteArray xml = R"(<?xml version="1.0" encoding="UTF-8"?>
            <body><Support>
              <item><chnID>4</chnID>
                <subItem><ledCtrl>6</ledCtrl></subItem>
                <subItem><lightType>2</lightType></subItem>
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
        QVERIFY(url.contains(QStringLiteral("type=0"))); // main = type 0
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
        // No cipher choice, so AES as before.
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
        // Duo 3 HD: declared 7680x2160, sent transposed as 2160x7680 -> shown
        // turned 270 clockwise, so the export must be too.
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
        putLE32(info, 32);
        putLE32(info, 1536);            // width
        putLE32(info, 432);             // height
        info.append(QByteArray(16, 0)); // rest of the 32-byte header

        const QByteArray nal = QByteArrayLiteral("\x00\x00\x00\x01\x65"); // 5 bytes
        QByteArray iframe;
        iframe.append("00dc");          // I-frame magic (channel 0)
        iframe.append("H264");
        putLE32(iframe, nal.size());
        putLE32(iframe, 0);
        putLE32(iframe, 12345);         // microseconds
        putLE32(iframe, 0);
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

        // An I-frame's 8-byte extra header starts with its POSIX time; a
        // P-frame's extra header is AI TLV data and carries no time.
        auto frame = [&](const char *magic, const QByteArray &extra) {
            QByteArray f;
            f.append(magic).append("H265");
            putLE32(f, nal.size());
            putLE32(f, extra.size());
            putLE32(f, 777);
            putLE32(f, 0);
            f.append(extra).append(nal).append(QByteArray(3, 0));
            return f;
        };
        QByteArray iExtra, pExtra;
        putLE32(iExtra, 1797746401);
        putLE32(iExtra, 0);
        putLE32(pExtra, 16799742); // TLV bytes that would read as a "time"
        frames.clear();
        mp.append(frame("00dc", iExtra) + frame("01dc", pExtra));
        QCOMPARE(frames.size(), 2);
        QCOMPARE(frames[0].time, quint32(1797746401));
        QVERIFY(!frames[1].keyFrame);
        QCOMPARE(frames[1].time, quint32(0));
    }

    // One TLV element: [tag u8][len u16 LE][value].
    static QByteArray tlv(int tag, const QByteArray &value)
    {
        QByteArray e;
        e.append(char(tag)).append(char(value.size() & 0xff)).append(char(value.size() >> 8));
        return e + value;
    }
    static QByteArray le16s(std::initializer_list<int> v)
    {
        QByteArray b;
        for (int x : v)
            b.append(char(x & 0xff)).append(char((x >> 8) & 0xff));
        return b;
    }
    // A box record: x1 y1 x2 y2 (u16) + the id's tail, padded to `len`.
    static QByteArray box(int x1, int y1, int x2, int y2, int len = 13)
    {
        QByteArray b = le16s({x1, y1, x2, y2});
        return b + QByteArray(len - b.size(), '\0');
    }

    void aiTlvBoxes()
    {
        // Outer 3: inner 1, inner 3, inner 2.
        const QByteArray l0 = tlv(3, le16s({1000, 500})) + tlv(4, box(100, 50, 300, 250));
        const QByteArray l1 = tlv(3, le16s({200, 100})) + tlv(4, box(10, 10, 20, 30))
                              + tlv(6, box(0, 0, 5, 5, 14)) + tlv(7, box(1, 2, 3, 4, 16))
                              + tlv(4, box(9, 9, 9, 9, 12)); // wrong length: dropped
        const QByteArray l2 = tlv(3, le16s({64, 64})) + tlv(4, box(1, 1, 2, 2));
        const QByteArray data = tlv(3, tlv(1, l0) + tlv(3, l1) + tlv(2, l2));
        rl::AiTlvParser p;
        rl::AiTlvParser::Frame f = p.parse(data);
        QVERIFY(f.any());
        QVERIFY(!f.rotated);
        QCOMPARE(int(f.lists[0].width), 1000);
        QCOMPARE(int(f.lists[0].height), 500);
        QCOMPARE(f.lists[0].boxes.size(), 1);
        QCOMPARE(int(f.lists[0].boxes[0].x), 100);
        QCOMPARE(int(f.lists[0].boxes[0].w), 200);
        QCOMPARE(int(f.lists[0].boxes[0].h), 200);
        QCOMPARE(f.lists[1].boxes.size(), 3);
        QCOMPARE(int(f.lists[1].boxes[0].h), 20);
        QCOMPARE(f.lists[2].boxes.size(), 1);
        QCOMPARE(int(f.lists[2].width), 64);

        // Tag 2 = the list as in the previous frame; the others start empty.
        f = p.parse(tlv(3, tlv(1, tlv(2, QByteArray()))));
        QCOMPARE(f.lists[0].boxes.size(), 1);
        QCOMPARE(int(f.lists[0].width), 1000);
        QVERIFY(f.lists[1].boxes.isEmpty());

        // A tag not in the table ends its level: the box after it is lost.
        f = p.parse(tlv(3, tlv(1, tlv(3, le16s({10, 10})) + tlv(9, QByteArray(2, 0))
                                      + tlv(4, box(1, 1, 2, 2)))));
        QVERIFY(f.lists[0].boxes.isEmpty());

        // At most 16 boxes a list.
        QByteArray many = tlv(3, le16s({100, 100}));
        for (int i = 0; i < 20; ++i)
            many += tlv(4, box(i, i, i + 1, i + 1));
        f = p.parse(tlv(3, tlv(1, many)));
        QCOMPARE(f.lists[0].boxes.size(), 16);
    }

    void aiTlvRotateAndLz4()
    {
        rl::AiTlvParser p;
        // 0xf9 0xf9 tag 1 = rotate byte; kept for later frames.
        const QByteArray l0 = tlv(3, le16s({1000, 500})) + tlv(4, box(100, 50, 300, 250));
        rl::AiTlvParser::Frame f = p.parse(tlv(0xf9, tlv(1, QByteArray(1, 1))) + tlv(3, tlv(1, l0)));
        QVERIFY(f.rotated);
        QCOMPARE(int(f.lists[0].width), 500);
        QCOMPARE(int(f.lists[0].height), 1000);
        // x' = H - (y + h) = 500 - (50 + 200), y' = x, w' = h, h' = w.
        QCOMPARE(int(f.lists[0].boxes[0].x), 250);
        QCOMPARE(int(f.lists[0].boxes[0].y), 100);
        // "Same as before" copies the frame before the turn, turned once.
        f = p.parse(tlv(3, tlv(1, tlv(2, QByteArray()))));
        QCOMPARE(int(f.lists[0].boxes[0].x), 250);

        // 255 / 2: "lz4" marker, then an LZ4 frame parsed from the top.
        const QByteArray inner = tlv(3, tlv(1, l0));
        QByteArray packed(int(LZ4F_compressFrameBound(inner.size(), nullptr)), '\0');
        const size_t n = LZ4F_compressFrame(packed.data(), packed.size(), inner.constData(),
                                            inner.size(), nullptr);
        QVERIFY(!LZ4F_isError(n));
        packed.truncate(int(n));
        rl::AiTlvParser q;
        f = q.parse(tlv(255, tlv(2, tlv(1, QByteArrayLiteral("lz4")) + tlv(2, packed))));
        QCOMPARE(f.lists[0].boxes.size(), 1);
        QCOMPARE(int(f.lists[0].boxes[0].x), 100);
    }

    void bcMediaParserTlv()
    {
        // I-frame: 8-byte time/size prefix, then the TLV; P-frame: all TLV.
        const QByteArray nal = QByteArrayLiteral("\x00\x00\x00\x01\x65");
        const QByteArray t = QByteArrayLiteral("\x03\x02\x00\xaa\xbb");
        QByteArray i("00dcH264");
        putLE32(i, nal.size());
        putLE32(i, 8 + t.size());
        putLE32(i, 1);
        putLE32(i, 0);
        i.append(QByteArray(8, '\x07')).append(t).append(nal).append(QByteArray(3, 0));
        QByteArray pf("01dcH264");
        putLE32(pf, nal.size());
        putLE32(pf, t.size());
        putLE32(pf, 2);
        putLE32(pf, 0);
        pf.append(t).append(nal).append(QByteArray(3, 0));
        rl::BcMediaParser mp;
        QList<rl::BcMediaParser::VideoFrame> frames;
        mp.onVideo = [&](const rl::BcMediaParser::VideoFrame &f) { frames.append(f); };
        mp.append(i + pf);
        QCOMPARE(frames.size(), 2);
        QCOMPARE(frames[0].tlv, t);
        QCOMPARE(frames[0].annexB, nal);
        QCOMPARE(frames[1].tlv, t);
        QCOMPARE(frames[1].annexB, nal);
    }

    void motionTrackComposer()
    {
        // The first frame is the background; later boxes that overlap a kept
        // one are skipped, the rest pasted in.
        auto frame = [](QRgb c) {
            QImage img(100, 50, QImage::Format_RGB32);
            img.fill(c);
            return img;
        };
        auto ai = [](std::initializer_list<std::array<int, 4>> boxes) {
            rl::AiTlvParser::Frame f;
            f.lists[0].width = 200; // boxes in a 200x100 space: halved
            f.lists[0].height = 100;
            for (const auto &b : boxes) {
                rl::AiTlvParser::Box x;
                x.x = quint16(b[0]); x.y = quint16(b[1]); x.w = quint16(b[2]); x.h = quint16(b[3]);
                f.lists[0].boxes.append(x);
            }
            return f;
        };
        rl::MotionTrackComposer c;
        c.feed(frame(qRgb(0, 0, 0)), rl::AiTlvParser::Frame(), 0); // no boxes: ignored
        QVERIFY(!c.hasPicture());
        c.feed(frame(qRgb(10, 10, 10)), ai({{0, 0, 20, 20}}), 0);
        QVERIFY(c.hasPicture());
        QCOMPARE(c.targets().size(), 1);
        QCOMPARE(c.targets()[0].w, 10);
        // Overlaps the first (x 5..15 vs 0..10): skipped.
        c.feed(frame(qRgb(200, 0, 0)), ai({{10, 0, 20, 20}}), 40);
        QCOMPARE(c.targets().size(), 1);
        // Touching edges is not overlap: x 10..20 is kept and pasted.
        c.feed(frame(qRgb(0, 200, 0)), ai({{20, 0, 20, 20}}), 80);
        QCOMPARE(c.targets().size(), 2);
        QCOMPARE(c.targets()[1].ms, qint64(80));
        const QImage pic = c.picture(false, 0);
        QCOMPARE(pic.pixel(12, 5), qRgb(0, 200, 0));
        QCOMPARE(pic.pixel(50, 40), qRgb(10, 10, 10));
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
        int otherAudio = 0;
        mp.onOtherAudio = [&] { ++otherAudio; };
        mp.onVideo = [&](const rl::BcMediaParser::VideoFrame &) { ++video; };

        // AAC is delivered byte-exact (even split mid-frame); ADPCM is skipped
        // without losing sync with the video frame after it.
        const QByteArray stream = audioFrame("05wb", adts) + audioFrame("01wb", adpcm) + pframe;
        mp.append(stream.left(11));
        QCOMPARE(audio.size(), 0);
        mp.append(stream.mid(11));
        QCOMPARE(audio.size(), 1);
        QCOMPARE(audio[0], adts);
        QCOMPARE(otherAudio, 1);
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
            "<item>\n<chnID>2</chnID>\n<ptzType>0</ptzType>\n<channelType>Doorbell</channelType>\n</item>\n"
            "</Support>\n</body>\n";
        const auto items = rl::bcptz::parseAbilityItems(xml);
        QCOMPARE(items.size(), 3);
        QCOMPARE(items.value(0).value(QStringLiteral("ptzType")), 3); // not the sub-item's 1
        QCOMPARE(items.value(2).value(QStringLiteral("@channelType"), -1), 4);
        QVERIFY(!items.value(0).contains(QStringLiteral("@channelType")));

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

    // Horizontal tracking range gate: <aitype> bit 13 per lens record, with
    // the X16's probed values (NVR ch 6: lens 0 122807 = 0x1DFB7 without bit
    // 13).
    void ptzPresetAndPatrolXml()
    {
        // Save: setPos, name, picture name, zeroed area as "%e", mode global.
        const QByteArray mark = rl::bcptz::presetMarkXml(6, 3, QStringLiteral("Gate & drive"),
                                                         QStringLiteral("preset_3"), false);
        QVERIFY(mark.contains("<PtzPreset version=\"1.1\">"));
        QVERIFY(mark.contains("<id>3</id>\n<command>setPos</command>\n<name>Gate &amp; drive</name>\n"
                              "<imageName>preset_3</imageName>\n<xpos>0.000000e+00</xpos>"));
        QVERIFY(mark.contains("<mode>global</mode>"));
        // Rename: no command.
        const QByteArray rename = rl::bcptz::presetMarkXml(6, 3, QStringLiteral("x"), {}, true);
        QVERIFY(!rename.contains("<command>"));
        QVERIFY(!rename.contains("<imageName>"));
        // Delete: delPos, no name.
        const QByteArray del = rl::bcptz::presetDeleteXml(6, 3);
        QVERIFY(del.contains("<command>delPos</command>"));
        QVERIFY(!del.contains("<name>"));
        const QByteArray start = rl::bcptz::patrolControlXml(6, true, 0);
        QVERIFY(start.contains("<channelId>6</channelId>\n<speed>3</speed>\n<command>startPatrol</command>\n"
                               "<patrolId>0</patrolId>"));
        QVERIFY(rl::bcptz::patrolControlXml(6, false, 0).contains("<command>stopPatrol</command>"));
        // Preset list keeps the picture name.
        const QVariantMap ps = rl::bcptz::presetsState(
            "<body><PtzPreset><channelId>6</channelId><presetList><preset><id>0</id><name>0</name>"
            "<imageName>preset_00</imageName></preset></presetList></PtzPreset></body>");
        QCOMPARE(ps.value("PtzPreset").toList().first().toMap().value("imageName").toString(),
                 QStringLiteral("preset_00"));
        // Focus area: read from the preset record, written back with no command.
        const QVariantMap fp = rl::bcptz::presetsState(
            "<body><PtzPreset><presetList><preset><id>2</id><name>Door</name><imageName>preset_2</imageName>"
            "<xpos>1.000000e-01</xpos><ypos>2.000000e-01</ypos><height>3.000000e-01</height>"
            "<width>4.000000e-01</width><mode>area</mode></preset><preset><id>5</id>"
            "<mode>center</mode></preset><preset><id>6</id><mode>odd</mode></preset></presetList>"
            "</PtzPreset></body>");
        const QVariantList fl = fp.value("PtzPreset").toList();
        const rl::bcptz::FocusArea fa = rl::bcptz::focusAreaFrom(fl.at(0).toMap());
        QCOMPARE(fa.mode, 2);
        QCOMPARE(fa.x, 0.1);
        QCOMPARE(fa.y, 0.2);
        QCOMPARE(fa.height, 0.3);
        QCOMPARE(fa.width, 0.4);
        QCOMPARE(rl::bcptz::focusAreaFrom(fl.at(1).toMap()).mode, 1);
        QCOMPARE(rl::bcptz::focusAreaFrom(fl.at(2).toMap()).mode, 0);
        rl::bcptz::FocusArea center;
        center.mode = 1;
        const QByteArray focus = rl::bcptz::presetFocusXml(6, 2, QStringLiteral("Door"),
                                                           QStringLiteral("preset_2"), fa);
        QVERIFY(!focus.contains("<command>"));
        QVERIFY(focus.contains("<id>2</id>\n<name>Door</name>\n<imageName>preset_2</imageName>\n"
                               "<xpos>1.000000e-01</xpos>\n<ypos>2.000000e-01</ypos>\n"
                               "<height>3.000000e-01</height>\n<width>4.000000e-01</width>\n"
                               "<mode>area</mode>\n</preset>"));
        QVERIFY(rl::bcptz::presetFocusXml(6, 2, QStringLiteral("Door"), {}, center)
                    .contains("<mode>center</mode>"));
    }

    void ptzCruiseRoundTrip()
    {
        // The X16's cmd-64 reply (shortened tables).
        const QByteArray table(168, '1');
        QByteArray keyPos;
        for (int i = 0; i < 3; ++i)
            keyPos += "<keyPos><keyPosId>" + QByteArray::number(i) + "</keyPosId><presetId>"
                      + QByteArray::number(i)
                      + "</presetId><speed>32</speed><dwellTime>1</dwellTime><trackEnable>1</trackEnable>"
                        "<trackTime>60</trackTime></keyPos>";
        const QByteArray reply = "<body><PtzCruise><channelId>6</channelId><separateCfg><cruise>1</cruise>"
                                 "</separateCfg><defSchedule>" + table + "</defSchedule><cruiseList><cruise>"
                                 "<patrolId>0</patrolId><enable>1</enable><starting>0</starting>"
                                 "<cruising>0</cruising><name>1</name><keyPosList>" + keyPos +
                                 "</keyPosList><valueTable>" + table + "</valueTable></cruise></cruiseList>"
                                 "</PtzCruise></body>";
        rl::bcptz::Cruise c = rl::bcptz::parseCruise(reply);
        QVERIFY(c.ok);
        QVERIFY(c.present);
        QVERIFY(c.enable);
        QCOMPARE(c.name, QStringLiteral("1"));
        QCOMPARE(c.valueTable.size(), 168);
        QCOMPARE(c.trackEnable, 1);
        QCOMPARE(c.stops[2].presetId, 2);
        QCOMPARE(c.stops[2].dwellTime, 1);
        QCOMPARE(c.stops[2].trackTime, 60);
        QCOMPARE(c.stops[3].presetId, -1);
        const QVariantList patrols = rl::bcptz::cruiseState(c).value("PtzPatrol").toList();
        QCOMPARE(patrols.size(), 1);
        QCOMPARE(patrols.first().toMap().value("preset").toList().size(), 3);

        QVERIFY(rl::bcptz::cruiseAddPreset(c, 5));
        QCOMPARE(c.stops[3].presetId, 5);
        QCOMPARE(c.stops[3].dwellTime, 10);
        QCOMPARE(c.stops[3].speed, 32);
        QVERIFY(!rl::bcptz::cruiseAddPreset(c, 5));
        QVERIFY(rl::bcptz::cruiseKeepPresets(c, [](int id) { return id != 1; }));
        QCOMPARE(c.stops[1].presetId, 2);
        QCOMPARE(c.stops[2].presetId, 5);
        QCOMPARE(c.stops[3].presetId, -1);

        const QByteArray out = rl::bcptz::buildCruise(6, c);
        QVERIFY(out.contains("<PtzCruise version=\"1.1\">\n<channelId>6</channelId>\n<intervalTime>0</intervalTime>"));
        QVERIFY(out.contains("<patrolId>0</patrolId>\n<enable>1</enable>\n<name>1</name>\n<valueTable>"));
        QVERIFY(out.contains("<keyPos>\n<keyPosId>2</keyPosId>\n<presetId>5</presetId>\n<speed>32</speed>\n"
                             "<dwellTime>10</dwellTime>\n<trackTime>0</trackTime>\n<trackEnable>1</trackEnable>"));
        QVERIFY(out.contains("<keyPos>\n<keyPosId>31</keyPosId>\n<presetId>-1</presetId>\n</keyPos>"));
        QCOMPARE(out.count("<keyPos>"), 32);
        // Parsing what we wrote gives the same patrol.
        const rl::bcptz::Cruise back = rl::bcptz::parseCruise(out);
        QCOMPARE(back.stops[2].presetId, 5);
        QCOMPARE(back.stops[4].presetId, -1);
    }

    void ptzCruiseSetStops()
    {
        const QByteArray def(168, '1');
        rl::bcptz::Cruise c = rl::bcptz::parseCruise(
            "<body><PtzCruise><channelId>6</channelId><defSchedule>" + def
            + "</defSchedule><cruiseList><cruise><patrolId>0</patrolId><enable>0</enable>"
              "<keyPosList><keyPos><keyPosId>0</keyPosId><presetId>-1</presetId></keyPos></keyPosList>"
              "</cruise></cruiseList></PtzCruise></body>");
        QCOMPARE(c.defSchedule.size(), 168);
        QCOMPARE(c.trackEnable, 0);
        rl::bcptz::cruiseSetStops(c, {{4, 48, 5, 0}, {1, 16, 300, 0}});
        QVERIFY(c.enable);
        QCOMPARE(c.trackEnable, 1);            // first stops: main track on
        QCOMPARE(c.valueTable, c.defSchedule); // and the default schedule
        QCOMPARE(c.stops[0].presetId, 4);
        QCOMPARE(c.stops[0].speed, 48);
        QCOMPARE(c.stops[1].dwellTime, 300);
        QCOMPARE(c.stops[2].presetId, -1);
        c.trackEnable = 0;
        rl::bcptz::cruiseSetStops(c, {{1, 16, 300, 0}});
        QCOMPARE(c.trackEnable, 0); // only when the route was empty
        QCOMPARE(c.stops[0].presetId, 1);
        QCOMPARE(c.stops[1].presetId, -1);
    }

    void ptzCoordinateReport()
    {
        // As an RLN8-410 pushed it for the X16 (NVR ch 6) right after login, 12-11.
        const QByteArray push =
            "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<coordinatePointList version=\"1.1\">\n"
            "<coordinatePoint>\n<channel>6</channel>\n<subChannel>0</subChannel>\n<xpos>0.38100001</xpos>\n"
            "<ypos>0.063000001</ypos>\n<type>normal</type>\n</coordinatePoint>\n</coordinatePointList>\n</body>\n";
        const auto pts = rl::bcptz::parseCoordinatePoints(push);
        QCOMPARE(pts.size(), 1);
        QCOMPARE(pts[0].channel, 6);
        QCOMPARE(pts[0].subChannel, 0);
        QVERIFY(qAbs(pts[0].x - 0.381) < 1e-6);
        QVERIFY(qAbs(pts[0].y - 0.063) < 1e-6);
        QCOMPARE(pts[0].type, 0);
        const QByteArray two =
            "<body><coordinatePointList><coordinatePoint><channelId>2</channelId><subChannel>1</subChannel>"
            "<xpos>5.000000e-01</xpos><ypos>2.500000e-01</ypos><type>pinpoint</type></coordinatePoint>"
            "<coordinatePoint><channelId>3</channelId><xpos>0.1</xpos><ypos>0.2</ypos></coordinatePoint>"
            "</coordinatePointList></body>";
        const auto p2 = rl::bcptz::parseCoordinatePoints(two);
        QCOMPARE(p2.size(), 2);
        QCOMPARE(p2[0].type, 1);
        QCOMPARE(p2[0].subChannel, 1);
        QCOMPARE(p2[1].channel, 3);
        QVERIFY(qAbs(p2[0].x - 0.5) < 1e-9);
        QVERIFY(rl::bcptz::parseCoordinatePoints("<body/>").isEmpty());
    }

    void ptzFocusSettings()
    {
        using namespace rl::bcptz;
        // Gates: <autoFocus> == 1; <ptzControl> bit 14 of lens 0 (else the
        // channel's) for Default Focus Mode; the channel's bit 10 for Night
        // Mode Focus enhancement.
        auto f = focusAbilities({ { "autoFocus", 1 }, { "ptzControl", 1 << 10 } });
        QVERIFY(f.autoFocus && !f.defaultMode && f.algorithm);
        f = focusAbilities({ { "autoFocus", 2 }, { "ptzControl", 1 << 14 } });
        QVERIFY(!f.autoFocus && f.defaultMode && !f.algorithm);
        f = focusAbilities({ { "ptzControl", 1 << 14 }, { "@subItems", 2 }, { "@sub0.ptzControl", 0 } });
        QVERIFY(!f.defaultMode);
        rl::api::ChannelCaps caps;
        caps.autoFocus = true; // HTTP said so; the native gate doesn't clear it
        applyFocusAbilities({ { "ptzControl", (1 << 14) | (1 << 10) } }, caps);
        QVERIFY(caps.autoFocus && caps.focusDefaultMode && caps.focusAlgorithm);
        // cmd 707 reply / 708 body.
        AfMode m = parseAfMode(
            "<body><afMode><mode>Center</mode><centerRatio>0.25</centerRatio><manualHightRatio>0.5</manualHightRatio>"
            "<manualWidthRatio>0.75</manualWidthRatio><range><min>0.1</min><max>0.9</max></range></afMode></body>");
        QVERIFY(m.ok);
        QCOMPARE(m.mode, 1);
        QCOMPARE(m.centerRatio, 0.25);
        QCOMPARE(m.manualHeightRatio, 0.5);
        QCOMPARE(m.manualWidthRatio, 0.75);
        QCOMPARE(m.rangeMin, 0.1);
        QCOMPARE(m.rangeMax, 0.9);
        QVERIFY(!parseAfMode("<body/>").ok);
        QCOMPARE(parseAfMode("<body><afMode><mode>global</mode></afMode></body>").mode, 0);
        m.mode = 0;
        const QByteArray w = afModeXml(m);
        QVERIFY(w.contains("<afMode version=\"1.1\">"));
        QVERIFY(w.contains("<mode>global</mode>"));
        QVERIFY(w.contains("<centerRatio>2.500000e-01</centerRatio>"));
        QVERIFY(w.contains("<manualHightRatio>5.000000e-01</manualHightRatio>"));
        QVERIFY(w.contains("<manualWidthRatio>7.500000e-01</manualWidthRatio>"));
        QVERIFY(!w.contains("channelId"));
        // cmd 224 / 225.
        QCOMPARE(parseAutoFocusEnabled("<body><AutoFocus><channelId>0</channelId><disable>0</disable></AutoFocus></body>"),
                 std::optional<bool>(true));
        QCOMPARE(parseAutoFocusEnabled("<body><AutoFocus><disable>1</disable></AutoFocus></body>"),
                 std::optional<bool>(false));
        QVERIFY(!parseAutoFocusEnabled("<body/>").has_value());
        const QByteArray af = autoFocusXml(3, false);
        QVERIFY(af.contains("<AutoFocus version=\"1.1\">"));
        QVERIFY(af.contains("<channelId>3</channelId>"));
        QVERIFY(af.contains("<disable>1</disable>"));
        // cmd 453 / 454.
        QCOMPARE(parseAfAlgorithm("<body><afAlgorithm><channelId>0</channelId><algorithm>1</algorithm></afAlgorithm></body>"),
                 std::optional<int>(1));
        QVERIFY(!parseAfAlgorithm("<body/>").has_value());
        const QByteArray al = afAlgorithmXml(2, 0);
        QVERIFY(al.contains("<afAlgorithm version=\"1.1\">"));
        QVERIFY(al.contains("<channelId>2</channelId>"));
        QVERIFY(al.contains("<algorithm>0</algorithm>"));
        // cmd 709: tap-to-focus; gate <ptzControl> bit 14 (channel / lens),
        // 3D location bit 8 (the lens's or the channel's).
        applyFocusAbilities({ { "ptzControl", 1 << 14 } }, caps);
        QVERIFY(caps.ptzManualFocus);
        applyFocusAbilities({ { "ptzControl", 1 << 10 } }, caps);
        QVERIFY(!caps.ptzManualFocus);
        const auto lenses = lensPtzAbilities({ { "ptzControl", 1 << 8 },
                                               { "@subItems", 2 },
                                               { "@sub0.ptzType", 0 },
                                               { "@sub0.ptzControl", 1 << 15 },
                                               { "@sub1.ptzType", 2 },
                                               { "@sub1.ptzControl", 1 << 14 } },
                                             {});
        QCOMPARE(lenses.size(), 2);
        QVERIFY(!lenses.at(0).manualFocus && lenses.at(1).manualFocus);
        QVERIFY(lenses.at(0).location3D && lenses.at(1).location3D); // channel bit 8
        const QByteArray mf = manualFocusXml(0.25, 0.75);
        QVERIFY(mf.contains("<manualFocus version=\"1.1\">"));
        QVERIFY(mf.contains("<xpos>2.500000e-01</xpos>"));
        QVERIFY(mf.contains("<ypos>7.500000e-01</ypos>"));
        QVERIFY(mf.contains("<height>0.000000e+00</height>"));
        QVERIFY(mf.contains("<width>0.000000e+00</width>"));
        QVERIFY(mf.indexOf("<xpos>") < mf.indexOf("<ypos>") && mf.indexOf("<ypos>") < mf.indexOf("<height>")
                && mf.indexOf("<height>") < mf.indexOf("<width>"));
    }

    void ptzZoomMultiple()
    {
        using namespace rl::bcptz;
        // Gate: <ptzControl> bit 19, the channel's or each lens's.
        rl::api::ChannelCaps caps;
        applyFocusAbilities({ { "ptzControl", 1 << 19 } }, caps);
        QVERIFY(caps.ptzZoomMultiple);
        applyFocusAbilities({ { "ptzControl", 1 << 18 } }, caps);
        QVERIFY(!caps.ptzZoomMultiple);
        const auto lenses = lensPtzAbilities({ { "@subItems", 2 },
                                               { "@sub0.ptzType", 0 },
                                               { "@sub0.ptzControl", 0 },
                                               { "@sub1.ptzType", 2 },
                                               { "@sub1.ptzControl", 1 << 19 } },
                                             {});
        QCOMPARE(lenses.size(), 2);
        QVERIFY(!lenses.at(0).zoomMultiple && lenses.at(1).zoomMultiple);
        // cmd 812 reply.
        const ZoomMultipleInfo info = parseZoomMultipleInfo(
            "<body><zoomInfo><currentZoomMultiple>2.0</currentZoomMultiple><maxZoomMultiple>6</maxZoomMultiple>"
            "<zoomMultiples><multiple>1</multiple><multiple>1.2</multiple><multiple>1.5</multiple>"
            "<multiple>2.3</multiple><multiple>6</multiple><multiple>5.5</multiple><multiple>4</multiple>"
            "<multiple>0</multiple><multiple>1.2</multiple></zoomMultiples></zoomInfo></body>");
        QVERIFY(info.ok);
        QCOMPARE(info.current, 2.0);
        QCOMPARE(info.max, 6.0);
        QCOMPARE(info.multiples.size(), 9);
        QVERIFY(!parseZoomMultipleInfo("<body/>").ok);
        // 1.5 and 5.5 are not allowed, 0 not > 0.
        const QVector<double> av = availableZoomMultiples(info.multiples);
        QCOMPARE(av.size(), 5);
        QVERIFY(qAbs(av.at(0) - 1.0) < 1e-4 && qAbs(av.at(1) - 1.2) < 1e-4 && qAbs(av.at(2) - 2.3) < 1e-4
                && qAbs(av.at(3) - 4.0) < 1e-4 && qAbs(av.at(4) - 6.0) < 1e-4);
        // First, nearest the midpoint (3.5 -> 4), last.
        const QVector<double> q = quickZoomValues(av);
        QCOMPARE(q.size(), 3);
        QVERIFY(qAbs(q.at(1) - 4.0) < 1e-4);
        QVERIFY(quickZoomValues({}).isEmpty());
        // Ties go to the smaller value: 1, 2, 3, 4 -> midpoint 2.5 -> 2.
        QCOMPARE(quickZoomValues({ 1, 2, 3, 4 }).at(1), 2.0);
        QCOMPARE(validZoomMultiple(0, av), av.first());
        QCOMPARE(validZoomMultiple(0, {}), 1.0);
        QCOMPARE(validZoomMultiple(2.5, av), 2.5);
        QCOMPARE(formatZoomMultiple(2.0), QStringLiteral("2"));
        QCOMPARE(formatZoomMultiple(double(1.2f)), QStringLiteral("1.2"));
        QCOMPARE(formatZoomMultiple(1.25), QStringLiteral("1.25"));
        QVERIFY(zoomRulerShowsLabel(3, 30) && !zoomRulerShowsLabel(6, 30) && zoomRulerShowsLabel(15, 30)
                && !zoomRulerShowsLabel(1.2, 30) && zoomRulerShowsLabel(6, 6) && !zoomRulerShowsLabel(5, 30));
        // cmd 813 body.
        const QByteArray w = zoomMultipleXml(1.2);
        QVERIFY(w.contains("<zoomInfo version=\"1.1\">"));
        QVERIFY(w.contains("<zoomMultiple>1.200000e+00</zoomMultiple>"));
        QVERIFY(!w.contains("channelId"));
    }

    void ptzCalibration()
    {
        using namespace rl::bcptz;
        // Gates: <ptzControl> bit 3 self test, bit 20 pinpoint calibration
        // (lens records inherit the item's), <ptAdjust> bit 0 auto calibration
        // from the host record on a standalone camera, else the channel's.
        const QHash<QString, int> item{ { "ptzControl", 0x8 },
                                        { "ptAdjust", 1 },
                                        { "@subItems", 2 },
                                        { "@sub1.ptzControl", 0x100000 } };
        const QHash<QString, int> host{ { "ptAdjust", 0 } };
        const auto nvr = calibrationAbilities(item, host, false);
        QVERIFY(nvr.selfTest);
        QVERIFY(!nvr.posCalibration);
        QVERIFY(nvr.autoCalibration);
        QCOMPARE(nvr.lensSelfTest, (QVector<bool>{ true, false }));
        QCOMPARE(nvr.lensPosCalibration, (QVector<bool>{ false, true }));
        QVERIFY(!calibrationAbilities(item, host, true).autoCalibration);
        QVERIFY(calibrationAbilities({ { "ptzControl", 0 } }, { { "ptAdjust", 3 } }, true).autoCalibration);
        rl::api::ChannelCaps caps;
        caps.lensPtz.resize(2);
        applyCalibrationAbilities(item, host, false, caps);
        QVERIFY(caps.ptzPosCalibration); // from lens 1
        QVERIFY(caps.lensPtz[0].selfTest && !caps.lensPtz[1].selfTest);
        QVERIFY(caps.lensPtz[1].posCalibration);
        // cmd 842 body.
        const QByteArray start = autoCalibControlXml(true);
        QVERIFY(start.contains("<PtAutoCalibCtrl version=\"1.1\">"));
        QVERIFY(start.contains("<action>start</action>"));
        QVERIFY(autoCalibControlXml(false).contains("<action>stop</action>"));
        // cmd 844 reply.
        QCOMPARE(parseAutoCalibProcessing("<body><PtAutoCalibStatus><status>processing</status></PtAutoCalibStatus></body>"),
                 std::optional<bool>(true));
        QCOMPARE(parseAutoCalibProcessing("<body><PtAutoCalibStatus><status>idle</status></PtAutoCalibStatus></body>"),
                 std::optional<bool>(false));
        QVERIFY(!parseAutoCalibProcessing("<body/>").has_value());
        // cmd 843 push.
        auto p = parseAutoCalibProgress(
            "<body><PtAutoCalibProgress><totalPointNum>8</totalPointNum><calibratedPointNum>3</calibratedPointNum>"
            "</PtAutoCalibProgress></body>");
        QCOMPARE(p.percent(), 37);
        QVERIFY(p.result.isEmpty());
        p = parseAutoCalibProgress("<body><x><totalPointNum>8</totalPointNum><calibratedPointNum>9</calibratedPointNum>"
                                   "<result>fail</result><failReason>sceneBad</failReason></x></body>");
        QCOMPARE(p.percent(), 100);
        QCOMPARE(p.result, QStringLiteral("fail"));
        QCOMPARE(p.failReason, QStringLiteral("sceneBad"));
        QCOMPARE(parseAutoCalibProgress("<body><x><totalPointNum>0</totalPointNum></x></body>").percent(), -1);
        // cmd 340 and 834 replies.
        QCOMPARE(parseSelfTestState("<body><PtSelfTestCfg><channelId>0</channelId><testStat>1</testStat></PtSelfTestCfg></body>"), 1);
        QCOMPARE(parseSelfTestState("<body/>"), -1);
        const auto pc = parsePosCalibration(
            "<body><PtPosCalibration><calibrated>0</calibrated><needRecalib>1</needRecalib></PtPosCalibration></body>");
        QCOMPARE(pc.calibrated, 0);
        QCOMPARE(pc.needRecalib, 1);
    }

    void ptzTaskStatusPush()
    {
        using namespace rl::bcptz;
        QCOMPARE(ptzTaskFromWord("none"), int(TaskNone));
        QCOMPARE(ptzTaskFromWord("smartTracking"), int(TaskSmartTracking));
        QCOMPARE(ptzTaskFromWord("CRUISEPOINTPATROL"), int(TaskCruisePointPatrol));
        QCOMPARE(ptzTaskFromWord("locked"), int(TaskLocked));
        QCOMPARE(ptzTaskFromWord("bogus"), -1);
        // An NVR: channel items, one with per-lens sub items.
        const QByteArray nvr =
            "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><PtzTaskStatusReport version=\"1.1\">"
            "<statusList><status><channelId>6</channelId><deviceTaskStatus>cruisePointPatrol</deviceTaskStatus>"
            "<subStatusList><status><subChannel>1</subChannel><deviceTaskStatus>smartTracking</deviceTaskStatus>"
            "</status></subStatusList></status>"
            "<status><channelId>2</channelId></status>"
            "<status><channelId>3</channelId><taskStatus>guarding</taskStatus></status>"
            "</statusList></PtzTaskStatusReport></body>";
        const auto r = parsePtzTaskReport(nvr);
        QCOMPARE(r.deviceStatus, 0);
        QCOMPARE(r.items.size(), 3); // channel 2 sets neither status: not kept
        QCOMPARE(r.items[0].channel, 6);
        QCOMPARE(r.items[0].subChannel, -1);
        QCOMPARE(r.items[0].deviceStatus, int(TaskCruisePointPatrol));
        QCOMPARE(r.items[1].channel, 6);
        QCOMPARE(r.items[1].subChannel, 1);
        QCOMPARE(r.items[1].deviceStatus, int(TaskSmartTracking));
        QCOMPARE(r.items[2].channel, 3);
        QCOMPARE(r.items[2].deviceStatus, 0);
        QCOMPARE(r.items[2].taskStatus, int(TaskGuarding));
        // A standalone camera: the report's own status.
        const auto ipc = parsePtzTaskReport(
            "<body><PtzTaskStatusReport><deviceTaskStatus>autoPatrol</deviceTaskStatus></PtzTaskStatusReport></body>");
        QCOMPARE(ipc.deviceStatus, int(TaskAutoPatrol));
        QVERIFY(ipc.items.isEmpty());
        // One-key cruise: <ptzPatrol> bit 4 on the channel or a lens.
        rl::api::ChannelCaps caps;
        applyPtzAbilities({ { "ptzType", 2 }, { "ptzPatrol", 0x11 } }, caps, { 2, true });
        QVERIFY(caps.ptzOneKeyCruise);
        QVERIFY(caps.hostIsIpc);
        rl::api::ChannelCaps caps2;
        applyPtzAbilities({ { "ptzType", 8 }, { "ptzPatrol", 1 }, { "@sub1.ptzType", 2 }, { "@sub1.ptzPatrol", 0x10 } },
                          caps2);
        QVERIFY(caps2.ptzOneKeyCruise);
        rl::api::ChannelCaps caps3;
        applyPtzAbilities({ { "ptzType", 2 }, { "ptzPatrol", 9 } }, caps3);
        QVERIFY(!caps3.ptzOneKeyCruise);
    }

    void ptzCruiseManyRoutes()
    {
        const QByteArray reply =
            "<body><PtzCruise><channelId>6</channelId><maxKeyPosCount>8</maxKeyPosCount><cruiseList>"
            "<cruise><patrolId>0</patrolId><enable>1</enable><keyPosList><keyPos><keyPosId>0</keyPosId>"
            "<presetId>2</presetId><speed>32</speed><dwellTime>1</dwellTime></keyPos></keyPosList></cruise>"
            "<cruise><patrolId>1</patrolId><enable>0</enable><cruising>1</cruising><keyPosList><keyPos>"
            "<keyPosId>0</keyPosId><presetId>5</presetId><speed>64</speed><dwellTime>9</dwellTime></keyPos>"
            "</keyPosList></cruise></cruiseList></PtzCruise></body>";
        const auto all = rl::bcptz::parseCruises(reply);
        QCOMPARE(all.size(), 2);
        QCOMPARE(all[1].patrolId, 1);
        QCOMPARE(all[1].stops[0].presetId, 5);
        QCOMPARE(all[1].maxKeyPosCount, 8);
        QVERIFY(all[1].cruising);
        QCOMPARE(rl::bcptz::parseCruise(reply).stops[0].presetId, 2);
        const QVariantList st = rl::bcptz::cruiseState(all, rl::bcptz::parseCruise(reply)).value("PtzPatrol").toList();
        QCOMPARE(st.size(), 2);
        QCOMPARE(st[1].toMap().value("maxStops").toInt(), 8);
        // No route listed: nothing to show, but still a cruise reply.
        const QByteArray none = "<body><PtzCruise><channelId>6</channelId></PtzCruise></body>";
        QVERIFY(rl::bcptz::parseCruises(none).isEmpty());
        QVERIFY(rl::bcptz::parseCruise(none).ok);
    }

    void ptzCruiseSettingsState()
    {
        const QByteArray table(168, '1');
        const QByteArray reply = "<body><PtzCruise><channelId>6</channelId><intervalTime>600</intervalTime>"
                                 "<timeList><time>0</time><time>600</time><time>1800</time></timeList>"
                                 "<cruiseList><cruise><patrolId>0</patrolId><enable>1</enable><keyPosList>"
                                 "<keyPos><keyPosId>0</keyPosId><presetId>1</presetId><trackEnable>1</trackEnable>"
                                 "</keyPos></keyPosList><valueTable>" + table + "</valueTable></cruise>"
                                 "</cruiseList></PtzCruise></body>";
        const QVariantMap st = rl::bcptz::cruiseState(rl::bcptz::parseCruises(reply), rl::bcptz::parseCruise(reply));
        QCOMPARE(st.value("intervalTime").toInt(), 600);
        QCOMPARE(st.value("intervals").toList().size(), 3);
        QCOMPARE(st.value("intervals").toList().at(2).toInt(), 1800);
        const QVariantMap r = st.value("PtzPatrol").toList().first().toMap();
        QVERIFY(r.value("trackEnable").toBool());
        QVERIFY(r.value("hasSchedule").toBool());
        QCOMPARE(r.value("valueTable").toString().size(), 168);
        // No route listed: the header still gives the interval choices.
        const QByteArray none = "<body><PtzCruise><intervalTime>0</intervalTime><timeList><time>0</time>"
                                "<time>60</time></timeList></PtzCruise></body>";
        QCOMPARE(rl::bcptz::parseCruise(none).intervals.size(), 2);
    }

    void ptzPatrolSettingsGate()
    {
        QHash<QString, int> item{{"ptzType", 8}, {"@subItems", 2}, {"@sub0.ptzType", 0},
                                 {"@sub1.ptzType", 2}, {"@sub1.ptzPatrol", 15}};
        QVERIFY(rl::bcptz::lensPtzAbilities(item)[1].patrolSettings);
        item["@sub1.ptzPatrol"] = 7; // bit 3 off
        QVERIFY(!rl::bcptz::lensPtzAbilities(item)[1].patrolSettings);
    }

    void ptzPresetImageGate()
    {
        // X16: lens 1 ptzPreset 3 (bit 1 = pictures), channel thumbnail 1.
        QHash<QString, int> item{{"ptzType", 8}, {"thumbnail", 1}, {"@subItems", 2},
                                 {"@sub0.ptzType", 0}, {"@sub0.ptzPreset", 0}, {"@sub0.ptzPatrol", 0},
                                 {"@sub1.ptzType", 2}, {"@sub1.ptzPreset", 3}, {"@sub1.ptzPatrol", 15}};
        const auto lenses = rl::bcptz::lensPtzAbilities(item);
        QCOMPARE(lenses.size(), 2);
        QVERIFY(!lenses[0].presetImage);
        QVERIFY(lenses[1].presetImage);
        QVERIFY(lenses[1].patrol);
        item["thumbnail"] = 0;
        QVERIFY(!rl::bcptz::lensPtzAbilities(item)[1].presetImage);
        rl::api::ChannelCaps caps;
        item["thumbnail"] = 1;
        rl::bcptz::applyPtzAbilities(item, caps);
        QVERIFY(caps.ptzPatrol);
    }

    void trackLimitLensGate()
    {
        const QByteArray xml =
            "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<Support version=\"1.1\">\n"
            "<item>\n<chnID>6</chnID>\n<aitype>122807</aitype>\n"
            "<subItem>\n<chnID>0</chnID>\n<aitype>122807</aitype>\n</subItem>\n"
            "<subItem>\n<chnID>1</chnID>\n<aitype>130999</aitype>\n</subItem>\n</item>\n"
            "<item>\n<chnID>7</chnID>\n<aitype>8192</aitype>\n"
            "<subItem>\n<chnID>0</chnID>\n</subItem>\n<subItem>\n<chnID>1</chnID>\n</subItem>\n</item>\n"
            "<item>\n<chnID>0</chnID>\n<aitype>8192</aitype>\n</item>\n"
            "<item>\n<chnID>1</chnID>\n<aitype>106295</aitype>\n</item>\n"
            "</Support>\n</body>\n";
        const auto items = rl::bcptz::parseAbilityItems(xml);
        QCOMPARE(rl::bcptz::trackLimitLens(items.value(6)), 1);
        QCOMPARE(rl::bcptz::trackLimitLens(items.value(7)), 0); // lenses inherit the item's
        QCOMPARE(rl::bcptz::trackLimitLens(items.value(0)), -1); // a single-lens channel
        QCOMPARE(rl::bcptz::trackLimitLens(items.value(1)), -2);
        QCOMPARE(rl::bcptz::trackLimitLens({}), -2);
    }

    // Lens names (cmd 738): the gate, the reply and the "track" rule, with
    // the X16's probed values (bit 19 set, subItems carry no newIspCfg and
    // inherit the item's, aitype 122807 has bit 7, AI tracking).
    void lensTypeInfo()
    {
        const QByteArray xml =
            "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<Support version=\"1.1\">\n"
            "<item>\n<chnID>6</chnID>\n<aitype>122807</aitype>\n<newIspCfg>612099</newIspCfg>\n"
            "<subItem>\n<chnID>0</chnID>\n<aitype>122807</aitype>\n</subItem>\n"
            "<subItem>\n<chnID>1</chnID>\n<aitype>130999</aitype>\n</subItem>\n</item>\n"
            "<item>\n<chnID>7</chnID>\n<newIspCfg>612099</newIspCfg>\n"
            "<subItem>\n<chnID>0</chnID>\n<newIspCfg>3</newIspCfg>\n</subItem>\n"
            "<subItem>\n<chnID>1</chnID>\n</subItem>\n</item>\n"
            "<item>\n<chnID>8</chnID>\n</item>\n"
            "</Support>\n</body>\n";
        const auto items = rl::bcptz::parseAbilityItems(xml);
        QVERIFY(rl::bcptz::lensTypeInfoSupported(items.value(6), -1));
        QVERIFY(rl::bcptz::lensTypeInfoSupported(items.value(6), 0));
        QVERIFY(rl::bcptz::lensTypeInfoSupported(items.value(6), 1));
        QVERIFY(!rl::bcptz::lensTypeInfoSupported(items.value(7), 0)); // its own, without bit 19
        QVERIFY(rl::bcptz::lensTypeInfoSupported(items.value(7), 1));
        QVERIFY(!rl::bcptz::lensTypeInfoSupported(items.value(8), 0)); // never reported

        // The X16's real replies.
        const QByteArray tele = "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n"
                                "<lensTypeInfo version=\"1.1\">\n<lensType>telephoto</lensType>\n"
                                "</lensTypeInfo>\n</body>\n";
        QCOMPARE(rl::bcptz::parseLensType(tele), QStringLiteral("telephoto"));
        QCOMPARE(rl::bcptz::parseLensType(QByteArray()), QString());
        QCOMPARE(rl::bcptz::effectiveLensType(QStringLiteral("telephoto"), 122807), QStringLiteral("track"));
        QCOMPARE(rl::bcptz::effectiveLensType(QStringLiteral("telephoto"), 0x37), QStringLiteral("telephoto"));
        QCOMPARE(rl::bcptz::effectiveLensType(QStringLiteral("telephoto"), -1), QStringLiteral("telephoto"));
        QCOMPARE(rl::bcptz::effectiveLensType(QStringLiteral("wide"), 122807), QStringLiteral("wide"));
    }

    // The per-record PTZ rules, and a dual-lens channel's subItems as lenses.
    // The lenses' ptzType/ptzControl are the X16's probed values (NVR ch 6);
    // the item's ptzControl is filler.
    // A TrackMix P760 on its own: login type "ipc" with two channels, a plain
    // cmd-199 item each, while HTTP's GetDevInfo says one channel.
    void secondLensOnItsOwnChannel()
    {
        using Items = QHash<int, QHash<QString, int>>;
        const QHash<QString, int> lens{{QStringLiteral("ptzType"), 3}, {QStringLiteral("aitype"), 65463}};
        const Items both{{0, lens}, {1, lens}};
        QCOMPARE(rl::bcptz::secondLensChannel(QStringLiteral("ipc"), 2, both), 1);

        // One lens; an NVR's two cameras; a channel cmd 199 doesn't describe.
        QCOMPARE(rl::bcptz::secondLensChannel(QStringLiteral("ipc"), 1, Items{{0, lens}}), -1);
        QCOMPARE(rl::bcptz::secondLensChannel(QStringLiteral("nvr"), 2, both), -1);
        QCOMPARE(rl::bcptz::secondLensChannel(QStringLiteral("base"), 2, both), -1);
        QCOMPARE(rl::bcptz::secondLensChannel(QStringLiteral("ipc"), 2, Items{{0, lens}}), -1);
        // Cmd 199 wasn't read (port 9000 closed).
        QCOMPARE(rl::bcptz::secondLensChannel(QString(), 0, {}), -1);
        // Both lenses on one channel, the way an NVR lists them.
        QHash<QString, int> pair = lens;
        pair[QStringLiteral("@subItems")] = 2;
        QCOMPARE(rl::bcptz::secondLensChannel(QStringLiteral("ipc"), 2, Items{{0, pair}, {1, lens}}), -1);
    }

    void ptzAbilitiesPerLens()
    {
        const QByteArray xml =
            "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<Support version=\"1.1\">\n"
            "<item>\n<chnID>6</chnID>\n<ptzType>8</ptzType>\n<ptzControl>229504</ptzControl>\n"
            "<subItem>\n<chnID>0</chnID>\n<ptzType>8</ptzType>\n<ptzControl>229504</ptzControl>\n"
            "<ptzPreset>0</ptzPreset>\n</subItem>\n"
            "<subItem>\n<chnID>1</chnID>\n<ptzType>2</ptzType>\n<ptzControl>131565</ptzControl>\n"
            "<ptzPreset>3</ptzPreset>\n<ptzPatrol>15</ptzPatrol>\n</subItem>\n</item>\n"
            "</Support>\n</body>\n";
        const auto items = rl::bcptz::parseAbilityItems(xml);
        const auto item = items.value(6);
        QCOMPARE(item.value(QStringLiteral("@subItems")), 2);
        QCOMPARE(item.value(QStringLiteral("@sub1.ptzType")), 2);

        rl::api::ChannelCaps caps;
        rl::bcptz::applyPtzAbilities(item, caps);
        QCOMPARE(caps.lensPtz.size(), 2);
        const rl::api::LensPtz wide = caps.lensPtz.at(0), tele = caps.lensPtz.at(1);
        // Tilts only (bit 16 -> up/down), pinpoint (bit 15), no zoom.
        QVERIFY(wide.pt && !wide.zoom && wide.pinpoint && !wide.preset);
        QCOMPARE(wide.direction, 9);
        // Eight-way, zoom, speed (type 2), presets, patrol.
        QVERIFY(tele.pt && tele.zoom && tele.speed && tele.preset && tele.patrol && !tele.pinpoint);
        QCOMPARE(tele.direction, 255);
        QVERIFY(caps.ptz && caps.zoom && caps.ptzPreset && caps.ptzSpeed);

        // ptzType: pan/tilt 2..8, zoom 1, 2, 4, 5; speed for 2 and 4.
        for (int type = 0; type <= 9; ++type) {
            const QHash<QString, int> r{{QStringLiteral("ptzType"), type}};
            const auto l = rl::bcptz::ptzAbility(r);
            QVERIFY(l.has_value());
            QCOMPARE(l->pt, type >= 2 && type <= 8);
            QCOMPARE(l->zoom, type == 1 || type == 2 || type == 4 || type == 5);
            QCOMPARE(l->speed, type == 2 || type == 4);
        }
        // Directions: bit 11 beats bit 1 beats bit 16.
        const auto dir = [](int control) {
            return rl::bcptz::ptzAbility({{QStringLiteral("ptzType"), 3},
                                          {QStringLiteral("ptzControl"), control}})->direction;
        };
        QCOMPARE(dir(0), 255);
        QCOMPARE(dir(1 << 1), 201);
        QCOMPARE(dir(1 << 16), 9);
        QCOMPARE(dir((1 << 11) | (1 << 1)), 192);
        QVERIFY(!rl::bcptz::ptzAbility({}).has_value());

        // The host's part. A standalone camera whose login ptzMode is below
        // "ptz" loses pan/tilt and speed whatever its record says; "none"
        // also loses zoom. An NVR's channels are never vetoed.
        const QHash<QString, int> ptzRecord{{QStringLiteral("ptzType"), 2}};
        const auto vetoed = rl::bcptz::ptzAbility(ptzRecord, {}, {1, true});
        QVERIFY(!vetoed->pt && !vetoed->speed && vetoed->zoom);
        QVERIFY(!rl::bcptz::ptzAbility(ptzRecord, {}, {0, true})->zoom);
        QVERIFY(rl::bcptz::ptzAbility(ptzRecord, {}, {0, false})->pt);
        // No <ptzType>: the abilities come from ptzMode alone.
        const auto byMode = [](int mode) { return *rl::bcptz::ptzAbility({}, {}, {mode, true}); };
        QVERIFY(byMode(2).pt && byMode(2).zoom && byMode(2).speed && byMode(2).preset);
        QVERIFY(byMode(3).pt && !byMode(3).zoom);
        QVERIFY(!byMode(1).pt && byMode(1).zoom);
        QVERIFY(!byMode(4).pt && !byMode(4).zoom && !byMode(0).pt);
        QVERIFY(rl::bcptz::isIpcHost(QStringLiteral("wifi_solo_ipc"), 1));
        QVERIFY(!rl::bcptz::isIpcHost(QStringLiteral("nvr"), 1));
        QVERIFY(rl::bcptz::isIpcHost(QStringLiteral("smart_bell"), 1));
        QVERIFY(!rl::bcptz::isIpcHost(QStringLiteral("homehub"), 8));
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
        QCOMPARE(g.value(QStringLiteral("focusMode")).toInt(), 0);
        const QVariantMap g2 = rl::bcptz::guardState(
            "<body><PtzGuard version=\"1.1\"><channelId>0</channelId><benable>0</benable>"
            "<bvalid>1</bvalid><timeout>30</timeout><imageName>guard</imageName>"
            "<xpos>5.000000e-01</xpos><ypos>2.500000e-01</ypos><height>2.000000e-01</height>"
            "<width>3.000000e-01</width><mode>center</mode></PtzGuard></body>")
                                   .value(QStringLiteral("PtzGuard")).toMap();
        QCOMPARE(g2.value(QStringLiteral("imageName")).toString(), QStringLiteral("guard"));
        QCOMPARE(g2.value(QStringLiteral("bexistPos")).toInt(), 1); // from <bvalid>
        const rl::bcptz::FocusArea ga = rl::bcptz::focusAreaFrom(g2);
        QCOMPARE(ga.mode, 1);
        QCOMPARE(ga.x, 0.5);
        QCOMPARE(ga.width, 0.3);
        QVERIFY(rl::bcptz::guardState("<body><Nothing/></body>").isEmpty());
    }

    // Wire 808/809 reports: compressType lz4 -> LZ4 frame, or a raw block of
    // rawSize bytes; else plain.
    void zipSearchPayload()
    {
        using rl::bcrecording::decodeZipPayload;
        const QByteArray xml = "<body><alarmVideoList><bFinished>1</bFinished></alarmVideoList></body>";
        const QByteArray ext = "<Extension><binaryData>1</binaryData><compressType>LZ4</compressType><rawSize>"
            + QByteArray::number(xml.size()) + "</rawSize></Extension>";
        // Frame.
        QByteArray frame(int(LZ4F_compressFrameBound(size_t(xml.size()), nullptr)), Qt::Uninitialized);
        frame.resize(int(LZ4F_compressFrame(frame.data(), size_t(frame.size()), xml.constData(),
                                            size_t(xml.size()), nullptr)));
        QCOMPARE(decodeZipPayload(ext, frame).xml, xml);
        // Block.
        QByteArray block(LZ4_compressBound(xml.size()), Qt::Uninitialized);
        block.resize(LZ4_compress_default(xml.constData(), block.data(), xml.size(), block.size()));
        const auto b = decodeZipPayload(ext, block);
        QVERIFY(b.ok);
        QCOMPARE(b.xml, xml);
        // Plain (no compressType).
        QCOMPARE(decodeZipPayload("<Extension><binaryData>1</binaryData></Extension>", xml).xml, xml);
        // rawSize out of range / wrong.
        QVERIFY(!decodeZipPayload("<Extension><compressType>lz4</compressType><rawSize>0</rawSize></Extension>", block).ok);
        QVERIFY(!decodeZipPayload("<Extension><compressType>lz4</compressType><rawSize>5</rawSize></Extension>", block).ok);
        QVERIFY(rl::bcrecording::recordPageFinished("<body><FileInfoList><bFinished>1</bFinished></FileInfoList></body>"));
        QVERIFY(!rl::bcrecording::recordPageFinished("<body><FileInfoList/></body>"));
        const QByteArray daysReq = rl::bcrecording::recordDaysXml(3, "UIDX", 2026, 2);
        QCOMPARE(rl::bcrecording::recordDaysXml(3, "", 2026, 2),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<DayRecords version=\"1.1\">\n"
                            "<startTime>\n<year>2026</year>\n<month>2</month>\n<day>1</day>\n<hour>0</hour>\n"
                            "<minute>0</minute>\n<second>0</second>\n</startTime>\n"
                            "<endTime>\n<year>2026</year>\n<month>2</month>\n<day>28</day>\n<hour>23</hour>\n"
                            "<minute>59</minute>\n<second>59</second>\n</endTime>\n"
                            "<DayRecordList>\n<DayRecord>\n<index>0</index>\n<channelId>3</channelId>\n"
                            "</DayRecord>\n</DayRecordList>\n</DayRecords>\n</body>\n"));
        QVERIFY(daysReq.contains("<channelId>3</channelId>\n<uid>UIDX</uid>\n</DayRecord>\n"));
        bool daysOk = false;
        const QList<int> days = rl::bcrecording::parseRecordDays(
            "<body><DayRecords version=\"1.1\"><DayRecordList><DayRecord><index>0</index><channelId>3</channelId>"
            "<dayTypeList><dayType><index>14</index><type>normal</type></dayType>"
            "<dayType><index>0</index><type>alarm</type></dayType></dayTypeList></DayRecord>"
            "<DayRecord><index>1</index><channelId>4</channelId><dayTypeList><dayType><index>5</index>"
            "<type>normal</type></dayType></dayTypeList></DayRecord></DayRecordList></DayRecords></body>",
            3, &daysOk);
        QVERIFY(daysOk);
        QCOMPARE(days, QList<int>({1, 15}));
        // Wire 14 and 808 share one body, byte for byte, one element per
        // line; no <uid> outside a Home Hub.
        const QByteArray t = "<startTime>S</startTime>\n<endTime>E</endTime>\n";
        QCOMPARE(rl::bcrecording::recordSearchXml(3, "", "mainStream", t),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<FileInfoList version=\"1.1\">\n"
                            "<FileInfo>\n<searchAITrack>0</searchAITrack>\n<channelId>3</channelId>\n"
                            "<streamType>mainStream</streamType>\n"
                            "<recordType>manual, sched, io, md, people, face, vehicle, dog_cat, visitor, other, "
                            "package, crossline, intrusion, loitering, legacy, loss, </recordType>\n"
                            "<fileRecordType>\n<i>manual</i>\n<i>sched</i>\n<i>io</i>\n<i>md</i>\n<i>people</i>\n"
                            "<i>face</i>\n<i>vehicle</i>\n<i>dog_cat</i>\n<i>visitor</i>\n<i>other</i>\n<i>package</i>\n"
                            "<i>crossline</i>\n<i>intrusion</i>\n<i>loitering</i>\n<i>legacy</i>\n<i>loss</i>\n"
                            "<i>answer</i>\n<i>nonmotorveh</i>\n</fileRecordType>\n"
                            "<startTime>S</startTime>\n<endTime>E</endTime>\n</FileInfo>\n</FileInfoList>\n</body>\n"));
        QVERIFY(rl::bcrecording::recordSearchXml(3, "U1", "subStream", t)
                    .contains("<FileInfo>\n<uid>U1</uid>\n<searchAITrack>0</searchAITrack>\n"));
        QCOMPARE(rl::bcrecording::recordSearchHandleXml(3, "", "7"),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<FileInfoList version=\"1.1\">\n"
                            "<FileInfo>\n<channelId>3</channelId>\n<searchAITrack>0</searchAITrack>\n"
                            "<handle>7</handle>\n</FileInfo>\n</FileInfoList>\n</body>\n"));
        QVERIFY(rl::bcrecording::recordSearchHandleXml(3, "U1", "7")
                    .contains("<channelId>3</channelId>\n<uid>U1</uid>\n<searchAITrack>"));
        // Calendar: "none" is not a recording day.
        bool noneOk = false;
        QCOMPARE(rl::bcrecording::parseRecordDays(
                     "<body><DayRecords version=\"1.1\"><DayRecordList><DayRecord><index>0</index><channelId>3</channelId>"
                     "<dayTypeList><dayType><index>2</index><type>none</type></dayType>"
                     "<dayType><index>3</index><type>Alarm</type></dayType></dayTypeList></DayRecord>"
                     "</DayRecordList></DayRecords></body>", 3, &noneOk),
                 QList<int>({4}));
        // An unknown day type fails the whole reply.
        bool badOk = true;
        QVERIFY(rl::bcrecording::parseRecordDays(
                    "<body><DayRecords version=\"1.1\"><DayRecordList><DayRecord><index>0</index><channelId>3</channelId>"
                    "<dayTypeList><dayType><index>2</index><type>normal</type></dayType>"
                    "<dayType><index>3</index><type>other</type></dayType></dayTypeList></DayRecord>"
                    "</DayRecordList></DayRecords></body>", 3, &badOk).isEmpty());
        QVERIFY(!badOk);
        // Index past 30, or a non-dayType child, fails the reply too.
        bool idxOk = true;
        QVERIFY(rl::bcrecording::parseRecordDays(
                    "<body><DayRecords version=\"1.1\"><DayRecordList><DayRecord><index>0</index><channelId>3</channelId>"
                    "<dayTypeList><dayType><index>31</index><type>normal</type></dayType>"
                    "<dayType><index>3</index><type>alarm</type></dayType></dayTypeList></DayRecord>"
                    "</DayRecordList></DayRecords></body>", 3, &idxOk).isEmpty());
        QVERIFY(!idxOk);
        bool childOk = true;
        QVERIFY(rl::bcrecording::parseRecordDays(
                    "<body><DayRecords version=\"1.1\"><DayRecordList><DayRecord><index>0</index><channelId>3</channelId>"
                    "<dayTypeList><dayType><index>3</index><type>alarm</type></dayType><x/></dayTypeList></DayRecord>"
                    "</DayRecordList></DayRecords></body>", 3, &childOk).isEmpty());
        QVERIFY(!childOk);
        // A DayRecord without channelId fails; the last entry for a day wins;
        // after 31 entries the list is done (a stray child then is ignored).
        bool chOk = true;
        QVERIFY(rl::bcrecording::parseRecordDays(
                    "<body><DayRecords><DayRecordList><DayRecord><index>0</index>"
                    "<dayTypeList><dayType><index>3</index><type>alarm</type></dayType></dayTypeList></DayRecord>"
                    "</DayRecordList></DayRecords></body>", 3, &chOk).isEmpty());
        QVERIFY(!chOk);
        bool lastOk = false;
        QCOMPARE(rl::bcrecording::parseRecordDays(
                     "<body><DayRecords><DayRecordList><DayRecord><index>0</index><channelId>3</channelId>"
                     "<dayTypeList><dayType><index>5</index><type>normal</type></dayType>"
                     "<dayType><index>5</index><type>none</type></dayType>"
                     "<dayType><index>6</index><type>normal</type></dayType></dayTypeList></DayRecord>"
                     "</DayRecordList></DayRecords></body>", 3, &lastOk),
                 QList<int>({7}));
        QByteArray many = "<body><DayRecords><DayRecordList><DayRecord><index>0</index><channelId>3</channelId><dayTypeList>";
        for (int i = 0; i < 31; ++i)
            many += "<dayType><index>" + QByteArray::number(i) + "</index><type>none</type></dayType>";
        many += "<foo/></dayTypeList></DayRecord></DayRecordList></DayRecords></body>";
        bool manyOk = false;
        QVERIFY(rl::bcrecording::parseRecordDays(many, 3, &manyOk).isEmpty());
        QVERIFY(manyOk);
    }
};

QTEST_GUILESS_MAIN(TestProtocol)
#include "test_protocol.moc"
