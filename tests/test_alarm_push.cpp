// The Baichuan alarm report (wire 33) and camera state (wire 145) parsers,
// the per-row alarm store, and the detection edge table the HTTP poll and
// the push share.
#include "device/DetectionEdges.h"
#include "protocol/BaichuanAlarmReport.h"
#include "protocol/BaichuanControl.h"

#include <QtTest>

using namespace rl;
using namespace rl::bcalarm;

namespace {

QByteArray eventRow(int channel, const char *status, const char *aiType = nullptr, int sub = -1,
                    const char *smart = nullptr)
{
    QByteArray x = "<AlarmEvent version=\"1.1\">\n<channelId>" + QByteArray::number(channel) + "</channelId>\n";
    if (sub >= 0)
        x += "<subChannel>" + QByteArray::number(sub) + "</subChannel>\n";
    x += QByteArray("<status>") + status + "</status>\n<recording>0</recording>\n<timeStamp>0</timeStamp>\n";
    if (aiType)
        x += QByteArray("<AItype>") + aiType + "</AItype>\n";
    if (smart)
        x += QByteArray("<smartAiTypeList>\n<smartAiType>\n<type>") + smart
             + "</type>\n<id>0</id>\n</smartAiType>\n</smartAiTypeList>\n";
    return x + "</AlarmEvent>\n";
}

// Every Baichuan XML body comes in a <body> document.
QByteArray body(const QByteArray &inner)
{
    return "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n" + inner + "</body>\n";
}

QByteArray eventList(const QByteArray &rows)
{
    return body("<AlarmEventList version=\"1.1\">\n" + rows + "</AlarmEventList>\n");
}

// The report's rows.
QVector<ChannelAlarm> rowsOf(const QByteArray &xml, bool *ok = nullptr)
{
    return parseAlarmReport(xml, ok).rows;
}

AlarmReport reportOf(const QByteArray &xml, bool *ok = nullptr)
{
    return parseAlarmReport(xml, ok);
}

} // namespace

class TestAlarmPush : public QObject
{
    Q_OBJECT
private slots:
    void parsesOneRow()
    {
        bool ok = false;
        const auto rows = rowsOf(eventList(eventRow(2, "MD")), &ok);
        QVERIFY(ok);
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows[0].channel, 2);
        QCOMPARE(rows[0].subChannel, -1);
        QCOMPARE(rows[0].bits, kMotion);
    }

    void parsesSeveralChannelsAndAiTypes()
    {
        bool ok = false;
        const auto rows = rowsOf(
            eventList(eventRow(0, "MD", "people,vehicle") + eventRow(5, "MD,visitor", "dog_cat")
                      + eventRow(7, "none", "none")),
            &ok);
        QVERIFY(ok);
        QCOMPARE(rows.size(), 3);
        QCOMPARE(rows[0].bits, kMotion | kPeople | kVehicle);
        QCOMPARE(rows[1].channel, 5);
        QCOMPARE(rows[1].bits, kMotion | kVisitor | kDogCat);
        QCOMPARE(rows[2].bits, quint64(0));
        const api::DetectionState d = detectionFromBits(rows[1].bits);
        QVERIFY(d.motion && d.pet && d.visitor);
        QVERIFY(!d.person && !d.vehicle && !d.face && !d.package);
    }

    void parsesFacePackageAndSmartAi()
    {
        bool ok = false;
        const auto rows = rowsOf(eventList(eventRow(1, "package", "face,package,cry,sound", 1, "crossline")), &ok);
        QVERIFY(ok);
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows[0].subChannel, 1);
        // Both cry and sound: only sound is kept.
        QCOMPARE(rows[0].bits, kPackage | kFace | kSound | kCrossline);
        const api::DetectionState d = detectionFromBits(rows[0].bits);
        QVERIFY(d.face && d.package);
        QVERIFY(!d.motion && !d.person); // line / zone rules aren't raised
    }

    void tagsMatchByPrefixAndChannelIdStartsARow()
    {
        bool ok = false;
        // Case-insensitive, the element's name against the start of the tag;
        // two rows in one <AlarmEvent>, each from its <channelId>.
        const auto rows = rowsOf(eventList("<AlarmEvent><CHANNELID>3</CHANNELID><STATUS>md</STATUS>"
                                           "<channelId>4</channelId><stat>visitor</stat>"
                                           "<AI>people</AI></AlarmEvent>"),
                                 &ok);
        QVERIFY(ok);
        QCOMPARE(rows.size(), 2);
        QCOMPARE(rows[0].channel, 3);
        QCOMPARE(rows[0].bits, kMotion);
        QCOMPARE(rows[1].channel, 4);
        QCOMPARE(rows[1].bits, kVisitor | kPeople);
        // channelId is kept as sent, sign and all.
        QCOMPARE(rowsOf(eventList(eventRow(-1, "MD")), &ok).value(0).channel, -1);
        QVERIFY(ok);
    }

    void emptyListIsValid()
    {
        bool ok = false;
        const AlarmReport report = parseAlarmReport(body("<AlarmEventList version=\"1.1\">\n</AlarmEventList>\n"), &ok);
        QVERIFY(ok);
        QVERIFY(report.rows.isEmpty());
        QVERIFY(rowsOf(body("<AlarmEventList/>"), &ok).isEmpty());
        QVERIFY(ok);
    }

    void needsTheBodyDocument()
    {
        bool ok = true;
        // A bare list is refused.
        QVERIFY(rowsOf("<AlarmEventList>" + eventRow(0, "MD") + "</AlarmEventList>", &ok).isEmpty());
        QVERIFY(!ok);
        ok = true;
        rowsOf("", &ok);
        QVERIFY(!ok);
        // <body> matches by prefix, the decoder name case-insensitively.
        QCOMPARE(rowsOf("<BODY><alarmeventlist>" + eventRow(1, "MD") + "</alarmeventlist></BODY>", &ok).value(0).channel, 1);
        QVERIFY(ok);
    }

    void aBodyWithoutAnAlarmElementIsNoReport()
    {
        bool ok = true;
        // No child decodes as a 1501 kind (list or event): no report.
        for (const QByteArray &xml : {body(""), QByteArray("<body/>"), body("<Foo/>"),
                                      body("<ChannelInfoList><ChannelInfo/></ChannelInfoList>"),
                                      // "AlarmEventLis" is neither decoder (a 31-character compare).
                                      body("<AlarmEventLis>" + eventRow(0, "MD") + "</AlarmEventLis>")}) {
            ok = true;
            rowsOf(xml, &ok);
            QVERIFY2(!ok, xml.constData());
        }
        // Other decoders' children are skipped around one.
        QCOMPARE(rowsOf(body("<Foo/><AlarmEventList>" + eventRow(2, "MD") + "</AlarmEventList><Bar/>"), &ok).value(0).channel, 2);
        QVERIFY(ok);
    }

    void aSecondAlarmElementDropsTheMessage()
    {
        // The first decoder leaves no room in the receive buffer for a
        // second: any second list or event, even an empty list, fails.
        bool ok = true;
        QVERIFY(rowsOf(body("<AlarmEventList>" + eventRow(0, "MD") + "</AlarmEventList>"
                            "<AlarmEventList>" + eventRow(1, "MD", "people") + "</AlarmEventList>"),
                       &ok).isEmpty());
        QVERIFY(!ok);
        ok = true;
        QVERIFY(rowsOf(body("<AlarmEventList>" + eventRow(3, "MD") + "</AlarmEventList>" + eventRow(4, "MD")), &ok).isEmpty());
        QVERIFY(!ok);
        ok = true;
        QVERIFY(rowsOf(body(eventRow(5, "MD") + "<AlarmEventList/>"), &ok).isEmpty());
        QVERIFY(!ok);
        ok = true;
        rowsOf(body("<AlarmEventList>" + eventRow(0, "MD") + "</AlarmEventList>" + eventRow(1, "none,MD")), &ok);
        QVERIFY(!ok);
    }

    void loneAlarmEventIsAReport()
    {
        bool ok = false;
        const AlarmReport report = parseAlarmReport(body(eventRow(2, "MD", "people", 1)), &ok);
        QVERIFY(ok);
        QCOMPARE(report.rows.size(), 1);
        QCOMPARE(report.rows[0].channel, 2);
        QCOMPARE(report.rows[0].subChannel, 1);
        QCOMPARE(report.rows[0].bits, kMotion | kPeople);
        QVERIFY(!report.range);
    }

    void textReadsAsTinyXmlGetText()
    {
        bool ok = false;
        // White space condensed: only ' ' and 0x09..0x0d.
        // (0x0b and 0x0c aren't XML 1.0 characters: QXmlStreamReader refuses
        // the document, where TinyXML would condense them.)
        QCOMPARE(rowsOf(eventList("<AlarmEvent><channelId>\t\n 1 \r </channelId></AlarmEvent>"), &ok).value(0).channel, 1);
        QVERIFY(ok);
        rowsOf(eventList("<AlarmEvent><channelId>&#32;1</channelId></AlarmEvent>"), &ok);
        QVERIFY(!ok);
        // NBSP isn't white space either.
        rowsOf(eventList("<AlarmEvent><channelId>\xc2\xa0" "1</channelId></AlarmEvent>"), &ok);
        QVERIFY(!ok);
        // Entities decode after condensing: "&#49;" is "1".
        QCOMPARE(rowsOf(eventList("<AlarmEvent><channelId> &#49; </channelId></AlarmEvent>"), &ok).value(0).channel, 1);
        QVERIFY(ok);
        // Is the first child only when it is text.
        auto rows = rowsOf(eventList("<AlarmEvent><channelId>0</channelId><status><x/>MD</status></AlarmEvent>"), &ok);
        QVERIFY(ok);
        QCOMPARE(rows.value(0).bits, quint64(0));
        rows = rowsOf(eventList("<AlarmEvent><channelId>0</channelId><status> <x/>MD</status></AlarmEvent>"), &ok);
        QVERIFY(ok);
        QCOMPARE(rows.value(0).bits, quint64(0)); // white space alone makes no text node
        rows = rowsOf(eventList("<AlarmEvent><channelId>0</channelId><status>MD<x/>visitor</status></AlarmEvent>"), &ok);
        QVERIFY(ok);
        QCOMPARE(rows.value(0).bits, kMotion);
        rows = rowsOf(eventList("<AlarmEvent><channelId>0</channelId><status><!--c-->MD</status></AlarmEvent>"), &ok);
        QVERIFY(ok);
        QCOMPARE(rows.value(0).bits, quint64(0));
        // A truncated document keeps what was read.
        rows = rowsOf("<body><AlarmEventList>" + eventRow(1, "MD") + "<AlarmEvent><channelId>2</channelId>", &ok);
        QVERIFY(ok);
        QCOMPARE(rows.size(), 2);
        QCOMPARE(rows[1].channel, 2);
    }

    void fieldsBeforeChannelIdGoToRowZero()
    {
        bool ok = false;
        // The first event: the status lands in row 0, which <channelId> then names.
        auto rows = rowsOf(eventList("<AlarmEvent><status>MD</status><channelId>0</channelId></AlarmEvent>"), &ok);
        QVERIFY(ok);
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows[0].channel, 0);
        QCOMPARE(rows[0].bits, kMotion);
        // A second event's leading fields go into row 0 as well, not its own row.
        rows = rowsOf(eventList("<AlarmEvent><channelId>3</channelId><status>none</status></AlarmEvent>"
                                "<AlarmEvent><AItype>people</AItype><subChannel>1</subChannel>"
                                "<channelId>4</channelId><status>MD</status></AlarmEvent>"),
                      &ok);
        QVERIFY(ok);
        QCOMPARE(rows.size(), 2);
        QCOMPARE(rows[0].channel, 3);
        QCOMPARE(rows[0].bits, kPeople);
        QCOMPARE(rows[0].subChannel, 1);
        QCOMPARE(rows[1].channel, 4);
        QCOMPARE(rows[1].bits, kMotion);
        QCOMPARE(rows[1].subChannel, -1);
    }

    void keepsTheFirst128Rows()
    {
        QByteArray many;
        for (int i = 0; i < 130; ++i)
            many += "<channelId>" + QByteArray::number(i) + "</channelId><status>MD</status>";
        bool ok = false;
        const auto rows = rowsOf(eventList("<AlarmEvent>" + many + "</AlarmEvent>" + eventRow(5, "MD")), &ok);
        QVERIFY(ok); // reading stops and succeeds
        QCOMPARE(rows.size(), 128);
        QCOMPARE(rows[126].bits, kMotion);
        QCOMPARE(rows[127].channel, 127);
        QCOMPARE(rows[127].bits, quint64(0)); // only its channelId was read
    }

    void fieldFormatsAsTheSdkReadsThem()
    {
        bool ok = false;
        auto with = [](const QByteArray &field) {
            return eventList("<AlarmEvent><channelId>0</channelId>" + field + "</AlarmEvent>");
        };
        // recording: 0 or 1 only, in at most 9 characters.
        for (const char *good : {"<recording>0</recording>", "<recording>1</recording>",
                                 "<recording>-0</recording>", "<recording>01</recording>"}) {
            rowsOf(with(good), &ok);
            QVERIFY2(ok, good);
        }
        for (const char *bad : {"<recording>true</recording>", "<recording>false</recording>",
                                "<recording>2</recording>", "<recording>-1</recording>",
                                "<recording>0000000000</recording>", "<recording></recording>"}) {
            rowsOf(with(bad), &ok);
            QVERIFY2(!ok, bad);
        }
        // Integers: 1-12 characters, an optional '-', digits; "-" reads 0.
        rowsOf(with("<timeStamp>-</timeStamp>"), &ok);
        QVERIFY(ok);
        rowsOf(with("<timeStamp>999999999</timeStamp>"), &ok);
        QVERIFY(ok);
        for (const char *bad : {"<timeStamp>+1</timeStamp>", "<timeStamp>1234567890123</timeStamp>",
                                "<timeStamp>1 2</timeStamp>", "<timeStamp></timeStamp>",
                                "<subChannel>-1</subChannel>", "<subChannel>+1</subChannel>"}) {
            rowsOf(with(bad), &ok);
            QVERIFY2(!ok, bad);
        }
        QCOMPARE(rowsOf(eventList("<AlarmEvent><channelId>-</channelId></AlarmEvent>"), &ok).value(0).channel, 0);
        QVERIFY(ok);
        // Strings of 128 characters or more fail; an empty one reads as "".
        const QByteArray longText(128, 'x');
        rowsOf(with("<status>" + longText + "</status>"), &ok);
        QVERIFY(!ok);
        rowsOf(with("<AItype>" + longText + "</AItype>"), &ok);
        QVERIFY(!ok);
        rowsOf(with("<smartAiTypeList><smartAiType><type>" + longText + "</type></smartAiType></smartAiTypeList>"), &ok);
        QVERIFY(!ok);
        QCOMPARE(rowsOf(with("<status>" + QByteArray(127, 'x') + "</status>"), &ok).size(), 1);
        QVERIFY(ok);
        QCOMPARE(rowsOf(with("<status></status>"), &ok).value(0).bits, quint64(0));
        QVERIFY(ok);
        // TinyXML condenses white space: runs of spaces count as one.
        QCOMPARE(rowsOf(with("<status>MD" + QByteArray(130, ' ') + "visitor</status>"), &ok).value(0).bits,
                 kMotion | kVisitor);
        QVERIFY(ok);
    }

    void refusesWhatTheSdkRefuses()
    {
        bool ok = true;
        // "none" next to another status word fails the report.
        QVERIFY(rowsOf(eventList(eventRow(0, "MD") + eventRow(1, "none,MD")), &ok).isEmpty());
        QVERIFY(!ok);
        // subChannel other than 0 / 1.
        ok = true;
        QVERIFY(rowsOf(eventList(eventRow(0, "MD") + eventRow(1, "MD", nullptr, 2)), &ok).isEmpty());
        QVERIFY(!ok);
        // A recording that isn't 0 or 1.
        ok = true;
        QVERIFY(rowsOf(eventList("<AlarmEvent><channelId>0</channelId><recording>yes</recording></AlarmEvent>"),
                       &ok).isEmpty());
        QVERIFY(!ok);
        // A negative or non-numeric timeStamp.
        ok = true;
        QVERIFY(rowsOf(eventList("<AlarmEvent><channelId>0</channelId><timeStamp>-5</timeStamp></AlarmEvent>"),
                       &ok).isEmpty());
        QVERIFY(!ok);
        ok = true;
        QVERIFY(rowsOf(eventList("<AlarmEvent><channelId>0</channelId><timeStamp>x</timeStamp></AlarmEvent>"),
                       &ok).isEmpty());
        QVERIFY(!ok);
        // A non-numeric channelId.
        ok = true;
        QVERIFY(rowsOf(eventList("<AlarmEvent><channelId>a</channelId></AlarmEvent>"), &ok).isEmpty());
        QVERIFY(!ok);
    }

    void rowsAreCutToTheChannelCount()
    {
        bool ok = false;
        const QByteArray four = eventRow(0, "MD") + eventRow(1, "MD") + eventRow(2, "MD") + eventRow(3, "MD");
        AlarmReport r = reportOf(eventList(four), &ok);
        QVERIFY(ok && !r.range);
        QCOMPARE(rowsToApply(r, 2).size(), 2);
        // With <range><start/><end/> they aren't cut ...
        r = reportOf(eventList("<range><start>0</start><end>3</end></range>" + four), &ok);
        QVERIFY(ok && r.range);
        // ... but the first channel the device doesn't have stops the rest.
        QCOMPARE(rowsToApply(r, 2).size(), 2);
        r = reportOf(eventList("<range><start>0</start></range>" + four), &ok);
        QVERIFY(ok && !r.range); // only one of the two
        // An unknown channel stops the report: rows before it apply.
        r = reportOf(eventList(eventRow(1, "MD") + eventRow(9, "MD") + eventRow(0, "MD")), &ok);
        const auto applied = rowsToApply(r, 8);
        QCOMPARE(applied.size(), 1);
        QCOMPARE(applied[0].channel, 1);
        r = reportOf(eventList(eventRow(-1, "MD") + eventRow(0, "MD")), &ok);
        QVERIFY(rowsToApply(r, 8).isEmpty());
    }

    void storeReplacesOnlyListedRows()
    {
        AlarmStore store;
        QCOMPARE(store.apply(rowsOf(eventList(eventRow(0, "MD") + eventRow(1, "MD", "people")))), QList<int>({0, 1}));
        QCOMPARE(store.channelBits(0), kMotion);
        QCOMPARE(store.channelBits(1), kMotion | kPeople);
        // Channel 0 clears; channel 1 isn't listed, so it stays as it was.
        QCOMPARE(store.apply(rowsOf(eventList(eventRow(0, "none")))), QList<int>({0}));
        QCOMPARE(store.channelBits(0), quint64(0));
        QCOMPARE(store.channelBits(1), kMotion | kPeople);
        QCOMPARE(store.activeChannels(), QList<int>({1}));
        // An empty report changes nothing.
        QVERIFY(store.apply(rowsOf(body("<AlarmEventList/>"))).isEmpty());
        QCOMPARE(store.channelBits(1), kMotion | kPeople);
        store.clear();
        QVERIFY(store.isEmpty());
        QCOMPARE(store.channelBits(1), quint64(0));
    }

    void storeKeysBySubChannelAsSent()
    {
        // A binocular channel (2 lenses) reads its entries 0 and 1.
        AlarmStore store;
        store.apply(rowsOf(eventList(eventRow(3, "MD", nullptr, 0) + eventRow(3, "none", "people", 1))));
        QCOMPARE(store.channelBits(3, 2), kMotion | kPeople);
        store.apply(rowsOf(eventList(eventRow(3, "none", nullptr, 0))));
        QCOMPARE(store.channelBits(3, 2), kPeople); // lens 2 still sees a person
        // A row without subChannel (-1) isn't one of its lenses.
        store.apply(rowsOf(eventList(eventRow(3, "MD"))));
        QCOMPARE(store.channelBits(3, 2), kPeople);
        // A single-lens channel reads only its -1 entry: "subChannel 0
        // none" doesn't clear it, and a lens-0 row isn't read.
        AlarmStore single;
        single.apply(rowsOf(eventList(eventRow(2, "MD"))));
        single.apply(rowsOf(eventList(eventRow(2, "none", nullptr, 0))));
        QCOMPARE(single.channelBits(2), kMotion);
        single.apply(rowsOf(eventList(eventRow(2, "none", "people", 0))));
        QCOMPARE(single.channelBits(2), kMotion);
        single.apply(rowsOf(eventList(eventRow(2, "none"))));
        QCOMPARE(single.channelBits(2), quint64(0));
    }

    void lensesFoldOverTheSubItemCount()
    {
        AlarmStore store;
        store.apply({{1, -1, kMotion}, {1, 0, kPeople}, {1, 1, kVehicle}, {1, 2, kDogCat}});
        QCOMPARE(store.channelBits(1, 0), kMotion);              // no subItems: key -1
        QCOMPARE(store.channelBits(1, 1), kPeople);              // key 0
        QCOMPARE(store.channelBits(1, 2), kPeople | kVehicle);   // keys 0, 1
        QCOMPARE(store.channelBits(1, 3), kPeople | kVehicle | kDogCat);
        // A standalone camera (channelNum 1) with 2 subItems reports its
        // lenses on channel 0. Without a range the rows are cut to the
        // channel count, so one row per report applies.
        AlarmStore cam;
        bool ok = false;
        const QByteArray lenses = eventRow(0, "MD", nullptr, 0) + eventRow(0, "none", "people", 1);
        QCOMPARE(rowsToApply(reportOf(eventList(lenses), &ok), 1).size(), 1);
        QVERIFY(ok);
        const auto rows = rowsToApply(reportOf(eventList("<range><start>0</start><end>0</end></range>" + lenses), &ok), 1);
        QVERIFY(ok);
        QCOMPARE(rows.size(), 2);
        cam.apply(rows);
        QCOMPARE(cam.channelBits(0, 2), kMotion | kPeople);
        QCOMPARE(cam.channelBits(0, 1), kMotion);
        QCOMPARE(cam.channelBits(0, 0), quint64(0));
    }

    void cameraStateOnlineOffline()
    {
        const QByteArray xml = body(
            "<ChannelInfoList version=\"1.1\">\n"
            "<ChannelInfo><channelId>0</channelId><state>connect</state><uid>A</uid></ChannelInfo>\n"
            "<ChannelInfo><channelId>1</channelId><state>disconnect</state></ChannelInfo>\n"
            "<ChannelInfo><channelId>2</channelId><state>none</state></ChannelInfo>\n"
            "</ChannelInfoList>\n");
        const auto rows = BaichuanControl::parseChannelInfoList(xml);
        QCOMPARE(rows.size(), 3);
        QVERIFY(rows[0].connected);
        QVERIFY(!rows[1].connected);
        QVERIFY(!rows[2].connected);
        QCOMPARE(rows[2].state, QStringLiteral("none"));
        QCOMPARE(channelInfoListType(xml), 0);
    }

    // A report it drops (a row field it can't read) changes nothing, and so
    // does an IoT list.
    void cameraStateFromSdkRows()
    {
        const QByteArray good = body("<ChannelInfoList><ChannelInfo><channelId>0</channelId><state>connect</state>"
                                     "</ChannelInfo><ChannelInfo><channelId>1</channelId><state>disconnect</state>"
                                     "</ChannelInfo></ChannelInfoList>");
        const auto online = cameraStateOnline(good);
        QCOMPARE(online.size(), 2);
        QVERIFY(online.value(0));
        QVERIFY(!online.value(1));
        QVERIFY(cameraStateOnline(body("<ChannelInfoList><ChannelInfo><channelId>0</channelId><state>connect</state>"
                                       "</ChannelInfo><ChannelInfo><channelId>1x</channelId><state>connect</state>"
                                       "</ChannelInfo></ChannelInfoList>")).isEmpty());
        QVERIFY(cameraStateOnline(body("<ChannelInfoList><ChannelInfo><channelId>0</channelId><!--c-->"
                                       "</ChannelInfo></ChannelInfoList>")).isEmpty());
        QVERIFY(cameraStateOnline(body("<ChannelInfoList><IOTInfo><channelId>0</channelId><state>connect</state>"
                                       "</IOTInfo></ChannelInfoList>")).isEmpty());
    }

    // A comment or text last in the list makes it type -1, unless its value
    // matches.
    void cameraStateListCountsCommentsAndText()
    {
        QCOMPARE(channelInfoListType(body("<ChannelInfoList><ChannelInfo/><!--x--></ChannelInfoList>")), -1);
        QCOMPARE(channelInfoListType(body("<ChannelInfoList><ChannelInfo/>junk</ChannelInfoList>")), -1);
        QCOMPARE(channelInfoListType(body("<ChannelInfoList><ChannelInfo/>\n  </ChannelInfoList>")), 0);
        QCOMPARE(channelInfoListType(body("<ChannelInfoList><IOTInfo/><!--Channel--></ChannelInfoList>")), 0);
        QVERIFY(!parseChannelInfoReport(body("<ChannelInfoList><ChannelInfo><channelId>0</channelId><!--c-->"
                                             "</ChannelInfo></ChannelInfoList>")).ok);
        QVERIFY(!parseChannelInfoReport(body("<ChannelInfoList><ChannelInfo><channelId>0</channelId>st"
                                             "</ChannelInfo></ChannelInfoList>")).ok);
        const auto other = parseChannelInfoReport(body("<ChannelInfoList><ChannelInfo><channelId>0</channelId>"
                                                       "<!--note--></ChannelInfo></ChannelInfoList>"));
        QVERIFY(other.ok); // matches no field: skipped
        QVERIFY(other.rows[0].has_value());
    }

    void cameraStateListKindIsItsLastChild()
    {
        QCOMPARE(channelInfoListType(body("<ChannelInfoList><ChannelInfo/><IOTInfo/></ChannelInfoList>")), 1);
        QCOMPARE(channelInfoListType(body("<ChannelInfoList><IOTInfo/><ChannelInfo/></ChannelInfoList>")), 0);
        QCOMPARE(channelInfoListType(body("<ChannelInfoList><ChannelInfo/><other/></ChannelInfoList>")), -1);
        QCOMPARE(channelInfoListType(body("<ChannelInfoList/>")), -1);
        // Only under <body>, and the first list counts.
        QCOMPARE(channelInfoListType("<ChannelInfoList><ChannelInfo/></ChannelInfoList>"), -1);
        QCOMPARE(channelInfoListType(body("<ChannelInfoList><ChannelInfo/></ChannelInfoList>"
                                          "<ChannelInfoList><IOTInfo/></ChannelInfoList>")), 0);
        QCOMPARE(channelInfoListType(body("<ChannelInfoList><IOTInfo/></ChannelInfoList>"
                                          "<ChannelInfoList><ChannelInfo/></ChannelInfoList>")), 1);
    }

    // Runs on the decoded value: "&#32;" alone is no node.
    void cameraStateBlankTextAfterDecode()
    {
        QCOMPARE(channelInfoListType(body("<ChannelInfoList><ChannelInfo/>&#32;</ChannelInfoList>")), 0);
        QCOMPARE(channelInfoListType(body("<ChannelInfoList><ChannelInfo/>&#9;&#10; &#x20;</ChannelInfoList>")), 0);
        QCOMPARE(channelInfoListType(body("<ChannelInfoList><ChannelInfo/>&#32;x</ChannelInfoList>")), -1);
        const auto r = parseChannelInfoReport(body("<ChannelInfoList><ChannelInfo>&#32;<channelId>1</channelId>"
                                                   "<state>connect</state>&#32;</ChannelInfo></ChannelInfoList>"));
        QVERIFY(r.ok);
        QVERIFY(r.rows[1].has_value());
        QCOMPARE(r.rows[1]->state, 1);
        // An element whose text is blank after decoding has no text.
        QVERIFY(!parseChannelInfoReport(body("<ChannelInfoList><ChannelInfo><channelId>&#32;</channelId>"
                                             "</ChannelInfo></ChannelInfoList>")).ok);
    }

    // Processing instructions and CDATA sections are child nodes too, their
    // TinyXML values matched like a comment's.
    void cameraStatePiAndCdataNodes()
    {
        // An unknown "<?pi?>" has the value "?pi?": no match, type -1.
        QCOMPARE(channelInfoListType(body("<ChannelInfoList><ChannelInfo/><?pi x?></ChannelInfoList>")), -1);
        // A CDATA's raw value: "ChannelInfo" matches (an empty row on ch0).
        const auto cd = parseChannelInfoReport(body("<ChannelInfoList><IOTInfo><channelId>3</channelId></IOTInfo>"
                                                    "<![CDATA[ChannelInfo]]></ChannelInfoList>"));
        QVERIFY(cd.ok);
        QCOMPARE(cd.type, 0);
        QVERIFY(cd.rows[0].has_value());
        QVERIFY(cd.rows[3].has_value());
        // Kept raw: no condensing, no entity decoding.
        QCOMPARE(channelInfoListType(body("<ChannelInfoList><IOTInfo/><![CDATA[ ChannelInfo]]></ChannelInfoList>")),
                 -1);
        // An empty CDATA (value "") matches every tag: IOTInfo is tried first.
        QCOMPARE(channelInfoListType(body("<ChannelInfoList><ChannelInfo/><![CDATA[]]></ChannelInfoList>")), 1);
        // Inside a row, a CDATA whose value is a field's tag fails the report.
        QVERIFY(!parseChannelInfoReport(body("<ChannelInfoList><ChannelInfo><channelId>0</channelId>"
                                             "<![CDATA[state]]></ChannelInfo></ChannelInfoList>")).ok);
        // Reads a CDATA first child raw.
        const auto t = parseChannelInfoReport(body("<ChannelInfoList><ChannelInfo><channelId><![CDATA[2]]>"
                                                   "</channelId><state><![CDATA[connect]]></state>"
                                                   "</ChannelInfo></ChannelInfoList>"));
        QVERIFY(t.ok);
        QVERIFY(t.rows[2].has_value());
        QCOMPARE(t.rows[2]->state, 1);
        QVERIFY(!parseChannelInfoReport(body("<ChannelInfoList><ChannelInfo><channelId><![CDATA[ 2]]>"
                                             "</channelId></ChannelInfo></ChannelInfoList>")).ok);
        QCOMPARE(channelInfoListType(body("<ChannelInfoList><ChannelInfo/><?xml-x a?></ChannelInfoList>")), 1);
        QCOMPARE(channelInfoListType(body("<ChannelInfoList><ChannelInfo/><?xml version=\"1.0\"?></ChannelInfoList>")), 1);
        // A comment holding "<?xml" is still read as a comment.
        const auto kept = parseChannelInfoReport(body("<ChannelInfoList><ChannelInfo><channelId>0</channelId>"
                                                      "<!--<?xml state--></ChannelInfo></ChannelInfoList>"));
        QVERIFY(kept.ok);
        QVERIFY(!parseChannelInfoReport(body("<ChannelInfoList><ChannelInfo><channelId><?p?>2</channelId>"
                                             "</ChannelInfo></ChannelInfoList>")).ok);
    }

    // The 145 tree is read as TinyXML reads it, where a strict XML reader
    // would differ or give up.
    void cameraStateReadAsTinyXml()
    {
        const QByteArray c0("<ChannelInfo><channelId>0</channelId><state>connect</state></ChannelInfo>");
        const auto plain = [](const QByteArray &inner) { return "<body>" + inner + "</body>"; };
        // A: a declaration ends at the first '>' outside its quoted values,
        // so "Chan" after it is text, a ChannelInfo (empty row on ch0).
        const auto a = parseChannelInfoReport(
            plain("<ChannelInfoList>" + c0 + "<?xml version=\"1>\"?>Chan</ChannelInfoList>"));
        QVERIFY(a.ok);
        QCOMPARE(a.type, 0);
        QVERIFY(a.rows[0].has_value());
        QCOMPARE(a.rows[0]->state, 0);
        // B: the same under <body>: the text "ChannelInfoList" is the report.
        const auto b = parseChannelInfoReport(
            plain("<?xml version=\"a>\"?>ChannelInfoList<ChannelInfoList>" + c0 + "</ChannelInfoList>"));
        QVERIFY(b.ok);
        QCOMPARE(b.type, -1);
        QVERIFY(!b.rows[0].has_value());
        // CDATA keeps CR LF raw: 64 pairs are a 128-byte uid, too long.
        QByteArray crlf;
        for (int i = 0; i < 64; ++i)
            crlf += "\r\n";
        QVERIFY(!parseChannelInfoReport(plain("<ChannelInfoList><ChannelInfo><channelId>0</channelId><uid><![CDATA["
                                              + crlf + "]]></uid><state>connect</state></ChannelInfo>"
                                                       "</ChannelInfoList>")).ok);
        QVERIFY(parseChannelInfoReport(plain("<ChannelInfoList><ChannelInfo><channelId>0</channelId><uid>a" + crlf
                                             + "</uid><state>connect</state></ChannelInfo></ChannelInfoList>")).ok);
        // An unknown ends at the first '>': the rest is text.
        for (const QByteArray pi : {QByteArray("<?a>b?>"), QByteArray("<?a b>c?>"), QByteArray("<?a?>"),
                                    QByteArray("<?xml>?>"), QByteArray("<!DOCTYPE x>"), QByteArray("<!x>")}) {
            QCOMPARE(cameraStateOnline(plain("<ChannelInfoList>" + pi + c0 + "</ChannelInfoList>")).size(), 1);
            QCOMPARE(channelInfoListType(plain("<ChannelInfoList>" + c0 + pi + "</ChannelInfoList>")), -1);
            QCOMPARE(cameraStateOnline(plain(pi + "<ChannelInfoList>" + c0 + "</ChannelInfoList>")).size(), 1);
        }
        // An unknown entity loses its '&': "&ChannelInfo" reads "ChannelInfo".
        QCOMPARE(channelInfoListType(plain("<ChannelInfoList><IOTInfo/>&ChannelInfo</ChannelInfoList>")), 0);
        // A bad character reference stops the parse there: the channelId
        // has no text, so the row fails.
        QVERIFY(!parseChannelInfoReport(plain("<ChannelInfoList><ChannelInfo><channelId>&#X31;</channelId>"
                                              "</ChannelInfo></ChannelInfoList>")).ok);
        // A parse error keeps the tree read so far: here the second
        // ChannelInfo is an empty row on ch0.
        const auto partial = parseChannelInfoReport(
            plain("<ChannelInfoList><ChannelInfo><channelId>1</channelId><state>connect</state></ChannelInfo>"
                  "<ChannelInfo></bad>"));
        QVERIFY(partial.ok);
        QCOMPARE(partial.type, 0);
        QCOMPARE(cameraStateOnline(plain("<ChannelInfoList><ChannelInfo><channelId>1</channelId><state>connect"
                                         "</state></ChannelInfo><ChannelInfo></bad>")).size(), 2);
    }

    // A byte order mark or an invalid UTF-8 byte is kept, and lengths are
    // byte counts.
    void cameraStateRawBytes()
    {
        const QByteArray bom("\xEF\xBB\xBF");
        const QByteArray decl("<?xml version=\"1.0\" encoding=\"UTF-8\"?>");
        const auto plain = [](const QByteArray &inner) { return "<body>" + inner + "</body>"; };
        const auto row = [](const QByteArray &ch, const QByteArray &st, const QByteArray &extra = {}) {
            return "<ChannelInfo><channelId>" + ch + "</channelId>" + extra + "<state>" + st
                   + "</state></ChannelInfo>";
        };
        // F1: outside UTF-8 mode text keeps a BOM: a BOM text node in the
        // list matches nothing (type -1), not IOTInfo.
        const auto bomText = parseChannelInfoReport(plain("<ChannelInfoList>" + bom + row("1", "connect")
                                                          + bom + "</ChannelInfoList>"));
        QVERIFY(bomText.ok);
        QCOMPARE(bomText.type, -1);
        QVERIFY(cameraStateOnline(plain("<ChannelInfoList>" + bom + row("1", "connect") + "</ChannelInfoList>"))
                    .isEmpty()); // ch1 only: nothing from ch0 on
        const auto bomState = parseChannelInfoReport(plain("<ChannelInfoList>" + row("1", bom + "connect")
                                                           + "</ChannelInfoList>"));
        QVERIFY(bomState.ok);
        QCOMPARE(bomState.rows[1]->state, 0);
        QVERIFY(!parseChannelInfoReport(plain("<ChannelInfoList>" + row(bom + "1", "connect") + "</ChannelInfoList>")).ok);
        // In UTF-8 mode (a BOM-led document or a declaration) the leading
        // white-space skip drops it from plain text...
        QVERIFY(parseChannelInfoReport(bom + plain("<ChannelInfoList>" + row(bom + "1", "connect")
                                                   + "</ChannelInfoList>")).ok);
        QVERIFY(parseChannelInfoReport(decl + plain("<ChannelInfoList>" + row(bom + "1", "connect")
                                                    + "</ChannelInfoList>")).ok);
        // ...but never from CDATA or a name.
        QVERIFY(!parseChannelInfoReport(decl + plain("<ChannelInfoList>" + row("<![CDATA[" + bom + "1]]>", "connect")
                                                     + "</ChannelInfoList>")).ok);
        QVERIFY(!parseChannelInfoReport(plain("<" + bom + "ChannelInfoList>" + row("1", "connect") + "</" + bom
                                              + "ChannelInfoList>")).ok);
        // F2: invalid UTF-8 counts byte for byte: 11 or 20 bytes of 0xB0
        // fit devName's 32-byte buffer.
        QVERIFY(parseChannelInfoReport(plain("<ChannelInfoList>" + row("1", "connect", "<devName>" + QByteArray(11, '\xB0')
                                                                                         + "</devName>")
                                             + "</ChannelInfoList>")).ok);
        QVERIFY(parseChannelInfoReport(plain("<ChannelInfoList>" + row("1", "connect", "<devName>" + QByteArray(20, '\xB0')
                                                                                         + "</devName>")
                                             + "</ChannelInfoList>")).ok);
        // A name cut mid-character: 30 bytes + E4 B8 is 32 bytes, too long.
        QByteArray cut;
        for (int i = 0; i < 10; ++i)
            cut += "\xE4\xB8\xAD";
        cut += "\xE4\xB8";
        QVERIFY(!parseChannelInfoReport(plain("<ChannelInfoList>" + row("0", "connect", "<devName>" + cut + "</devName>")
                                              + "</ChannelInfoList>")).ok);
        QByteArray fits;
        for (int i = 0; i < 10; ++i)
            fits += "\xE4\xB8\xAD";
        QVERIFY(parseChannelInfoReport(plain("<ChannelInfoList>" + row("0", "connect", "<devName>" + fits + "\xE4</devName>")
                                             + "</ChannelInfoList>")).ok); // 31 bytes
        // A character reference: UTF-8 bytes in UTF-8 mode, one truncated
        // byte otherwise (&#x163; is then 'c').
        QCOMPARE(parseChannelInfoReport(plain("<ChannelInfoList>" + row("1", "&#x163;onnect") + "</ChannelInfoList>"))
                     .rows[1]->state, 1);
        QCOMPARE(parseChannelInfoReport(decl + plain("<ChannelInfoList>" + row("1", "&#x163;onnect")
                                                     + "</ChannelInfoList>")).rows[1]->state, 0);
    }

    // Named ChannelInfoList it is the (empty, type -1) report; otherwise
    // skipped.
    void cameraStateNodeUnderBody()
    {
        const QByteArray list("<ChannelInfoList><ChannelInfo><channelId>0</channelId><state>connect</state>"
                              "</ChannelInfo></ChannelInfoList>");
        const auto named = parseChannelInfoReport(body("<!--ChannelInfoList-->" + list));
        QVERIFY(named.ok);
        QCOMPARE(named.type, -1);
        QVERIFY(!named.rows[0].has_value());
        QVERIFY(cameraStateOnline(body("<!--channelinfolist-->" + list)).isEmpty());
        QCOMPARE(channelInfoListType(body("ChannelInfoList" + list)), -1);
        // Any other comment or text is skipped.
        QCOMPARE(cameraStateOnline(body("<!--note-->" + list)).size(), 1);
        QCOMPARE(cameraStateOnline(body("junk" + list)).size(), 1);
        QCOMPARE(cameraStateOnline(body("<?ChannelInfoList?>" + list)).size(), 1); // value "?ChannelInfoList?"
        // A later list that fails drops the message.
        QVERIFY(!parseChannelInfoReport(body(list + "<ChannelInfoList><ChannelInfo><channelId>x</channelId>"
                                                    "</ChannelInfo></ChannelInfoList>")).ok);
        // 12 lists fit the receive buffer, a 13th doesn't.
        QByteArray twelve;
        for (int i = 0; i < 12; ++i)
            twelve += list;
        QVERIFY(parseChannelInfoReport(body(twelve)).ok);
        QVERIFY(!parseChannelInfoReport(body(twelve + list)).ok);
    }

    // Channels 0, 1... come out Up to the first one missing.
    void cameraStateStopsAtFirstMissingChannel()
    {
        const QByteArray gap = body("<ChannelInfoList><ChannelInfo><channelId>0</channelId><state>connect</state>"
                                    "</ChannelInfo><ChannelInfo><channelId>2</channelId><state>connect</state>"
                                    "</ChannelInfo></ChannelInfoList>");
        const auto online = cameraStateOnline(gap);
        QCOMPARE(online.size(), 1);
        QVERIFY(online.value(0));
        QVERIFY(!online.contains(2));
        QCOMPARE(sdkChannelRows(parseChannelInfoReport(gap)).size(), 1);
        QVERIFY(cameraStateOnline(body("<ChannelInfoList><ChannelInfo><channelId>1</channelId>"
                                       "<state>connect</state></ChannelInfo></ChannelInfoList>")).isEmpty());
    }

    // Dropped, the rest kept.
    void cameraStateChannel64Dropped()
    {
        const auto r = parseChannelInfoReport(body("<ChannelInfoList><ChannelInfo><channelId>0</channelId>"
                                                   "<state>connect</state></ChannelInfo><ChannelInfo>"
                                                   "<channelId>64</channelId><state>connect</state></ChannelInfo>"
                                                   "</ChannelInfoList>"));
        QVERIFY(r.ok);
        QCOMPARE(r.type, 0);
        QCOMPARE(sdkChannelRows(r).size(), 1);
        QCOMPARE(cameraStateOnline(body("<ChannelInfoList><ChannelInfo><channelId>64</channelId>"
                                        "<state>connect</state></ChannelInfo></ChannelInfoList>")).size(), 0);
    }

    void ipcAsGetIsIpcSaysIt()
    {
        for (int t : {2, 4, 6, 7})
            QVERIFY(sdkIsIpc(t, 16));
        for (int t : {1, 3, 5, 8, 0x7e})
            QVERIFY(!sdkIsIpc(t, 1));
        for (int t : {0, 9, 10, 11, 12, 13, 14}) {
            QVERIFY(sdkIsIpc(t, 1));
            QVERIFY(!sdkIsIpc(t, 4));
        }
    }

    void pushIsHealthyOnlyOnceAReportParsed()
    {
        QVERIFY(!pushSessionHealthy(true, 200, false)); // a 200 alone isn't enough
        QVERIFY(pushSessionHealthy(true, 200, true));
        QVERIFY(!pushSessionHealthy(false, 200, true));
        QVERIFY(!pushSessionHealthy(true, 0, true));   // no answer
        QVERIFY(!pushSessionHealthy(true, 400, true)); // refused
        QVERIFY(!pushSessionHealthy(true, -1, true));  // not sent
    }

    void aiSuppressesMotion()
    {
        DetectionTable t;
        api::DetectionState s;
        s.motion = true;
        s.person = true;
        QCOMPARE(t.apply(1, 0, s), QStringList({QStringLiteral("person")}));
        // AI ends, motion goes on: no motion event for the same activity.
        s.person = false;
        QVERIFY(t.apply(1, 0, s).isEmpty());
        // Everything clears, then motion alone is a new event.
        QVERIFY(t.apply(1, 0, {}).isEmpty());
        api::DetectionState m;
        m.motion = true;
        QCOMPARE(t.apply(1, 0, m), QStringList({QStringLiteral("motion")}));
        // Face and package count as AI; a visitor stands alone.
        api::DetectionState f;
        f.motion = true;
        f.face = true;
        f.visitor = true;
        QCOMPARE(t.apply(1, 1, f), QStringList({QStringLiteral("face"), QStringLiteral("visitor")}));
    }

    void pollAndPushGiveOneEvent()
    {
        DetectionTable t;
        // The push sees a person on channel 4 of host 7 ...
        AlarmStore store;
        store.apply(rowsOf(eventList(eventRow(4, "MD", "people"))));
        QCOMPARE(t.apply(7, 4, detectionFromBits(store.channelBits(4))),
                 QStringList({QStringLiteral("person")}));
        // ... then the HTTP poll reads the same: nothing new.
        api::DetectionState poll;
        poll.motion = true;
        poll.person = true;
        QVERIFY(t.apply(7, 4, poll).isEmpty());
        // Another camera is its own.
        QCOMPARE(t.apply(7, 5, poll), QStringList({QStringLiteral("person")}));
    }

    void handoverToPushStartsOver()
    {
        DetectionTable t;
        api::DetectionState person;
        person.motion = true;
        person.person = true;
        // A poll started at this generation ...
        const quint64 pollGen = t.generation(7);
        QCOMPARE(t.applyAt(7, 0, person, pollGen), QStringList({QStringLiteral("person")}));
        const quint64 secondPoll = t.generation(7);
        // ... then the alarm reports start (192 answered 200): a new person
        // reported by wire 33 is an event, though the poll's reading had one.
        t.resetHost(7);
        QCOMPARE(t.apply(7, 0, person), QStringList({QStringLiteral("person")}));
        // A poll that began before the switch and ends after the 33 is
        // dropped: it doesn't write its old reading back.
        QVERIFY(t.applyAt(7, 0, {}, secondPoll).isEmpty());
        QVERIFY(t.value(7, 0).person);
        // Other hosts keep their rows and generation.
        QCOMPARE(t.applyAt(8, 0, person, t.generation(8)), QStringList({QStringLiteral("person")}));
        t.resetHost(7);
        QVERIFY(t.value(8, 0).person);
    }

    void handoverBackToPollStartsOver()
    {
        DetectionTable t;
        api::DetectionState person;
        person.motion = true;
        person.person = true;
        // The push had a person; the session drops and the poll takes over.
        QCOMPARE(t.apply(7, 0, person), QStringList({QStringLiteral("person")}));
        t.resetHost(7);
        QVERIFY(!t.value(7, 0).person);
        // The poll's first reading starts from nothing (EventManager merges
        // a repeat within its window).
        QCOMPARE(t.applyAt(7, 0, person, t.generation(7)), QStringList({QStringLiteral("person")}));
    }

    void pollFallsBackWhenPushIsNotHealthy()
    {
        // No session, or the start-alarm-report got an error or no answer:
        // the poll asks everything.
        DetectionPollPlan p = detectionPollPlan(false, false);
        QVERIFY(p.detections && p.channelStatus);
        p = detectionPollPlan(false, true); // a 145 came, but the session isn't healthy
        QVERIFY(p.detections && p.channelStatus);
        // Healthy: no detection reads; camera state only until a 145 came.
        p = detectionPollPlan(true, false);
        QVERIFY(!p.detections && p.channelStatus);
        p = detectionPollPlan(true, true);
        QVERIFY(!p.detections && !p.channelStatus);
        // The safety net: 192 answered 200 but no wire-33 report has parsed
        // on the session yet (or none ever will): the poll keeps going.
        p = detectionPollPlan(pushSessionHealthy(true, 200, false), true);
        QVERIFY(p.detections && p.channelStatus);
        p = detectionPollPlan(pushSessionHealthy(true, 200, true), false);
        QVERIFY(!p.detections && p.channelStatus);
    }

    void pollLeavesPushOnlyTypesAlone()
    {
        // The start-alarm-report wasn't answered with 200, so the poll keeps
        // running while wire-33 reports still arrive: a package the report
        // raised isn't cleared by the poll and raised again by the next one.
        DetectionTable t;
        api::DetectionState pushed;
        pushed.package = true;
        pushed.visitor = true;
        QCOMPARE(t.apply(7, 0, pushed), QStringList({QStringLiteral("package"), QStringLiteral("visitor")}));
        api::DetectionState poll; // nothing the poll can see
        QVERIFY(t.apply(7, 0, withPushOnlyTypes(poll, t.value(7, 0))).isEmpty());
        QVERIFY(t.value(7, 0).package && t.value(7, 0).visitor);
        QVERIFY(t.apply(7, 0, pushed).isEmpty()); // the next report: nothing new
        // The poll still drives the types it reads.
        poll.motion = true;
        poll.person = true;
        QCOMPARE(t.apply(7, 0, withPushOnlyTypes(poll, t.value(7, 0))), QStringList({QStringLiteral("person")}));
        QVERIFY(t.value(7, 0).package);
    }
};

QTEST_GUILESS_MAIN(TestAlarmPush)
#include "test_alarm_push.moc"
