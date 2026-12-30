#include "device/EventManager.h"
#include "protocol/BaichuanFeatures.h"
#include "protocol/BcCrypto.h"
#include <QDateTime>
#include "media/AudioFileCodec.h"
#include "protocol/BaichuanTalk.h"
#include "media/VoiceChanger.h"
#include "media/TalkEchoCanceller.h"

#include <QtTest>
#include <QTemporaryDir>
#include <cmath>

using namespace rl::bcfeatures;

class TestFeatures : public QObject
{
    Q_OBJECT
private slots:
    // Reply captured from an RLN8-410 channel (cmd 296).
    void talkAbilityParsesDeviceReply()
    {
        // RLN8-410 channel 0, cmd 10 (2026-12-10).
        const QByteArray xml =
            "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<TalkAbility version=\"1.1\">\n"
            "<duplexList>\n<duplex>FDX</duplex>\n</duplexList>\n<audioStreamModeList>\n"
            "<audioStreamMode>followVideoStream</audioStreamMode>\n"
            "<audioStreamMode>mixAudioStream</audioStreamMode>\n</audioStreamModeList>\n"
            "<audioConfigList>\n<audioConfig>\n<priority>0</priority>\n<audioType>adpcm</audioType>\n"
            "<sampleRate>16000</sampleRate>\n<samplePrecision>16</samplePrecision>\n"
            "<lengthPerEncoder>1024</lengthPerEncoder>\n<soundTrack>mono</soundTrack>\n"
            "</audioConfig>\n</audioConfigList>\n</TalkAbility>\n</body>\n";
        const auto a = rl::bctalk::parseTalkAbility(xml);
        QCOMPARE(a.duplex, QStringList{QStringLiteral("FDX")});
        QCOMPARE(a.audioStreamModes, (QStringList{QStringLiteral("followVideoStream"), QStringLiteral("mixAudioStream")}));
        QCOMPARE(a.configs.size(), 1);
        QCOMPARE(a.configs[0].audioType, QStringLiteral("adpcm"));
        QCOMPARE(a.configs[0].sampleRate, 16000);
        QCOMPARE(a.configs[0].lengthPerEncoder, 1024);
        QCOMPARE(a.configs[0].soundTrack, QStringLiteral("mono"));
        QCOMPARE(rl::bctalk::talkBlockBytes(a.configs[0]), 2048);
        const QByteArray body = rl::bctalk::talkConfigBody(3, QStringLiteral("FDX"), QStringLiteral("mixAudioStream"), a.configs[0]);
        QVERIFY(body.contains("<TalkConfig version=\"1.1\">\n<channelId>3</channelId>\n<duplex>FDX</duplex>\n"
                              "<audioStreamMode>mixAudioStream</audioStreamMode>\n<audioConfig>\n"
                              "<audioType>adpcm</audioType>\n<sampleRate>16000</sampleRate>\n"
                              "<samplePrecision>16</samplePrecision>\n<lengthPerEncoder>1024</lengthPerEncoder>\n"
                              "<soundTrack>mono</soundTrack>\n</audioConfig>\n</TalkConfig>"));
        QVERIFY(rl::bctalk::talkStreamExtension(3).contains("<binaryData>1</binaryData>\n<channelId>3</channelId>"));
    }

    // Each voice does what its name says, at both talk sample rates.
    void voiceChangerVoices_data()
    {
        QTest::addColumn<int>("rate");
        QTest::newRow("16 kHz") << 16000;
        QTest::newRow("8 kHz") << 8000;
    }
    void voiceChangerVoices()
    {
        QFETCH(int, rate);
        using VC = rl::VoiceChanger;
        auto level = [&](const QVector<qint16> &x, double f) {
            double re = 0, im = 0;
            for (int i = 0; i < x.size(); ++i) {
                re += x[i] * std::cos(2 * M_PI * f * i / rate);
                im += x[i] * std::sin(2 * M_PI * f * i / rate);
            }
            return 2 * std::hypot(re, im) / x.size();
        };
        auto peakHz = [&](const QVector<qint16> &x) {
            double bestF = 0, best = -1;
            for (int f = 200; f <= 3000; f += 5)
                if (const double l = level(x, f); l > best) {
                    best = l;
                    bestF = f;
                }
            return bestF;
        };
        // One second of a tone in talk-sized chunks; the second half is kept.
        auto run = [&](VC::Voice voice, double hz) {
            VC vc(rate);
            QVector<qint16> all;
            for (int at = 0; at < rate; at += 1024) {
                QVector<qint16> b(1024);
                for (int i = 0; i < b.size(); ++i)
                    b[i] = qint16(9000 * std::sin(2 * M_PI * hz * (at + i) / rate));
                vc.process(b.data(), int(b.size()), voice);
                all += b;
            }
            return all.mid(rate / 2, rate / 2);
        };
        QCOMPARE(peakHz(run(VC::Original, 1000)), 1000.0);
        QVERIFY(qAbs(peakHz(run(VC::Deep, 1000)) - 720.0) <= 30.0);
        QVERIFY(qAbs(peakHz(run(VC::Squeaky, 1000)) - 1700.0) <= 45.0);
        const auto robot = run(VC::Robot, 1000); // the tone splits in two
        QVERIFY(level(robot, 1000) < level(robot, 945) / 5);
        QVERIFY(level(robot, 1000) < level(robot, 1055) / 5);
        QVERIFY(level(run(VC::WalkieTalkie, 100), 100) < level(run(VC::WalkieTalkie, 1000), 1000) / 2);

        // A short click comes back in the cave, and only there; silence after
        // changing the voice stays silent.
        VC vc(rate);
        auto echo = [&](VC::Voice voice) {
            QVector<qint16> b(rate / 2, 0);
            b[0] = 20000;
            vc.process(b.data(), int(b.size()), voice);
            int loudest = 0;
            for (int i = rate / 10; i < b.size(); ++i)
                loudest = qMax(loudest, qAbs(int(b[i])));
            return loudest;
        };
        QVERIFY(echo(VC::Cave) > 5000);
        QCOMPARE(echo(VC::Deep), 0);

        // Shouting never wraps around, and stereo sides stay apart.
        for (int v = VC::Original; v < VC::VoiceCount; ++v) {
            VC st(rate, 2);
            QVector<qint16> b(4096, 0);
            for (int i = 0; i < b.size(); i += 2)
                b[i] = (i / 40) % 2 ? 32767 : -32768;
            st.process(b.data(), int(b.size()), VC::Voice(v));
            for (int i = 1; i < b.size(); i += 2)
                QCOMPARE(b[i], qint16(0));
        }
    }

    // A near end that is only the far end's (40 ms late) echo comes out much quieter.
    void talkEchoCancellerRemovesOurVoice()
    {
        if (!rl::TalkEchoCanceller::available())
            QSKIP("built without webrtc-audio-processing");
        rl::TalkEchoCanceller aec(16000, 1);
        quint32 seed = 1;
        double inE = 0, outE = 0;
        QVector<qint16> history(640, 0); // the echo reaches the mic 40 ms later
        for (int b = 0; b < 120; ++b) { // ~7.7 s of 2048-byte frames
            QByteArray farEnd(2048, Qt::Uninitialized), nearEnd(2048, Qt::Uninitialized);
            auto *f = reinterpret_cast<qint16 *>(farEnd.data());
            auto *n = reinterpret_cast<qint16 *>(nearEnd.data());
            for (int i = 0; i < 1024; ++i) {
                seed = seed * 1103515245u + 12345u;
                f[i] = qint16(int((seed >> 16) & 0x3fff) - 0x2000);
                history.append(f[i]);
                n[i] = qint16(history.takeFirst() / 2);
            }
            const QByteArray out = aec.process(nearEnd, farEnd);
            if (b >= 90) {
                const auto *o = reinterpret_cast<const qint16 *>(out.constData());
                for (int i = 0; i < out.size() / 2; ++i)
                    outE += double(o[i]) * o[i];
                for (int i = 0; i < 1024; ++i)
                    inE += double(n[i]) * n[i];
            }
        }
        QVERIFY2(outE < inE / 10, qPrintable(QString::number(10 * std::log10(inE / qMax(outE, 1.0)))));
    }

    void talkMixFrameSplitsNearAndFar()
    {
        // Header + extra header of a frame the RLN8-410 sent back (2026-12-10).
        QByteArray f = QByteArray::fromHex(
            "30316463483236340010000028000000bcb0b4f059000000f92300020400"
            "4e4f4e450304000000000004040000080000050400000800000604000008"
            "00000000");
        QCOMPARE(f.size(), 64);
        f += QByteArray(2048, '\x11') + QByteArray(2048, '\x22');
        rl::bctalk::MixFrame mf;
        QVERIFY(rl::bctalk::parseMixFrame(f, &mf));
        QCOMPARE(mf.nearEnd, QByteArray(2048, '\x11'));
        QCOMPARE(mf.farEnd, QByteArray(2048, '\x22'));
        QVERIFY(!rl::bctalk::parseMixFrame(f.left(100), &mf));
        QVERIFY(!rl::bctalk::parseMixFrame(QByteArray("01wb") + QByteArray(100, '\0'), &mf));
    }

    void talkFrameFollowsTheSdk()
    {
        // Two 1024-sample blocks: header, state carried.
        QByteArray pcm(4096, '\0');
        for (int i = 0; i < 2048; ++i) {
            const qint16 v = qint16(8000 * std::sin(i * 0.05));
            pcm[2 * i] = char(v & 0xff);
            pcm[2 * i + 1] = char((v >> 8) & 0xff);
        }
        int valpred = 0, index = 0;
        const QByteArray f1 = rl::bctalk::talkAudioFrame(pcm.left(2048), valpred, index);
        const int vp1 = valpred, ix1 = index;
        const QByteArray f2 = rl::bctalk::talkAudioFrame(pcm.mid(2048), valpred, index);
        QCOMPARE(f1.size(), 16 + 512);
        QCOMPARE(f1.left(4), QByteArray("01wb"));
        QCOMPARE(quint8(f1[4]) | (quint8(f1[5]) << 8), 520);
        QCOMPARE(quint8(f1[6]) | (quint8(f1[7]) << 8), 520);
        QCOMPARE(QByteArray(f1.constData() + 8, 4), QByteArray("\x00\x01\x02\x00", 4)); // (512/2+2) & 0xff
        QCOMPARE(QByteArray(f1.constData() + 12, 4), QByteArray(4, '\0'));             // state at open
        QCOMPARE(qint16(quint8(f2[12]) | (quint8(f2[13]) << 8)), qint16(vp1));
        QCOMPARE(quint8(f2[14]) | (quint8(f2[15]) << 8), ix1);
        // Same coder as the file import, state kept across blocks.
        QCOMPARE(f1.mid(16) + f2.mid(16), rl::audiofile::adpcmEncode(pcm));
    }

    void dayNightThresholdParsesDeviceReply()
    {
        const QByteArray xml = R"(<?xml version="1.0" encoding="UTF-8" ?>
<body>
<DayNightThreshold version="1.1">
<channelId>0</channelId>
<threshold>custom</threshold>
<stat>night</stat>
<thresholdval>
<min>0</min>
<max>100</max>
<cur>50</cur>
</thresholdval>
</DayNightThreshold>
</body>)";
        const QVariantMap m = parseDayNightThreshold(xml);
        QCOMPARE(m.value("mode").toString(), QString("custom"));
        QCOMPARE(m.value("state").toString(), QString("night"));
        QCOMPARE(m.value("min").toInt(), 0);
        QCOMPARE(m.value("max").toInt(), 100);
        QCOMPARE(m.value("cur").toInt(), 50);
        QCOMPARE(m.value("modes").toStringList(), QStringList({"default", "custom"}));
        QVERIFY(!m.contains("schedule"));
    }

    void dayNightThresholdBuildsAppRequest()
    {
        QCOMPARE(buildDayNightThreshold(3, {{"mode", "custom"}, {"cur", 35}}),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><DayNightThreshold version=\"1.1\"><channelId>3</channelId>"
                            "<threshold>custom</threshold><thresholdVal><cur>35</cur>"
                            "</thresholdVal></DayNightThreshold></body>\n"));
        const QVariantMap sch{{"dayStartHour", 6}, {"dayStartMinute", 30},
                              {"nightStartHour", 19}, {"nightStartMinute", 0}};
        const QByteArray x = buildDayNightThreshold(0, {{"mode", "schedule"}, {"cur", 50}, {"schedule", sch}});
        QVERIFY(x.contains("<threshold>schedule</threshold>"));
        QVERIFY(x.contains("<schedule><dayStartHour>6</dayStartHour><dayStartMinute>30</dayStartMinute>"
                           "<nightStartHour>19</nightStartHour><nightStartMinute>0</nightStartMinute></schedule>"));
        // Round trip through the parser.
        const QVariantMap back = parseDayNightThreshold(x);
        QCOMPARE(back.value("schedule").toMap().value("dayStartMinute").toInt(), 30);
        QVERIFY(readBackMatches("dayNightThreshold", {{"mode", "schedule"}, {"cur", 50}, {"schedule", sch}}, back));
        QVERIFY(!readBackMatches("dayNightThreshold", {{"cur", 51}}, back));
    }

    void shelterTrackMasksRoundTrip()
    {
        const qint64 tx = (320LL << 16) | 1280, ty = (180LL << 16) | 720;
        const qint64 tw = (640LL << 16) | 1280, th = (360LL << 16) | 720;
        const QByteArray reply = QByteArray(R"(<body><Shelter version="1.1"><channelId>0</channelId>
<enable>0</enable><shelterList/><maxNum>4</maxNum><trackEnable>1</trackEnable><maxTrackShelterNum>3</maxTrackShelterNum>
<trackShelterList><trackShelter><name>Gate</name><enable>1</enable><layer>0</layer><color>0</color>
<topLeftX>)") + QByteArray::number(tx) + "</topLeftX><topLeftY>" + QByteArray::number(ty)
            + "</topLeftY><width>" + QByteArray::number(tw) + "</width><height>" + QByteArray::number(th)
            + R"(</height><pPos>1200</pPos><tPos>40</tPos><zPos>7</zPos></trackShelter>
<trackShelter><name></name><enable>0</enable><topLeftX>0</topLeftX><topLeftY>0</topLeftY><width>0</width><height>0</height>
<pPos>0</pPos><tPos>0</tPos><zPos>0</zPos></trackShelter></trackShelterList></Shelter></body>)";
        const QVariantMap m = parseShelter(reply);
        QCOMPARE(m.value("mode").toString(), QString("track"));
        QCOMPARE(m.value("maxTrackNum").toInt(), 3);
        const QVariantList t = m.value("trackMasks").toList();
        QCOMPARE(t.size(), 2);
        const QVariantMap gate = t.at(0).toMap();
        QCOMPARE(gate.value("name").toString(), QString("Gate"));
        QVERIFY(gate.value("valid").toBool());
        QVERIFY(!t.at(1).toMap().value("valid").toBool());
        QCOMPARE(gate.value("x").toDouble(), 0.25);
        QCOMPARE(gate.value("h").toDouble(), 0.5);
        QCOMPARE(gate.value("pPos").toLongLong(), 1200LL);

        // Apply: the kept mask echoes its raw values, the new one is packed
        // on the editor's reference; exactly maxTrackShelterNum slots.
        QVariantMap added{{"name", "Unnamed"}, {"enable", 1}, {"x", 0.5}, {"y", 0.0}, {"w", 0.25}, {"h", 0.5},
                          {"pPos", 10}, {"tPos", 20}, {"zPos", 3}};
        QVariantMap v = m;
        v.insert("mode", "track");
        v.insert("masks", QVariantList{});
        v.insert("trackMasks", QVariantList{gate, added});
        v.insert("refW", 800);
        v.insert("refH", 450);
        const QByteArray x = buildShelter(0, v);
        QVERIFY(x.contains("<enable>0</enable><ShelterList><Shelter><id>0</id><enable>0</enable></Shelter>"));
        QVERIFY(x.contains("<trackEnable>1</trackEnable>"));
        QVERIFY(x.contains(QByteArray("<trackShelter><name>Gate</name><enable>1</enable><topLeftX>")
                           + QByteArray::number(tx) + "</topLeftX>"));
        QVERIFY(x.contains(QByteArray("<trackShelter><name>Unnamed</name><enable>1</enable><topLeftX>")
                           + QByteArray::number((400LL << 16) | 800) + "</topLeftX><topLeftY>"
                           + QByteArray::number(450LL) + "</topLeftY><width>"
                           + QByteArray::number((200LL << 16) | 800) + "</width><height>"
                           + QByteArray::number((225LL << 16) | 450)
                           + "</height><pPos>10</pPos><tPos>20</tPos><zPos>3</zPos></trackShelter>"));
        QVERIFY(x.contains("<trackShelter><name></name><enable>0</enable><topLeftX>0</topLeftX><topLeftY>0</topLeftY>"
                           "<width>0</width><height>0</height><pPos>0</pPos><tPos>0</tPos><zPos>0</zPos></trackShelter>"
                           "</trackShelterList>"));
        QCOMPARE(x.count("<trackShelter>"), 3);

        // Cmd 545: position first, then the packed rectangle; no channel tag.
        const QByteArray mv = trackAreaBody(gate);
        QVERIFY(mv.contains(QByteArray("<body><trackShelter version=\"1.1\"><pPos>1200</pPos><tPos>40</tPos><zPos>7</zPos><topLeftX>")
                            + QByteArray::number(tx) + "</topLeftX><topLeftY>" + QByteArray::number(ty)
                            + "</topLeftY><width>" + QByteArray::number(tw) + "</width><height>"
                            + QByteArray::number(th) + "</height></trackShelter></body>"));

        // Read-back: names of the enabled, valid masks.
        QVERIFY(readBackMatches("privacyMask", {{"mode", "track"}, {"trackMasks", QVariantList{gate}}}, m));
        QVERIFY(!readBackMatches("privacyMask", {{"mode", "track"}, {"trackMasks", QVariantList{gate, added}}}, m));

        // Cmd 433, as the screen reads it.
        const QVariantMap pos = parsePtzPosition("<body><ptzCurPos><pPos>5</pPos><tPos>6</tPos><zPos>7</zPos></ptzCurPos></body>");
        QCOMPARE(pos.value("tPos").toInt(), 6);
        QVERIFY(parsePtzPosition("<body><ptzCurPos/></body>").isEmpty());
    }

    // Reply captured from an RLN8-410 channel with no masks (cmd 52).
    void shelterParsesEmptyDeviceReply()
    {
        const QByteArray xml = R"(<?xml version="1.0" encoding="UTF-8" ?>
<body>
<Shelter version="1.1">
<channelId>0</channelId>
<separateCfg>
<shelter>0</shelter>
</separateCfg>
<logicChannel>0</logicChannel>
<enable>0</enable>
<shelterList />
</Shelter>
</body>)";
        const QVariantMap m = parseShelter(xml);
        QCOMPARE(m.value("mode").toString(), QString("disable"));
        QCOMPARE(m.value("masks").toList().size(), 0);
        QCOMPARE(m.value("maxNum").toInt(), 0);
        QCOMPARE(m.value("modes").toStringList(), QStringList({"disable", "normal"}));
    }

    void shelterPacksCoordinatesLikeTheApp()
    {
        const QVariantList masks{QVariantMap{{"x", 0.25}, {"y", 0.5}, {"w", 0.5}, {"h", 0.25}},
                                 QVariantMap{{"x", 0.0}, {"y", 0.0}, {"w", 0.0}, {"h", 0.0}}};
        const QByteArray x = buildShelter(2, {{"mode", "normal"}, {"masks", masks}, {"maxNum", 4}});
        // (value << 16) | reference, on a 1280x720 reference frame.
        QVERIFY(x.startsWith("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><Shelter version=\"1.1\"><logicChannel>0</logicChannel><channelId>2</channelId>"
                             "<enable>1</enable><ShelterList>"));
        QVERIFY(x.contains(QByteArray("<Shelter><id>0</id><enable>1</enable><topLeftX>")
                           + QByteArray::number((320LL << 16) | 1280) + "</topLeftX><topLeftY>"
                           + QByteArray::number((360LL << 16) | 720) + "</topLeftY><width>"
                           + QByteArray::number((640LL << 16) | 1280) + "</width><height>"
                           + QByteArray::number((180LL << 16) | 720) + "</height></Shelter>"));
        QVERIFY(x.contains("<Shelter><id>1</id><enable>0</enable></Shelter>"));
        // Exactly maxNum slots go out.
        QVERIFY(x.contains("<Shelter><id>3</id><enable>0</enable></Shelter></ShelterList>"));
        QVERIFY(!x.contains("<id>4</id>"));
        const QByteArray eight = buildShelter(0, {{"mode", "normal"}, {"masks", masks}, {"maxNum", 8}});
        QVERIFY(eight.contains("<id>7</id>") && !eight.contains("<id>8</id>"));
        // The writer stops at 16 slots, and sends none when maxNum is 0.
        const QByteArray many = buildShelter(0, {{"mode", "normal"}, {"masks", masks}, {"maxNum", 40}});
        QVERIFY(many.contains("<id>15</id>") && !many.contains("<id>16</id>"));
        const QByteArray none = buildShelter(0, {{"mode", "normal"}, {"masks", masks}});
        QVERIFY(none.contains("<ShelterList></ShelterList>"));
        // A caller-given reference (the editor's size) is packed as is.
        const QByteArray ref = buildShelter(0, {{"mode", "normal"}, {"masks", masks}, {"maxNum", 1},
                                                {"refW", 800}, {"refH", 450}});
        QVERIFY(ref.contains(QByteArray("<topLeftX>") + QByteArray::number((200LL << 16) | 800) + "</topLeftX>"));
        QVERIFY(x.endsWith("</ShelterList><trackEnable>0</trackEnable><trackShelterList></trackShelterList></Shelter></body>\n"));

        // A reply carrying the same packed values reads back as the same fractions.
        QByteArray reply = x;
        reply.replace("ShelterList", "shelterList");
        const QVariantMap back = parseShelter(reply);
        QCOMPARE(back.value("mode").toString(), QString("normal"));
        QCOMPARE(back.value("masks").toList().size(), 1);
        const QVariantMap r = back.value("masks").toList().first().toMap();
        QCOMPARE(r.value("x").toDouble(), 0.25);
        QCOMPARE(r.value("h").toDouble(), 0.25);
        QVERIFY(!readBackMatches("privacyMask", {{"mode", "normal"}, {"masks", masks}}, back)); // reply has no maxNum
        QVariantMap backWithMax = back;
        backWithMax.insert("maxNum", 4);
        QVERIFY(readBackMatches("privacyMask", {{"mode", "normal"}, {"masks", masks}}, backWithMax));
    }

    void shelterClampsToFrameAndKeepsTrackMasks()
    {
        const QVariantList masks{QVariantMap{{"x", 0.9}, {"y", 0.0}, {"w", 0.5}, {"h", 1.0}}};
        const QVariantList tracks{QVariantMap{{"name", "Gate"}, {"enable", "1"}, {"pPos", "120"}}};
        const QByteArray x = buildShelter(0, {{"mode", "normal"}, {"masks", masks}, {"trackMasks", tracks},
                                              {"maxNum", 1}, {"maxTrackNum", 2}});
        QVERIFY(x.contains(QByteArray("<width>") + QByteArray::number((128LL << 16) | 1280) + "</width>"));
        QVERIFY(x.contains("<trackShelter><name>Gate</name><enable>1</enable>"));
        QVERIFY(x.contains("<pPos>120</pPos>"));
        // maxTrackShelterNum slots; none when the camera reported no maximum.
        QCOMPARE(x.count("<trackShelter>"), 2);
        const QByteArray none = buildShelter(0, {{"mode", "normal"}, {"masks", masks}, {"trackMasks", tracks}, {"maxNum", 1}});
        QVERIFY(none.contains("<trackShelterList></trackShelterList>"));
    }

    void disablingSendsNoEnable()
    {
        const QByteArray x = buildShelter(0, {{"mode", "disable"}, {"masks", QVariantList{}}, {"maxNum", 4}});
        QVERIFY(x.contains("<enable>0</enable><ShelterList><Shelter><id>0</id><enable>0</enable></Shelter>"));
    }

    // No camera here answers cmd 863.
    void nightVisionModeFollowsTheSdk()
    {
        const QByteArray xml = R"(<?xml version="1.0" encoding="UTF-8" ?>
<body><NightVisionMode version="1.1"><mode>detect</mode>
<modeList><item>detect</item><item>fullColor</item><item>infrared</item><item>custom</item></modeList>
</NightVisionMode></body>)";
        const QVariantMap m = parseNightVisionMode(xml);
        QCOMPARE(m.value("mode").toString(), QString("detect"));
        QCOMPARE(m.value("modes").toStringList(),
                 QStringList({"detect", "fullColor", "infrared", "custom"}));
        QCOMPARE(buildNightVisionMode(3, {{"mode", "fullColor"}}),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><NightVisionMode version=\"1.1\">"
                            "<mode>fullColor</mode></NightVisionMode></body>\n"));
        QVERIFY(readBackMatches("nightVisionMode", {{"mode", "detect"}}, m));
        QVERIFY(!readBackMatches("nightVisionMode", {{"mode", "infrared"}}, m));
    }

    // Battery state for the Recording page: batteryInfo 253, batteryMode 626,
    // adapterWorkMode 771.
    void batteryStateFollowsTheSdk()
    {
        const QVariantMap bi = parseBatteryInfo(
            R"(<body><BatteryInfo version="1.1"><channelId>0</channelId><chargeStatus>charging</chargeStatus>)"
            R"(<batteryPercent>80</batteryPercent><powerSupplyStatus>Normal</powerSupplyStatus></BatteryInfo></body>)");
        QCOMPARE(bi.value("powerSupplyStatus").toString(), QString("normal"));
        QVERIFY(bi.value("hasPowerSupplyStatus").toBool());
        const QVariantMap bi2 = parseBatteryInfo(
            R"(<body><BatteryInfo version="1.1"><batteryPercent>80</batteryPercent></BatteryInfo></body>)");
        QCOMPARE(bi2.value("powerSupplyStatus").toString(), QString("unknown"));
        QVERIFY(!bi2.value("hasPowerSupplyStatus").toBool());

        const QVariantMap bm = parseBatteryMode(
            R"(<body><BatteryMode version="1.1"><batteryMode>3</batteryMode><recordTimeSec>20</recordTimeSec>)"
            R"(<aiExtendRecord>0</aiExtendRecord></BatteryMode></body>)");
        QCOMPARE(bm.value("mode").toString(), QString("diyMode"));
        QCOMPARE(bm.value("recordTimeSec").toInt(), 20);
        QVERIFY(bm.value("supportAiExtendRecord").toBool());
        const QVariantMap bm2 = parseBatteryMode(
            R"(<body><BatteryMode version="1.1"><batteryModeStr>preRecordModeV2</batteryModeStr></BatteryMode></body>)");
        QCOMPARE(bm2.value("mode").toString(), QString("preRecordModeV2"));
        QVERIFY(!bm2.value("supportAiExtendRecord").toBool());

        QCOMPARE(parseAdapterWorkMode(R"(<body><AdapterWorkModeCfg version="1.1"><adapterWorkMode>continuous</adapterWorkMode></AdapterWorkModeCfg></body>)")
                     .value("adapterWorkMode").toString(), QString("continuous"));

        // <batteryMode> bits 0|5 = battery mode, bit 6 = adapter mode; only
        // on a battery camera.
        QHash<QString, int> a{{kDeviceTypeKey, 2}, {"battery", 1}, {"batteryMode", 0x40}};
        QVERIFY(batteryDeviceSupported(&a) && !batteryModeSupported(&a) && adapterWorkModeSupported(&a));
        QVERIFY(batteryInfoRange(&a).value("supportAdapterMode").toBool());
        a.insert("host.batteryMode", 0x20);
        QVERIFY(batteryModeSupported(&a));
        a.remove("battery");
        QVERIFY(!batteryDeviceSupported(&a) && !batteryModeSupported(&a));
    }

    // Battery page: the full battery info, the working mode
    // read/write (626/627: mode-only vs whole config, pirSensitive 101 -
    // wire), the wired mode (771/772) and its custom config (779/780).
    void batteryPageFollowsTheSdk()
    {
        const QVariantMap bi = parseBatteryInfo(
            R"(<body><BatteryInfo version="1.1"><batteryVersion>1</batteryVersion><chargeStatus>chargeComplete</chargeStatus>)"
            R"(<adapterStatus>solarPanel</adapterStatus><batteryPercent>15</batteryPercent><lowPower>1</lowPower>)"
            R"(<temperature>21</temperature></BatteryInfo></body>)");
        QCOMPARE(bi.value("batteryType").toString(), QString("dry"));
        QCOMPARE(bi.value("chargeStatus").toString(), QString("completed"));
        QCOMPARE(bi.value("adapterStatus").toString(), QString("solarPanels"));
        QCOMPARE(bi.value("batteryPercent").toInt(), 15);
        QVERIFY(bi.value("lowPower").toBool());
        QHash<QString, int> a{{kDeviceTypeKey, 2}, {"battery", 1}, {"batteryVersion", 4}, {"batteryMode", 0x121},
                              {"largeBattery", 8}};
        const QVariantMap r = batteryInfoRange(&a);
        QVERIFY(r.value("supportBatteryType").toBool() && r.value("supportSwitchBatteryAdapterMode").toBool());
        QVERIFY(r.value("supportNoBuiltInBattery").toBool() && !r.value("supportLargeBattery").toBool());
        QVERIFY(!r.value("supportBatteryAnalysis").toBool());

        const QVariantMap bm = parseBatteryMode(
            R"(<body><BatteryMode version="1.1"><batteryMode>3</batteryMode><pirCdSec>30</pirCdSec>)"
            R"(<recordTimeSec>20</recordTimeSec><pirEnable>1</pirEnable><recEnable>1</recEnable>)"
            R"(<pirSensitive>31</pirSensitive><autoLongrun>1</autoLongrun><usePlanList>0</usePlanList>)"
            R"(<supportBatteryMode>longrunMode,balancedMoniteringMode,diyMode</supportBatteryMode>)"
            R"(<recommendMode>balancedMoniteringMode</recommendMode></BatteryMode></body>)");
        QCOMPARE(bm.value("pirSensitive").toInt(), 70);
        QVERIFY(bm.value("autoLongRun").toBool() && bm.value("supportAutoLongRun").toBool());
        QVERIFY(!bm.contains("longRunModeFps") && !bm.value("supportPlanTime").toBool());
        QCOMPARE(bm.value("rangeMode").toMap().value("normal").toList().size(), 3);
        QCOMPARE(bm.value("recommendMode").toList().value(0).toString(), QString("balancedMoniteringMode"));
        const QByteArray full = buildBatteryMode(0, bm);
        QVERIFY(full.contains("<batteryMode>3</batteryMode><pirCdSec>30</pirCdSec>"));
        QVERIFY(full.contains("<pirSensitive>31</pirSensitive><autoLongrun>1</autoLongrun>"));
        QVERIFY(full.contains("<longRunModeFps>0</longRunModeFps>"));
        QVERIFY(full.contains("<usePlanList>0</usePlanList><planTime />"));
        QVERIFY(full.contains("<typeScheduleList>"));
        const QByteArray only = buildBatteryMode(0, {{"mode", "preRecordModeV2"}});
        QVERIFY(only.contains("<batteryModeStr>preRecordModeV2</batteryModeStr></BatteryMode>"));
        QVERIFY(!only.contains("pirCdSec"));
        QVERIFY(readBackMatches("batteryMode", {{"mode", "longrunMode"}, {"pirCdSec", 5}},
                                {{"mode", "longrunMode"}, {"pirCdSec", 30}}));
        QVERIFY(!readBackMatches("batteryMode", {{"mode", "diyMode"}}, {{"mode", "longrunMode"}}));
        QVERIFY(readBackMatches("batteryMode", {{"autoLongRun", false}}, {{"mode", "diyMode"}, {"autoLongRun", false}}));
        QVERIFY(!readBackMatches("batteryMode", {{"pirCdSec", 60}}, {{"mode", "diyMode"}, {"pirCdSec", 30}}));
        QVERIFY(readBackMatches("batteryMode", {{"pirSensitive", 0}}, {{"pirSensitive", 101}}));

        const QVariantMap aw = parseAdapterWorkMode(
            R"(<body><AdapterWorkModeCfg version="1.1"><adapterWorkMode>custom</adapterWorkMode>)"
            R"(<supportAdapterWorkMode>Custom,alarm_based</supportAdapterWorkMode><recommendMode>continuous</recommendMode>)"
            R"(</AdapterWorkModeCfg></body>)");
        QCOMPARE(aw.value("rangeAdapterWorkMode").toStringList(), QStringList({"alarm_based", "custom"}));
        QCOMPARE(aw.value("recommendMode").toStringList(), QStringList({"continuous"}));
        QVERIFY(buildAdapterWorkMode(0, aw).contains(
            "<AdapterWorkModeCfg version=\"1.1\"><adapterWorkMode>custom</adapterWorkMode></AdapterWorkModeCfg>"));
        const QVariantMap diy = parseAdapterWorkModeDiy(
            R"(<body><AdapterWorkModeDIYCfg version="1.1"><recEnable>1</recEnable><typeScheduleList><item>)"
            R"(<type>MD</type><valueTable>)" + QByteArray(168, '1') + R"(</valueTable></item></typeScheduleList>)"
            R"(</AdapterWorkModeDIYCfg></body>)");
        QVERIFY(diy.value("recEnable").toBool());
        QCOMPARE(diy.value("typeScheduleList").toList().value(0).toMap().value("type").toString(), QString("md"));
        QVERIFY(buildAdapterWorkModeDiy(0, diy).contains("<recEnable>1</recEnable><typeScheduleList><item><type>MD</type>"));
    }

    // AI extended recording (655/656), AI detection enhancement (739/740) and
    // the post-record list (cmd 54).
    void recordingExtrasFollowTheSdk()
    {
        const QVariantMap ext = parseAiExtRec(
            R"(<body><aiExtendRecord version="1.1"><enable>1</enable></aiExtendRecord></body>)");
        QVERIFY(ext.value("enable").toBool());
        QCOMPARE(buildAiExtRec(3, {{"enable", false}}),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><aiExtendRecord version=\"1.1\">"
                            "<enable>0</enable></aiExtendRecord></body>\n"));
        QVERIFY(readBackMatches("aiExtRec", {{"enable", true}}, ext));
        QVERIFY(!readBackMatches("aiExtRec", {{"enable", false}}, ext));

        const QVariantMap enh = parseAiEnhanceDetect(
            R"(<body><aiEnhanceDetect version="1.1"><mode>off</mode><supportMode>off,on</supportMode></aiEnhanceDetect></body>)");
        QCOMPARE(enh.value("mode").toString(), QString("off"));
        QCOMPARE(enh.value("supportMode").toList().size(), 2);
        QCOMPARE(buildAiEnhanceDetect(0, {{"mode", "on"}}),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><aiEnhanceDetect version=\"1.1\">"
                            "<mode>on</mode></aiEnhanceDetect></body>\n"));
        QVERIFY(!readBackMatches("aiEnhanceDetect", {{"mode", "on"}}, enh));

        const QVariantMap prt = parsePostRecordTime(
            R"(<body><RecordCfg version="1.1"><channelId>0</channelId><recordDelayTime>30</recordDelayTime>)"
            R"(<timeList><time>0</time><time>15</time><time>30</time></timeList></RecordCfg></body>)");
        QCOMPARE(prt.value("postRecordTime").toInt(), 30);
        QCOMPARE(prt.value("timeList").toList(), (QVariantList{0, 15, 30}));

        // <recordCfg> bit 0 = post-record list, bit 8 = AI extend; bit 24 of
        // <aitype> = AI enhance. Type 2 passes the record gate with a disk.
        QHash<QString, int> a{{kDeviceTypeKey, 2}, {kDiskNumKey, 1}, {"recordCfg", 0x101}, {"aitype", 1 << 24}};
        QVERIFY(aiExtRecSupported(&a) && postRecordTimeSupported(&a) && aiEnhanceDetectSupported(&a));
        QCOMPARE(postRecordTimeRange(&a).value("fallback").toList(), (QVariantList{15, 30, 60}));
        a.insert("recordCfg", 0x20);
        a.insert("host.recordCfg", 0x20); // channel || host, so both listed
        a.insert("aitype", 1);
        QVERIFY(!aiExtRecSupported(&a) && !postRecordTimeSupported(&a) && !aiEnhanceDetectSupported(&a));
        a.remove("recordCfg"); // unlisted: post-record unless a battery camera
        a.remove("host.recordCfg");
        QVERIFY(postRecordTimeSupported(&a));
        a.insert("battery", 1);
        QVERIFY(!postRecordTimeSupported(&a));
        a.insert(kDiskNumKey, 0); // no storage: the record gate fails
        a.insert("host.recordCfg", 0x101);
        QVERIFY(!aiExtRecSupported(&a));
        a.insert(kDeviceTypeKey, 8);
        QVERIFY(aiExtRecSupported(&a));
        QCOMPARE(postRecordTimeRange(&a).value("fallback").toList(), (QVariantList{60, 120, 300, 600}));
        QVERIFY(find("aiExtRec")->getCommand == 655 && find("aiEnhanceDetect")->setCommand == 740);

        // The NVR's Record page: RecordEnable 308/309 and the device-level
        // RecordCfg (cmd 54/55 at channel -1).
        const QVariantMap ren = parseRecordEnable(
            R"(<body><RecordEnable version="1.1"><enable>255</enable><mainSwitch>1</mainSwitch></RecordEnable></body>)");
        QVERIFY(ren.value("mainSwitch").toBool() && ren.value("enable").toLongLong() == 255);
        QCOMPARE(buildRecordEnable(-1, {{"enable", 255}, {"mainSwitch", false}}),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><RecordEnable version=\"1.1\">"
                            "<enable>255</enable><mainSwitch>0</mainSwitch></RecordEnable></body>\n"));
        QVERIFY(find("recordEnable")->hostScope && find("recordEnable")->setCommand == 309);
        QVariantMap nrc = parseNvrRecordCfg(
            R"(<body><RecordCfg version="1.1"><cycle>1</cycle><recordDelayTime>60</recordDelayTime>)"
            R"(<preRecordTime>10</preRecordTime><packageTime>60</packageTime><batteryRecordTime>15</batteryRecordTime>)"
            R"(<smartRecord>0</smartRecord></RecordCfg></body>)");
        QCOMPARE(nrc.value("packageTime").toInt(), 60);
        QCOMPARE(nrc.value("batteryRecordTime").toInt(), 15);
        QCOMPARE(nrc.value("tlpCycle").toInt(), -1);
        nrc.insert("packageTime", 45);
        QCOMPARE(buildNvrRecordCfg(-1, nrc),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><RecordCfg version=\"1.1\">"
                            "<cycle>1</cycle><recordDelayTime>60</recordDelayTime><batteryRecordTime>15</batteryRecordTime>"
                            "<preRecordTime>1</preRecordTime><packageTime>45</packageTime><tlpCycle>0</tlpCycle>"
                            "<smartRecord>0</smartRecord><talkRecord>0</talkRecord><autoExtendRecord>0</autoExtendRecord>"
                            "<disapperTime>0</disapperTime><stillnessTime>0</stillnessTime><maxTime>0</maxTime>"
                            "</RecordCfg></body>\n"));
        QVERIFY(!readBackMatches("nvrRecordCfg", {{"packageTime", 45}}, parseNvrRecordCfg(
            R"(<body><RecordCfg version="1.1"><packageTime>60</packageTime></RecordCfg></body>)")));
        // NVR (type 3): record gate passes; host <recordCfg> unlisted -> pack
        // duration (not an IPC, <battery> < 1) and post-record; no battery list.
        QHash<QString, int> nv{{kDeviceTypeKey, 3}};
        QVERIFY(nvrRecordSupported(&nv));
        QVariantMap nr = nvrRecordRange(&nv);
        QVERIFY(nr.value("supportPackageTime").toBool() && nr.value("supportPostRecordTime").toBool());
        QCOMPARE(nr.value("fallback").toList(), (QVariantList{60, 120, 300, 600}));
        QVERIFY(nr.value("batteryPostRecordTimes").toList().isEmpty());
        nv.insert("recordCfg", 0x1); // listed: bit 3 off -> no pack duration
        nv.insert(kBatteryDeviceKey, 1);
        nr = nvrRecordRange(&nv);
        QVERIFY(!nr.value("supportPackageTime").toBool() && nr.value("supportPostRecordTime").toBool());
        QCOMPARE(nr.value("batteryPostRecordTimes").toList(), (QVariantList{8, 15, 30}));
        // Host-scope hash, <recordCfg> listed with bit 0 clear: no
        // post-record row.
        nv.insert("recordCfg", 0x8);
        nv.insert(kBatteryDeviceKey, 0);
        nr = nvrRecordRange(&nv);
        QVERIFY(nr.value("supportPackageTime").toBool() && !nr.value("supportPostRecordTime").toBool());
        nv.insert(kDeviceTypeKey, 2);
        QVERIFY(!nvrRecordSupported(&nv));

        // gate <aitype> bit 0 (ai.ver) + bit 25.
        const QVariantMap tmp = parseTamperAlarm(
            R"(<body><tamperAlarmCfg version="1.1"><enable>1</enable></tamperAlarmCfg></body>)");
        QCOMPARE(tmp.value("enable").toBool(), true);
        QVERIFY(parseTamperAlarm(R"(<body><RecordCfg version="1.1"></RecordCfg></body>)").isEmpty());
        QCOMPARE(buildTamperAlarm(0, {{"enable", false}}),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><tamperAlarmCfg version=\"1.1\">"
                            "<enable>0</enable></tamperAlarmCfg></body>\n"));
        QVERIFY(!readBackMatches("tamperAlarm", {{"enable", false}}, tmp));
        QHash<QString, int> t{{"aitype", int(1u | (1u << 25))}};
        QVERIFY(tamperAlarmSupported(&t));
        t.insert("aitype", 1 << 25); // no ai.ver
        QVERIFY(!tamperAlarmSupported(&t));
        t.insert("aitype", 1);
        QVERIFY(!tamperAlarmSupported(&t));
        QVERIFY(find("tamperAlarm")->getCommand == 763 && find("tamperAlarm")->setCommand == 764
                && !find("tamperAlarm")->hostScope);

        // isPaired = bpaired != 0; gate <supportHomeKit> bit 0 on an IPC.
        QCOMPARE(parseHomeKitInfo("<body><HomeKitInfo><bpaired>1</bpaired><paringCode>x</paringCode>"
                                  "</HomeKitInfo></body>")
                     .value("isPaired")
                     .toBool(),
                 true);
        QCOMPARE(parseHomeKitInfo("<body><HomeKitInfo><bpaired>0</bpaired></HomeKitInfo></body>")
                     .value("isPaired")
                     .toBool(),
                 false);
        QVERIFY(parseHomeKitInfo("<body><Other/></body>").isEmpty());
        QHash<QString, int> hk{{kDeviceTypeKey, 2}, {"supportHomeKit", 1}};
        QVERIFY(homeKitInfoSupported(&hk));
        hk.insert("supportHomeKit", 2);
        QVERIFY(!homeKitInfoSupported(&hk));
        hk.insert("supportHomeKit", 1);
        hk.insert(kDeviceTypeKey, 3); // NVR
        QVERIFY(!homeKitInfoSupported(&hk));
        QVERIFY(find("homeKitInfo")->getCommand == 700 && find("homeKitInfo")->setCommand == 0
                && find("homeKitInfo")->hostScope);

        // Sports Mode (852/853): shape / s2x (no capture: no camera here has
        // it). osdAbility 5 = name + timestamp.
        const QVariantMap sp = parseSportRecordCfg(
            R"(<body><sportRecordCfg version="1.1"><enable>0</enable><recordDuration>7200</recordDuration>)"
            R"(<osdAbility>5</osdAbility><osdCfg><recordName><enable>1</enable><name>Cup</name>)"
            R"(<topLeftX>1</topLeftX><topLeftY>1</topLeftY></recordName><timestampCfg><enable>1</enable>)"
            R"(<topLeftX>65536</topLeftX><topLeftY>65536</topLeftY></timestampCfg></osdCfg>)"
            R"(<current><resolution><width>3840</width><height>2160</height></resolution><framerate>30</framerate>)"
            R"(<bitrate>8192</bitrate><batteryDuration>14400</batteryDuration><sdCardDuration>9000</sdCardDuration></current>)"
            R"(<options><item><resolution><width>3840</width><height>2160</height></resolution><framerate>30</framerate>)"
            R"(<bitrate>8192</bitrate><needReboot>0</needReboot></item><item><resolution><width>2560</width>)"
            R"(<height>1440</height></resolution><framerate>60</framerate><bitrate>6144</bitrate></item></options>)"
            R"(</sportRecordCfg></body>)");
        QCOMPARE(sp.value("osdAbility").toInt(), 5);
        QCOMPARE(sp.value("recordName").toMap().value("name").toString(), QString("Cup"));
        QVERIFY(!sp.value("logoCfg").toMap().value("present").toBool());
        QCOMPARE(sp.value("current").toMap().value("sdCardDuration").toInt(), 9000);
        QCOMPARE(sp.value("options").toList().size(), 2);
        QCOMPARE(sp.value("options").toList().at(1).toMap().value("framerate").toInt(), 60);
        QVariantMap spw = sp;
        spw.insert("enable", true);
        spw.insert("countdown", 10);
        QCOMPARE(buildSportRecordCfg(0, spw),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><sportRecordCfg version=\"1.1\">"
                            "<enable>1</enable><recordDuration>7200</recordDuration><countdown>10</countdown>"
                            "<osdCfg><recordName><enable>1</enable><name>Cup</name><topLeftX>1</topLeftX>"
                            "<topLeftY>1</topLeftY></recordName><timestampCfg><enable>1</enable>"
                            "<topLeftX>65536</topLeftX><topLeftY>65536</topLeftY></timestampCfg></osdCfg>"
                            "<resolution><width>3840</width><height>2160</height></resolution>"
                            "<framerate>30</framerate><bitrate>8192</bitrate></sportRecordCfg></body>\n"));
        spw.insert("resolution", QVariantMap{{"width", 2560}, {"height", 1440}});
        spw.insert("framerate", 60);
        spw.insert("bitrate", 6144);
        QVERIFY(buildSportRecordCfg(0, spw).contains("<width>2560</width><height>1440</height></resolution>"
                                                     "<framerate>60</framerate><bitrate>6144</bitrate>"));
        spw.insert("osdAbility", 0);
        QVERIFY(!buildSportRecordCfg(0, spw).contains("osdCfg"));
        QVERIFY(sportRecordReadBackMatches({{"enable", false}, {"countdown", 10}}, sp));
        QVERIFY(!sportRecordReadBackMatches({{"enable", true}}, sp));
        QVERIFY(!sportRecordReadBackMatches({{"framerate", 60}}, sp));
        QHash<QString, int> s{{kDeviceTypeKey, 2}, {kSdCardKey, 1}, {"host.recordCfg", 0x400}};
        QVERIFY(sportRecordSupported(&s));
        s.insert("host.recordCfg", 0x20);
        QVERIFY(!sportRecordSupported(&s));
        s = {{kDeviceTypeKey, 2}, {"host.recordCfg", 0x400}}; // no storage
        QVERIFY(!sportRecordSupported(&s));
        // A camera behind an NVR or hub reads the host bit too (channel -1).
        s = {{kDeviceTypeKey, 3}, {"recordCfg", 0x400}, {"host.recordCfg", 0x20}};
        QVERIFY(!sportRecordSupported(&s));
        s = {{kDeviceTypeKey, 13}, {"host.recordCfg", 0x400}};
        QVERIFY(sportRecordSupported(&s));
        s = {{kDeviceTypeKey, 3}, {"recordCfg", 0x400}}; // host-scope hash
        QVERIFY(sportRecordSupported(&s));
        QVERIFY(sportRecordAbilityBit({{"recordCfg", 0x401}}, "ipc", true, 0));
        QVERIFY(!sportRecordAbilityBit({{"recordCfg", 0x401}}, "ipc", false, 0)); // no storage
        QVERIFY(sportRecordAbilityBit({{"recordCfg", 0x400}}, "nvr", false, 0));
        QVERIFY(!sportRecordAbilityBit({}, "nvr", false, 0));
        const SportStatus st = parseSportStatus(
            R"(<body><sportRecordStatus version="1.1"><status>1</status><remainTime>0</remainTime>)"
            R"(<startTime>1797000000</startTime></sportRecordStatus></body>)");
        QVERIFY(st.valid && st.status == 1 && st.startTime == 1797000000LL);
        QVERIFY(!parseSportStatus("<body></body>").valid);
        QVERIFY(find("sportRecord")->getCommand == 852 && find("sportRecord")->setCommand == 853
                && !find("sportRecord")->hostScope);
    }

    void osdFollowsTheSdk()
    {
        const QByteArray xml = R"(<?xml version="1.0" encoding="UTF-8" ?>
<body><OsdChannelName version="1.1"><channelId>2</channelId><name>Front Door</name><enable>1</enable>
<topLeftX>1</topLeftX><topLeftY>65536</topLeftY><enBgcolor>0</enBgcolor><enWatermark>1</enWatermark>
<WMXPos>3</WMXPos><WMYPos>4</WMYPos></OsdChannelName><OsdDatetime version="1.1"><channelId>2</channelId>
<enable>0</enable><topLeftX>0</topLeftX><topLeftY>0</topLeftY><width>10</width><height>20</height>
<language>English</language></OsdDatetime></body>)";
        const QVariantMap m = parseOsd(xml);
        QCOMPARE(m.value("name").toString(), QString("Front Door"));
        QVERIFY(m.value("nameEnable").toBool() && !m.value("timeEnable").toBool());
        QCOMPARE(m.value("nameY").toLongLong(), 65536);
        QCOMPARE(m.value("watermark").toInt(), 1);
        QVariantMap w = m;
        w.insert("timeEnable", true);
        w.insert("timeX", 65537);
        w.insert("timeY", 1);
        QCOMPARE(buildOsd(2, w),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><OsdChannelName version=\"1.1\">"
                            "<channelId>2</channelId><name>Front Door</name><enable>1</enable><topLeftX>1</topLeftX>"
                            "<topLeftY>65536</topLeftY><enBgcolor>0</enBgcolor><enWatermark>1</enWatermark>"
                            "</OsdChannelName><OsdDatetime version=\"1.1\"><channelId>2</channelId><enable>1</enable>"
                            "<topLeftX>65537</topLeftX><topLeftY>1</topLeftY><language>English</language>"
                            "</OsdDatetime></body>\n"));
        QVERIFY(readBackMatches("osd", {{"nameX", 1}, {"nameY", 65536}, {"nameEnable", true}}, m));
        QVERIFY(!readBackMatches("osd", {{"name", "Back"}}, m));
        QVERIFY(parseOsd("<body><Other/></body>").isEmpty());
        QVERIFY(find("osd") && find("osd")->getCommand == 44 && find("osd")->setCommand == 45);
    }

    // A lens on a channel of its own, on a camera added on port 9000 (#93).
    void encodeCfgMainStream()
    {
        const QByteArray enc("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<Compression version=\"1.1\">\n"
                             "<channelId>1</channelId>\n<mainStream>\n<width>3840</width>\n<height>2160</height>\n"
                             "</mainStream>\n</Compression>\n</body>\n");
        QVERIFY(encodeCfgHasMain(enc, 1));
        QVERIFY(!encodeCfgHasMain(enc, 0)); // another channel's answer
        QVERIFY(!encodeCfgHasMain(QByteArray(enc).replace("3840", "0"), 1));
        QVERIFY(!encodeCfgHasMain({}, 1));  // refused
    }

    void encodeCfgFollowsTheSdk()
    {
        const QByteArray xml = R"(<?xml version="1.0" encoding="UTF-8" ?>
<body><Compression version="1.1"><channelId>6</channelId><separateCfg><encodeCfg>1</encodeCfg></separateCfg>
<isNoTranslateFrame>0</isNoTranslateFrame><mainStream><audio>1</audio><resolutionName>7680*2160</resolutionName>
<width>7680</width><height>2160</height><encoderType>vbr</encoderType><frame>20</frame><bitRate>10240</bitRate>
<encoderProfile>high</encoderProfile><videoEncType>1</videoEncType><gop><cur>2</cur><max>2</max><min>1</min></gop>
<ability><gopRange /></ability><smartH265><support>1</support><enable>0</enable><level>2</level></smartH265></mainStream>
<subStream><audio>1</audio><width>1536</width><height>432</height><encoderType>vbr</encoderType><frame>20</frame>
<bitRate>1024</bitRate><encoderProfile>default</encoderProfile><videoEncType>0</videoEncType><gop><cur>4</cur>
<max>4</max><min>1</min></gop><smartH265><support>0</support><enable>0</enable><level>2</level></smartH265></subStream>
<thirdStream><audio>1</audio><width>0</width><height>0</height><encoderType>vbr</encoderType><frame>0</frame>
<bitRate>0</bitRate><videoEncType>0</videoEncType><gop><cur>0</cur><max>0</max><min>0</min></gop></thirdStream>
</Compression></body>)";
        const QVariantMap m = parseEncodeCfg(xml);
        QCOMPARE(m.value("mainStream/width").toInt(), 7680);
        QCOMPARE(m.value("mainStream/gop").toInt(), 2);
        QCOMPARE(m.value("mainStream/gopMax").toInt(), 2);
        QVERIFY(m.value("mainStream/smartH265Support").toBool());
        QCOMPARE(m.value("subStream/videoEncType").toInt(), 0);
        QCOMPARE(m.value("separateCfg").toInt(), 1);
        QVariantMap w = m;
        w.insert("mainStream/smartH265Enable", true);
        w.insert("mainStream/gop", 4);
        QCOMPARE(buildEncodeCfg(6, w),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><Compression version=\"1.1\">"
                            "<channelId>6</channelId><mainStream><audio>1</audio><width>7680</width>"
                            "<height>2160</height><encoderType>vbr</encoderType><frame>20</frame>"
                            "<bitRate>10240</bitRate><videoEncType>1</videoEncType><encoderProfile>high</encoderProfile>"
                            "<gop><cur>4</cur></gop><smartH265><enable>1</enable><level>2</level></smartH265>"
                            "</mainStream><subStream><audio>1</audio><width>1536</width><height>432</height>"
                            "<encoderType>vbr</encoderType><frame>20</frame><bitRate>1024</bitRate>"
                            "<videoEncType>0</videoEncType><gop><cur>4</cur></gop><smartH265><enable>0</enable>"
                            "<level>2</level></smartH265></subStream></Compression></body>\n"));
        QVERIFY(readBackMatches("encodeCfg", {{"mainStream/frameRate", 20}}, m));
        QVERIFY(!readBackMatches("encodeCfg", {{"mainStream/bitRate", 8192}}, m));
        // With a new resolution the camera picks its own format, and may
        // adjust the size; the frame rate and bitrate still have to stick.
        const int format = m.value("mainStream/videoEncType").toInt() == 1 ? 0 : 1;
        const QVariantMap resize{{"mainStream/width", 2560}, {"mainStream/height", 1440},
                                 {"mainStream/videoEncType", format}, {"mainStream/frameRate", 20}};
        QVERIFY(readBackMatches("encodeCfg", resize, m));
        QVERIFY(!readBackMatches("encodeCfg", {{"mainStream/videoEncType", format}}, m));
        QVERIFY(!readBackMatches("encodeCfg", {{"mainStream/width", 2560}, {"mainStream/frameRate", 7}}, m));

        // No streams in the read after a change: fine while the camera
        // restarts for a new resolution (of any stream), unconfirmed else.
        const QVariantMap sent{{"mainStream/present", true}, {"mainStream/frameRate", 20}};
        const QVariantMap noStreams{{"isNoTranslateFrame", 1}};
        QCOMPARE(encodeReadBack(resize, sent, m), m);
        for (const char *stream : {"mainStream", "subStream", "thirdStream"}) {
            const QVariantMap wanted{{QString::fromLatin1(stream) + "/width", 640}};
            QCOMPARE(encodeReadBack(wanted, sent, {}), sent);
            QCOMPARE(encodeReadBack(wanted, sent, noStreams), sent);
        }
        QVERIFY(encodeReadBack({{"mainStream/frameRate", 20}}, sent, {}).isEmpty());
        QVERIFY(encodeReadBack({{"mainStream/frameRate", 20}}, sent, noStreams).isEmpty());
        // A new format alone: only where the device restarts for it.
        QVariantMap restarting = sent;
        restarting.insert("restartWhenResChanged", true);
        QVERIFY(encodeReadBack({{"mainStream/videoEncType", 1}}, sent, {}).isEmpty());
        QCOMPARE(encodeReadBack({{"mainStream/videoEncType", 1}}, restarting, {}), restarting);
        QVERIFY(encodeReadBack({{"mainStream/frameRate", 20}}, restarting, {}).isEmpty());

        // Still the old size: not saved. The new or an adjusted one: saved.
        const auto size = [](int w, int h) {
            return QVariantMap{{"mainStream/width", w}, {"mainStream/height", h}};
        };
        QVERIFY(encodeSizeIgnored(size(2560, 1440), size(3840, 2160), size(3840, 2160)));
        QVERIFY(!encodeSizeIgnored(size(2560, 1440), size(3840, 2160), size(2560, 1440)));
        QVERIFY(!encodeSizeIgnored(size(1920, 1080), size(3840, 2160), size(1920, 1088)));
        QVERIFY(!encodeSizeIgnored(size(3840, 2160), size(3840, 2160), size(3840, 2160)));
        QVERIFY(!encodeSizeIgnored({{"mainStream/frameRate", 20}}, size(3840, 2160), size(3840, 2160)));

        const QHash<QString, int> ab{{"encCtrl", 3}, {"previewVersion", 0x10}};
        const QVariantMap r = encodeCfgRange(&ab);
        QVERIFY(r.value("gopCfg").toBool() && r.value("mainEncTypeCfg").toBool());
        QVERIFY(!r.value("subEncTypeCfg").toBool() && !r.value("previewSubStream").toBool());

        const QByteArray table = R"(<?xml version="1.0" encoding="UTF-8" ?>
<body><StreamInfoList version="1.1"><StreamInfo><channelBits>1</channelBits><encodeTable><type>mainStream</type>
<resolution><width>7680</width><height>2160</height></resolution><videoEncType>1</videoEncType>
<defaultFramerate>20</defaultFramerate><defaultBitrate>10240</defaultBitrate><defaultGop>2</defaultGop>
<framerateTable>20,18,16</framerateTable><bitrateTable>3072,4096</bitrateTable></encodeTable>
<encodeTable><type>subStream</type><resolution><width>1536</width><height>432</height></resolution>
<defaultFramerate>20</defaultFramerate><defaultBitrate>1024</defaultBitrate><defaultGop>4</defaultGop>
<framerateTable>20,15</framerateTable><bitrateTable>256,512</bitrateTable></encodeTable></StreamInfo>
</StreamInfoList></body>)";
        const QVariantList groups = parseEncodeTable(table).value("groups").toList();
        QCOMPARE(groups.size(), 1);
        const QVariantMap g = groups.first().toMap();
        QCOMPARE(g.value("mainStream").toMap().value("frameRate").toList().size(), 3);
        QCOMPARE(g.value("subStream").toMap().value("defBitRate").toInt(), 1024);
        QVERIFY(find("encodeCfg") && find("encodeCfg")->setCommand == 57);
        QVERIFY(find("encodeTable") && find("encodeTable")->getCommand == 730);
    }

    void tableUsesWireNumbers()
    {
        // The wire's commands end below 870.
        for (const char *n : {"doorbellLedRgb", "polygonMask", "uiCfg", "snapTlpsEnable", "email", "privacyMask"}) {
            const Feature *f = find(QString::fromLatin1(n));
            QVERIFY2(f && f->getCommand < 870 && f->setCommand < 870, n);
        }
        QCOMPARE(find("doorbellLedRgb")->getCommand, 792u);
        QCOMPARE(find("doorbellLedRgb")->setCommand, 793u);
    }

    void polygonMask()
    {
        const QByteArray xml = R"(<?xml version="1.0" encoding="UTF-8" ?>
<body><PolygonPrivacyMask version="1.1"><enable>1</enable><width>1000</width><height>500</height><polygons><polygon><points>
<point><xpos>10</xpos><ypos>20</ypos></point><point><xpos>200</xpos><ypos>20</ypos></point><point><xpos>200</xpos><ypos>100</ypos></point>
<point><xpos>10</xpos><ypos>100</ypos></point><point><xpos>5</xpos><ypos>60</ypos></point><point><xpos>5</xpos><ypos>60</ypos></point>
</points></polygon></polygons><maxRegions>3</maxRegions><maxPointsPerRegion>8</maxPointsPerRegion>
<validPointCountList><count>4</count><count>6</count><count>8</count></validPointCountList></PolygonPrivacyMask></body>)";
        QVariantMap m = parsePolygonMask(xml);
        QCOMPARE(m.value("maxRegions").toInt(), 3);
        QCOMPARE(m.value("polygons").toList().size(), 1);
        QCOMPARE(m.value("polygons").toList().at(0).toList().size(), 5); // the padding is gone
        const QVariantList counts = m.value("validCounts").toList();
        QCOMPARE(polygonMaskPointCount(4, 8, counts), 4);
        QCOMPARE(polygonMaskPointCount(5, 8, counts), 6);
        QCOMPARE(polygonMaskPointCount(3, 8, counts), 0);
        QCOMPARE(polygonMaskPointCount(9, 8, counts), 0);
        QCOMPARE(polygonMaskPointCount(7, 7, counts), 0);
        const QByteArray out = buildPolygonMask(0, m);
        QVERIFY(out.contains("<PolygonPrivacyMask version=\"1.1\"><enable>1</enable><width>1000</width><height>500</height>"));
        QCOMPARE(out.count("<point>"), 6); // padded again
        QVERIFY(!out.contains("maxRegions"));
        QCOMPARE(parsePolygonMask(out).value("polygons"), m.value("polygons"));
        // Another reply size is the same mask; a moved corner isn't.
        QVariantMap doubled = m;
        doubled["width"] = 2000;
        doubled["height"] = 1000;
        QVariantList area = m.value("polygons").toList().at(0).toList();
        for (QVariant &p : area)
            p = QVariantMap{{"x", p.toMap().value("x").toInt() * 2}, {"y", p.toMap().value("y").toInt() * 2}};
        doubled["polygons"] = QVariantList{QVariant(area)};
        QVERIFY(readBackMatches("polygonMask", doubled, m));
        area[0] = QVariantMap{{"x", 200}, {"y", 40}};
        doubled["polygons"] = QVariantList{QVariant(area)};
        QVERIFY(!readBackMatches("polygonMask", doubled, m));
        m["polygons"] = QVariantList();
        QVERIFY(buildPolygonMask(0, m).contains("<enable>0</enable>"));
        const QHash<QString, int> yes{{"newIspCfg", 1 << 20}}, no{{"newIspCfg", 1 << 19}}, none;
        QVERIFY(polygonMaskSupported(&yes) && !polygonMaskSupported(&no) && !polygonMaskSupported(&none));
    }

    void recorderCameras()
    {
        const QVariantMap ui = parseUiCfg("<body><UICfg version=\"1.1\"><enableAutoAddDev>0</enableAutoAddDev>"
                                          "<enableAutoAddIot>1</enableAutoAddIot></UICfg></body>");
        QCOMPARE(ui.value("enableAutoAddDev").toBool(), false);
        QVariantMap w = ui;
        w["enableAutoAddDev"] = true;
        QVERIFY(buildUiCfg(0, w).contains("<enableAutoAddDev>1</enableAutoAddDev><enableAutoAddIot>1</enableAutoAddIot>"));
        QVERIFY(readBackMatches("uiCfg", {{"enableAutoAddDev", false}}, ui));
        QVERIFY(!readBackMatches("uiCfg", {{"enableAutoAddDev", true}}, ui));
        const QHash<QString, int> both{{"user", 0x60}, {kDeviceTypeKey, 3}}, neither{{"user", 0x1f}};
        QVERIFY(uiCfgSupported(&both) && deviceManagementSupported(&both));
        QVERIFY(!uiCfgSupported(&neither) && !deviceManagementSupported(&neither));
        QVERIFY(find("hostEntryGates")->range(&both).value("cameraManage").toBool());
        QVERIFY(buildDevManage({{"channel", 5}}).contains(
            "<devManage version=\"1.1\"><chnInfo><channelId>5</channelId><chnType>0</chnType><chnNum>1</chnNum><port>0</port>"
            "<proto>0</proto><ip></ip><uid></uid><userName></userName><password></password></chnInfo></devManage>"));
        QVERIFY(buildDevManage({{"channel", 1}, {"userName", "admin"}, {"password", "a<b"}}).contains(
            "<userName>admin</userName><password>a&lt;b</password>"));
        QVERIFY(buildDeviceScan(1).contains("<devType>0</devType><netType>1</netType></ScanList>"));
        // Both searches: one entry per UID, the IP result wins, no-UID ones by address.
        const auto item = [](const char *uid, const char *ip) {
            return QByteArray("<item><uid>") + uid + "</uid><ip>" + ip + "</ip><port>9000</port></item>";
        };
        const QVariantList merged = mergeDeviceScans(
            parseDeviceScan("<body><ScanList>" + item("aaa", "") + item("BBB", "") + "</ScanList></body>", 1),
            parseDeviceScan("<body><ScanList>" + item("AAA", "10.0.0.3") + item("", "10.0.0.4") + item("", "") + "</ScanList></body>", 0));
        QCOMPARE(merged.size(), 3);
        QCOMPARE(merged.at(0).toMap().value("netType").toInt(), 0);
        QCOMPARE(merged.at(0).toMap().value("ip").toString(), QStringLiteral("10.0.0.3"));
        QCOMPARE(merged.at(1).toMap().value("netType").toInt(), 1);
        QCOMPARE(parseDevManageReply("<body><devManage><chnInfo><channelId>4</channelId></chnInfo></devManage></body>")
                     .value("channel").toInt(), 4);
        const QVariantMap locked = parseDevManageReply("<body><devManage><manageErrInfo><LoginErrInfo><remainTimes>0</remainTimes>"
                                                       "<unlockTime>290</unlockTime></LoginErrInfo></manageErrInfo></devManage></body>");
        QCOMPARE(locked.value("channel").toInt(), -1);
        QCOMPARE(locked.value("unlockTime").toInt(), 290);
        const QVariantList found = parseDeviceScan("<body><ScanList version=\"1.1\"><item><uid>ABC</uid><ip>10.0.0.2</ip>"
                                                   "<port>9000</port><devname>Yard</devname></item></ScanList></body>", 0);
        QCOMPARE(found.size(), 1);
        QCOMPARE(found.at(0).toMap().value("name").toString(), QStringLiteral("Yard"));
        QCOMPARE(found.at(0).toMap().value("port").toInt(), 9000);
    }

    void hubMotionTrackSwitch()
    {
        QCOMPARE(parseSnapTlpsEnable("<body><snaptlpsEnableCfg version=\"1.1\"><enable>1</enable></snaptlpsEnableCfg></body>")
                     .value("enable").toBool(), true);
        QVERIFY(buildSnapTlpsEnable(2, {{"enable", true}}).contains(
            "<snaptlpsEnableCfg version=\"1.1\"><enable>1</enable></snaptlpsEnableCfg>"));
        const QHash<QString, int> hub{{"aitype", 0x10000}, {kDeviceTypeKey, 13}}, cam{{"aitype", 0x10000}, {kDeviceTypeKey, 2}},
            nvr{{"aitype", 0x10000}, {kDeviceTypeKey, 3}};
        QVERIFY(snapTlpsEnableSupported(&hub) && aiSnapTlpsSupported(&hub));
        QVERIFY(!snapTlpsEnableSupported(&cam) && !snapTlpsEnableSupported(&nvr));
    }

    void doorbellLedRgbFollowsTheSdk()
    {
        const QByteArray xml = R"(<?xml version="1.0" encoding="UTF-8" ?>
<body><DoorbellLedRgbCfg version="1.1"><device>2</device><LedNum>3</LedNum><ColorKey></ColorKey>
<rgbArray><rgb index="1">65280</rgb><rgb index="0">16711680</rgb><rgb index="2">255</rgb></rgbArray></DoorbellLedRgbCfg></body>)";
        const QVariantMap m = parseDoorbellLedRgb(xml);
        QCOMPARE(m.value("ledNum").toInt(), 3);
        QCOMPARE(m.value("device").toInt(), 2);
        QCOMPARE(m.value("rgbArray").toList().size(), 3);
        QCOMPARE(m.value("rgbArray").toList().at(0).toLongLong(), 0xff0000);
        QCOMPARE(m.value("rgbArray").toList().at(1).toLongLong(), 0x00ff00);
        QCOMPARE(buildDoorbellLedRgb(0, {{"rgbArray", QVariantList{0x112233, 0x112233}}}),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><DoorbellLedRgbCfg version=\"1.1\">"
                            "<ColorKey></ColorKey><rgbArray><rgb index=\"0\">1122867</rgb>"
                            "<rgb index=\"1\">1122867</rgb></rgbArray></DoorbellLedRgbCfg></body>\n"));
        QVERIFY(readBackMatches("doorbellLedRgb", {{"rgbArray", QVariantList{0xff0000, 0x00ff00}}}, m));
        QVERIFY(!readBackMatches("doorbellLedRgb", {{"rgbArray", QVariantList{0x00ff00}}}, m));
        QHash<QString, int> a{{"ledCtrl", 1 << 21}};
        QVERIFY(doorbellLedRgbSupported(&a));
        a["ledCtrl"] = 0;
        QVERIFY(!doorbellLedRgbSupported(&a));
    }

    void ledStateWritesOnlyChangedFields()
    {
        const QVariantMap m = parseLedState("<body><LedState version=\"1.1\"><channelId>0</channelId><state>auto</state>"
                                            "<lightState>open</lightState><IRLedAbility>3</IRLedAbility>"
                                            "<IRLedBrightMode>medium</IRLedBrightMode></LedState></body>");
        QCOMPARE(m.value("state").toString(), QStringLiteral("auto"));
        QCOMPARE(m.value("IRLedAbility").toInt(), 3);
        QCOMPARE(m.value("IRLedBrightMode").toString(), QStringLiteral("medium"));
        QCOMPARE(buildLedState(2, {{"state", "close"}}),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><LedState version=\"1.1\">"
                            "<channelId>2</channelId><state>close</state></LedState></body>\n"));
        QCOMPARE(buildLedState(0, {{"mode", 1}, {"IRLedBrightMode", "high"}}),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><LedState version=\"1.1\">"
                            "<channelId>0</channelId><mode>1</mode><IRLedBrightMode>high</IRLedBrightMode>"
                            "</LedState></body>\n"));
        QVERIFY(readBackMatches("ledState", {{"mode", 1}, {"IRLedBrightMode", "medium"}}, m));
        QVERIFY(!readBackMatches("ledState", {{"state", "close"}}, m));
    }

    void sceneModeFlagsBabyScene()
    {
        QVariantMap m = parseSceneMode("<body><SceneModeCfg><enable>1</enable><curSceneId>250</curSceneId></SceneModeCfg></body>");
        QVERIFY(m.value("baby").toBool());
        m = parseSceneMode("<body><SceneModeCfg><enable>0</enable><curSceneId>250</curSceneId></SceneModeCfg></body>");
        QVERIFY(!m.value("baby").toBool());
        QVERIFY(parseSceneMode("<body><Other/></body>").isEmpty());
        // Wire id 601 (not a wire id).
        QVERIFY(find("sceneMode") && find("sceneMode")->getCommand == 601 && find("sceneMode")->hostScope);
        m = parseSceneMode("<body><sceneModeCfg><enable>1</enable><curSceneId>3</curSceneId>"
                           "<ipcTask>record,push,track</ipcTask></sceneModeCfg></body>");
        QCOMPARE(m.value("ipcTask").toStringList(), (QStringList{"record", "push", "track"}));
        QHash<QString, int> a{{"sceneModeCfg", 3}, {kDeviceTypeKey, 13}};
        QVERIFY(sceneModeSupported(&a));
        QVERIFY(sceneModeRange(&a).value("supportSchedule").toBool());
        QVERIFY(sceneModeRange(&a).value("hub").toBool());
        QVERIFY(!sceneModeRange(&a).value("ipc").toBool());
        a["sceneModeCfg"] = 2;
        QVERIFY(!sceneModeSupported(&a));
    }

    void lensWire()
    {
        const Feature *fe = find("fishEyeCfg");
        QVERIFY(fe && fe->getCommand == 443 && fe->setCommand == 444 && !fe->hostScope);
        QHash<QString, int> a{{"fishEye", 1}, {"binoCfg", 1}};
        QVERIFY(!fe->supported(&a));
        a[kDeviceTypeKey] = 12;
        QVERIFY(fe->supported(&a));
        QVERIFY(displayGatesRange(&a).value("fishEyeLayout").toBool());
        a["@channelType"] = 0;
        QVERIFY(!fe->supported(&a));
        a["@channelType"] = 6;
        QVERIFY(fe->supported(&a));
        {
            // Absent installType / imageType read as floor / original; an
            // unknown string writes 0.
            QVariantMap d = parseFishEyeCfg("<body><fishEyeCfg version=\"1.1\"></fishEyeCfg></body>");
            QCOMPARE(d["value"].toMap()["installType"].toString(), QStringLiteral("floor"));
            QCOMPARE(d["value"].toMap()["imageType"].toString(), QStringLiteral("original"));
            const QByteArray z = fe->build(0, QVariantMap{{"value", QVariantMap{{"installType", "x"}}}});
            QVERIFY(z.contains("<installType>0</installType><imageType>0</imageType>"));
            // Installation Preset: newIspCfg listed + bit 15, not a BASE.
            QHash<QString, int> n{{kDeviceTypeKey, 2}, {"newIspCfg", 1 << 15}};
            QVERIFY(displayGatesRange(&n).value("firstFrame").toBool());
            n[kDeviceTypeKey] = 8;
            QVERIFY(!displayGatesRange(&n).value("firstFrame").toBool());
            n.remove("newIspCfg");
            n[kDeviceTypeKey] = 2;
            QVERIFY(!displayGatesRange(&n).value("firstFrame").toBool());
        }
        QVariantMap v = parseFishEyeCfg("<body><fishEyeCfg version=\"1.1\"><installType>2</installType>"
                                        "<imageType>1</imageType><expandAbility>9</expandAbility><rotationAngle>"
                                        "<min>0</min><max>360</max><def>0</def><cur>90</cur></rotationAngle>"
                                        "</fishEyeCfg></body>");
        QCOMPARE(v["value"].toMap()["installType"].toString(), QStringLiteral("wall"));
        QCOMPARE(v["value"].toMap()["imageType"].toString(), QStringLiteral("fivePanel"));
        QCOMPARE(v["range"].toMap()["imageType"].toStringList(),
                 (QStringList{"original", "fivePanel", "twoPanoramic"}));
        QVariantMap w{{"value", QVariantMap{{"installType", "top"}, {"imageType", "original"}, {"rotationAngle", 45}}}};
        const QByteArray x = fe->build(0, w);
        QVERIFY(x.contains("<fishEyeCfg version=\"1.1\"><installType>1</installType><imageType>0</imageType>"
                           "<rotationAngle><cur>45</cur></rotationAngle></fishEyeCfg>"));
        const Feature *bs = find("binoStitchCfg");
        QVERIFY(bs && bs->getCommand == 417 && bs->setCommand == 418 && bs->supported(&a));
        v = parseBinoStitchCfg("<body><BinoStitch version=\"1.1\"><distance><min>1.0</min><max>10.0</max><def>3.5</def>"
                               "<cur>2.5</cur></distance><xpixel><min>-50</min><max>50</max><def>0</def><cur>4</cur></xpixel>"
                               "<ypixel><min>-20</min><max>20</max><def>1</def><cur>-3</cur></ypixel></BinoStitch></body>");
        QCOMPARE(v["value"].toMap()["distance"].toDouble(), 2.5);
        QCOMPARE(v["initial"].toMap()["yPixel"].toInt(), 1);
        QCOMPARE(v["range"].toMap()["xPixel"].toMap()["min"].toInt(), -50);
        const QByteArray b = bs->build(0, v);
        QVERIFY(b.contains("<BinoStitch version=\"1.1\"><distance><cur>2.500000e+00</cur></distance>"
                           "<xpixel><cur>4</cur></xpixel><ypixel><cur>-3</cur></ypixel></BinoStitch>"));
        const Feature *cc = find("crossCameraTrack");
        QVERIFY(cc && cc->getCommand == 795 && cc->setCommand == 796 && cc->hostScope);
        QHash<QString, int> h{{"replayVersion", 1 << 14}};
        QVERIFY(cc->supported(&h));
        h.insert("replayVersion", 1);
        QVERIFY(!cc->supported(&h));
        v = parseCrossCameraTrack("<body><crossCameraTrackCfg version=\"1.1\"><enable>1</enable><chnbits>5</chnbits>"
                                  "</crossCameraTrackCfg></body>");
        QVERIFY(v["enable"].toBool());
        QCOMPARE(v["chnbits"].toULongLong(), 5ull);
        QVERIFY(cc->build(0, {{"enable", false}}).contains(
            "<crossCameraTrackCfg version=\"1.1\"><enable>0</enable></crossCameraTrackCfg>"));
    }

    void iftttWire()
    {
        const Feature *ids = find("iftttIds");
        QVERIFY(ids && ids->getCommand == 685 && !ids->hostScope);
        // <linkages> bit 1, lone cameras only.
        QHash<QString, int> a{{kDeviceTypeKey, 2}, {"host.linkages", 2}};
        QVERIFY(ids->supported(&a));
        a.insert("host.linkages", 1);
        QVERIFY(!ids->supported(&a));
        a.insert("replayIpcVersion", 2);
        QVERIFY(!ids->supported(&a));
        QHash<QString, int> nvr{{kDeviceTypeKey, 1}, {"host.linkages", 2}};
        QVERIFY(!ids->supported(&nvr));
        QVariantMap v = parseIftttIdList("<?xml version=\"1.0\"?><body><IFTTTIdList version=\"1.1\"><id>3</id><id>7</id>"
                                         "<linakgeMaxNum>16</linakgeMaxNum><timeRangeMaxNum>5</timeRangeMaxNum>"
                                         "</IFTTTIdList></body>");
        QCOMPARE(v.value("ids").toList().size(), 2);
        QCOMPARE(v.value("linkageMaxNum").toInt(), 16);
        QCOMPARE(v.value("timeRangeMaxNum").toInt(), 5);
        // GET: at most two ids.
        const QByteArray q = queryIftttRules(0, {{"ids", QVariantList{1, 2, 3}}});
        QVERIFY(q.contains("<IFTTTList version=\"1.1\"><id>1</id><id>2</id></IFTTTList>"));
        // Add: one condition / action on channel 0, four slots each.
        QVariantMap r{{"name", "Night"},
                      {"enable", true},
                      {"timeRange", QVariantList{QVariantMap{{"startHour", 20}, {"startMin", 0}, {"endHour", 23},
                                                             {"endMin", 59}, {"weekday", 127}}}},
                      {"alarmType", QStringList{"md", "people", "crossline1"}},
                      {"actions", QVariantMap{{"record", true}, {"email", true}}}};
        const QByteArray add = buildIftttAdd(0, r);
        QVERIFY(add.contains("<IFTTTAdd version=\"1.1\"><linkage><valid>1</valid><abandon>0</abandon><enable>1</enable>"
                             "<id>0</id><name>Night</name><description></description><timeRange><i>0</i>"
                             "<startHour>20</startHour>"));
        QVERIFY(add.contains("<srcConditionType>1</srcConditionType><srcOrCondition><type>1</type><i>0</i>"
                             "<channel>0</channel><ioType>0</ioType><alarmType>md,people,crossline1</alarmType>"
                             "<customAiDetectList></customAiDetectList></srcOrCondition>"
                             "<srcOrCondition><type>0</type><i>1</i></srcOrCondition>"));
        QVERIFY(add.contains("<dstActionType>1</dstActionType><dstOrAction><type>1</type><i>0</i><channel>0</channel>"
                             "<record><valid>1</valid></record><ftp><valid>0</valid></ftp><email><valid>1</valid></email>"));
        QCOMPARE(add.count("<dstOrAction>"), 4);
        // Timer rule: no conditions.
        r.insert("timer", true);
        QVERIFY(!buildIftttAdd(0, r).contains("srcOrCondition"));
        QVERIFY(buildIftttUpdate(0, r).contains("<IFTTTUpdate version=\"1.1\">"));
        QVERIFY(buildIftttDelete(0, {{"id", 9}}).contains("<IFTTTDel version=\"1.1\"><id>9</id></IFTTTDel>"));
        // Read back.
        const int from = add.indexOf("<linkage>"), to = add.indexOf("</linkage>") + 10;
        const QVariantMap got = parseIftttRules("<body><IFTTTList>" + add.mid(from, to - from) + "</IFTTTList></body>");
        QCOMPARE(got.value("rules").toList().size(), 1);
        const QVariantMap g = got.value("rules").toList().first().toMap();
        QCOMPARE(g.value("name").toString(), QString("Night"));
        QCOMPARE(g.value("alarmType").toStringList(), (QStringList{"md", "people", "crossline1"}));
        QCOMPARE(g.value("timeRange").toList().size(), 1);
        QVERIFY(g.value("actions").toMap().value("record").toBool());
        QVERIFY(!g.value("timer").toBool());
    }

    void sleepAndPrivacyModeWire()
    {
        // 423/424 Timed Sleep: device level, gate powerSavingCfg == 1.
        const Feature *ps = find("powerSavingSchedule");
        QVERIFY(ps && ps->getCommand == 423 && ps->setCommand == 424 && ps->hostScope);
        QHash<QString, int> a{{"powerSavingCfg", 1}};
        QVERIFY(powerSavingSupported(&a));
        a["powerSavingCfg"] = 3;
        QVERIFY(powerSavingSupported(&a));
        a["powerSavingCfg"] = 2;
        QVERIFY(!powerSavingSupported(&a));
        const QString day = QString(8, u'1') + QString(12, u'0') + QString(4, u'1');
        QVariantMap m = parsePowerSaving("<body><PowerSaving version=\"1.1\"><enable>1</enable><timeTable>" + day.repeated(7).toUtf8()
                                         + "</timeTable><syncMode>pir</syncMode><syncTime>1</syncTime></PowerSaving></body>");
        QVERIFY(m.value("enable").toBool());
        QCOMPARE(m.value("timeTable").toString(), day.repeated(7));
        QCOMPARE(m.value("syncTime").toString(), QString("1") + QString(23, u'0'));
        m.insert("enable", false);
        // syncMode custom and 24 zeros always go out.
        QVERIFY(buildPowerSaving(-1, m).contains("<PowerSaving version=\"1.1\"><enable>0</enable><timeTable>" + day.repeated(7).toUtf8()
                                                 + "</timeTable><syncMode>custom</syncMode><syncTime>"
                                                 + QByteArray(24, '0') + "</syncTime></PowerSaving>"));
        // 574/575 Privacy Mode: channel level, <remoteAbility> bits 0/1, snap bit 1.
        const Feature *pm = find("privacyMode");
        QVERIFY(pm && pm->getCommand == 574 && pm->setCommand == 575 && !pm->hostScope);
        QHash<QString, int> c{{"remoteAbility", 3}, {"snap", 2}};
        QVERIFY(sleepModeSupported(&c));
        QVERIFY(sleepModeRange(&c).value("supportSleepModePosition").toBool());
        QVERIFY(!sleepModeRange(&c).value("snapSubStream").toBool());
        c["snap"] = 0x10;
        QVERIFY(sleepModeRange(&c).value("snapSubStream").toBool());
        c["remoteAbility"] = 4;
        QVERIFY(!sleepModeSupported(&c));
        m = parseSleepCfg("<body><sleepState version=\"1.1\"><sleep>1</sleep><mode>1</mode><panPos>120</panPos>"
                          "<tiltPos>-5</tiltPos><imageName>privacyPositionImage</imageName></sleepState></body>");
        QVERIFY(m.value("state").toBool() && m.value("mode").toBool());
        QCOMPARE(m.value("pPos").toInt(), 120);
        QCOMPARE(m.value("tPos").toInt(), -5);
        QVERIFY(buildSleepState(0, {{"state", false}}).contains("<sleepState version=\"1.1\"><operate>2</operate><sleep>0</sleep></sleepState>"));
        m.insert("mode", false);
        QVERIFY(buildSleepPosition(0, m).contains("<sleepState version=\"1.1\"><operate>1</operate><mode>0</mode><panPos>120</panPos>"
                                                  "<tiltPos>-5</tiltPos><imageName>privacyPositionImage</imageName></sleepState>"));
        QVERIFY(snapBody(2, true).contains("<Snap version=\"1.1\"><channelId>2</channelId><logicChannel>2</logicChannel>"
                                           "<time>0</time><fullFrame>0</fullFrame><streamType>sub</streamType></Snap>"));
        QCOMPARE(snapPictureSize("<body><Snap><channelId>0</channelId><fileName>a.jpg</fileName><pictureSize>1234</pictureSize></Snap></body>"), qint64(1234));
    }

    void sleepStatusReport()
    {
        // 623: <statusList><status> items.
        bool ok = false;
        auto items = parseSleepStatusReport(
            "<body><sleepStatusList version=\"1.1\"><statusList>"
            "<status><channelId>0</channelId><sleep>1</sleep></status>"
            "<status><channelId>3</channelId><sleep>0</sleep></status>"
            "<other>9</other>"
            "</statusList></sleepStatusList></body>", &ok);
        QVERIFY(ok);
        QCOMPARE(items.size(), 2);
        QCOMPARE(items.at(0).channel, 0);
        QVERIFY(items.at(0).sleep);
        QCOMPARE(items.at(1).channel, 3);
        QVERIFY(!items.at(1).sleep);
        QCOMPARE(kCmdSleepStatusReport, quint32(623));
        // Any non-zero sleep is on; an item without channelId is channel 0.
        items = parseSleepStatusReport("<body><r><statusList><status><sleep>2</sleep></status></statusList></r></body>", &ok);
        QVERIFY(ok && items.size() == 1 && items.at(0).channel == 0 && items.at(0).sleep);
        // A <sleep> at the top is an item of its own (channel 0).
        items = parseSleepStatusReport("<body><r><sleep>1</sleep></r></body>", &ok);
        QVERIFY(ok && items.size() == 1 && items.at(0).channel == 0 && items.at(0).sleep);
        // A device tag "chan" reads as channelId.
        items = parseSleepStatusReport("<body><r><statusList><status><chan>5</chan><sleep>1</sleep></status></statusList></r></body>", &ok);
        QVERIFY(ok && items.size() == 1 && items.at(0).channel == 5);
        // An int that doesn't read drops the report.
        items = parseSleepStatusReport("<body><r><statusList><status><channelId>x</channelId><sleep>1</sleep></status></statusList></r></body>", &ok);
        QVERIFY(!ok && items.isEmpty());
        items = parseSleepStatusReport("<body><r><statusList><status><channelId>1</channelId><sleep></sleep></status></statusList></r></body>", &ok);
        QVERIFY(!ok && items.isEmpty());
        items = parseSleepStatusReport("<body><r><sleep>1234567890123</sleep></r></body>", &ok);
        QVERIFY(!ok && items.isEmpty());
        // atoi on a 64-bit long: a 12-digit number keeps its low 32 bits, so
        // 999999999999 is on and 4294967296 (2^32) is off.
        items = parseSleepStatusReport("<body><r><sleep>999999999999</sleep></r></body>", &ok);
        QVERIFY(ok && items.size() == 1 && items.at(0).sleep);
        items = parseSleepStatusReport("<body><r><sleep>4294967296</sleep></r></body>", &ok);
        QVERIFY(ok && items.size() == 1 && !items.at(0).sleep);
        int v = 7;
        QVERIFY(sdkXmlInt(u"-", &v) && v == 0);
        QVERIFY(sdkXmlInt(u" 12 ", &v) && v == 12);
        QVERIFY(!sdkXmlInt(u"+1", &v));
        // A failed read.
        items = parseSleepStatusReport("<body><r><sleep><x/>1</sleep></r></body>", &ok);
        QVERIFY(!ok && items.isEmpty());
        items = parseSleepStatusReport("<body><r><sleep><!--c-->1</sleep></r></body>", &ok);
        QVERIFY(!ok && items.isEmpty());
        // ...but white space before the text is no child, and what follows
        // the text is ignored.
        items = parseSleepStatusReport("<body><r><sleep> 1<x/></sleep></r></body>", &ok);
        QVERIFY(ok && items.size() == 1 && items.at(0).sleep);
        // No more than 64 items.
        QByteArray many = "<body><r><statusList>";
        for (int i = 0; i < 70; ++i)
            many += "<status><channelId>" + QByteArray::number(i) + "</channelId><sleep>1</sleep></status>";
        many += "</statusList></r></body>";
        items = parseSleepStatusReport(many, &ok);
        QVERIFY(ok);
        QCOMPARE(items.size(), 64);
        QCOMPARE(items.last().channel, 63);
    }

    void pirSwitchWire()
    {
        // switchPir's 213: only rfID and enable (changed fields "<bEnable>").
        const QByteArray b = buildRfAlarmEnable(3, true);
        QVERIFY(b.contains("<rfAlarmCfg version=\"1.1\"><rfID>3</rfID><enable>1</enable></rfAlarmCfg>"));
        QVERIFY(!b.contains("timeBlockList") && !b.contains("alarmHandle") && !b.contains("interval"));
        QVERIFY(buildRfAlarmEnable(0, false).contains("<enable>0</enable>"));
        // A channel's <rfVersion> 2 or 4; the device's host <rfVersion> with
        // a login <rfNumber> below 2.
        const QHash<QString, int> item{{"rfVersion", 4}}, host{{"rfVersion", 2}};
        QVERIFY(rfConfigAbility(item, {}, 8, false));
        QVERIFY(!rfConfigAbility({{"rfVersion", 1}}, host, 1, false));
        QVERIFY(rfConfigAbility({}, host, 1, true));
        QVERIFY(rfConfigAbility({}, host, 0, true));
        QVERIFY(!rfConfigAbility({}, host, 2, true));
        QVERIFY(!rfConfigAbility(item, {{"rfVersion", 3}}, 1, true));
        // <powerSupplyStatus> read by prefix (strncasecmp with the literal's
        // length).
        QCOMPARE(parseBatteryInfo("<body><BatteryInfo><powerSupplyStatus>NormalX</powerSupplyStatus>"
                                  "</BatteryInfo></body>").value("powerSupplyStatus").toString(), QString("normal"));
        QCOMPARE(parseBatteryInfo("<body><BatteryInfo><powerSupplyStatus>norm</powerSupplyStatus>"
                                  "</BatteryInfo></body>").value("powerSupplyStatus").toString(), QString("unknown"));
    }

    void sceneModePageWire()
    {
        // 602 leaves out a key/private field that is -1 (the read lacked it).
        QVariantMap m = parseSceneMode("<body><sceneModeCfg><enable>1</enable><curSceneId>2</curSceneId>"
                                       "<keyEnable>1</keyEnable><ipcTask>record</ipcTask></sceneModeCfg></body>");
        QVERIFY(m.value("supportKeyEnable").toBool());
        QVERIFY(!m.value("supportEnterPrivateMode").toBool());
        QCOMPARE(m.value("enterPrivateMode").toInt(), -1);
        QVERIFY(find("sceneMode")->setCommand == 602);
        m.insert("enable", false);
        QByteArray b = buildSceneModeCfg(-1, m);
        QVERIFY(b.contains("<sceneModeCfg version=\"1.1\"><enable>0</enable><curSceneId>2</curSceneId>"
                           "<keyEnable>1</keyEnable></sceneModeCfg>"));
        QVERIFY(!b.contains("enterPrivateMode"));
        // 605 cuts names/remarks at a UTF-8 boundary (127 bytes): 42 x 3-byte chars.
        QVariantMap cjk{{"name", "n"}, {"description", QString(52, QChar(0x4E2D))}};
        QVERIFY(buildScene(-1, cjk).contains("<description>" + QString(42, QChar(0x4E2D)).toUtf8() + "</description>"));
        // 836 always carries both limits (missing = 0).
        QCOMPARE(parseSceneScheduleV2("<body><sceneScheduleV2></sceneScheduleV2></body>").value("limits").toMap().value("minInterval"), QVariant(0));
        QVERIFY(!b.contains("Extension"));
        QHash<QString, int> a{{"sceneModeCfg", 5}};
        QVERIFY(sceneModeRange(&a).value("supportSceneScheduleV2").toBool());
        QVERIFY(sceneScheduleV2Supported(&a));
        a["sceneModeCfg"] = 3;
        QVERIFY(!sceneScheduleV2Supported(&a));
        // 603: up to 8 ids; a ninth fails the read.
        m = parseSceneIdList("<body><sceneIdList><id>1</id><id>2</id><id>3</id></sceneIdList></body>");
        QCOMPARE(m.value("sceneId").toList(), (QVariantList{1, 2, 3}));
        QByteArray nine = "<body><sceneIdList>";
        for (int i = 0; i < 9; ++i)
            nine += "<id>" + QByteArray::number(i) + "</id>";
        QVERIFY(parseSceneIdList(nine + "</sceneIdList></body>").isEmpty());
        // 604 / 847 request and reply.
        QVERIFY(find("sceneById")->getCommand == 604 && find("sceneDefById")->getCommand == 847);
        QVERIFY(querySceneId(-1, {{"sceneId", 4}}).contains("<sceneCfg version=\"1.1\"><id>4</id></sceneCfg>"));
        m = parseScene("<body><sceneCfg version=\"1.1\"><valid>1</valid><id>4</id><delay>1</delay><iconId>2</iconId>"
                       "<iconColor>purple_5</iconColor><name>Night</name><description>d</description>"
                       "<ipc><chn>0</chn><switch>5</switch></ipc></sceneCfg></body>");
        QCOMPARE(m.value("sceneId").toInt(), 4);
        QCOMPARE(m.value("modeDelay").toInt(), 1);
        QCOMPARE(m.value("ipcTask").toList(), (QVariantList{5}));
        // 605 writes every field, then ipc/iot entries by index.
        QVERIFY(find("sceneSet")->setCommand == 605 && find("sceneSet")->getCommand == 0);
        m.insert("name", "A&B");
        b = buildScene(-1, m);
        QVERIFY(b.contains("<sceneCfg version=\"1.1\"><valid>1</valid><id>4</id><delay>1</delay><iconId>2</iconId>"
                           "<iconColor>purple_5</iconColor><name>A&amp;B</name><description>d</description>"
                           "<ipc><chn>0</chn><switch>5</switch></ipc></sceneCfg>"));
        // 836/837: weekMask bit 0 = sunday.
        m = parseSceneScheduleV2("<body><sceneScheduleV2><maxEntry>20</maxEntry><minInterval>30</minInterval>"
                                 "<entry><index>0</index><weekMask>65</weekMask><startMinute>540</startMinute>"
                                 "<endMinute>1080</endMinute><sceneId>2</sceneId></entry></sceneScheduleV2></body>");
        const QVariantMap e = m.value("entry").toList().value(0).toMap();
        QCOMPARE(e.value("week").toStringList(), (QStringList{"sunday", "saturday"}));
        QCOMPARE(m.value("limits").toMap().value("maxEntry").toInt(), 20);
        b = buildSceneScheduleV2(-1, m);
        QVERIFY(b.contains("<sceneScheduleV2 version=\"1.1\"><entry><weekMask>65</weekMask><startMinute>540</startMinute>"
                           "<endMinute>1080</endMinute><sceneId>2</sceneId></entry></sceneScheduleV2>"));
        QVERIFY(find("sceneScheduleV2")->getCommand == 836 && find("sceneScheduleV2")->setCommand == 837);
    }

    void sceneStatusIndexesIpcTasksByChannel()
    {
        // Entry i = <switch> of the <ipc> with <chn> i, else 0; one entry per
        // <ipc>.
        const QVariantMap m = parseSceneStatus(
            "<body><sceneCfg version=\"1.1\"><valid>1</valid><id>2</id><name>away</name>"
            "<ipc><chn>1</chn><switch>129</switch></ipc><ipc><chn>5</chn><switch>1</switch></ipc>"
            "</sceneCfg></body>");
        QCOMPARE(m.value("name").toString(), QStringLiteral("away"));
        QCOMPARE(m.value("ipcTask").toList(), (QVariantList{0, 129}));
        QVERIFY(find("sceneStatus") && find("sceneStatus")->getCommand == 621 && find("sceneStatus")->hostScope);
    }

    void featureTrackFollowsTheSdk()
    {
        const QVariantMap m = parseFeatureTrack(
            "<body><featureTrackCfg version=\"1.1\"><enable>1</enable><ability>3</ability>"
            "<trackTypeList><type>people</type></trackTypeList>"
            "<trackPriorityList><type>people</type><type>vehicle</type></trackPriorityList>"
            "<supportTrackType><type>people</type><type>vehicle</type></supportTrackType>"
            "<streamTypeList><type>mainStream</type><type>featureTrack</type></streamTypeList>"
            "</featureTrackCfg></body>");
        QVERIFY(m.value("enable").toBool());
        QVERIFY(m.value("supportType").toBool() && m.value("supportPriority").toBool());
        QCOMPARE(m.value("types").toStringList(), QStringList{"people"});
        QCOMPARE(m.value("priorities").toStringList(), (QStringList{"people", "vehicle"}));
        QCOMPARE(m.value("supportTypes").toStringList(), (QStringList{"people", "vehicle"}));
        QVERIFY(m.value("featureTrackStream").toBool());
        // Lists only pass with their ability bit.
        const QVariantMap bare = parseFeatureTrack(
            "<body><featureTrackCfg><enable>0</enable><ability>0</ability>"
            "<trackTypeList><type>people</type></trackTypeList><streamTypeList><type>mainStream</type></streamTypeList>"
            "</featureTrackCfg></body>");
        QVERIFY(bare.value("types").toStringList().isEmpty());
        QVERIFY(!bare.value("featureTrackStream").toBool());
        QVERIFY(parseFeatureTrack("<body><AiCfg/></body>").isEmpty());

        QVariantMap w = m;
        w["enable"] = false;
        const QByteArray x = buildFeatureTrack(6, w);
        QVERIFY(x.contains("<featureTrackCfg version=\"1.1\"><enable>0</enable><trackTypeList><type>people</type>"
                           "</trackTypeList><trackPriorityList><type>people</type><type>vehicle</type>"
                           "</trackPriorityList></featureTrackCfg>"));
        QVERIFY(!x.contains("channelId"));
        QVERIFY(!buildFeatureTrack(0, bare).contains("trackTypeList"));
        QVERIFY(readBackMatches("featureTrack", w, QVariantMap(w)));
        QVERIFY(!readBackMatches("featureTrack", w, m));

        // Gate: aitype bit 26 or 27 on either lens of a dual-lens channel.
        QHash<QString, int> a{{"aitype", 1 << 7}, {"@subItems", 2}, {"@sub1.aitype", 1 << 26}};
        QVERIFY(featureTrackSupported(&a));
        QVERIFY(featureTrackRange(&a).value("smartTrack").toBool());
        QVERIFY(!featureTrackRange(&a).value("streamTypeListBit").toBool());
        a.remove("@sub1.aitype");
        QVERIFY(!featureTrackSupported(&a));
        a = {{"aitype", 1 << 27}};
        QVERIFY(featureTrackSupported(&a));
        QVERIFY(!featureTrackRange(&a).value("smartTrack").toBool());
        const Feature *f = find("featureTrack");
        QVERIFY(f && f->getCommand == 803 && f->setCommand == 804 && !f->hostScope);

        // Playback tracking stream: lens aitype bit 26 && replayVersion bit 18
        // (the channel item's on an NVR, the host's on a stand-alone camera).
        const QHash<QString, int> host{{"replayVersion", 1 << 18}};
        QHash<QString, int> item{{"aitype", 1 << 26}};
        QCOMPARE(replayFeatureTrackLenses(item, host, true), 3);  // no subchannels: -1 both groups
        QCOMPARE(replayFeatureTrackLenses(item, {}, true), 0);
        QCOMPARE(replayFeatureTrackLenses(item, host, false), 0); // NVR asks the channel
        item["replayVersion"] = 1 << 18;
        QCOMPARE(replayFeatureTrackLenses(item, {}, false), 3);
        // Binocular on an NVR: each group's own subchannel.
        item = {{"replayVersion", 1 << 18}, {"aitype", 0}, {"@subItems", 2},
                {"@sub0.aitype", 0}, {"@sub1.aitype", 1 << 26}};
        QCOMPARE(replayFeatureTrackLenses(item, {}, false), 2);
        // A stand-alone camera reads the channel's own flag.
        QCOMPARE(replayFeatureTrackLenses(item, host, true), 0);
    }

    // tip and button lights only on a doorbell.
    void lightGatesSplitDoorbellLights()
    {
        QHash<QString, int> a{{"ledCtrl", 0x1 | (1 << 10) | (1 << 21)}, {"@channelType", 4}};
        QVariantMap g = lightGatesRange(&a);
        QVERIFY(g.value("tip").toBool());
        QVERIFY(g.value("doorbellLight").toBool());
        QVERIFY(g.value("doorbellRgb").toBool());
        QVERIFY(!g.value("power").toBool());
        a["@channelType"] = 0;
        a[kDeviceTypeKey] = 10; // channelType wins over the login type
        g = lightGatesRange(&a);
        QVERIFY(g.value("power").toBool());
        QVERIFY(!g.value("tip").toBool() && !g.value("doorbellLight").toBool());
        a.remove("@channelType");
        QVERIFY(isDoorbellDevice(&a));
        a[kDeviceTypeKey] = 2;
        QVERIFY(!isDoorbellDevice(&a));
        a[kDoorbellModelKey] = 1;
        QVERIFY(isDoorbellDevice(&a));
        QVERIFY(isDoorbellModel(QStringLiteral(" reolink video doorbell poe ")));
        QVERIFY(!isDoorbellModel(QStringLiteral("RLC-810A")));
    }

    void humanBlurFollowsTheSdk()
    {
        const QByteArray xml = R"(<?xml version="1.0" encoding="UTF-8" ?>
<body><humanBlurCfg version="1.1"><enable>1</enable><current><width>16</width><height>16</height></current>
<options><item><width>8</width><height>8</height></item><item><width>16</width><height>16</height></item>
<item><width>32</width><height>32</height></item></options></humanBlurCfg></body>)";
        const QVariantMap m = parseHumanBlur(xml);
        QVERIFY(m.value("enable").toBool());
        QCOMPARE(m.value("width").toInt(), 16);
        QCOMPARE(m.value("options").toList().size(), 3);
        QCOMPARE(m.value("options").toList().at(2).toMap().value("height").toInt(), 32);
        QCOMPARE(buildHumanBlur(2, {{"enable", false}, {"width", 8}, {"height", 8}}),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><humanBlurCfg version=\"1.1\">"
                            "<enable>0</enable><current><width>8</width><height>8</height></current>"
                            "</humanBlurCfg></body>\n"));
        QVERIFY(readBackMatches("humanBlur", {{"enable", true}}, m));
        QVERIFY(readBackMatches("humanBlur", {{"width", 16}, {"height", 16}}, m));
        QVERIFY(!readBackMatches("humanBlur", {{"width", 32}, {"height", 32}}, m));
        QVERIFY(!readBackMatches("humanBlur", {{"enable", false}}, m));
        QVERIFY(find("humanBlur") && find("humanBlur")->getCommand == 818 && find("humanBlur")->setCommand == 819);
    }

    // Cmd 46 on the RLN8-410's ch 0 (probed 12-10, valueTable trimmed): both
    // shapes sent, so the "new MD" one (sensInfoNew wins).
    void mdSensFollowsTheSdk()
    {
        const QByteArray xml = R"(<?xml version="1.0" encoding="UTF-8" ?>
<body>
<MD version="1.1">
<channelId>0</channelId>
<separateCfg>
<nonDetectArea>0</nonDetectArea>
</separateCfg>
<enable>1</enable>
<usepir>0</usepir>
<width>120</width>
<height>33</height>
<scope>
<columns>120</columns>
<rows>33</rows>
<valueTable>AAAA</valueTable>
</scope>
<sensitivityInfoList>
<sensitivityInfo><id>0</id><sensitivity>10</sensitivity><beginHour>0</beginHour><beginMinute>0</beginMinute><endHour>6</endHour><endMinute>0</endMinute></sensitivityInfo>
<sensitivityInfo><id>1</id><sensitivity>10</sensitivity><beginHour>6</beginHour><beginMinute>0</beginMinute><endHour>12</endHour><endMinute>0</endMinute></sensitivityInfo>
<sensitivityInfo><id>2</id><sensitivity>10</sensitivity><beginHour>12</beginHour><beginMinute>0</beginMinute><endHour>18</endHour><endMinute>0</endMinute></sensitivityInfo>
<sensitivityInfo><id>3</id><sensitivity>10</sensitivity><beginHour>18</beginHour><beginMinute>0</beginMinute><endHour>23</endHour><endMinute>59</endMinute></sensitivityInfo>
</sensitivityInfoList>
<sensInfoNew>
<sensitivityDefault>50</sensitivityDefault>
<sensInfoList />
</sensInfoNew>
<timeBlockList />
</MD>
</body>
)";
        const Feature *f = find("mdSens");
        QVERIFY(f && f->getCommand == 46 && f->setCommand == 47);
        QVariantMap m = parseMdSens(xml);
        QCOMPARE(m.value("mode").toString(), QStringLiteral("new"));
        QCOMPARE(m.value("sensDef").toInt(), 1); // 51 - 50
        QVERIFY(m.value("sens").toList().isEmpty());
        QVERIFY(m.value("enable").toBool());
        QCOMPARE(m.value("timeTable").toString(), QString(168, QLatin1Char('0')));

        // Unchanged: the body is the device's own <MD>.
        QByteArray body = buildMdSens(0, m);
        QVERIFY(body.contains("<sensInfoList />"));
        QVERIFY(body.contains("<timeBlockList />"));

        // A frame and a new default: only <sensInfoNew> is rebuilt.
        QVariantMap w = m;
        w.insert("sensDef", 20);
        w.insert("sens", QVariantList{QVariantMap{{"priority", 4}, {"sensitivity", 41}, {"beginHour", 22},
                                                  {"beginMin", 30}, {"endHour", 6}, {"endMin", 0}}});
        body = buildMdSens(0, w);
        QVERIFY(body.contains("<sensInfoNew><sensitivityDefault>31</sensitivityDefault><sensInfoList><sensInfo>"
                              "<priority>4</priority><sensitivity>10</sensitivity><beginHour>22</beginHour>"
                              "<beginMinute>30</beginMinute><endHour>6</endHour><endMinute>0</endMinute>"
                              "</sensInfo></sensInfoList></sensInfoNew>"));
        QVERIFY(body.contains("<sensitivity>10</sensitivity><beginHour>0</beginHour>")); // old list untouched
        QVERIFY(body.contains("<timeBlockList />"));
        QVERIFY(body.contains("<valueTable>AAAA</valueTable>"));
        const QVariantMap after = parseMdSens(body);
        QCOMPARE(after.value("sensDef").toInt(), 20);
        QCOMPARE(after.value("sens").toList().size(), 1);
        QVERIFY(readBackMatches("mdSens", {{"sensDef", 20}, {"sens", w.value("sens")}}, after));
        QVERIFY(!readBackMatches("mdSens", {{"sensDef", 21}}, after));

        // The switch and the schedule.
        w = m;
        w.insert("enable", false);
        QString tt(168, QLatin1Char('0'));
        for (int h = 8; h <= 17; ++h)
            tt[24 + h] = QLatin1Char('1'); // Monday 08-17
        w.insert("timeTable", tt);
        body = buildMdSens(0, w);
        QVERIFY(body.contains("</separateCfg>\n<enable>0</enable>"));
        QVERIFY(body.contains("<timeBlock><enable>0</enable><weekDay>Sunday</weekDay><beginHour>0</beginHour>"
                              "<endHour>23</endHour></timeBlock>"));
        QVERIFY(body.contains("<timeBlock><enable>0</enable><weekDay>Monday</weekDay><beginHour>0</beginHour>"
                              "<endHour>7</endHour></timeBlock><timeBlock><enable>1</enable><weekDay>Monday"
                              "</weekDay><beginHour>8</beginHour><endHour>17</endHour></timeBlock><timeBlock>"
                              "<enable>0</enable><weekDay>Monday</weekDay><beginHour>18</beginHour><endHour>23"
                              "</endHour></timeBlock>"));
        QCOMPARE(parseMdSens(body).value("timeTable").toString(), tt);

        // Old MD: no <sensInfoNew>.
        QByteArray old = xml;
        old.replace(old.indexOf("<sensInfoNew>"), old.indexOf("<timeBlockList") - old.indexOf("<sensInfoNew>"), "");
        m = parseMdSens(old);
        QCOMPARE(m.value("mode").toString(), QStringLiteral("old"));
        QCOMPARE(m.value("segments").toList().size(), 4);
        QCOMPARE(m.value("segments").toList().at(3).toMap().value("endMin").toInt(), 59);
        QCOMPARE(m.value("segments").toList().at(0).toMap().value("sensitivity").toInt(), 41);
        QVariantList segs = m.value("segments").toList();
        QVariantMap s0 = segs.at(0).toMap();
        s0.insert("sensitivity", 50);
        segs[0] = s0;
        w = m;
        w.insert("segments", segs);
        body = buildMdSens(0, w);
        QVERIFY(body.contains("<sensitivityInfoList><sensitivityInfo><id>0</id><sensitivity>1</sensitivity>"
                              "<beginHour>0</beginHour><beginMinute>0</beginMinute><endHour>6</endHour>"
                              "<endMinute>0</endMinute></sensitivityInfo><sensitivityInfo><id>1</id>"
                              "<sensitivity>10</sensitivity>"));
        QVERIFY(readBackMatches("mdSens", {{"segments", segs}}, parseMdSens(body)));
    }

    // cmd 299 <imageStatusDetect> and the AiCfg write.
    void imageDetectFollowsTheSdk()
    {
        const Feature *f = find("imageDetect");
        QVERIFY(f && f->getCommand == 299 && f->setCommand == 300 && f->supported && f->range);
        const QHash<QString, int> none{{"aitype", 106295}};
        QVERIFY(!f->supported(&none));
        const QHash<QString, int> all{{"imageDetectVersion", 0xf}};
        QVERIFY(f->supported(&all));
        QVERIFY(f->range(&all).value("supportExposeDetectLevel").toBool());
        const QHash<QString, int> one{{"imageDetectVersion", 0x3}};
        QVERIFY(f->range(&one).value("supportGlareDetectLevel").toBool());
        QVERIFY(!f->range(&one).value("supportBinoDiffDetectLevel").toBool());
        // The RLN8-410 ch 0 reply has no <imageStatusDetect>.
        QVariantMap m = parseImageDetect(R"(<body><AiCfg version="1.1"><channelId>0</channelId><smartTrack>0</smartTrack>
<detectType>people,vehicle,dog_cat</detectType></AiCfg></body>)");
        QVERIFY(!m.value("imageDetectEnable").toBool());
        QVERIFY(!m.contains("glareEnable"));
        m = parseImageDetect(R"(<body><AiCfg version="1.1"><imageStatusDetect><imageDetectEnable>1</imageDetectEnable>
<glareEnable>0</glareEnable></imageStatusDetect></AiCfg></body>)");
        QVERIFY(m.value("imageDetectEnable").toBool());
        QVERIFY(m.contains("glareEnable") && !m.contains("exposeEnable"));
        QCOMPARE(buildImageDetect(3, {{"imageDetectEnable", true}, {"glareEnable", true}}),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><AiCfg version=\"1.1\">"
                            "<channelId>3</channelId><imageStatusDetect><imageDetectEnable>1</imageDetectEnable>"
                            "<glareEnable>1</glareEnable></imageStatusDetect></AiCfg></body>\n"));
        QVERIFY(readBackMatches("imageDetect", {{"imageDetectEnable", true}}, m));
    }

    // Sound / cry detection on cmd 299/300.
    void soundDetectFollowsTheSdk()
    {
        const Feature *f = find("soundDetect");
        QVERIFY(f && f->getCommand == 299 && f->setCommand == 300 && !f->supported);
        QVariantMap m = parseSoundDetect(R"(<body><AiCfg version="1.1"><channelId>0</channelId><smartTrack>0</smartTrack>
<detectType>people,vehicle,dog_cat</detectType></AiCfg></body>)");
        QCOMPARE(m.value("cryAbility").toInt(), 0);
        QVERIFY(!m.contains("level"));
        QVERIFY(m.value("modelVersion").toString().isEmpty());
        m = parseSoundDetect(R"(<body><AiCfg version="1.1"><cryDetectLevel>4</cryDetectLevel><cryDetectAbility>1</cryDetectAbility>
<soundDetect><modelVersion>sed_v1</modelVersion><labelList><id>dog_bark</id><id>glass_break</id></labelList></soundDetect></AiCfg></body>)");
        QCOMPARE(m.value("level").toInt(), 4);
        QCOMPARE(m.value("modelVersion").toString(), QStringLiteral("sed_v1"));
        QCOMPARE(m.value("labels").toStringList(), QStringList({"dog_bark", "glass_break"}));
        QCOMPARE(buildSoundDetect(2, {{"level", 3}}),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><AiCfg version=\"1.1\">"
                            "<channelId>2</channelId><cryDetectLevel>3</cryDetectLevel></AiCfg></body>\n"));
        QVERIFY(readBackMatches("soundDetect", {{"level", 4.0}}, m));
        QVERIFY(!readBackMatches("soundDetect", {{"level", 2}}, m));
    }

    // AI tracking on cmd 299/300 and its schedule on 436/437.
    void aiTrackFollowsTheSdk()
    {
        const Feature *f = find("aiTrack");
        QVERIFY(f && f->getCommand == 299 && f->setCommand == 300 && f->supported && f->range);
        QHash<QString, int> ab{{"aitype", (1 << 1) | (1 << 2) | (1 << 7) | (1 << 12) | (1 << 14)}};
        QVERIFY(f->supported(&ab));
        QVariantMap r = f->range(&ab);
        QCOMPARE(r.value("types").toStringList(), QStringList({"people", "vehicle", "dog_cat"}));
        QCOMPARE(r.value("animalName").toString(), QStringLiteral("dogCat"));
        QVERIFY(r.value("schedule").toBool() && !r.value("priority").toBool());
        QHash<QString, int> none{{"aitype", 1 << 13}};
        QVERIFY(!f->supported(&none));
        // The X16's reply shape (probed 12-06: on, PT only, three types).
        QVariantMap m = parseAiTrack(R"(<body><AiCfg version="1.1"><channelId>6</channelId><smartTrack>1</smartTrack>
<smartTrackType>people,vehicle,dog_cat</smartTrackType><smartTrackMode>1</smartTrackMode>
<smartTrackModeAbility>5</smartTrackModeAbility><trackMethod>ptTracking</trackMethod>
<smartTrackObjectDisappearDelay>20</smartTrackObjectDisappearDelay><smartTrackObjectStopDelay>30</smartTrackObjectStopDelay>
<trackPriorities><item>vehicle</item><item>people</item></trackPriorities></AiCfg></body>)");
        QVERIFY(m.value("enable").toBool() && m.value("hasTypes").toBool());
        QCOMPARE(m.value("types").toStringList(), QStringList({"people", "vehicle", "dog_cat"}));
        QCOMPARE(m.value("mode").toString(), QStringLiteral("onlyPt"));
        QCOMPARE(m.value("modes").toStringList(), QStringList({"none", "onlyPt", "preferDigital"}));
        QCOMPARE(m.value("disappearDelay").toInt(), 20);
        QCOMPARE(m.value("stopDelay").toInt(), 30);
        QCOMPARE(m.value("variant").toString(), QStringLiteral("normal"));
        QCOMPARE(m.value("priorities").toStringList(), QStringList({"vehicle", "people"}));
        // No mode ability: no mode; unnamed delays stay -1.
        const QVariantMap bare = parseAiTrack(R"(<body><AiCfg><smartTrack>0</smartTrack></AiCfg></body>)");
        QVERIFY(!bare.contains("mode") && !bare.value("hasTypes").toBool());
        QCOMPARE(bare.value("disappearDelay").toInt(), -1);
        m.insert("enable", false);
        m.insert("types", QStringList({"dog_cat", "people"}));
        m.insert("mode", "preferDigital");
        m.insert("priorities", QStringList({"people", "dogCat", "animal"}));
        QCOMPARE(buildAiTrack(6, m),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><AiCfg version=\"1.1\">"
                            "<channelId>6</channelId><smartTrack>0</smartTrack>"
                            "<smartTrackType>people,dog_cat</smartTrackType><smartTrackMode>3</smartTrackMode>"
                            "<smartTrackObjectDisappearDelay>20</smartTrackObjectDisappearDelay>"
                            "<smartTrackObjectStopDelay>30</smartTrackObjectStopDelay>"
                            "<trackPriorities><item>people</item><item>animal</item></trackPriorities>"
                            "</AiCfg></body>\n"));
        QVERIFY(!buildAiTrack(6, bare).contains("smartTrackMode"));
        QVERIFY(!buildAiTrack(6, bare).contains("Delay"));
        QVariantMap after = m;
        after.insert("types", QStringList({"people", "dog_cat"}));
        QVERIFY(readBackMatches("aiTrack", m, after));
        after.insert("stopDelay", 10);
        QVERIFY(!readBackMatches("aiTrack", m, after));

        const Feature *s = find("aiTrackSchedule");
        QVERIFY(s && s->getCommand == 436 && s->setCommand == 437 && s->supported(&ab));
        QHash<QString, int> noSched{{"aitype", 1 << 7}};
        QVERIFY(!s->supported(&noSched));
        const QString week = QString(24, u'1').repeated(7);
        QCOMPARE(parseTrackSchedule("<body><trackSchedule version=\"1.1\"><timeTable>" + week.toLatin1()
                                    + "</timeTable></trackSchedule></body>")
                     .value("timeTable").toString(), week);
        QString t = QString(168, u'0');
        t[25] = u'1';
        QCOMPARE(buildTrackSchedule(6, {{"timeTable", t}}),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><trackSchedule version=\"1.1\">"
                            "<channelId>6</channelId><timeTable>") + t.toLatin1()
                     + "</timeTable></trackSchedule></body>\n");
    }

    // Cmd 132 on the RLN8-410's ch 0 (probed 12-09, trimmed).
    void detectGatesFollowTheSdk()
    {
        const Feature *f = find("detectGates");
        QVERIFY(f && f->getCommand == 0 && f->range);
        // An RLN8-410 channel: no <motion>/<mdConfig>, <audioVersion> 31.
        const QHash<QString, int> nvr{{kDeviceTypeKey, 3}, {"aitype", 106295}, {"audioVersion", 31},
                                     {"battery", 0}, {"host.emailVersion", 19}};
        QVariantMap g = f->range(&nvr);
        QVERIFY(g.value("ai").toBool());
        QVERIFY(g.value("md").toBool());
        QVERIFY(g.value("whistle").toBool());
        QCOMPARE(g.value("whistleSource").toString(), QStringLiteral("self"));
        QVERIFY(g.value("emailTask").toBool());
        QVERIFY(!whistleMdSupported(&nvr));
        // An empty NVR channel: no AI, no siren.
        const QHash<QString, int> empty{{kDeviceTypeKey, 3}, {"aitype", 0}, {"audioVersion", 0}};
        g = f->range(&empty);
        QVERIFY(!g.value("ai").toBool());
        QVERIFY(!g.value("whistle").toBool());
        // Not listed: NVR channels get the MD route, cameras fall back to the
        // host <audioAlarm>.
        const QHash<QString, int> bare{{kDeviceTypeKey, 3}};
        QCOMPARE(f->range(&bare).value("whistleSource").toString(), QStringLiteral("md"));
        QVERIFY(!f->range(&bare).value("whistle").toBool());
        QVERIFY(whistleMdSupported(&bare));
        const QHash<QString, int> ipc{{kDeviceTypeKey, 2}, {"host.audioAlarm", 1}};
        g = f->range(&ipc);
        QVERIFY(g.value("whistle").toBool());
        QCOMPARE(g.value("whistleSource").toString(), QStringLiteral("self"));
        // A battery camera: no MD; its siren rides the PIR alarm.
        const QHash<QString, int> bat{{kDeviceTypeKey, 2}, {"battery", 1}, {"rfVersion", 2},
                                     {"audioVersion", 0x8}};
        g = f->range(&bat);
        QVERIFY(!g.value("md").toBool());
        QVERIFY(g.value("whistle").toBool());
        QCOMPARE(g.value("whistleSource").toString(), QStringLiteral("pir"));
        QVERIFY(whistleRfSupported(&bat));
        // RF handle "audio" is bit 10.
        const QByteArray rf = R"(<?xml version="1.0" encoding="UTF-8" ?>
<body><rfAlarmCfg version="1.1"><rfID>0</rfID><enable>1</enable><alarmHandle><item><channel>0</channel>
<handleType>audio,push</handleType></item></alarmHandle></rfAlarmCfg></body>)";
        QVERIFY(parseRfAlarmAudio(rf).value("audio").toBool());
    }

    void playbackEventGatesFollowTheSdk()
    {
        const Feature *f = find("playbackEventGates");
        QVERIFY(f && f->getCommand == 0 && f->range);
        // No motion: rows follow eventTypeVersion / aitype / smartAI alone.
        const QHash<QString, int> cam{{kDeviceTypeKey, 2}, {"motion", 0},
                                      {"eventTypeVersion", (1 << 1) | (1 << 9) | (1 << 11)},
                                      {"aitype", (1 << 4) | (1 << 25)}, {"smartAI", (1 << 2) | (1 << 5)},
                                      {"audioVersion", 1 << 14}, {"animalType", 0x1fe}};
        QVariantMap g = f->range(&cam);
        QVERIFY(!g.value("md").toBool());
        QVERIFY(g.value("people").toBool());
        QVERIFY(!g.value("vehicle").toBool());
        QVERIFY(g.value("nonmotor").toBool());
        QVERIFY(g.value("animal").toBool());
        QCOMPARE(g.value("animalTypes").toInt(), 0x1fe);
        QVERIFY(g.value("visitorAnswered").toBool() && g.value("visitorNotAnswered").toBool());
        QVERIFY(!g.value("visitor").toBool()); // the answer event hides Ring
        QVERIFY(g.value("intrusion").toBool() && g.value("loss").toBool());
        QVERIFY(!g.value("crossline").toBool());
        QVERIFY(g.value("tamper").toBool());
        QVERIFY(g.value("lmsg").toBool());
        QVERIFY(!g.value("unlock").toBool());
        QVERIFY(!g.value("other").toBool());
        // Motion turns on vehicle, other, visitor, animal and package, not
        // people.
        const QHash<QString, int> md{{kDeviceTypeKey, 3}, {"motion", 1}};
        g = f->range(&md);
        for (const char *k : {"md", "vehicle", "other", "visitor", "animal", "package"})
            QVERIFY2(g.value(k).toBool(), k);
        QVERIFY(!g.value("people").toBool());
        QCOMPARE(g.value("animalTypes").toInt(), 0);
    }

    void displayGatesFollowTheSdk()
    {
        const Feature *f = find("displayGates");
        QVERIFY(f && f->getCommand == 0 && f->range);
        // RLN8-410 channel: newIspCfg 87811 (bit 16 set, bit 22 clear).
        const QHash<QString, int> nvr{{kDeviceTypeKey, 3}, {"newIspCfg", 87811}, {"osdCfg", 1}, {"battery", 1}};
        QVariantMap g = f->range(&nvr);
        QVERIFY(!g.value("nvm").toBool());
        QVERIFY(g.value("threshold").toBool());
        QVERIFY(g.value("waterMark").toBool());
        QVERIFY(!g.value("battery").toBool()); // never through an NVR
        QVERIFY(dayNightThresholdSupported(&nvr));
        // Night vision mode alone enables the threshold.
        const QHash<QString, int> nv{{kDeviceTypeKey, 2}, {"newIspCfg", 1 << 22}};
        QVERIFY(f->range(&nv).value("threshold").toBool());
        // Nothing listed: no threshold, no watermark.
        const QHash<QString, int> bare{{kDeviceTypeKey, 2}, {"battery", 2}};
        g = f->range(&bare);
        QVERIFY(!g.value("threshold").toBool());
        QVERIFY(!g.value("waterMark").toBool());
        QVERIFY(g.value("battery").toBool());
        QVERIFY(!dayNightThresholdSupported(&bare));
        QVERIFY(find("dayNightThreshold")->supported == &dayNightThresholdSupported);
        // Light and shadow: newIspCfg bit 14 when listed (87811 has it).
        QVERIFY(f->range(&nvr).value("brightDark").toBool());
        const QHash<QString, int> noBd{{kDeviceTypeKey, 2}, {"newIspCfg", 87811 & ~(1 << 14)}};
        QVERIFY(!f->range(&noBd).value("brightDark").toBool());
        QVERIFY(!f->range(&bare).value("brightDark").toBool());
    }

    void ispSceneReadsAndWritesOneScene()
    {
        const Feature *f = find("ispScene");
        QVERIFY(f && f->getCommand == 26 && f->setCommand == 25 && f->query);
        const QByteArray q = f->query(3, {{"videoParamSet", "nightBw"}});
        QVERIFY(q.contains("<VideoInput><videoParamSet>nightBw</videoParamSet></VideoInput>"));
        const QVariantMap v = f->parse(
            "<body><VideoInput version=\"1.1\"><channelId>3</channelId><videoParamSet>nightBw</videoParamSet>"
            "<bright>100</bright><contrast>110</contrast><saturation>120</saturation><hue>130</hue>"
            "<sharpen>140</sharpen></VideoInput><InputAdvanceCfg/></body>");
        QCOMPARE(v.value("videoParamSet").toString(), QStringLiteral("nightBw"));
        QCOMPARE(v.value("hue").toInt(), 130);
        QVERIFY(f->parse("<body><VideoInput><bright>1</bright></VideoInput></body>").isEmpty());
        QVariantMap w = v;
        w["bright"] = 90;
        const QByteArray b = f->build(3, w);
        QVERIFY(b.contains("<VideoInput version=\"1.1\"><channelId>3</channelId><videoParamSet>nightBw</videoParamSet>"
                           "<bright>90</bright><contrast>110</contrast><saturation>120</saturation><hue>130</hue>"
                           "<sharpen>140</sharpen></VideoInput>"));
        QVERIFY(readBackMatches("ispScene", w, w));
        QVERIFY(!readBackMatches("ispScene", w, v));
    }

    void soundGatesFollowTheSdk()
    {
        const Feature *f = find("soundGates");
        QVERIFY(f && f->getCommand == 0 && f->range);
        // RLN8-410 camera channels (probed): noAudio 0, audioVersion 31,
        // aitype 106295 (bit 15 set).
        const QHash<QString, int> nvr{{kDeviceTypeKey, 3}, {"noAudio", 0}, {"audioVersion", 31}, {"aitype", 106295}};
        QVariantMap g = f->range(&nvr);
        QVERIFY(g.value("audio").toBool());
        QVERIFY(g.value("denoise").toBool());
        QVERIFY(g.value("volume").toBool());
        QVERIFY(g.value("page").toBool());
        // noAudio 1, no AI denoise, audioVersion without bit 4.
        const QHash<QString, int> mute{{kDeviceTypeKey, 2}, {"noAudio", 1}, {"audioVersion", 0xf}, {"aitype", 0x7fff}};
        g = f->range(&mute);
        QVERIFY(!g.value("audio").toBool());
        QVERIFY(!g.value("denoise").toBool());
        QVERIFY(!g.value("volume").toBool());
        QVERIFY(!g.value("page").toBool());
        // AI denoise alone still offers Record Audio.
        const QHash<QString, int> dn{{kDeviceTypeKey, 2}, {"noAudio", 1}, {"aitype", 0x8000}};
        g = f->range(&dn);
        QVERIFY(g.value("audio").toBool() && g.value("denoise").toBool() && !g.value("volume").toBool());
        // Nothing listed: noAudio absent reads 0, so sound is supported.
        const QHash<QString, int> bare{{kDeviceTypeKey, 2}};
        g = f->range(&bare);
        QVERIFY(g.value("audio").toBool());
        QVERIFY(!g.value("denoise").toBool());
        QVERIFY(!g.value("volume").toBool());
        QVERIFY(!g.value("doorbell").toBool() && !g.value("buttonSound").toBool());
        // A doorbell (channelType 4): audioVersion bits 4 volume, 6 file
        // list, 7 auto reply, 9 visitor loudspeaker, 13 doorbell audio; AI
        // denoise is hidden on doorbells.
        const QHash<QString, int> bell{{kDeviceTypeKey, 2}, {"@channelType", 4}, {"noAudio", 1},
                                       {"aitype", 0x8000},
                                       {"audioVersion", (1 << 4) | (1 << 6) | (1 << 7) | (1 << 9) | (1 << 13)}};
        g = f->range(&bell);
        QVERIFY(g.value("doorbell").toBool() && g.value("page").toBool() && g.value("audio").toBool());
        QVERIFY(!g.value("denoise").toBool());
        QVERIFY(g.value("buttonSound").toBool() && g.value("replyVolume").toBool());
        QVERIFY(g.value("doorbellAudio").toBool() && g.value("audioFileList").toBool()
                && g.value("autoReply").toBool());
        // The button sound, no reply volume.
        const QHash<QString, int> bell9{{kDeviceTypeKey, 2}, {"@channelType", 4}, {"audioVersion", 1 << 9}};
        g = f->range(&bell9);
        QVERIFY(g.value("buttonSound").toBool() && !g.value("replyVolume").toBool()
                && !g.value("volume").toBool());
    }

    void doorbellAudioBodiesMatchTheSdk()
    {
        const Feature *f = find("doorbellButtonAudio");
        QVERIFY(f && f->getCommand == 789 && f->setCommand == 790);
        const QVariantMap v = f->parse(
            "<body><DoorbellAudioCfg version=\"1.1\"><id>-2</id><fileName>Chime</fileName><type>custom</type>"
            "<extId>17</extId><btnFormatSupport><format>adpcm</format><format>aac</format></btnFormatSupport>"
            "</DoorbellAudioCfg></body>");
        QCOMPARE(v.value("id").toInt(), -2);
        QCOMPARE(v.value("fileName").toString(), QStringLiteral("Chime"));
        QCOMPARE(v.value("btnFormatSupport").toStringList(), QStringList({"adpcm", "aac"}));
        // btnFormatSupport is never written.
        const QByteArray b = f->build(0, {{"id", -3}, {"type", "default"}, {"extId", "-3"},
                                          {"fileName", "Default Reply"}});
        QVERIFY(b.contains("<DoorbellAudioCfg version=\"1.1\"><id>-3</id><fileName>Default Reply</fileName>"
                           "<type>default</type><extId>-3</extId></DoorbellAudioCfg>"));
        QVERIFY(!b.contains("btnFormatSupport"));

        const Feature *list = find("audioFileList");
        QVERIFY(list && list->getCommand == 347);
        const QVariantList files = list->parse(
            "<body><audioFileInfoList><audioFileInfo><id>2</id><fileName>a</fileName><custom>0</custom>"
            "</audioFileInfo><audioFileInfo><id>5</id><fileName>b</fileName><custom>1</custom><audioLen>4</audioLen>"
            "</audioFileInfo></audioFileInfoList></body>").value("files").toList();
        QCOMPARE(files.size(), 2);
        QVERIFY(!files.at(0).toMap().value("custom").toBool());
        QCOMPARE(files.at(1).toMap().value("id").toInt(), 5);
        QVERIFY(files.at(1).toMap().value("custom").toBool());

        const Feature *ar = find("autoReply");
        QVERIFY(ar && ar->getCommand == 427);
        QCOMPARE(ar->parse("<body><AutoReply><enable>1</enable><timeout>30</timeout><audioId>4</audioId>"
                           "</AutoReply></body>").value("audioId").toInt(), 4);

        QVERIFY(audioAlarmPlayBody(1, 5, 1).contains(
            "<audioPlayInfo version=\"1.1\"><channelId>1</channelId><playMode>5</playMode>"
            "<playDuration>0</playDuration><playTimes>1</playTimes><onOff>0</onOff></audioPlayInfo>"));
        QVERIFY(playAudioFileBody(1, 5, 10).contains(
            "<audioFileInfo version=\"1.1\"><channelId>1</channelId><id>5</id><timeout>10</timeout></audioFileInfo>"));
    }

    void hostEntryGatesFollowTheApp()
    {
        const Feature *f = find("hostEntryGates");
        QVERIFY(f && f->getCommand == 0 && f->hostScope && f->range);
        // An NVR: HDD storage by type.
        QHash<QString, int> nvr{{kDeviceTypeKey, 3}};
        QVERIFY(f->range(&nvr).value("storage").toBool());
        // A camera with no SD card: no Storage page.
        QHash<QString, int> cam{{kDeviceTypeKey, 2}};
        QVERIFY(!f->range(&cam).value("storage").toBool());
    }

    void entryGatesFollowTheApp()
    {
        const Feature *f = find("entryGates");
        QVERIFY(f && f->getCommand == 0 && f->range && f->userAbility);
        // A camera on an NVR: no MD/AI, audio (no <noAudio>), no light;
        // the NVR's Record page is always there.
        QHash<QString, int> nvrCam{{kDeviceTypeKey, 3}, {"noAudio", 1}, {"motion", 0}};
        QVariantMap g = f->range(&nvrCam);
        QVERIFY(!g.value("detection").toBool() && !g.value("sounds").toBool() && !g.value("light").toBool());
        QVERIFY(g.value("recording").toBool());
        QCOMPARE(g.value("lightTitle").toString(), QString());
        nvrCam["ledCtrl"] = 0x2;
        nvrCam["lightType"] = 2;
        QCOMPARE(f->range(&nvrCam).value("lightTitle").toString(), QString("flood"));
        nvrCam["ledCtrl"] = 0x3;
        QCOMPARE(f->range(&nvrCam).value("lightTitle").toString(), QString());
        nvrCam["aitype"] = 1;
        QVERIFY(f->range(&nvrCam).value("detection").toBool());
        // PTZ: AI tracking (bit 7) or the feature track (26 / 27).
        QVERIFY(!f->range(&nvrCam).value("ptz").toBool());
        for (int bit : {7, 26, 27}) {
            nvrCam["aitype"] = 1 << bit;
            QVERIFY(f->range(&nvrCam).value("ptz").toBool());
            QCOMPARE(f->range(&nvrCam).value("autoFraming").toBool(), bit != 7); // the feature track alone
        }
        nvrCam["aitype"] = 1;
        // Standalone camera: the host <recordCfg>, else storage and no battery.
        QHash<QString, int> cam{{kDeviceTypeKey, 2}, {kSdCardKey, 1}};
        QVERIFY(f->range(&cam).value("recording").toBool());
        cam["host.battery"] = 1;
        QVERIFY(!f->range(&cam).value("recording").toBool());
        cam["host.recordCfg"] = 0x20;
        QVERIFY(f->range(&cam).value("recording").toBool());
        cam.remove(kSdCardKey);
        QVERIFY(!f->range(&cam).value("recording").toBool());
        // Hub camera: the channel's own <recordCfg>.
        QHash<QString, int> hubCam{{kDeviceTypeKey, 13}, {"recordCfg", 0}};
        QVERIFY(!f->range(&hubCam).value("recording").toBool());
        hubCam["recordCfg"] = 1;
        QVERIFY(f->range(&hubCam).value("recording").toBool());
    }

    void lightGatesFollowTheSdk()
    {
        const Feature *f = find("lightGates");
        QVERIFY(f && f->getCommand == 0 && f->range && f->userAbility);
        // Spotlight camera with IR (cmd-151 image ledState) and a status LED.
        QHash<QString, int> a{{kDeviceTypeKey, 2}, {"ledCtrl", 0x1003}, {"lightType", 1},
                              {"@user.chn.image.ledState", 1}};
        QVariantMap g = f->range(&a);
        QCOMPARE(g.value("white").toInt(), 1);
        QVERIFY(g.value("ir").toBool() && g.value("irBrightness").toBool() && g.value("power").toBool());
        QVERIFY(g.value("page").toBool());
        // lightType 2 is a floodlight; 0 falls back to binoType 2 + ledCtrl bit 4.
        a["lightType"] = 2;
        QCOMPARE(f->range(&a).value("white").toInt(), 2);
        a["lightType"] = 0;
        QCOMPARE(f->range(&a).value("white").toInt(), 1);
        a[kBinoTypeKey] = 2;
        a["ledCtrl"] = 0x12;
        QCOMPARE(f->range(&a).value("white").toInt(), 2);
        // No bit 1: no white light; bit 2 alone isn't one either.
        a["ledCtrl"] = 0x4;
        QCOMPARE(f->range(&a).value("white").toInt(), 0);
        // The night vision mode switch (<newIspCfg> bit 22) hides the IR
        // entry, but the page stays for it.
        QHash<QString, int> nvm{{kDeviceTypeKey, 2}, {"newIspCfg", 1 << 22}, {"@user.chn.image.ledState", 1}};
        g = f->range(&nvm);
        QVERIFY(!g.value("ir").toBool());
        QVERIFY(g.value("page").toBool());
        // Nothing: no lights.
        const QHash<QString, int> none{{kDeviceTypeKey, 3}, {"ledCtrl", 0}};
        g = f->range(&none);
        QVERIFY(!g.value("page").toBool() && !g.value("ir").toBool() && !g.value("power").toBool());

        // cmd 151: channel entries are kept per channel and added for the
        // feature's own channel only.
        const auto u = parseUserAbility(
            "<body><AbilityInfo version=\"1.1\"><userName>x</userName><network><subModule><abilityValue>"
            "ptop_rw</abilityValue></subModule></network><image><subModule><channelId>0</channelId>"
            "<abilityValue>ispBasic_rw, ledState_rw</abilityValue></subModule><subModule><channelId>3"
            "</channelId><abilityValue>ispBasic_rw</abilityValue></subModule></image></AbilityInfo></body>");
        QCOMPARE(u.value("@user.0.image.ledState"), 1);
        QVERIFY(!u.contains("@user.3.image.ledState"));
        QHash<QString, int> h;
        addUserAbility(h, u, 0);
        QCOMPARE(h.value("@user.chn.image.ledState"), 1);
        QCOMPARE(h.value("@user.network.ptop"), 1);
        QVERIFY(!h.contains("@user.0.image.ledState"));
        h.clear();
        addUserAbility(h, u, 3);
        QVERIFY(!h.contains("@user.chn.image.ledState"));
        QCOMPARE(h.value("@user.chn.image.ispBasic"), 1);
    }

    void ispDefaultsFollowsTheSdk()
    {
        const QByteArray xml = R"(<?xml version="1.0" encoding="UTF-8" ?>
<body><VideoInput version="1.1"><channelId>0</channelId><bright>128</bright><hue>128</hue></VideoInput>
<InputAdvanceCfg version="1.1"><channelId>0</channelId><PowerLineFrequency><mode>50hz</mode><enable>0</enable>
</PowerLineFrequency><Exposure><mode>auto</mode><Gainctl><defMin>1</defMin><defMax>100</defMax><curMin>1</curMin>
<curMax>62</curMax></Gainctl></Exposure><Scene><mode>auto</mode><Redgain><min>0</min><max>255</max><cur>128</cur>
</Redgain></Scene><nr3d><value>high</value><enable>1</enable></nr3d><bdNight><mode>auto</mode><bright><cur>128</cur>
</bright><dark><cur>64</cur></dark></bdNight></InputAdvanceCfg></body>)";
        const QVariantMap m = parseIspDefaults(xml);
        QCOMPARE(m.value("bdNight/dark/cur").toInt(), 64);
        QCOMPARE(m.value("bright").toInt(), 128);
        QCOMPARE(m.value("PowerLineFrequency/enable").toInt(), 0);
        QCOMPARE(m.value("Gainctl/curMax").toInt(), 62);
        QCOMPARE(m.value("Redgain/cur").toInt(), 128);
        QCOMPARE(m.value("nr3d/value").toString(), QStringLiteral("high"));
        QVERIFY(parseIspDefaults("<body><Other/></body>").isEmpty());
        const Feature *f = find("ispDefaults");
        QVERIFY(f && f->getCommand == 132 && f->setCommand == 0 && f->range);
        // <ispCfg> only when it isn't listed; neither = all.
        const QHash<QString, int> a{{"newIspCfg", 87811}, {"ispCfg", 4}, {"host.linkages", 2}};
        QCOMPARE(f->range(&a).value("ispBits").toLongLong(), 87811);
        QVERIFY(f->range(&a).value("ifttt").toBool());
        const QHash<QString, int> b{{"ispCfg", 1 << 8}};
        QCOMPARE(f->range(&b).value("ispBits").toLongLong(), 256);
        QCOMPARE(f->range(nullptr).value("ispBits").toLongLong(), -1);
    }

    // Shape (no camera here answers cmd 865).
    void nightVisionSceneFollowsTheSdk()
    {
        const QByteArray xml = R"(<?xml version="1.0" encoding="UTF-8" ?>
<body><NightVisionScene version="1.1"><mode>custom</mode><scene>
<defaultScene><videoParamSet>nightBw</videoParamSet><lightBrightness><cur>60</cur><min>0</min><max>100</max></lightBrightness></defaultScene>
<detectedScene><videoParamSet>nightColor</videoParamSet><lightBrightness><cur>80</cur><min>0</min><max>100</max></lightBrightness></detectedScene>
</scene></NightVisionScene></body>)";
        const QVariantMap m = parseNightVisionScene(xml);
        QCOMPARE(m.value("mode").toString(), QString("custom"));
        const QVariantMap det = m.value("detectedScene").toMap();
        QCOMPARE(det.value("videoParamSet").toString(), QString("nightColor"));
        QCOMPARE(det.value("lightBrightness").toInt(), 80);
        QCOMPARE(det.value("max").toInt(), 100);

        QCOMPARE(queryNightVisionScene(0, {{"mode", "detect"}}),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><NightVisionScene version=\"1.1\">"
                            "<mode>detect</mode></NightVisionScene></body>\n"));
        // Custom mode sends videoParamSet; the other modes send brightness only.
        const QVariantMap a{{"videoParamSet", "nightBw"}, {"lightBrightness", 40}};
        const QVariantMap b{{"videoParamSet", "nightColor"}, {"lightBrightness", 70}};
        QCOMPARE(buildNightVisionScene(0, {{"mode", "custom"}, {"defaultScene", a}, {"detectedScene", b}}),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><NightVisionScene version=\"1.1\">"
                            "<mode>custom</mode><scene><defaultScene><videoParamSet>nightBw</videoParamSet>"
                            "<lightBrightness><cur>40</cur></lightBrightness></defaultScene><detectedScene>"
                            "<videoParamSet>nightColor</videoParamSet><lightBrightness><cur>70</cur></lightBrightness>"
                            "</detectedScene></scene></NightVisionScene></body>\n"));
        const QByteArray d = buildNightVisionScene(0, {{"mode", "detect"}, {"defaultScene", a}, {"detectedScene", b}});
        QVERIFY(!d.contains("videoParamSet"));
        QVERIFY(readBackMatches("nightVisionScene", {{"mode", "custom"}, {"detectedScene", QVariantMap{{"videoParamSet", "nightColor"}, {"lightBrightness", 80}}}}, m));
        QVERIFY(!readBackMatches("nightVisionScene", {{"mode", "custom"}, {"detectedScene", QVariantMap{{"lightBrightness", 81}}}}, m));
    }

    void supportChecksFollowTheSdk()
    {
        const QHash<QString, int> none;
        const QHash<QString, int> isp{{"newIspCfg", 1 << 22}};
        const QHash<QString, int> ispOther{{"newIspCfg", 1 << 21}};
        const QHash<QString, int> high{{"newIspCfg", int(0x80400000u)}};
        QVERIFY(!nightVisionModeSupported(nullptr));
        QVERIFY(!nightVisionModeSupported(&none));
        QVERIFY(nightVisionModeSupported(&isp));
        QVERIFY(!nightVisionModeSupported(&ispOther));
        QVERIFY(nightVisionModeSupported(&high));
        const QHash<QString, int> off{{"shelter", 0}}, on{{"shelter", 1}};
        QVERIFY(shelterSupported(nullptr));
        QVERIFY(shelterSupported(&none)); // not listed: supported, as on RLN8-410 channels
        QVERIFY(!shelterSupported(&off));
        QVERIFY(shelterSupported(&on));
    }

    // Reply captured from the RLN8-410 (cmd 42, host), credentials masked.
    static QByteArray nvrEmailReply()
    {
        return R"(<?xml version="1.0" encoding="UTF-8" ?>
<body>
<Email version="1.1">
<smtpServer>smtp.example.com</smtpServer>
<userName></userName>
<senderMaxLen>127</senderMaxLen>
<password>secret</password>
<pwdMaxLen>127</pwdMaxLen>
<address1></address1>
<address2></address2>
<address3></address3>
<sendNickname>NVR</sendNickname>
<smtpPort>465</smtpPort>
<attachment>1</attachment>
<attachmentType>picture</attachmentType>
<textType>withText</textType>
<ssl>1</ssl>
<interval>30</interval>
<batteryInterval>300</batteryInterval>
</Email>
</body>)";
    }

    void emailParsesDeviceReply()
    {
        const QVariantMap m = parseEmail(nvrEmailReply());
        QCOMPARE(m.value("smtpServer").toString(), QString("smtp.example.com"));
        QCOMPARE(m.value("smtpPort").toInt(), 465);
        QCOMPARE(m.value("sendNickname").toString(), QString("NVR"));
        QVERIFY(m.value("ssl").toBool());
        QCOMPARE(m.value("interval").toInt(), 30);
        QCOMPARE(m.value("attachmentType").toInt(), 1);
        QVERIFY(m.value("hasTextType").toBool());
        QCOMPARE(m.value("content").toString(), QString("picAndText"));
        QCOMPARE(m.value("loginType").toString(), QString("password"));
        QCOMPARE(m.value("loginUserMaxLen").toInt(), 127); // absent
        // No emailAttachAbility, emailAttachType 0, a textType: 0x19 | 0x02.
        QCOMPARE(m.value("contents").toStringList(),
                 QStringList({"textOnly", "picOnly", "picAndText", "videoAndText"}));
    }

    void emailContentRules()
    {
        auto reply = [](const QByteArray &inner) {
            return QByteArray("<body><Email version=\"1.1\">") + inner + "</Email></body>";
        };
        // withoutText: picture/video are the "only" choices; none has none.
        QCOMPARE(parseEmail(reply("<attachmentType>video</attachmentType><textType>withoutText</textType>"))
                     .value("content").toString(), QString("videoOnly"));
        QCOMPARE(parseEmail(reply("<attachmentType>none</attachmentType><textType>withoutText</textType>"))
                     .value("content").toString(), QString());
        // mustBeText counts as no textType: no picOnly, and none is textOnly.
        const QVariantMap must = parseEmail(reply("<attachment>0</attachment><textType>mustBeText</textType>"));
        QVERIFY(!must.value("hasTextType").toBool());
        QCOMPARE(must.value("content").toString(), QString("textOnly"));
        QCOMPARE(must.value("contents").toStringList(), QStringList({"textOnly", "picAndText", "videoAndText"}));
        // emailAttachType non-zero: 0x09; emailAttachAbility wins when set.
        QCOMPARE(parseEmail(reply("<emailAttachType>1</emailAttachType>")).value("contents").toStringList(),
                 QStringList({"textOnly", "picAndText"}));
        QCOMPARE(parseEmail(reply("<emailAttachAbility>6</emailAttachAbility><textType>withText</textType>"))
                     .value("contents").toStringList(), QStringList({"picOnly", "videoOnly"}));
    }

    void emailBuildsAppRequest()
    {
        QVariantMap v = parseEmail(nvrEmailReply());
        v.insert("content", "picOnly");
        // The save (cmd 43): login type before ssl/interval, then the stream
        // types (0 when the reply had none); no delay without delayEnable.
        QCOMPARE(buildEmail(0, v),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><Email version=\"1.1\">"
                            "<smtpServer>smtp.example.com</smtpServer><anonymous>0</anonymous>"
                            "<loginUser></loginUser><userName></userName><password>secret</password>"
                            "<address1></address1><address2></address2><address3></address3>"
                            "<smtpPort>465</smtpPort><sendNickname>NVR</sendNickname>"
                            "<attachment>1</attachment><attachmentType>picture</attachmentType>"
                            "<textType>withoutText</textType><emailLoginType>password</emailLoginType>"
                            "<ssl>1</ssl><interval>30</interval>"
                            "<picStreamType>0</picStreamType><videoStreamType>0</videoStreamType>"
                            "</Email></body>\n"));
        QVariantMap d = v;
        d.insert("delayEnable", 1);
        d.insert("delay", 5);
        QVERIFY(buildEmail(0, d).contains("<interval>30</interval><delay>5</delay><delayEnable>1</delayEnable>"
                                          "<picStreamType>0</picStreamType>"));
        d.insert("picStreamType", -1);
        QVERIFY(!buildEmail(0, d).contains("<picStreamType>"));
        // The test (cmd 141): ssl, interval, then the login type; nothing after.
        QCOMPARE(buildEmailTest(v),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><Email version=\"1.1\">"
                            "<smtpServer>smtp.example.com</smtpServer><anonymous>0</anonymous>"
                            "<loginUser></loginUser><userName></userName><password>secret</password>"
                            "<address1></address1><address2></address2><address3></address3>"
                            "<smtpPort>465</smtpPort><sendNickname>NVR</sendNickname>"
                            "<attachment>1</attachment><attachmentType>picture</attachmentType>"
                            "<textType>withoutText</textType><ssl>1</ssl><interval>30</interval>"
                            "<emailLoginType>password</emailLoginType></Email></body>\n"));
        // Video: no <attachment>; no textType when the reply had none.
        v.insert("content", "videoAndText");
        v.insert("hasTextType", false);
        const QByteArray b = buildEmail(0, v);
        QVERIFY(b.contains("<sendNickname>NVR</sendNickname><attachmentType>video</attachmentType>"
                           "<emailLoginType>password</emailLoginType><ssl>1</ssl>"));
        QVERIFY(!b.contains("<attachment>"));
        QVERIFY(!b.contains("<textType>"));
    }

    void emailGates()
    {
        // RLN8-410: <emailVersion>19</emailVersion>, an NVR, <battery>0.
        const QHash<QString, int> nvr{{"emailVersion", 19}, {"battery", 0}, {kDeviceTypeKey, 3}};
        QVERIFY(emailSupported(&nvr));
        const QVariantMap r = emailRange(&nvr);
        QVERIFY(r.value("nickName").toBool());
        QVERIFY(!r.value("userName").toBool());
        QVERIFY(!r.value("anonymous").toBool());
        QVERIFY(r.value("interval").toBool()); // bit 2 clear: not Wi-Fi, no battery
        const QHash<QString, int> wifi{{kDeviceTypeKey, deviceTypeCode("wifi_ipc")}};
        QVERIFY(!emailSupported(&wifi));
        const QHash<QString, int> battery{{"battery", 1}, {kDeviceTypeKey, 2}};
        QVERIFY(!emailRange(&battery).value("interval").toBool());
        const QHash<QString, int> v12{{"emailVersion", 0x4 | 0x20 | 0x40}};
        QVERIFY(!emailRange(&v12).value("interval").toBool()); // bit 2 set, bit 3 clear
        QVERIFY(emailRange(&v12).value("userName").toBool());
        QVERIFY(emailRange(&v12).value("anonymous").toBool());
        QCOMPARE(deviceTypeCode("NVR"), 3);
        QCOMPARE(deviceTypeCode("homehub"), 13);
        QCOMPARE(deviceTypeCode("x"), 0);
    }

    // Reply captured from the RLN8-410 (cmd 68, host; FTP not set up there).
    static QByteArray nvrFtpReply()
    {
        return R"(<?xml version="1.0" encoding="UTF-8" ?>
<body>
<Ftp version="1.1">
<server></server>
<port>21</port>
<nonymous>0</nonymous>
<remoteDir></remoteDir>
<userName></userName>
<password></password>
<pwdMaxLen>127</pwdMaxLen>
<fileLen>100</fileLen>
<supportTest>1</supportTest>
<streamType>0</streamType>
<ftpVersion>1</ftpVersion>
<intervals>15</intervals>
<mode>0</mode>
<autoDir>1</autoDir>
<picPolicy>0</picPolicy>
<picName></picName>
<picType>0</picType>
<picHeight>0</picHeight>
<picWidth>0</picWidth>
<picIntervals>60</picIntervals>
<videoPolicy>0</videoPolicy>
<videoName></videoName>
<onlyFtps>0</onlyFtps>
<batteryPackSize>100</batteryPackSize>
<batteryStreamType>4</batteryStreamType>
<batteryProlongTime>8</batteryProlongTime>
<batteryVideoDelayList>
<delay>8</delay>
<delay>15</delay>
<delay>30</delay>
</batteryVideoDelayList>
</Ftp>
</body>)";
    }

    void ftpParsesDeviceReply()
    {
        const QVariantMap m = parseFtp(nvrFtpReply());
        QCOMPARE(m.value("port").toInt(), 21);
        QCOMPARE(m.value("upload").toString(), QString("video&image"));
        QCOMPARE(m.value("resolution").toString(), QString("clear"));
        QCOMPARE(m.value("transportMode").toString(), QString("auto"));
        QVERIFY(m.value("hasMode").toBool());
        QCOMPARE(m.value("subDirFormat").toString(), QString("YYYY-MM-DD"));
        QCOMPARE(m.value("overWrite").toString(), QString("close"));
        QCOMPARE(m.value("fileLen").toInt(), 100);
        QCOMPARE(m.value("picIntervals").toInt(), 60);
        QCOMPARE(m.value("videoIntervals").toList(), QVariantList({15, 30, 60, 300, 600, 1800}));
        QVERIFY(!m.value("periodicClip").toBool());
        // Absent fields are -1 and stay out of the request.
        const QVariantMap bare = parseFtp("<body><Ftp version=\"1.1\"><server>s</server></Ftp></body>");
        QCOMPARE(bare.value("streamType").toInt(), -1);
        QCOMPARE(bare.value("upload").toString(), QString());
        const QByteArray b = buildFtp(0, bare);
        QVERIFY(!b.contains("<fileLen>"));
        QVERIFY(!b.contains("<picIntervals>"));
        QVERIFY(b.contains("<streamType>-1</streamType><intervals>-1</intervals>"));
    }

    void ftpBuildsAppRequest()
    {
        QVariantMap v = parseFtp(nvrFtpReply());
        v.insert("upload", "video");
        v.insert("resolution", "fluent");
        v.insert("transportMode", "pasv");
        v.insert("subDirFormat", "YYYY-MM");
        QCOMPARE(buildFtp(0, v),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><Ftp version=\"1.1\">"
                            "<server></server><port>21</port><nonymous>0</nonymous><remoteDir></remoteDir>"
                            "<userName></userName><password></password><fileLen>100</fileLen>"
                            "<streamType>5</streamType><intervals>15</intervals><bNameEncrypt>1</bNameEncrypt>"
                            "<picPolicy>0</picPolicy><picHeight>0</picHeight><picWidth>0</picWidth>"
                            "<videoPolicy>0</videoPolicy><onlyFtps>0</onlyFtps><picName></picName>"
                            "<videoName></videoName><picType>0</picType><batteryStreamType>4</batteryStreamType>"
                            "<batteryProlongTime>8</batteryProlongTime><picIntervals>60</picIntervals>"
                            "<mode>2</mode><autoDir>2</autoDir></Ftp></body>\n"));
        v.insert("upload", "image");
        QVERIFY(buildFtp(0, v).contains("<streamType>3</streamType>"));
        v.insert("upload", "video&image");
        v.insert("resolution", "balanced");
        QVERIFY(buildFtp(0, v).contains("<streamType>2</streamType>"));
        v.insert("periodicClip", true);
        v.insert("clipIntervalSec", 60);
        QVERIFY(buildFtp(0, v).contains("<batteryProlongTime>8</batteryProlongTime><periodicClipCfg>"
                                        "<clipIntervalSec>60</clipIntervalSec></periodicClipCfg><picIntervals>"));
    }

    void ftpGates()
    {
        // RLN8-410: <ftp>8503</ftp> = bits 0,1,2,4,5,8,13; <ftpTest>1.
        const QHash<QString, int> nvr{{"ftp", 8503}, {"ftpTest", 1}, {"battery", 0}};
        QVERIFY(ftpSupported(&nvr));
        const QVariantMap r = ftpRange(&nvr);
        QVERIFY(r.value("supportFtps").toBool());
        QCOMPARE(r.value("subDirFormat").toStringList(), QStringList({"close", "YYYY-MM-DD", "YYYY-MM"}));
        QCOMPARE(r.value("upload").toStringList(), QStringList({"video", "image", "video&image"}));
        QCOMPARE(r.value("resolution").toStringList(), QStringList({"clear", "fluent", "balanced"}));
        QCOMPARE(r.value("overWrite").toStringList(), QStringList({"close"}));
        QVERIFY(!r.value("supportResolutionConfig").toBool());
        QVERIFY(r.value("supportTest").toBool());
        const QHash<QString, int> none{{"ftp", 0}}, battery{{"ftp", 8503}, {"battery", 1}},
            trusted{{"ftp", (1 << 14) | (1 << 8)}, {"battery", 1}}, noPic{{"ftp", 8}};
        QVERIFY(!ftpSupported(&none));
        QVERIFY(!ftpSupported(&battery));
        QVERIFY(ftpSupported(&trusted));
        QVERIFY(ftpRange(&trusted).value("supportFtps").toBool());
        QCOMPARE(ftpRange(&noPic).value("upload").toStringList(), QStringList({"video"}));
    }

    void buzzerEnableRoundTrip()
    {
        // RLN8-410 reply (cmd 316, host).
        const QByteArray reply = "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>"
                                 "<BuzzerEnable version=\"1.1\"><enable>0</enable>"
                                 "<mainSwitch>0</mainSwitch></BuzzerEnable></body>";
        QVariantMap v = parseBuzzerEnable(reply);
        QCOMPARE(v.value("enable").toLongLong(), 0);
        QCOMPARE(v.value("mainSwitch").toBool(), false);
        v.insert("mainSwitch", true);
        v.insert("enable", 5);
        QCOMPARE(buildBuzzerEnable(0, v),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><BuzzerEnable version=\"1.1\">"
                            "<enable>5</enable><mainSwitch>1</mainSwitch></BuzzerEnable></body>\n"));
        const QHash<QString, int> nvr{{"switchCtrl", 1}}, off{{"switchCtrl", 0}};
        QVERIFY(buzzerEnableSupported(&nvr));
        QVERIFY(!buzzerEnableSupported(&off));
        QVERIFY(!buzzerEnableSupported(nullptr));
        // Email/FTP main switches: an NVR only (types 3 and 5).
        const QHash<QString, int> nvrT{{"switchCtrl", 1}, {kDeviceTypeKey, 3}},
            wifiNvr{{"switchCtrl", 1}, {kDeviceTypeKey, 5}}, ipc{{"switchCtrl", 1}, {kDeviceTypeKey, 2}},
            nvrOff{{"switchCtrl", 0}, {kDeviceTypeKey, 3}};
        QVERIFY(nvrMainSwitchSupported(&nvrT));
        QVERIFY(nvrMainSwitchSupported(&wifiNvr));
        QVERIFY(!nvrMainSwitchSupported(&ipc));
        QVERIFY(!nvrMainSwitchSupported(&nvrOff));
        QVERIFY(!nvrMainSwitchSupported(nullptr));
    }

    void emailReadBackAcceptsMaskedAddresses()
    {
        // RLN8-410 (12-09): the reply masks the sender as t**t@test.com.
        const QVariantMap after{{"userName", "t**t@test.com"}, {"address1", "j**n@example.org"}};
        QVERIFY(readBackMatches("email", {{"userName", "test@test.com"}}, after));
        QVERIFY(readBackMatches("email", {{"address1", "john@example.org"}}, after));
        QVERIFY(!readBackMatches("email", {{"userName", "test@test.org"}}, after));
        QVERIFY(!readBackMatches("email", {{"userName", "tst@test.com"}}, after));
    }

    void aiSnapTlpsFollowsTheSdk()
    {
        const QByteArray xml = "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><aiSnapTlps version=\"1.1\">"
                               "<enable>1</enable><OSDEnable>0</OSDEnable></aiSnapTlps></body>";
        const QVariantMap m = parseAiSnapTlps(xml);
        QCOMPARE(m.value("enable").toBool(), true);
        QCOMPARE(m.value("osdEnable").toBool(), false);
        QCOMPARE(buildAiSnapTlps(0, {{"enable", true}, {"osdEnable", true}}),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><aiSnapTlps version=\"1.1\">"
                            "<enable>1</enable><osdEnable>1</osdEnable></aiSnapTlps></body>\n"));
        QVERIFY(readBackMatches("aiSnapTlps", {{"osdEnable", false}}, m));
        QVERIFY(!readBackMatches("aiSnapTlps", {{"enable", false}}, m));
        // <aitype> bit 16 on a camera; never on an NVR (no layout places it).
        const QHash<QString, int> cam{{"aitype", 0x10001}, {kDeviceTypeKey, 2}},
            camNo{{"aitype", 0x1}, {kDeviceTypeKey, 2}}, nvr{{"aitype", 0x10001}, {kDeviceTypeKey, 3}};
        QVERIFY(aiSnapTlpsSupported(&cam));
        QVERIFY(!aiSnapTlpsSupported(&camNo));
        QVERIFY(!aiSnapTlpsSupported(&nvr));
        QCOMPARE(find("aiSnapTlps")->getCommand, 520u);
        QCOMPARE(find("aiSnapTlps")->setCommand, 521u);
        // The NVR battery interval tip: login DeviceInfo <supportBatteryDevice>.
        const QHash<QString, int> bat{{kBatteryDeviceKey, 1}}, noBat{{kBatteryDeviceKey, 0}};
        QVERIFY(emailRange(&bat).value("batteryDevice").toBool());
        QVERIFY(!emailRange(&noBat).value("batteryDevice").toBool());
    }

    void buzzerTaskDropsUnknownTypes()
    {
        // RLN8-410 channel 0 reply (cmd 306), with its "none" placeholders.
        const QString ones(168, '1'), zeros(168, '0');
        QByteArray reply = "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><BuzzerTask version=\"1.1\">"
                           "<channelId>0</channelId><enable>0</enable><typeScheduleList>";
        reply += "<item><type>MD</type><valueTable>" + ones.toLatin1() + "</valueTable></item>";
        for (int i = 0; i < 4; ++i)
            reply += "<item><type>none</type><valueTable>" + zeros.toLatin1() + "</valueTable></item>";
        for (const char *t : {"people", "vehicle", "dog_cat"})
            reply += QByteArray("<item><type>") + t + "</type><valueTable>" + zeros.toLatin1() + "</valueTable></item>";
        reply += "</typeScheduleList></BuzzerTask></body>";
        QVariantMap v = parseBuzzerTask(reply);
        QCOMPARE(v.value("enable").toBool(), false);
        QStringList types;
        for (const QVariant &r : v.value("timeTable").toList())
            types << r.toMap().value("type").toString();
        QCOMPARE(types, QStringList({"md", "people", "vehicle", "dogCat"}));
        QCOMPARE(v.value("timeTable").toList().at(0).toMap().value("valueTable").toString(), ones);
        v.insert("enable", true);
        QByteArray want = "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><BuzzerTask version=\"1.1\">"
                          "<channelId>3</channelId><enable>1</enable><typeScheduleList>";
        want += "<item><type>MD</type><valueTable>" + ones.toLatin1() + "</valueTable></item>";
        for (const char *t : {"people", "vehicle", "dog_cat"})
            want += QByteArray("<item><type>") + t + "</type><valueTable>" + zeros.toLatin1() + "</valueTable></item>";
        want += "</typeScheduleList></BuzzerTask></body>\n";
        QCOMPARE(buildBuzzerTask(3, v), want);
    }

    void buzzerTaskTypeMapping()
    {
        // XML names match by substring; IO and face are left out. Smart AI
        // items use their <index>.
        const QByteArray reply = "<body><BuzzerTask version=\"1.1\"><enable>1</enable><typeScheduleList>"
                                 "<item><type>IO</type><valueTable>1</valueTable></item>"
                                 "<item><type>face</type><valueTable>1</valueTable></item>"
                                 "<item><type>intrude</type><index>1</index><valueTable>01</valueTable></item>"
                                 "<item><type>nonmotorveh</type><valueTable>001</valueTable></item>"
                                 "</typeScheduleList></BuzzerTask></body>";
        const QVariantMap v = parseBuzzerTask(reply);
        QStringList types;
        for (const QVariant &r : v.value("timeTable").toList())
            types << r.toMap().value("type").toString();
        QCOMPARE(types, QStringList({"intrusion1", "nonMotorVehicle"}));
        const QByteArray b = buildBuzzerTask(0, v);
        QVERIFY(b.contains("<item><type>intrude</type><index>1</index><valueTable>01"));
        QVERIFY(b.contains("<item><type>nonmotorveh</type><valueTable>001"));
        QVERIFY(!b.contains("<type>IO</type>") && !b.contains("<type>face</type>"));
        QVERIFY(b.indexOf("intrude") < b.indexOf("nonmotorveh")); // bit 30 before bit 42
        // "animal" is dogCat.
        QVariantMap a{{"enable", false},
                      {"timeTable", QVariantList{QVariantMap{{"type", "animal"}, {"valueTable", "1"}}}}};
        QVERIFY(buildBuzzerTask(0, a).contains("<type>dog_cat</type>"));
        const QHash<QString, int> nvr{{"host.buzzerVersion", 7}}, bit0{{"host.buzzerVersion", 1}},
            none{{"host.buzzerVersion", 6}};
        QVERIFY(buzzerTaskSupported(&nvr));
        QVERIFY(!buzzerTaskSupported(&none));
        QVERIFY(buzzerTaskRange(&nvr).value("supportBuzzerSchedule").toBool());
        QVERIFY(!buzzerTaskRange(&bit0).value("supportBuzzerSchedule").toBool());
    }

    void scheduleTypeOrder()
    {
        QCOMPARE(sortScheduleTypes({"dogCat", "vehicle", "md", "people", "timer"}),
                 QStringList({"timer", "md", "people", "vehicle", "dogCat"}));
        QCOMPARE(sortScheduleTypes({"other", "loss0", "visitor", "crossline1"}),
                 QStringList({"visitor", "crossline1", "loss0", "other"}));
        QVERIFY(isSmartAiScheduleType("intrusion2"));
        QVERIFY(!isSmartAiScheduleType("people"));
    }

    void mdAlarmAudioRoundTrip()
    {
        const QByteArray reply = "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><MD version=\"1.1\">"
                                 "<channelId>1</channelId><enable>1</enable><timeBlockList />"
                                 "<handleException><handleType>rec,push,ftp</handleType>"
                                 "<relAlarmOut>0</relAlarmOut></handleException></MD></body>";
        QVariantMap v = parseMdAlarmAudio(reply);
        QCOMPARE(v.value("audio").toBool(), false);
        QCOMPARE(v.value("push").toBool(), true);
        v.insert("audio", true);
        // Only io/snap/buzz/push survive, in that order.
        const QByteArray b = buildMdAlarmAudio(1, v);
        QVERIFY(b.contains("<handleException><handleType>buzz,push</handleType><relAlarmOut>0</relAlarmOut>"));
        QVERIFY(b.startsWith("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><MD version=\"1.1\"><channelId>1"));
        // No handleException: added after the time blocks.
        QVariantMap w = parseMdAlarmAudio("<body><MD version=\"1.1\"><enable>1</enable><timeBlockList />"
                                          "<sens>1</sens></MD></body>");
        QCOMPARE(w.value("audio").toBool(), false);
        w.insert("audio", true);
        QVERIFY(buildMdAlarmAudio(0, w).contains(
            "<timeBlockList /><handleException><handleType>buzz</handleType></handleException><sens>"));
        w.insert("audio", false);
        QVERIFY(buildMdAlarmAudio(0, w).contains("<handleType>none</handleType>"));
    }

    void mdAlarmAudioGate()
    {
        QHash<QString, int> ch{{"host.buzzerVersion", 0}, {"motion", 1}, {"@eType", 3}};
        QVERIFY(mdAlarmAudioSupported(&ch));
        ch.insert("host.buzzerVersion", 1); // BuzzerTask route instead
        QVERIFY(!mdAlarmAudioSupported(&ch));
        QHash<QString, int> ipc{{"host.buzzerVersion", 0}, {"motion", 1}, {"@eType", 2}};
        QVERIFY(!mdAlarmAudioSupported(&ipc));
        ipc.insert("mdConfig", 1);
        QVERIFY(mdAlarmAudioSupported(&ipc));
        ipc.insert("motion", 0);
        QVERIFY(!mdAlarmAudioSupported(&ipc));
        QHash<QString, int> wifi{{"host.buzzerVersion", 0}, {"@eType", 4}, {"mdConfig", 1}};
        QVERIFY(!mdAlarmAudioSupported(&wifi)); // no MD on a Wi-Fi camera without <motion>
    }

    void powerModeRoundTrip()
    {
        const QByteArray reply = "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><powerMode version=\"1.1\">"
                                 "<mode>1</mode><low>20</low><high>60</high><min>10</min><max>90</max>"
                                 "<lowDef>15</lowDef><infraredLedBrightness>3</infraredLedBrightness>"
                                 "<videoFps>2</videoFps><aiEnable>1</aiEnable>"
                                 "<listOfFps><item>2</item><item>5</item><item>15</item></listOfFps>"
                                 "<recommendFps>5</recommendFps><configList>"
                                 "<configItem><fps>2</fps><runningTime>90</runningTime><sunshineTime>10</sunshineTime>"
                                 "</configItem></configList></powerMode></body>";
        QVariantMap v = parsePowerMode(reply);
        QCOMPARE(v.value("mode").toBool(), true);
        QCOMPARE(v.value("lowPercent").toInt(), 20);
        QCOMPARE(v.value("highPercent").toInt(), 60);
        QCOMPARE(v.value("minPercent").toInt(), 10);
        QCOMPARE(v.value("fps").toInt(), 2);
        QCOMPARE(v.value("fpsList").toList().size(), 3);
        QCOMPARE(v.value("fpsConfig").toMap().value("2").toMap().value("runningTime").toInt(), 90);
        QCOMPARE(v.value("recommendFps").toInt(), 5);
        v.insert("lowPercent", 25);
        QCOMPARE(buildPowerMode(1, v),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><powerMode version=\"1.1\">"
                            "<mode>1</mode><low>25</low><high>60</high><infraredLedBrightness>3"
                            "</infraredLedBrightness><videoFps>2</videoFps><aiEnable>1</aiEnable></powerMode>"
                            "</body>\n"));
        QCOMPARE(parsePowerMode("<body><powerMode version=\"1.1\"/></body>").value("lowDefPercent").toInt(), 10);
        QVERIFY(powerModeReadBackMatches({{"lowPercent", 25}}, v));
        QVERIFY(!powerModeReadBackMatches({{"mode", false}}, v));
    }

    void preRecordRoundTrip()
    {
        const QByteArray reply = "<body><longRunModeCfg version=\"1.1\"><enable>1</enable><value>30</value>"
                                 "<preTime>3</preTime><ability>1</ability><maxTime>10</maxTime><minTime>1</minTime>"
                                 "<usePlanList>1</usePlanList><fps>2</fps>"
                                 "<planTime><enable>1</enable><planType>2</planType><weekTable>65</weekTable>"
                                 "<startHour>22</startHour><startMin>0</startMin><endHour>6</endHour><endMin>30</endMin>"
                                 "</planTime><planTime><enable>0</enable><planType>1</planType>"
                                 "<startHour>0</startHour><startMin>0</startMin><endHour>23</endHour><endMin>59</endMin>"
                                 "</planTime><preRecordList><preRecord>2</preRecord><preRecord>5</preRecord>"
                                 "</preRecordList><listOfFps><item>2</item><item>5</item><item>15</item></listOfFps>"
                                 "<recommendFps>2</recommendFps><configList><configItem><fps>2</fps>"
                                 "<runningTime>60</runningTime><sunshineTime>20</sunshineTime></configItem>"
                                 "</configList></longRunModeCfg></body>";
        QVariantMap v = parsePreRecord(reply);
        QCOMPARE(v.value("enable").toBool(), true);
        QCOMPARE(v.value("powerThreshold").toInt(), 30);
        QCOMPARE(v.value("mode").toString(), QString("planTime"));
        QCOMPARE(v.value("preTimeRange").toMap().value("max").toInt(), 10);
        QCOMPARE(v.value("preTimeList").toList().size(), 2);
        QCOMPARE(v.value("fpsConfig").toMap().value("2").toMap().value("sunshineTime").toInt(), 20);
        const QVariantList plans = v.value("planTime").toList();
        QCOMPARE(plans.size(), 2);
        const QVariantMap p0 = plans.at(0).toMap();
        QCOMPARE(p0.value("planType").toString(), QString("weekly"));
        const QVariantList days = p0.value("weekTable").toList();
        QVERIFY(days.at(0).toBool() && days.at(6).toBool() && !days.at(1).toBool()); // 65 = Sun + Sat
        QCOMPARE(p0.value("endTime").toMap().value("minute").toInt(), 30);
        v.insert("powerThreshold", 40);
        QCOMPARE(buildPreRecord(1, v),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><longRunModeCfg version=\"1.1\">"
                            "<enable>1</enable><value>40</value><preTime>3</preTime><usePlanList>1</usePlanList>"
                            "<fps>2</fps><planTime><enable>1</enable><planType>2</planType><startHour>22</startHour>"
                            "<startMin>0</startMin><endHour>6</endHour><endMin>30</endMin><weekTable>65</weekTable>"
                            "</planTime><planTime><enable>0</enable><planType>1</planType><startHour>0</startHour>"
                            "<startMin>0</startMin><endHour>23</endHour><endMin>59</endMin></planTime>"
                            "</longRunModeCfg></body>\n"));
        // No entries: one empty <planTime/>, which reads back as a blank entry.
        v.insert("planTime", QVariantList());
        v.insert("mode", "alwaysOn");
        QVERIFY(buildPreRecord(1, v).contains("<usePlanList>0</usePlanList><fps>2</fps><planTime />"));
        const QVariantMap back = parsePreRecord("<body><longRunModeCfg version=\"1.1\"><enable>1</enable>"
                                                "<usePlanList>0</usePlanList><planTime /></longRunModeCfg></body>");
        QCOMPARE(back.value("planTime").toList().size(), 1);
        QVERIFY(!back.contains("preTimeRange"));
        QVERIFY(preRecordReadBackMatches({{"planTime", QVariantList()}, {"mode", "alwaysOn"}}, back));
        QVERIFY(!preRecordReadBackMatches({{"enable", false}}, back));
    }

    void preRecordGate()
    {
        QHash<QString, int> ch{{kDeviceTypeKey, 2}, {kSdCardKey, 1}, {"recordCfg", 0x80}};
        QVERIFY(preRecordSupported(&ch));
        QHash<QString, int> host{{kDeviceTypeKey, 2}, {kSdCardKey, 1}, {"host.recordCfg", 0x81}};
        QVERIFY(preRecordSupported(&host));
        QHash<QString, int> noRec{{kDeviceTypeKey, 2}, {"recordCfg", 0x80}}; // no SD card or disk
        QVERIFY(!preRecordSupported(&noRec));
        QHash<QString, int> bit{{kDeviceTypeKey, 1}, {"recordCfg", 0x7f}};
        QVERIFY(!preRecordSupported(&bit));
    }

    void photoRecordRoundTrip()
    {
        const QString md = "1" + QString(167, '0');
        const QString timer = QString(24, '1') + QString(144, '0');
        const QByteArray reply = "<body><photoRecord version=\"1.1\"><channelId>0</channelId><enable>1</enable>"
                                 "<number>2</number><typeScheduleList><item><type>MD</type><valueTable>"
                                 + md.toLatin1() + "</valueTable></item><item><type>pir</type><valueTable>"
                                 + md.toLatin1() + "</valueTable></item><item><type>Normal</type><valueTable>"
                                 + timer.toLatin1() + "</valueTable></item><item><type>people</type><valueTable>"
                                 + QByteArray(168, '0') + "</valueTable></item></typeScheduleList></photoRecord></body>";
        const QVariantMap v = parsePhotoRecord(reply);
        QCOMPARE(v.value("enable").toBool(), true);
        QCOMPARE(v.value("numberOfPhoto").toInt(), 2);
        QCOMPARE(v.value("numberOfPhotoRange").toList(), (QVariantList{1, 2}));
        // Md / rf / timer only, when set.
        const QVariantList tt = v.value("timeTable").toList();
        QCOMPARE(tt.size(), 2);
        QCOMPARE(tt.at(0).toMap().value("type").toString(), QString("md"));
        QCOMPARE(tt.at(1).toMap().value("type").toString(), QString("timer"));
        QCOMPARE(tt.at(1).toMap().value("valueTable").toString(), timer);
        const QByteArray out = buildPhotoRecord(3, v);
        QVERIFY(out.contains("<photoRecord version=\"1.1\"><channelId>3</channelId><enable>1</enable>"
                             "<number>2</number><typeScheduleList><item><type>MD</type>"));
        QVERIFY(out.contains("<item><type>Normal</type><valueTable>" + timer.toLatin1()));
        QVERIFY(!out.contains("pir"));
        QVERIFY(photoRecordReadBackMatches(v, parsePhotoRecord(reply)));
        QVariantMap off = v;
        off.insert("timeTable", QVariantList{QVariantMap{{"type", "md"}, {"valueTable", QString(168, '0')}}});
        const QVariantMap back = parsePhotoRecord(buildPhotoRecord(0, off));
        QVERIFY(back.value("timeTable").toList().isEmpty());
        QVERIFY(photoRecordReadBackMatches(off, back));
        QVERIFY(!photoRecordReadBackMatches(v, back));
    }

    void coverPreviewFollowsTheSdk()
    {
        // lambda. The NVR's 298 replies (probed 12-18) say <EncryptLen>.
        const QByteArray nvr = buildCoverPreview(0, -1, QString(), 1, QDateTime(QDate(2026, 12, 18), QTime(0, 0, 0)),
                                                 QDateTime(QDate(2026, 12, 18), QTime(0, 43, 9)));
        QVERIFY(nvr.contains("<CoverPreview version=\"1.1\"><channelId>0</channelId><desc>0</desc>"
                             "<streamType>subStream</streamType><startTime><year>2026</year><month>12</month>"
                             "<day>18</day><hour>0</hour><minute>0</minute><second>0</second></startTime><endTime>"
                             "<year>2026</year><month>12</month><day>18</day><hour>0</hour><minute>43</minute>"
                             "<second>9</second></endTime><frameList><frameNo>2</frameNo><frameNo>4</frameNo>"
                             "<frameNo>6</frameNo></frameList></CoverPreview>"));
        const QByteArray sd = buildCoverPreview(3, 3, QStringLiteral("UID1"), 6, QDateTime(QDate(2026, 1, 2), QTime(3, 4, 5)),
                                                QDateTime(QDate(2026, 1, 2), QTime(3, 4, 9)));
        QVERIFY(sd.contains("<CoverPreview version=\"1.1\"><destination>3</destination><channelId>3</channelId>"
                            "<uid>UID1</uid><desc>0</desc><streamType>featureTrack</streamType>"));
        QVERIFY(sd.contains("<frameList><frameNo>1</frameNo><frameNo>3</frameNo><frameNo>5</frameNo></frameList>"));
        QCOMPARE(coverStreamType(0, false, true), 1);
        QCOMPARE(coverStreamType(0, false, false), 0);
        QCOMPARE(coverStreamType(2, true, true), 2);
        QCOMPARE(coverStreamType(4, false, true), 1);
        QCOMPARE(coverStreamType(6, true, false), 6);
        QCOMPARE(playbackCoverCaps({}, {{"replayVersion", 15095}}, 3), 1);
        QCOMPARE(playbackCoverCaps({{"replayVersion", 4}}, {}, 13), 7);
        QCOMPARE(playbackCoverCaps({}, {{"replayVersion", 3}}, 3), 0);
        QVERIFY(previewSubStream({}, {{"previewVersion", 0x10}}, false));
        QVERIFY(!previewSubStream({}, {{"previewVersion", 0x10}}, true));
        QCOMPARE(rl::bc::extEncryptLen("<Extension version=\"1.1\"><binaryData>1</binaryData><EncryptLen>1024</EncryptLen></Extension>"), 1024);
        QCOMPARE(rl::bc::extEncryptLen("<encryptLen>16</encryptLen>"), 16);
        QCOMPARE(rl::bc::extEncryptLen("<binaryData>1</binaryData>"), 0);
    }

    void recordDeleteFollowsTheSdk()
    {
        const QByteArray out = buildRecordDelete(
            5, {{"streamType", 1}, {"start", "2026-12-18T09:05:00"}, {"end", "2026-12-18T09:15:07"}});
        QVERIFY(out.contains("<DeleteRecordFile version=\"1.1\"><chnbits>32</chnbits><streamType>1</streamType>"
                             "<bmerge>0</bmerge><startTime><year>2026</year><month>12</month><day>18</day>"
                             "<hour>9</hour><minute>5</minute><second>0</second></startTime><endTime>"
                             "<year>2026</year><month>12</month><day>18</day><hour>9</hour><minute>15</minute>"
                             "<second>7</second></endTime></DeleteRecordFile>"));
        const QByteArray both = buildRecordDelete(
            0, {{"chnbits", 3}, {"merge", true}, {"start", "2026-12-18T00:00:00"}, {"end", "2026-12-18T00:01:00"}});
        QVERIFY(both.contains("<chnbits>3</chnbits><streamType>0</streamType><bmerge>1</bmerge>"));
        QVERIFY(buildRecordDelete(0, {{"start", "bad"}, {"end", "2026-12-18T00:01:00"}}).isEmpty());
    }

    void photoRecordGate()
    {
        QHash<QString, int> on{{"photoRecord", 1}};
        QVERIFY(photoRecordSupported(&on));
        QHash<QString, int> off{{"photoRecord", 2}};
        QVERIFY(!photoRecordSupported(&off));
        QHash<QString, int> none;
        QVERIFY(!photoRecordSupported(&none));
    }

    void powerModeGate()
    {
        QHash<QString, int> ch{{"largeBattery", 0x2}};
        QVERIFY(powerModeSupported(&ch));
        QCOMPARE(powerModeRange(&ch).value("supportPowerModeV2").toBool(), false);
        QHash<QString, int> host{{"host.largeBattery", 0x20}};
        QVERIFY(powerModeSupported(&host));
        QCOMPARE(powerModeRange(&host).value("supportPowerModeV2").toBool(), true);
        QHash<QString, int> none{{"largeBattery", 0x1}};
        QVERIFY(!powerModeSupported(&none));
    }

    void mdTriggerRecordRoundTrip()
    {
        const QByteArray reply = "<body><MD version=\"1.1\"><channelId>1</channelId><enable>1</enable>"
                                 "<timeBlockList /><handleException><handleType>rec</handleType>"
                                 "<relAlarmOut>0</relAlarmOut><chnHandleType>1,0,1</chnHandleType>"
                                 "</handleException></MD></body>";
        QVariantMap v = parseMdTriggerRecord(reply);
        const QVariantList ch = v.value("channels").toList();
        QCOMPARE(ch.size(), 64);
        QVERIFY(ch.at(0).toBool() && !ch.at(1).toBool() && ch.at(2).toBool() && !ch.at(3).toBool());
        // Only channel 3, the rest false.
        QVariantList pick;
        for (int i = 0; i < 8; ++i) pick << (i == 3);
        v.insert("channels", pick);
        QVERIFY(buildMdTriggerRecord(1, v).contains(
            "<relAlarmOut>0</relAlarmOut><chnHandleType>0,0,0,1</chnHandleType></handleException>"));
        QVERIFY(mdTriggerRecordReadBackMatches(v, parseMdTriggerRecord(buildMdTriggerRecord(1, v))));
        // Nothing picked: an empty element (trailing zeros trimmed).
        v.insert("channels", QVariantList{false, false});
        QVERIFY(buildMdTriggerRecord(1, v).contains("<chnHandleType />"));
        // No chnHandleType yet: last inside handleException.
        QVariantMap w = parseMdTriggerRecord("<body><MD version=\"1.1\"><handleException><handleType>none"
                                             "</handleType></handleException></MD></body>");
        w.insert("channels", QVariantList{false, true});
        QVERIFY(buildMdTriggerRecord(0, w).contains(
            "<handleType>none</handleType><chnHandleType>0,1</chnHandleType></handleException>"));
    }

    void mdTriggerRecordGate()
    {
        // NVR channel: MD, NVR type (replay), no email task, <mdConfig> unlisted.
        QHash<QString, int> ch{{"motion", 1}, {"@eType", 3}};
        QVERIFY(mdTriggerRecordSupported(&ch));
        ch.insert("mdConfig", 1); // listed without bit 1
        QVERIFY(!mdTriggerRecordSupported(&ch));
        ch.insert("mdConfig", 3);
        QVERIFY(mdTriggerRecordSupported(&ch));
        ch.insert("host.emailVersion", 1);
        QVERIFY(!mdTriggerRecordSupported(&ch));
        QHash<QString, int> ipc{{"motion", 1}, {"@eType", 2}}; // no SD card / disk
        QVERIFY(!mdTriggerRecordSupported(&ipc));
    }

    void sceneAlarmRoundTrip()
    {
        // x2s: exact task names, types by substring; an unknown task or an
        // empty type is skipped.
        const QByteArray reply = "<body><sceneAlarmCfg version=\"1.1\">"
                                 "<alarm><task>REC</task><type>md,people,Normal,dog_cat</type></alarm>"
                                 "<alarm><task>FTP</task><type>none</type></alarm>"
                                 "<alarm><task>rec</task><type>vehicle</type></alarm>"
                                 "<alarm><task>TRACK</task><type>intrude1,cry</type></alarm>"
                                 "</sceneAlarmCfg></body>";
        QVariantMap v = parseSceneAlarm(reply);
        QCOMPARE(v.value("record").toStringList(), QStringList({"md", "timer", "people", "dogCat"}));
        QVERIFY(v.value("ftp").toStringList().isEmpty());
        QCOMPARE(v.value("track").toStringList(), QStringList({"intrusion1", "cry"}));
        // The writer: all eight slots in order, "none" for an empty one.
        v.insert("record", QVariantList{"animal", "timer"});
        const QByteArray b = buildSceneAlarm(0, v);
        QVERIFY(b.contains("<sceneAlarmCfg version=\"1.1\"><alarm><task>REC</task><type>Normal,dog_cat</type>"
                           "</alarm><alarm><task>FTP</task><type>none</type></alarm>"));
        QVERIFY(b.contains("<alarm><task>TRACK</task><type>cry,intrude1</type></alarm></sceneAlarmCfg>"));
        QCOMPARE(b.count("<alarm>"), 8);
        QVERIFY(sceneAlarmReadBackMatches(v, parseSceneAlarm(b)));
        QHash<QString, int> hub{{"@eType", 13}, {"host.sceneModeCfg", 3}};
        QVERIFY(sceneAlarmSupported(&hub));
        hub.insert("host.sceneModeCfg", 1); // scene mode without schedules
        QVERIFY(!sceneAlarmSupported(&hub));
        QHash<QString, int> nvr{{"@eType", 3}, {"host.sceneModeCfg", 3}};
        QVERIFY(!sceneAlarmSupported(&nvr));
    }

    void recordSwitchRoutes()
    {
        // PIR route: item 0's handleType "rec".
        const QByteArray rf = "<body><rfAlarmCfg version=\"1.1\"><rfID>0</rfID><alarmHandle><item>"
                              "<channel>0</channel><handleType>snap,rec</handleType></item></alarmHandle>"
                              "</rfAlarmCfg></body>";
        QVariantMap v = parseRfAlarmRec(rf);
        QVERIFY(v.value("rec").toBool());
        v.insert("rec", false);
        QVERIFY(buildRfAlarmRec(0, v).contains("<handleType>snap</handleType>"));
        QCOMPARE(parseLargeBattery("<body><largeBattery><version></version><addr>0</addr></largeBattery>"
                                   "</body>").value("version").toString(), QString());
        QHash<QString, int> a{{"largeBattery", 0x22}};
        QVERIFY(!largeBatterySupported(&a));
        a.insert("host.largeBattery", 1);
        QVERIFY(largeBatterySupported(&a));
    }

    void batteryAnalysis()
    {
        // 30 values, missing ones -1.
        const QVariantMap v = parseBatteryAnalysis("<body><BatteryAnalysis version=\"1.1\"><channelId>0</channelId>"
                                                   "<batteryTable>80,75,-1,60</batteryTable></BatteryAnalysis></body>");
        const QVariantList r = v.value("batteryRemain").toList();
        QCOMPARE(r.size(), 30);
        QCOMPARE(r.at(0).toInt(), 80);
        QCOMPARE(r.at(2).toInt(), -1);
        QCOMPARE(r.at(3).toInt(), 60);
        QCOMPARE(r.at(29).toInt(), -1);
        QCOMPARE(v.value("days").toInt(), 2);
        // atoi: an empty token is 0, "75%" is 75.
        const QVariantList r2 = parseBatteryAnalysis("<body><batteryTable>80,,75%,5.5</batteryTable></body>")
                                    .value("batteryRemain").toList();
        QCOMPARE(r2.at(1).toInt(), 0);
        QCOMPARE(r2.at(2).toInt(), 75);
        QCOMPARE(r2.at(3).toInt(), 5);
        QHash<QString, int> a{{"battery", 1}, {"batAnalysis", 1}};
        QVERIFY(batteryAnalysisSupported(&a));
        a.insert("batAnalysis", 0);
        QVERIFY(!batteryAnalysisSupported(&a));
    }

    void batteryPack()
    {
        // 449 reply: <version>, <addr>.
        const QVariantMap v = parseLargeBattery("<body><largeBattery version=\"1.1\"><version> BP_1.0.2 </version>"
                                                "<addr>A1b2C3d4</addr></largeBattery></body>");
        QCOMPARE(v.value("version").toString(), QString("BP_1.0.2"));
        QCOMPARE(v.value("address").toString(), QString("A1b2C3d4"));
        // 450: the address only.
        QCOMPARE(buildLargeBattery(0, {{"address", "A1b2C3d4"}, {"version", "x"}}),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><largeBattery version=\"1.1\">"
                            "<addr>A1b2C3d4</addr></largeBattery></body>\n"));
        // 8-16 characters from the white list.
        QVERIFY(largeBatteryAddressValid("abcd1234"));
        QVERIFY(!largeBatteryAddressValid("abcd-1234"));
        QVERIFY(largeBatteryAddressValid("0123456789ABCDEF"));
        QVERIFY(!largeBatteryAddressValid("abc1234"));
        QVERIFY(!largeBatteryAddressValid("0123456789ABCDEFG"));
        QVERIFY(!largeBatteryAddressValid("abcd 1234"));
        QVERIFY(!largeBatteryAddressValid("abcd#1234"));
        const QVariantMap r = largeBatteryRange(nullptr);
        QCOMPARE(r.value("addressMin").toInt(), 8);
        QCOMPARE(r.value("addressMax").toInt(), 16);
        QVERIFY(readBackMatches("largeBatteryInfo", {{"address", "x"}}, {{"address", "y"}}));
        // supportDongleLargeBattery: host <IOTLink> bit 4.
        QHash<QString, int> a{{"host.IOTLink", 0x8}};
        QVERIFY(!batteryInfoRange(&a).value("supportDongleLargeBattery").toBool());
        a.insert("host.IOTLink", 0x18);
        QVERIFY(batteryInfoRange(&a).value("supportDongleLargeBattery").toBool());
        // The battery mode rows' recordCfg flags: largeBattery bit 1 = powerMode.
        QHash<QString, int> pm{{"largeBattery", 0x2}};
        QVERIFY(batteryInfoRange(&pm).value("supportPowerMode").toBool());
        QVERIFY(!batteryInfoRange(&a).value("supportPowerMode").toBool());
    }

    void emailTestReplies()
    {
        const QVariantMap r = parseEmailTest("<body><EmailTestResult><rspCode>482</rspCode>"
                                             "<errCode>535</errCode></EmailTestResult></body>");
        QCOMPARE(r.value("code").toInt(), 482);
        QCOMPARE(r.value("smtpRsp").toInt(), 535);
        QCOMPARE(parseEmailTest("").value("code").toInt(), -1);
        QCOMPARE(parseFtpTest("<body><x><rspCode>451</rspCode><detail>login</detail></x></body>")
                     .value("detail").toString(), QString("login"));
    }

    void ftpTestDropsBatteryAndClip()
    {
        QVariantMap v{{"server", "ftp.example.com"}, {"port", 21}, {"periodicClip", true},
                      {"clipIntervalSec", 60}, {"batteryStreamType", 1}};
        QVERIFY(buildFtp(0, v).contains("<batteryStreamType>1</batteryStreamType>"));
        QVERIFY(buildFtp(0, v).contains("<periodicClipCfg>"));
        const QByteArray t = buildFtpTest(v);
        QVERIFY(!t.contains("battery"));
        QVERIFY(!t.contains("periodicClipCfg"));
        QVERIFY(t.contains("<picType>0</picType><mode>0</mode>"));
    }

    void emailAndFtpMainSwitch()
    {
        const QByteArray x = "<body><EmailEnable version=\"1.1\"><enable>0</enable><mainSwitch>1</mainSwitch>"
                             "</EmailEnable></body>";
        QVERIFY(parseEmailEnable(x).value("mainSwitch").toBool());
        QVERIFY(parseFtpEnable(x).isEmpty());
        QCOMPARE(buildFtpEnable(0, {{"enable", 3}, {"mainSwitch", false}}),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><FtpEnable version=\"1.1\">"
                            "<enable>3</enable><mainSwitch>0</mainSwitch></FtpEnable></body>\n"));
        QCOMPARE(find("emailEnable")->getCommand, 310u);
        QCOMPARE(find("ftpEnable")->setCommand, 313u);
    }

    void taskTypeScheduleOrder()
    {
        // The NVR's live FtpTask reply (ch 0), trimmed.
        const QString ones(168, '1'), zeros(168, '0');
        const QByteArray x = "<body><FtpTask version=\"1.1\"><channelId>0</channelId><enable>0</enable>"
                             "<typeScheduleList><item><type>MD</type><valueTable>" + zeros.toLatin1()
                             + "</valueTable></item><item><type>Normal</type><valueTable>" + ones.toLatin1()
                             + "</valueTable></item></typeScheduleList><IOInTableList><x/></IOInTableList>"
                               "<customAiScheduleList><y/></customAiScheduleList></FtpTask></body>";
        const QVariantMap v = parseFtpTask(x);
        QCOMPARE(v.value("scheduleVersion").toInt(), 2);
        const QVariantList tt = v.value("timeTable").toList();
        QCOMPARE(tt.size(), 2);
        QCOMPARE(tt.at(1).toMap().value("type").toString(), QString("timer"));
        const QByteArray b = buildFtpTask(0, v);
        // EmailTask/FtpTask write the IO table before the custom-AI one.
        QVERIFY(b.contains("</typeScheduleList><IOInTableList><x></x></IOInTableList><customAiScheduleList>"));
        QVERIFY(b.contains("<item><type>Normal</type><valueTable>" + ones.toLatin1()));
        // BuzzerTask keeps its own order.
        QVERIFY(buildBuzzerTask(0, v).contains("</typeScheduleList><customAiScheduleList>"));
    }

    void recordScheduleRoundTrip()
    {
        const QString t1 = QString(167, '0') + "1", t2 = "1" + QString(167, '0');
        const QByteArray x = "<body><Record version=\"1.1\"><channelId>6</channelId><enable>1</enable>"
                             "<typeScheduleList><item><type>MD</type><valueTable>" + t1.toLatin1()
                             + "</valueTable></item><item><type>Normal</type><valueTable>" + t2.toLatin1()
                             + "</valueTable></item><item><type>crossline</type><index>1</index><valueTable>"
                             + t1.toLatin1() + "</valueTable></item></typeScheduleList>"
                               "<IOInTableList><item><index>0</index></item></IOInTableList></Record></body>";
        const QVariantMap v = parseRecordSchedule(x);
        QCOMPARE(v.value("scheduleVersion").toInt(), 2);
        QVERIFY(v.value("supportContinuousRecording").toBool());
        QStringList types;
        for (const QVariant &r : v.value("timeTable").toList())
            types << r.toMap().value("type").toString();
        QCOMPARE(types, QStringList({"md", "timer", "crossline1"}));
        const QByteArray b = buildRecordSchedule(6, v);
        QVERIFY(b.contains("<Record version=\"1.1\"><channelId>6</channelId><enable>1</enable><typeScheduleList>"));
        QVERIFY(b.contains("<item><type>crossline</type><index>1</index>"));
        QVERIFY(b.contains("</typeScheduleList><IOInTableList>"));
        QCOMPARE(parseRecordSchedule(b).value("timeTable"), v.value("timeTable"));
        // No timer type: no continuous (timer) schedule.
        QByteArray noTimer = x;
        noTimer.replace("<type>Normal</type>", "<type>people</type>");
        QVERIFY(!parseRecordSchedule(noTimer).value("supportContinuousRecording").toBool());
    }

    void recordScheduleRangeGates()
    {
        QHash<QString, int> a{{kDeviceTypeKey, 1}, {QStringLiteral("host.newRecordType"), 2}};
        QVariantMap r = recordScheduleRange(&a);
        QVERIFY(r.value("supportRecordSchedule").toBool()); // NVR, no <recordCfg>, not battery
        QVERIFY(r.value("supportTimingRecord").toBool());
        a.insert(QStringLiteral("recordCfg"), 0x40);
        a.insert(QStringLiteral("battery"), 1);
        a.insert(QStringLiteral("host.battery"), 1);
        QVERIFY(!recordScheduleRange(&a).value("supportRecordSchedule").toBool());
        a.insert(QStringLiteral("recordCfg"), 0x20);
        QVERIFY(recordScheduleRange(&a).value("supportRecordSchedule").toBool());
        QHash<QString, int> ipc{{kDeviceTypeKey, 2}, {QStringLiteral("host.record"), 2}};
        QVERIFY(!recordScheduleRange(&ipc).value("supportRecordSchedule").toBool()); // no storage
        QVERIFY(!recordScheduleRange(&ipc).value("supportTimingRecord").toBool());
        ipc.insert(kSdCardKey, 1);
        QVERIFY(recordScheduleRange(&ipc).value("supportTimingRecord").toBool());
        ipc.insert(QStringLiteral("replayIpcVersion"), 2);
        QVERIFY(!recordScheduleRange(&ipc).value("ifttt").toBool());
        ipc.insert(QStringLiteral("host.linkages"), 2);
        QVERIFY(recordScheduleRange(&ipc).value("ifttt").toBool());
    }

    void legacyScheduleListRoundTrip()
    {
        const QByteArray x =
            "<body><EmailTask version=\"1.1\"><channelId>0</channelId><enable>1</enable><ScheduleList>"
            "<Schedule><alarmType>MD</alarmType><timeBlockList>"
            "<timeBlock><enable>1</enable><weekDay>Sunday</weekDay><beginHour>0</beginHour><endHour>5</endHour></timeBlock>"
            "<timeBlock><enable>1</enable><weekDay>Saturday</weekDay><beginHour>20</beginHour><endHour>23</endHour></timeBlock>"
            "</timeBlockList></Schedule>"
            "<Schedule><alarmType>Normal</alarmType><timeBlockList>"
            "<timeBlock><enable>1</enable><weekDay>Monday</weekDay><beginHour>8</beginHour><endHour>8</endHour></timeBlock>"
            "<timeBlock><enable>0</enable><weekDay>Monday</weekDay><beginHour>10</beginHour><endHour>12</endHour></timeBlock>"
            "</timeBlockList></Schedule></ScheduleList></EmailTask></body>";
        const QVariantMap v = parseEmailTask(x);
        QCOMPARE(v.value("scheduleVersion").toInt(), 1);
        QVERIFY(v.value("enable").toBool());
        const QVariantList tt = v.value("timeTable").toList();
        QCOMPARE(tt.size(), 2);
        QCOMPARE(tt.at(0).toMap().value("type").toString(), QString("md"));
        QCOMPARE(tt.at(1).toMap().value("type").toString(), QString("timer"));
        const QString md = tt.at(0).toMap().value("valueTable").toString();
        QCOMPARE(md.left(7), QString("1111110"));
        QCOMPARE(md.mid(6 * 24 + 19, 5), QString("01111"));
        QCOMPARE(tt.at(1).toMap().value("valueTable").toString().mid(24 + 7, 3), QString("010"));

        const QByteArray b = buildEmailTask(0, v);
        QVERIFY(!b.contains("typeScheduleList"));
        QVERIFY(b.contains("<Schedule><alarmType>MD</alarmType><timeBlockList><timeBlock><enable>1</enable>"
                           "<weekDay>Sunday</weekDay><beginHour>0</beginHour><endHour>5</endHour></timeBlock>"
                           "<timeBlock><enable>1</enable><weekDay>Saturday</weekDay><beginHour>20</beginHour>"
                           "<endHour>23</endHour></timeBlock></timeBlockList></Schedule>"));
        QVERIFY(b.contains("<alarmType>Normal</alarmType><timeBlockList><timeBlock><enable>1</enable>"
                           "<weekDay>Monday</weekDay><beginHour>8</beginHour><endHour>8</endHour></timeBlock>"
                           "</timeBlockList>"));
        // Empty hours make a "none" schedule, after the others.
        QVERIFY(b.indexOf("<alarmType>none</alarmType>") > b.indexOf("<alarmType>Normal</alarmType>"));
        QCOMPARE(parseEmailTask(b).value("timeTable"), v.value("timeTable"));
        // md + timer in one hour matches no combination: the hour is dropped.
        QVariantMap both = v;
        both.insert("timeTable", QVariantList{QVariantMap{{"type", "md"}, {"valueTable", QString(168, '1')}},
                                              QVariantMap{{"type", "timer"}, {"valueTable", QString(168, '1')}}});
        QVERIFY(!buildEmailTask(0, both).contains("<Schedule>"));
        // A bad hour fails the read.
        QByteArray bad = x;
        bad.replace("<endHour>5</endHour>", "<endHour>24</endHour>");
        QVERIFY(parseEmailTask(bad).isEmpty());
    }

    void emailSwitchSources()
    {
        // NVR channel with the EmailTask ability: the task.
        QHash<QString, int> ch{{"host.emailVersion", 19}, {"motion", 1}, {"@eType", 3}, {"ftp", 1}};
        QVERIFY(emailTaskSupported(&ch));
        QVERIFY(emailTaskRange(&ch).value("supportEmailSchedule").toBool());
        QVERIFY(!mdAlarmEmailSupported(&ch));
        QVERIFY(!rfAlarmEmailSupported(&ch));
        QVERIFY(find("ftpTask")->supported == nullptr);
        // Without it: MD, then PIR.
        ch.insert("host.emailVersion", 2);
        QVERIFY(!emailTaskSupported(&ch));
        QVERIFY(mdAlarmEmailSupported(&ch));
        ch.insert("motion", 0);
        QVERIFY(!mdAlarmEmailSupported(&ch));
        QVERIFY(!rfAlarmEmailSupported(&ch));
        ch.insert("rfVersion", 4);
        QVERIFY(rfAlarmEmailSupported(&ch));
        ch.insert("rfVersion", 3);
        QVERIFY(!rfAlarmEmailSupported(&ch));
    }

    void rfAlarmEmailToggle()
    {
        const QByteArray x = "<body><rfAlarmCfg version=\"1.1\"><rfID>0</rfID><enable>1</enable>"
                             "<alarmHandle><item><channel>0</channel><handleType>rec,push</handleType></item>"
                             "</alarmHandle></rfAlarmCfg></body>";
        QVariantMap v = parseRfAlarmEmail(x);
        QVERIFY(!v.value("email").toBool());
        v.insert("email", true);
        const QByteArray b = buildRfAlarmEmail(0, v);
        QVERIFY(b.contains("<handleType>snap,rec,push</handleType>"));
        QVERIFY(parseRfAlarmEmail(b).value("email").toBool());
        QCOMPARE(rfAlarmExtension(2, v),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<Extension version=\"1.1\">"
                            "<rfId>0</rfId><channelId>2</channelId></Extension>\n"));
        QVERIFY(!rfAlarmExtension(-1, {}).contains("channelId"));
        QVERIFY(find("rfAlarmEmail")->extension);
    }


    // RLN8-410 replies (cmd 104, 106, 38), device name masked.
    void sysGeneralParseAndWriteForms()
    {
        const QByteArray reply =
            "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<SystemGeneral version=\"1.1\">\n"
            "<timeZone>21600</timeZone>\n<osdFormat>MDY</osdFormat>\n<year>2026</year>\n<month>12</month>\n"
            "<day>6</day>\n<hour>16</hour>\n<minute>34</minute>\n<second>58</second>\n<deviceId>0</deviceId>\n"
            "<timeFormat>1</timeFormat>\n<language>English</language>\n<deviceName>Home</deviceName>\n"
            "<loginLock>1</loginLock>\n<lockTime>300</lockTime>\n<allowedTimes>10</allowedTimes>\n"
            "<isDst>0</isDst>\n</SystemGeneral>\n<Norm version=\"1.1\">\n<norm>NTSC</norm>\n</Norm>\n</body>\n";
        QVariantMap v = parseSysGeneral(reply);
        QCOMPARE(v.value("timeZone").toInt(), 21600);
        QCOMPARE(v.value("osdFormat").toString(), QString("MDY"));
        QCOMPARE(v.value("timeFormat").toInt(), 1);
        QCOMPARE(v.value("loginLock").toInt(), 1);
        QCOMPARE(v.value("lockTime").toInt(), 300);
        QCOMPARE(v.value("syncTime").toInt(), -1); // not in the reply
        QCOMPARE(v.value("norm").toString(), QString("NTSC"));
        QCOMPARE(v.value("deviceName").toString(), QString("Home"));

        // Login lock: <iLoginLock> only, so <year>0</year> and the flag.
        v["loginLock"] = 0;
        QVERIFY(buildLoginLock(-1, v).contains(
            "<SystemGeneral version=\"1.1\"><year>0</year><loginLock>0</loginLock></SystemGeneral>"));
        v["loginLock"] = -1;
        QVERIFY(!buildLoginLock(-1, v).contains("loginLock"));
        // Rename: its own writer.
        v["deviceName"] = QStringLiteral("A&B");
        QVERIFY(buildDeviceName(-1, v).contains("<SystemGeneral version=\"1.1\"><year>0</year>"
                                                "<deviceName>A&amp;B</deviceName><deviceNameOnly>1</deviceNameOnly>"
                                                "</SystemGeneral>"));
        // Sync: tz, format, clock.
        const QByteArray t = buildSystemTime(-1, v);
        QVERIFY(t.contains("<SystemGeneral version=\"1.1\"><timeZone>21600</timeZone><osdFormat>MDY</osdFormat>"
                           "<timeFormat>1</timeFormat><year>2026</year><month>12</month><day>6</day><hour>16</hour>"
                           "<minute>34</minute><second>58</second></SystemGeneral>"));
        QVERIFY(!t.contains("deviceName") && !t.contains("loginLock") && !t.contains("Norm"));
        QVariantMap later = v;
        later["second"] = 59;
        later["minute"] = 34;
        QVERIFY(readBackMatches("systemTime", v, later));
        later["minute"] = 36;
        QVERIFY(!readBackMatches("systemTime", v, later));
    }

    void dstParseAndBuild()
    {
        const QByteArray reply =
            "<body><Dst version=\"1.1\"><enable>1</enable><offset>1</offset><startMonth>3</startMonth>"
            "<startWeekIndex>2</startWeekIndex><startWeekday>Sunday</startWeekday><startHour>2</startHour>"
            "<startMinute>0</startMinute><startSecond>0</startSecond><endMonth>11</endMonth>"
            "<endWeekIndex>1</endWeekIndex><endWeekday>Sunday</endWeekday><endHour>2</endHour>"
            "<endMinute>0</endMinute><endSecond>0</endSecond><version>1</version></Dst></body>";
        const QVariantMap v = parseDst(reply);
        QCOMPARE(v.value("enable").toBool(), true);
        QCOMPARE(v.value("start").toMap().value("month").toInt(), 3);
        QCOMPARE(v.value("start").toMap().value("index").toInt(), 2);
        QCOMPARE(v.value("end").toMap().value("weekday").toInt(), 0);
        const QByteArray b = buildDst(-1, v);
        QVERIFY(b.contains("<Dst version=\"1.1\"><enable>1</enable><offset>1</offset><startMonth>3</startMonth>"
                           "<startWeekIndex>2</startWeekIndex><startWeekday>Sunday</startWeekday>"
                           "<startHour>2</startHour><startMinute>0</startMinute><startSecond>0</startSecond>"
                           "<endMonth>11</endMonth><endWeekIndex>1</endWeekIndex><endWeekday>Sunday</endWeekday>"
                           "<endHour>2</endHour><endMinute>0</endMinute><endSecond>0</endSecond></Dst>"));
        QVERIFY(!b.contains("<version>"));
        QCOMPARE(parseDst(b), v);
    }

    void ntpParseAndBuild()
    {
        const QVariantMap v = parseNtp("<body><Ntp version=\"1.1\"><enable>1</enable><server>pool.ntp.org</server>"
                                       "<synchronizeInterval>1440</synchronizeInterval><port>123</port></Ntp></body>");
        QCOMPARE(v.value("interval").toInt(), 1440);
        QCOMPARE(v.value("server").toString(), QString("pool.ntp.org"));
        QVERIFY(buildNtp(-1, v).contains("<Ntp version=\"1.1\"><enable>1</enable><server>pool.ntp.org</server>"
                                         "<synchronizeInterval>1440</synchronizeInterval><port>123</port></Ntp>"));
        const QVariantMap r = ntpRange(nullptr);
        QCOMPARE(r.value("intervalMin").toInt(), 60);
        QCOMPARE(r.value("intervalMax").toInt(), 65535);
    }

    void networkFeatures()
    {
        // The RLN8-410's replies (MAC masked).
        const QVariantMap ll = parseLocalLink(
            "<body><Dhcp version=\"1.1\"><enable>1</enable></Dhcp><AutoDns version=\"1.1\"><enable>1</enable>"
            "</AutoDns><Ip version=\"1.1\"><ip>192.168.1.20</ip><mask>255.255.255.0</mask><mac>aa:bb</mac>"
            "<gateway>192.168.1.1</gateway></Ip><Dns version=\"1.1\"><dns1>192.168.1.1</dns1><dns2></dns2></Dns>"
            "</body>");
        QCOMPARE(ll.value("type").toString(), QString("DHCP"));
        QCOMPARE(ll.value("dnsAuto").toBool(), true);
        QCOMPARE(ll.value("gateway").toString(), QString("192.168.1.1"));
        QVERIFY(buildLocalLink(-1, ll).contains(
            "<Dhcp version=\"1.1\"><enable>1</enable></Dhcp><AutoDns version=\"1.1\"><enable>1</enable></AutoDns>"
            "<Ip version=\"1.1\"><ip>192.168.1.20</ip><mask>255.255.255.0</mask><mac>aa:bb</mac>"
            "<gateway>192.168.1.1</gateway></Ip><Dns version=\"1.1\"><dns1>192.168.1.1</dns1><dns2></dns2></Dns>"));
        QVariantMap st = ll;
        st["type"] = "Static";
        st["dnsAuto"] = false;
        QVERIFY(buildLocalLink(-1, st).contains("<Dhcp version=\"1.1\"><enable>0</enable></Dhcp><AutoDns "
                                                "version=\"1.1\"><enable>0</enable>"));

        const QVariantMap up = parseUpnp("<body><Upnp version=\"1.1\"><enable>0</enable></Upnp></body>");
        QCOMPARE(up.value("enable").toBool(), false);
        QVERIFY(buildUpnp(-1, {{"enable", true}}).contains("<Upnp version=\"1.1\"><enable>1</enable></Upnp>"));
        // No <upnp>: every type but base (8) and 126.
        QHash<QString, int> a{{kDeviceTypeKey, 3}};
        QVERIFY(upnpSupported(&a));
        a[kDeviceTypeKey] = 8;
        QVERIFY(!upnpSupported(&a));
        a["upnp"] = 1;
        QVERIFY(upnpSupported(&a));

        const QVariantMap dd = parseDdns("<body><Ddns version=\"1.1\"><enable>0</enable><ddnsType>no-ip</ddnsType>"
                                         "<ddnsName>x.ddns.net</ddnsName><userName>u</userName>"
                                         "<password>p</password></Ddns></body>");
        QCOMPARE(dd.value("type").toString(), QString("no-ip"));
        QVERIFY(buildDdns(-1, dd).contains("<Ddns version=\"1.1\"><enable>0</enable><ddnsType>no-ip</ddnsType>"
                                           "<ddnsName>x.ddns.net</ddnsName><userName>u</userName>"
                                           "<password>p</password></Ddns>"));
        QHash<QString, int> d{{"ddnsCfg", 3}};
        QVERIFY(ddnsSupported(&d));
        d = {{"battery", 1}};
        QVERIFY(!ddnsSupported(&d));

        // The NVR's PTOP reply carries only <enable>; port 0 and an empty
        // domain are sent.
        const QVariantMap pp = parseP2p("<body><PTOP version=\"1.1\"><enable>1</enable></PTOP></body>");
        QVERIFY(buildP2p(-1, pp).contains("<PTOP version=\"1.1\"><enable>1</enable><port>0</port>"
                                          "<domainName></domainName></PTOP>"));
        QHash<QString, int> p{{"p2pCfg", 4}};
        QCOMPARE(p2pRange(&p).value("supportEnable").toBool(), true);
        QCOMPARE(p2pRange(&p).value("supportPort").toBool(), false);
        p = parseUserAbility(
            "<body><AbilityInfo version=\"1.1\"><userName>x</userName><system><subModule><abilityValue>general_rw"
            "</abilityValue></subModule></system><network><subModule><abilityValue>port_rw, upnp_rw, ptop_rw"
            "</abilityValue></subModule></network><alarm><subModule><channelId>0</channelId><abilityValue>"
            "motion_rw</abilityValue></subModule></alarm></AbilityInfo></body>");
        QCOMPARE(p.value("@user.network.ptop"), 1);
        QCOMPARE(p.value("@user.system.general"), 1);
        QVERIFY(!p.contains("@user.alarm.motion")); // per channel
        QCOMPARE(p2pRange(&p).value("supportEnable").toBool(), true);
        QCOMPARE(p2pRange(nullptr).value("supportEnable").toBool(), false);

        QHash<QString, int> h{{"hybridgeVersion", 1}, {kDeviceTypeKey, 3}};
        QVERIFY(hybridgeSupported(&h));
        h[kDeviceTypeKey] = 2;
        QVERIFY(!hybridgeSupported(&h));
        QVERIFY(buildHybridge(-1, {{"enable", false}}).contains("<hybridge version=\"1.1\"><enable>0</enable></hybridge>"));
        QVERIFY(userAbilityExtension("ad<m").contains("<userName>ad&lt;m</userName>\n<token>system, network, alarm, "
                                                      "record, video, image</token>"));
    }

    void netPortFeature()
    {
        // The RLN8-410's reply.
        const QVariantMap v = parseNetPort(
            "<body><ServerPort version=\"1.1\"><serverPort>9000</serverPort><enable>0</enable></ServerPort>"
            "<HttpPort version=\"1.1\"><httpPort>80</httpPort><enable>0</enable></HttpPort>"
            "<HttpsPort version=\"1.1\"><httpsPort>443</httpsPort><enable>1</enable></HttpsPort>"
            "<RtspPort version=\"1.1\"><rtspPort>554</rtspPort><enable>1</enable></RtspPort>"
            "<RtmpPort version=\"1.1\"><rtmpPort>1935</rtmpPort><enable>0</enable></RtmpPort>"
            "<OnvifPort version=\"1.1\"><onvifPort>8000</onvifPort><enable>0</enable></OnvifPort></body>");
        QCOMPARE(v.value("https").toMap().value("port").toInt(), 443);
        QCOMPARE(v.value("rtsp").toMap().value("enable").toBool(), true);
        QCOMPARE(v.value("rtsp").toMap().value("enableValid").toBool(), true);
        const QList<QByteArray> parts = buildNetPortParts(0, v);
        QCOMPARE(parts.size(), 2);
        QVERIFY(parts[0].contains("<body><ServerPort version=\"1.1\"><serverPort>9000</serverPort><enable>0</enable>"
                                  "</ServerPort><HttpPort version=\"1.1\"><httpPort>80</httpPort><enable>0</enable>"
                                  "</HttpPort><HttpsPort version=\"1.1\"><httpsPort>443</httpsPort><enable>1</enable>"
                                  "</HttpsPort></body>"));
        QVERIFY(parts[1].contains("<body><RtspPort version=\"1.1\"><rtspPort>554</rtspPort><enable>1</enable></RtspPort>"
                                  "<OnvifPort version=\"1.1\"><onvifPort>8000</onvifPort><enable>0</enable></OnvifPort>"
                                  "<RtmpPort version=\"1.1\"><rtmpPort>1935</rtmpPort><enable>0</enable></RtmpPort></body>"));
        // A service without a port is left out; the server port never is.
        QVariantMap noHttp = v;
        noHttp.remove("http");
        noHttp.remove("server");
        QVERIFY(buildNetPortParts(0, noHttp)[0].contains("<serverPort>0</serverPort><enable>0</enable></ServerPort>"
                                                         "<HttpsPort"));
        QHash<QString, int> a{{"netPort", 55}, {"rtsp", 3}, {"onvif", 3}, {"rtmp", 1}};
        const QVariantMap r = netPortRange(&a);
        QVERIFY(r.value("supportServer").toBool() && r.value("supportHttps").toBool());
        QVERIFY(r.value("supportHttpEnable").toBool() && r.value("supportHttpsEnable").toBool());
        QVERIFY(!r.value("force").toBool());
        QVERIFY(r.value("supportRtmp").toBool() && !r.value("supportRtmpEnable").toBool());
        QHash<QString, int> base{{kDeviceTypeKey, 8}};
        QVERIFY(!netPortRange(&base).value("supportHttp").toBool());
        // The page needs one service, no floodlight, and no battery unless
        // forced.
        QVERIFY(r.value("pageSupported").toBool() && r.value("showServer").toBool() && r.value("showRtmp").toBool());
        QHash<QString, int> forced{{"netPort", 55 | 64}, {"rtsp", 3}, {"rtmp", 1}, {"battery", 1}};
        const QVariantMap fr = netPortRange(&forced);
        QVERIFY(!fr.value("showServer").toBool() && !fr.value("showHttp").toBool());
        QVERIFY(!fr.value("showHttps").toBool() && !fr.value("showRtmp").toBool());
        QVERIFY(fr.value("supportRtsp").toBool() && fr.value("pageSupported").toBool());
        forced.insert("netPort", 55);
        QVERIFY(!netPortRange(&forced).value("pageSupported").toBool());
        QHash<QString, int> light{{"netPort", 55}, {kDeviceTypeKey, 11}};
        QVERIFY(!netPortRange(&light).value("pageSupported").toBool());
        QHash<QString, int> cert{{"netSecurity", 1}};
        QVERIFY(netPortRange(&cert).value("httpsCert").toBool());
    }

    void httpsCertFeature()
    {
        // RLN8-410 reply, self-signed certificate.
        const QByteArray x = "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<certificateInfo version=\"1.1\">\n"
                             "<enable>0</enable>\n<certName></certName>\n<keyName></keyName>\n</certificateInfo>\n</body>";
        const QVariantMap v = parseHttpsCert(x);
        QCOMPARE(v.value("enable").toBool(), false);
        QCOMPARE(v.value("certName").toString(), QString());
        QVERIFY(buildHttpsCert(-1, {{"action", "clear"}})
                    .contains("<certificateInfo version=\"1.1\"><option>clear</option></certificateInfo>"));
        const QByteArray imp = buildHttpsCert(-1, {{"action", "import"}, {"cert", "Q0VSVA=="}, {"certName", "a.crt"},
                                                   {"key", "S0VZ"}, {"keyName", "a.key"}});
        QVERIFY(imp.contains("<certificateInfo version=\"1.1\"><option>import</option><cert>Q0VSVA==</cert>"
                             "<certName>a.crt</certName><key>S0VZ</key><keyName>a.key</keyName></certificateInfo>"));
        QHash<QString, int> host{{"netSecurity", 1}};
        QVERIFY(find("httpsCert")->supported(&host));
        host.insert("netSecurity", 0);
        QVERIFY(!find("httpsCert")->supported(&host));
        QVERIFY(readBackMatches("httpsCert", {{"action", "import"}, {"certName", "a.crt"}, {"keyName", "a.key"}},
                                {{"enable", true}, {"certName", "a.crt"}, {"keyName", "a.key"}}));
        QVERIFY(!readBackMatches("httpsCert", {{"action", "import"}, {"certName", "a.crt"}, {"keyName", "a.key"}}, v));
    }

    void storageFeature()
    {
        // RLN8-410 reply.
        const QByteArray x = "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<HddInfoList version=\"1.1\">\n"
                             "<HddInfo>\n<number>0</number>\n<capacity>1833</capacity>\n<capacityM>219</capacityM>\n"
                             "<format>1</format>\n<mount>1</mount>\n<remainSize>63</remainSize>\n"
                             "<remainSizeM>120</remainSizeM>\n<type>0</type>\n</HddInfo>\n"
                             "<HddInfo>\n<number>1</number>\n<capacity>59</capacity>\n<capacityV2>64000000000</capacityV2>\n"
                             "<remainSize>2</remainSize>\n<type>1</type>\n<used>0</used>\n<hasAIModel>1</hasAIModel>\n</HddInfo>\n"
                             "<HddInfo>\n<number>2</number>\n<capacity>10</capacity>\n</HddInfo>\n</HddInfoList>\n</body>";
        const QVariantList d = parseStorage(x).value("hardDisk").toList();
        QCOMPARE(d.size(), 3);
        const QVariantMap a = d[0].toMap(), b = d[1].toMap(), c = d[2].toMap();
        QCOMPARE(a.value("storageType").toString(), QString("hardDisk"));
        QCOMPARE(qint64(a.value("capacity").toDouble()), (qint64(1833) << 30) + (qint64(219) << 20));
        QCOMPARE(qint64(a.value("remainSize").toDouble()), (qint64(63) << 30) + (qint64(120) << 20));
        QVERIFY(a.value("format").toBool() && a.value("mount").toBool() && a.value("inUse").toBool());
        QVERIFY(!a.contains("hasAIModel")); // -1 when absent: left out
        QCOMPARE(b.value("storageType").toString(), QString("sdCard"));
        QCOMPARE(qint64(b.value("capacity").toDouble()), qint64(64000000000)); // capacityV2 wins
        QCOMPARE(b.value("inUse").toBool(), false);
        QCOMPARE(b.value("hasAIModel").toBool(), true);
        QCOMPARE(c.value("storageType").toString(), QString("unknown"));
        QCOMPARE(qint64(c.value("capacity").toDouble()), qint64(11) << 30); // no capacityM: +1 GiB
        QVERIFY(parseStorage("<body><Other/></body>").isEmpty());

        const QByteArray f = buildStorageInit(0, {{"init", QVariantList{QVariantMap{{"number", 0}, {"storageType", "hardDisk"}},
                                                                         QVariantMap{{"number", 2}, {"storageType", "unknown"}}}}});
        QVERIFY(f.contains("<body><formatExpandCfg><time>0</time></formatExpandCfg><HddInitList version=\"1.1\">"
                           "<HddInit><initId>0</initId><type>0</type></HddInit>"
                           "<HddInit><initId>2</initId></HddInit></HddInitList></body>"));
        QVERIFY(buildStorageInit(0, {{"init", QVariantList{QVariantMap{{"number", 1}, {"storageType", "sdCard"}}}}})
                    .contains("<initId>1</initId><type>1</type>"));

        // <storagemode> decides when listed.
        QHash<QString, int> nvr{{"storagemode", 1}, {kDeviceTypeKey, 3}};
        QVariantMap r = storageRange(&nvr);
        QVERIFY(r.value("supported").toBool());
        QCOMPARE(r.value("storageType").toStringList(), (QStringList{"unknown", "hardDisk"}));
        QCOMPARE(r.value("reboot").toBool(), true);
        QHash<QString, int> cam{{"storagemode", 6}, {kDeviceTypeKey, 2}, {"reboot", 0}};
        r = storageRange(&cam);
        QCOMPARE(r.value("storageType").toStringList(), (QStringList{"unknown", "sdCard"}));
        QVERIFY(r.value("supportSdCardFormatWithoutReboot").toBool());
        QCOMPARE(r.value("reboot").toBool(), false);
        // Without it: by device type and the login DeviceInfo.
        QHash<QString, int> ipc{{kDeviceTypeKey, 2}, {kDiskNumKey, 1}, {"battery", 1}};
        r = storageRange(&ipc);
        QCOMPARE(r.value("storageType").toStringList(), (QStringList{"unknown", "sdCard"}));
        QCOMPARE(r.value("reboot").toBool(), false); // battery device
        QHash<QString, int> bare{{kDeviceTypeKey, 2}};
        QVERIFY(!storageRange(&bare).value("supported").toBool());
        QHash<QString, int> base{{kDeviceTypeKey, 8}, {kSdCardKey, 1}};
        QCOMPARE(storageRange(&base).value("storageType").toStringList(), (QStringList{"unknown", "sdCard"}));
        QHash<QString, int> plug{{kDeviceTypeKey, 9}, {kSdCardKey, 1}};
        QVERIFY(!storageRange(&plug).value("supported").toBool());

        QVERIFY(readBackMatches("storage", {}, parseStorage(x)));
        QVERIFY(!readBackMatches("storage", {}, {}));

        // The overwrite setting: RecordCfg <cycle> and <cyclelist>.
        const QByteArray rec = "<body><RecordCfg version=\"1.1\"><channelId>0</channelId><cycle>-7</cycle>"
                               "<cyclelist><item>0</item><item>1</item><item>-1</item><item>-30</item></cyclelist>"
                               "</RecordCfg></body>";
        const QVariantMap o = parseRecordOverwrite(rec);
        QCOMPARE(o.value("overwrite").toInt(), -7);
        QCOMPARE(o.value("options").toList(), (QVariantList{0, 1, -1, -30}));
    }

    void videoExport()
    {
        // Replies: the root's children are read, whatever the root is named.
        const QVariantMap usb = parseUsbDeviceInfo(
            "<body><UsbDeviceInfo version=\"1.1\"><count>2</count>"
            "<partInfo><id>3</id><totalSize>64000000000</totalSize><usedSize>1000</usedSize><label>KINGSTON</label>"
            "<bmounted>1</bmounted><bformat>1</bformat></partInfo>"
            "<partInfo><id>4</id><totalSize>0</totalSize><usedSize>0</usedSize><label></label><bmounted>0</bmounted>"
            "<bformat>0</bformat></partInfo></UsbDeviceInfo></body>");
        QCOMPARE(usb.value("count").toInt(), 2);
        const QVariantList parts = usb.value("parts").toList();
        QCOMPARE(parts.at(0).toMap().value("partId").toInt(), 3);
        QCOMPARE(parts.at(0).toMap().value("totalSize").toDouble(), 64000000000.0);
        QCOMPARE(parts.at(0).toMap().value("label").toString(), QStringLiteral("KINGSTON"));
        QVERIFY(parts.at(0).toMap().value("isFormatted").toBool());
        QVERIFY(!parts.at(1).toMap().value("isFormatted").toBool());

        const QVariantMap devs = parseRecordDeviceList(
            "<body><BindNasInfoList version=\"1.1\"><info><devName>Front</devName><uid>95270001ABC</uid>"
            "<bBinded>1</bBinded></info><info><devName>Back</devName><uid>95270002DEF</uid></info></BindNasInfoList></body>");
        QCOMPARE(devs.value("count").toInt(), 2);
        QCOMPARE(devs.value("deviceList").toList().at(1).toMap().value("deviceName").toString(), QStringLiteral("Back"));

        const QVariantMap st = parseBackupState(
            "<body><BackupState version=\"1.1\"><finishedFiles>3</finishedFiles><backedSuccFiles>2</backedSuccFiles>"
            "<totalFiles>9</totalFiles><isRunning>1</isRunning><err>-12</err><countDown>10</countDown>"
            "<curFile>a.mp4</curFile></BackupState></body>");
        QVERIFY(st.value("isRunning").toBool());
        QCOMPARE(st.value("backedSuccFiles").toInt(), 2);
        QCOMPARE(st.value("errorCode").toInt(), -12);
        QCOMPARE(st.value("currentFile").toString(), QStringLiteral("a.mp4"));
        const QVariantMap sr = parseBackupSearchResult(
            "<body><x><fileCount>5</fileCount><bHasEncrypted>1</bHasEncrypted><dataSize>123456</dataSize></x></body>");
        QCOMPARE(sr.value("fileCount").toInt(), 5);
        QCOMPARE(sr.value("encrypted").toInt(), 1);
        QCOMPARE(sr.value("dataSize").toDouble(), 123456.0);

        // Requests.
        const QVariantMap t0{{"year", 2026}, {"month", 12}, {"day", 7}, {"hour", 8}, {"minute", 30}, {"second", 0}};
        const QVariantMap t1{{"year", 2026}, {"month", 12}, {"day", 7}, {"hour", 9}, {"minute", 0}, {"second", 0}};
        const QVariantList devices{QVariantMap{{"uid", "95270001ABC"}, {"logicChnBitmap", 255}},
                                   QVariantMap{{"uid", ""}, {"logicChnBitmap", 255}}};
        const QByteArray times = "<startTime><year>2026</year><month>12</month><day>7</day><hour>8</hour><minute>30</minute>"
                                 "<second>0</second></startTime><endTime><year>2026</year><month>12</month><day>7</day>"
                                 "<hour>9</hour><minute>0</minute><second>0</second></endTime>";
        const QByteArray list = "<devList><deviceInfo><uid>95270001ABC</uid><logicChnBitmap>255</logicChnBitmap></deviceInfo></devList>";
        QVERIFY(buildBackupSearch({{"devices", devices}, {"startTime", t0}, {"endTime", t1}})
                    .contains("<BackupStartInfo version=\"1.1\">" + list + "<streamType>mainStream</streamType>" + times
                              + "</BackupStartInfo>"));
        QVERIFY(buildBackupStart({{"devices", devices}, {"startTime", t0}, {"endTime", t1}, {"partId", 3}, {"force", true}})
                    .contains("<backupStartInfo version=\"1.1\">" + list + "<id>3</id><streamType>mainStream</streamType>"
                              "<bForce>1</bForce>" + times + "</backupStartInfo>"));
        QVERIFY(buildBackupResume({{"strategy", "force"}}).contains("<backupResume version=\"1.1\"><strategy>1</strategy></backupResume>"));
        QVERIFY(buildBackupResume({{"strategy", "skip"}}).contains("<strategy>2</strategy>"));
        QVERIFY(buildUsbFormat({{"partId", 4}}).contains("<USBDevicePartId version=\"1.1\"><partId>4</partId></USBDevicePartId>"));

        // ability.recordBackUp: <newrecordtype> bit 4.
        QHash<QString, int> a{{QStringLiteral("newRecordType"), 0x17}};
        QVERIFY(recordBackupSupported(&a));
        a.insert(QStringLiteral("newRecordType"), 7); // the RLN8-410's
        QVERIFY(!recordBackupSupported(&a));
        QVERIFY(!recordBackupSupported(nullptr));

        QHash<QString, int> nvr{{kDeviceTypeKey, 3}, {QStringLiteral("host.storagemode"), 1}};
        QVERIFY(recordOverwriteSupported(&nvr)); // the RLN8-410: <recordCfg> unlisted
        nvr.insert(QStringLiteral("host.recordCfg"), 0x100);
        QVERIFY(!recordOverwriteSupported(&nvr)); // listed, low byte 0
        nvr.insert(QStringLiteral("host.recordCfg"), 0x20);
        QVERIFY(recordOverwriteSupported(&nvr));
        QHash<QString, int> ipc{{kDeviceTypeKey, 2}};
        QVERIFY(!recordOverwriteSupported(&ipc)); // no SD card
        ipc.insert(kSdCardKey, 1);
        QVERIFY(recordOverwriteSupported(&ipc));
        ipc.insert(QStringLiteral("battery"), 1);
        QVERIFY(!recordOverwriteSupported(&ipc));
    }

    void storageExtras()
    {
        // Home Hub: <nasVersion> bit 5 = Home Hub Pro, bit 7 = Home Hub Mini.
        QHash<QString, int> hub{{kDeviceTypeKey, 13}, {QStringLiteral("storagemode"), 3}, {QStringLiteral("nasVersion"), 0x20}};
        QVariantMap r = storageRange(&hub);
        QVERIFY(r.value("supportHomehub").toBool());
        QVERIFY(!r.value("supportHomehubMini").toBool());
        hub.insert(QStringLiteral("nasVersion"), 0x80);
        r = storageRange(&hub);
        QVERIFY(!r.value("supportHomehub").toBool());
        QVERIFY(r.value("supportHomehubMini").toBool());

        // Record schedule recommendation: cmd 827/828, storagemode bit 4.
        const Feature *f = find(QStringLiteral("recTaskStatus"));
        QVERIFY(f);
        QCOMPARE(f->getCommand, 827u);
        QCOMPARE(f->setCommand, 828u);
        QVERIFY(f->hostScope);
        QHash<QString, int> a{{QStringLiteral("storagemode"), 0x12}};
        QVERIFY(recTaskStatusSupported(&a));
        a.insert(QStringLiteral("storagemode"), 0x02);
        QVERIFY(!recTaskStatusSupported(&a));
        QHash<QString, int> none{{kDeviceTypeKey, 3}};
        QVERIFY(!recTaskStatusSupported(&none));
        QVERIFY(!recTaskStatusSupported(nullptr));

        const QVariantMap v = parseRecTaskStatus("<body><RecTaskStatus version=\"1.1\"><status>0</status><id>12</id></RecTaskStatus></body>");
        QCOMPARE(v.value("status").toBool(), false);
        QCOMPARE(v.value("id").toInt(), 12);
        QVERIFY(parseRecTaskStatus("<body><Other/></body>").isEmpty());
        const QByteArray b = buildRecTaskStatus(-1, {{"status", true}, {"id", 12}});
        QVERIFY(b.contains("<RecTaskStatus version=\"1.1\"><status>1</status><id>-1</id></RecTaskStatus>"));
        QVERIFY(readBackMatches("recTaskStatus", {{"status", true}}, {{"status", true}, {"id", 12}}));
        QVERIFY(!readBackMatches("recTaskStatus", {{"status", true}}, v));
    }

    void userCfgFeature()
    {
        // RLN8-410 reply (names changed).
        const QByteArray x = "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<AbilitySuppport version=\"1.1\">\n"
                             "<userName>admin</userName>\n<system>1</system>\n</AbilitySuppport>\n"
                             "<UserList version=\"1.1\">\n<User>\n<userId>0</userId>\n<userName>admin</userName>\n"
                             "<userLevel>1</userLevel>\n<validpassword>1</validpassword>\n<loginState>1</loginState>\n"
                             "<userSetState>none</userSetState>\n</User>\n<User>\n<userId>1</userId>\n"
                             "<userName>guest1</userName>\n<userLevel>0</userLevel>\n</User>\n<User>\n"
                             "<userName>odd</userName>\n<userLevel>5</userLevel>\n</User>\n</UserList>\n</body>";
        const QVariantList users = parseUserCfg(x).value("user").toList();
        QCOMPARE(users.size(), 2);
        QCOMPARE(users[0].toMap().value("userName").toString(), QString("admin"));
        QCOMPARE(users[0].toMap().value("userLevel").toString(), QString("admin"));
        QCOMPARE(users[1].toMap().value("userLevel").toString(), QString("normal"));

        const QByteArray body = buildUserCfg(0, {{"user", QVariantList{
            QVariantMap{{"userName", "admin"}, {"userLevel", "admin"}},
            QVariantMap{{"userName", "guest1"}, {"userLevel", "normal"}, {"password", "Pa55-word"}, {"action", "modify"}},
            QVariantMap{{"userName", "x"}, {"userLevel", "normal"}, {"action", "bogus"}}}}});
        QVERIFY(body.contains("<UserList version=\"1.1\"><User><userName>admin</userName><nickname></nickname>"
                              "<password></password><userLevel>1</userLevel><userSetState>none</userSetState></User>"
                              "<User><userName>guest1</userName><nickname></nickname><password>Pa55-word</password>"
                              "<userLevel>0</userLevel><userSetState>modify</userSetState></User>"));
        QVERIFY(body.contains("<userName>x</userName><nickname></nickname><password></password><userLevel>0</userLevel>"
                              "<userSetState>none</userSetState>"));
        QVERIFY(userCfgExtension(-1, {{"@loginUser", "admin"}}).contains("<Extension version=\"1.1\">\n<userName>admin</userName>"));

        // A camera's password through the NVR: the gate is the host <user>
        // bit 7; the Extension adds <channelId>.
        {
            QHash<QString, int> c{{"host.user", 0x80}};
            QVERIFY(chPasswordSupported(&c));
            QVERIFY(chPasswordRange(&c).value("passwordMode").toBool());
            c.insert(kAuthModeKey, 2); // authCode
            QVERIFY(!chPasswordRange(&c).value("passwordMode").toBool());
            c = {{"host.user", 0x7f}};
            QVERIFY(!chPasswordSupported(&c));
            QVERIFY(!chPasswordSupported(nullptr));
            QCOMPARE(chPasswordExtension(3, {{"@loginUser", "admin"}}),
                     QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<Extension version=\"1.1\">\n"
                                "<userName>admin</userName>\n<channelId>3</channelId>\n</Extension>\n"));
            QVERIFY(!chPasswordExtension(-1, {{"@loginUser", "admin"}}).contains("channelId"));
            const QByteArray one = buildUserCfg(3, {{"user", QVariantList{QVariantMap{
                {"userName", "admin"}, {"password", "Pa55-word"}, {"action", "modify"}}}}});
            QVERIFY(one.contains("<UserList version=\"1.1\"><User><userName>admin</userName><nickname></nickname>"
                                 "<password>Pa55-word</password><userLevel>0</userLevel>"
                                 "<userSetState>modify</userSetState></User></UserList>"));
            const Feature *f = find(QStringLiteral("chPassword"));
            QVERIFY(f && f->getCommand == 0 && f->setCommand == 59 && !f->hostScope);
        }

        QHash<QString, int> a{{kDeviceTypeKey, 3}, {kUserVerKey, 1}};
        QVERIFY(userCfgRange(&a).value("multiUser").toBool());
        a.insert(kUserVerKey, 0);
        QVERIFY(!userCfgRange(&a).value("multiUser").toBool());
        a = {{kDeviceTypeKey, 14}, {kUserVerKey, 1}}; // repeater
        QVERIFY(!userCfgRange(&a).value("multiUser").toBool());
        a = {{kDeviceTypeKey, 2}, {kUserVerKey, 1}, {"battery", 1}};
        QVERIFY(!userCfgRange(&a).value("multiUser").toBool());
        QCOMPARE(userCfgRange(nullptr).value("password").toMap().value("min").toInt(), 8);
        // Device share: host <user> bit 3 on an NVR, bit 1 elsewhere.
        a = {{kDeviceTypeKey, 3}, {kUserVerKey, 1}, {"user", 0x08}};
        QVERIFY(userCfgRange(&a).value("deviceShare").toBool());
        a.insert("user", 0x02);
        QVERIFY(!userCfgRange(&a).value("deviceShare").toBool());
        a.insert(kDeviceTypeKey, 2);
        QVERIFY(userCfgRange(&a).value("deviceShare").toBool());
        a.insert("user", 0x10);
        QVERIFY(!userCfgRange(&a).value("deviceShare").toBool());

        const QVariantMap after = parseUserCfg(x);
        QVERIFY(readBackMatches("userCfg", {{"user", QVariantList{QVariantMap{{"userName", "guest1"}, {"userLevel", "normal"}, {"action", "add"}}}}}, after));
        QVERIFY(!readBackMatches("userCfg", {{"user", QVariantList{QVariantMap{{"userName", "guest1"}, {"userLevel", "admin"}, {"action", "add"}}}}}, after));
        QVERIFY(!readBackMatches("userCfg", {{"user", QVariantList{QVariantMap{{"userName", "guest1"}, {"action", "delete"}}}}}, after));
        QVERIFY(readBackMatches("userCfg", {{"user", QVariantList{QVariantMap{{"userName", "gone"}, {"action", "delete"}}}}}, after));
        QVERIFY(readBackMatches("userCfg", {{"user", QVariantList{QVariantMap{{"userName", "admin"}, {"action", "modify"}}}}}, after));

        const QByteArray on = "<body><OnlineUserList version=\"1.1\"><OnlineUser><userId>0</userId><sessionId>7</sessionId>"
                              "<userName>admin</userName><userLevel>1</userLevel><ipAddress>192.0.2.5</ipAddress>"
                              "<macAddress>00:00:00:00:00:00</macAddress><enableOutoffLine>0</enableOutoffLine>"
                              "<isOnline>1</isOnline></OnlineUser></OnlineUserList></body>";
        const QVariantMap o = parseOnlineUsers(on).value("onlineUser").toList().value(0).toMap();
        QCOMPARE(o.value("ipAddress").toString(), QString("192.0.2.5"));
        QCOMPARE(o.value("onlineState").toBool(), true);
        QCOMPARE(o.value("userLevel").toString(), QString("admin"));
        QCOMPARE(find("onlineUsers")->setCommand, 0u);
    }

    void localTimeSyncRules()
    {
        auto at = [](const char *zone, const QDateTime &utc) {
            return localTimeSync(utc, QTimeZone(zone), {}, QStringLiteral("MDY"), false);
        };
        const QDateTime winter(QDate(2026, 12, 6), QTime(22, 34, 58), QTimeZone::UTC);
        // US Central: the NVR's own rule (2nd Sunday March 2:00, 1st Sunday Nov 2:00).
        QVariantMap r = at("America/Chicago", winter);
        QVariantMap d = r.value("dst").toMap(), t = r.value("time").toMap();
        QVERIFY(r.value("supported").toBool());
        QCOMPARE(t.value("timeZone").toInt(), 21600);
        QCOMPARE(t.value("hour").toInt(), 16);
        QCOMPARE(t.value("timeFormat").toInt(), 1);
        QCOMPARE(d.value("enable").toBool(), true);
        QCOMPARE(d.value("offset").toInt(), 1);
        QCOMPARE(d.value("start").toMap(), (QVariantMap{{"month", 3}, {"index", 2}, {"weekday", 0},
                                                        {"hour", 2}, {"min", 0}, {"second", 0}}));
        QCOMPARE(d.value("end").toMap(), (QVariantMap{{"month", 11}, {"index", 1}, {"weekday", 0},
                                                      {"hour", 2}, {"min", 0}, {"second", 0}}));
        // Central Europe: last Sunday of March 2:00 and of October 3:00 (index 5).
        d = at("Europe/Berlin", winter).value("dst").toMap();
        QCOMPARE(d.value("start").toMap().value("index").toInt(), 5);
        QCOMPARE(d.value("start").toMap().value("hour").toInt(), 2);
        QCOMPARE(d.value("end").toMap().value("month").toInt(), 10);
        QCOMPARE(d.value("end").toMap().value("hour").toInt(), 3);
        QCOMPARE(at("Europe/Berlin", winter).value("time").toMap().value("timeZone").toInt(), -3600);
        // Southern hemisphere: start 1st Sunday October, end 1st Sunday April 3:00.
        r = at("Australia/Sydney", winter); // in DST now
        d = r.value("dst").toMap();
        QCOMPARE(d.value("start").toMap().value("month").toInt(), 10);
        QCOMPARE(d.value("end").toMap().value("month").toInt(), 4);
        QCOMPARE(d.value("end").toMap().value("hour").toInt(), 3);
        QCOMPARE(r.value("time").toMap().value("timeZone").toInt(), -36000); // standard, not +DST
        QCOMPARE(r.value("time").toMap().value("isDst").toInt(), 1);
        // No DST: the device's rule is kept, disabled.
        const QVariantMap deviceDst{{"enable", true}, {"offset", 1},
                                    {"start", QVariantMap{{"month", 3}, {"index", 2}}},
                                    {"end", QVariantMap{{"month", 11}, {"index", 1}}}};
        r = localTimeSync(winter, QTimeZone("Asia/Tokyo"), deviceDst, QStringLiteral("YMD"), true);
        d = r.value("dst").toMap();
        QCOMPARE(d.value("enable").toBool(), false);
        QCOMPARE(d.value("start").toMap().value("month").toInt(), 3);
        QCOMPARE(d.value("start").toMap().value("hour").toInt(), 0);
        QCOMPARE(r.value("time").toMap().value("timeFormat").toInt(), 0);
        QCOMPARE(r.value("time").toMap().value("timeZone").toInt(), -32400);
        // Lord Howe's 30-minute DST counts as one hour.
        d = at("Australia/Lord_Howe", winter).value("dst").toMap();
        QCOMPARE(d.value("enable").toBool(), true);
        QCOMPARE(d.value("offset").toInt(), 1);
        // Date order from the locale pattern.
        QCOMPARE(boardDateFormat("M/d/yy"), QString("MDY"));
        QCOMPARE(boardDateFormat("yyyy-MM-dd"), QString("YMD"));
        QCOMPARE(boardDateFormat("dd.MM.yy"), QString("DMY"));
    }

    void timeLapse()
    {
        const QVariantMap v = parseTimelapseCfg(
            "<body><timelapseCfg version=\"1.1\"><channelId>0</channelId><overwrite>1</overwrite>"
            "<maxFileNum>8640</maxFileNum><item><enable>1</enable><id>1765000000</id>"
            "<properties>v1_1765000000_Sunset</properties><taskType>mp4</taskType><buseThumbnail>0</buseThumbnail>"
            "<neverEnd>0</neverEnd><streamType>externStream</streamType><interval>10</interval><frameRate>15</frameRate>"
            "<startTime><year>2026</year><month>12</month><day>7</day><hour>18</hour><minute>0</minute><second>0</second></startTime>"
            "<endTime><year>2026</year><month>12</month><day>7</day><hour>19</hour><minute>0</minute><second>0</second></endTime>"
            "<duration><valid>1</valid><startTime><hour>0</hour><minute>0</minute><second>0</second></startTime>"
            "<endTime><hour>23</hour><minute>59</minute><second>59</second></endTime></duration>"
            "<duration><valid>0</valid></duration></item></timelapseCfg></body>");
        QCOMPARE(v.value("overwrite").toBool(), true);
        QCOMPARE(v.value("maxFileNum").toInt(), 8640);
        QCOMPARE(v.value("hasTask").toBool(), true);
        QCOMPARE(v.value("taskType").toString(), QString("mp4"));
        QCOMPARE(v.value("streamType").toString(), QString("externStream"));
        QCOMPARE(v.value("saveLocation").toInt(), -1); // the parser's default
        QVERIFY(v.value("saveLocationOptions").toStringList().isEmpty());
        QCOMPARE(v.value("startTime").toMap().value("hour").toInt(), 18);
        const QVariantList dur = v.value("duration").toList();
        QCOMPARE(dur.size(), 2);
        QCOMPARE(dur.at(0).toMap().value("endHour").toInt(), 23);
        QCOMPARE(dur.at(1).toMap().value("valid").toBool(), false);

        // four <duration>s; no saveLocation at -1; buseThumbnail only for
        // stream 0/4.
        const QByteArray b = buildTimelapseCfg(0, v);
        QVERIFY(b.contains("<timelapseCfg version=\"1.1\"><channelId>0</channelId><overwrite>1</overwrite><item>"
                           "<startTime><year>2026</year><month>12</month><day>7</day><hour>18</hour>"));
        QCOMPARE(b.count("<duration>"), 4);
        QVERIFY(b.contains("<duration><valid>0</valid></duration>"));
        QVERIFY(b.contains("</duration><enable>1</enable><neverEnd>0</neverEnd><frameRate>15</frameRate>"
                           "<interval>10</interval><buseThumbnail>0</buseThumbnail><streamType>externStream</streamType>"
                           "<taskType>mp4</taskType><id>1765000000</id><properties>v1_1765000000_Sunset</properties></item>"));
        QVERIFY(!b.contains("saveLocation"));
        QVariantMap sub = v;
        sub.insert("streamType", "subStream");
        sub.insert("saveLocation", 1);
        const QByteArray b2 = buildTimelapseCfg(0, sub);
        QVERIFY(!b2.contains("buseThumbnail"));
        QVERIFY(b2.contains("<interval>10</interval><saveLocation>1</saveLocation><streamType>subStream</streamType>"));
        // Without a task no <item> is sent (only the overwrite switch).
        QVariantMap none = v;
        none.insert("hasTask", false);
        QVERIFY(buildTimelapseCfg(0, none).contains("<overwrite>1</overwrite></timelapseCfg>"));

        // Gates and range.
        QHash<QString, int> ipc{{kDeviceTypeKey, 2}, {kChannelNumKey, 1}, {"cam.timelapse", 3}, {"timelapse", 3},
                                {"snap", 0}, {"host.noExternStream", 0}};
        QVERIFY(timelapseSupported(&ipc));
        QVariantMap r = timelapseRange(&ipc);
        QCOMPARE(r.value("pageVisible").toBool(), true);
        QCOMPARE(r.value("supportThumbnail").toBool(), true);
        QCOMPARE(r.value("mp4Streams").toStringList(), QStringList({"mainStream", "subStream", "externStream"}));
        QCOMPARE(r.value("jpegStreams").toStringList(), QStringList({"mainStream", "subStream", "externStream"}));
        ipc.insert("host.noExternStream", 1);
        ipc.insert("snap", 1);
        ipc.insert("timelapse", 1);
        r = timelapseRange(&ipc);
        QCOMPARE(r.value("supportThumbnail").toBool(), false);
        QCOMPARE(r.value("jpegStreams").toStringList(), QStringList({"subStream"}));
        // A binocular camera on its own: no Time Lapse page.
        QHash<QString, int> bino{{kDeviceTypeKey, 2}, {kChannelNumKey, 2}, {kBinoTypeKey, 0}, {"cam.timelapse", 1}};
        QCOMPARE(timelapseRange(&bino).value("pageVisible").toBool(), false);
        bino.insert(kBinoTypeKey, 1); // wide-telephoto
        QCOMPARE(timelapseRange(&bino).value("pageVisible").toBool(), true);
        // Other types by channel count (a doorbell, 10).
        QHash<QString, int> bell{{kDeviceTypeKey, 10}, {kChannelNumKey, 1}};
        QVERIFY(timelapseIsIpc(&bell));
        QHash<QString, int> nvr{{kDeviceTypeKey, 3}, {kExternStreamKey, 1}, {"timelapse", 1}};
        QVERIFY(!timelapseIsIpc(&nvr));
        QVERIFY(!timelapseSupported(&nvr));
        QCOMPARE(timelapseRange(&nvr).value("mp4Streams").toStringList().last(), QString("externStream"));
        QCOMPARE(timelapseRange(&nvr).value("overwriteVisible").toBool(), true);
        QHash<QString, int> hub{{kDeviceTypeKey, 13}, {"snap", 0x10 | 2}};
        QVERIFY(timelapseSupported(&hub));
        QCOMPARE(timelapseRange(&hub).value("jpegStreams").toStringList(), QStringList({"mainStream", "externStream"}));
        hub.insert("snap", 0);
        QCOMPARE(timelapseRange(&hub).value("jpegStreams").toStringList(), QStringList({"mainStream"}));

        // Task search and its reply.
        QVERIFY(buildTimelapseTaskSearch(2, "95270000ABCDEFGH")
                    .contains("<timelapseTasks version=\"1.1\"><channelId>2</channelId><uid>95270000ABCDEFGH</uid></timelapseTasks>"));
        QVERIFY(!buildTimelapseTaskSearch(0, QString()).contains("<uid>"));
        const QVariantMap t = parseTimelapseTasks(
            "<body><timelapseTasks version=\"1.1\"><channelId>0</channelId><uid>X</uid>"
            "<item><id>1</id><properties>v1_1_Crops</properties><taskType>jpeg</taskType><taskState>RUNNING</taskState></item>"
            "</timelapseTasks></body>");
        QCOMPARE(t.value("task").toList().size(), 1);
        QCOMPARE(t.value("task").toList().at(0).toMap().value("state").toString(), QString("RUNNING"));
        QCOMPARE(t.value("task").toList().at(0).toMap().value("property").toString(), QString("v1_1_Crops"));
        QVERIFY(find("timeLapse") && find("timeLapse")->fixedChannel == 0);
        QVERIFY(readBackMatches("timeLapse", {{"overwrite", true}}, v));
        QVERIFY(!readBackMatches("timeLapse", {{"enable", false}}, v));
    }

    void administration()
    {
        // Auto reboot: the RLN8-410's own wire-101 reply.
        const QVariantMap ar = parseAutoReboot(
            "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><AutoReboot version=\"1.1\"><enable>1</enable>"
            "<weekDay>Sunday</weekDay><hour>2</hour><minute>0</minute><second>0</second></AutoReboot></body>");
        QCOMPARE(ar.value("enable").toBool(), true);
        QCOMPARE(ar.value("weekDay").toInt(), 1);
        QCOMPARE(ar.value("hour").toInt(), 2);
        QCOMPARE(parseAutoReboot("<body><AutoReboot><enable>0</enable><weekDay>everyday</weekDay></AutoReboot></body>")
                     .value("weekDay").toInt(), 0);
        // Everyday for 0, else the day's name.
        QVERIFY(buildAutoReboot(0, ar).contains("<AutoReboot version=\"1.1\"><enable>1</enable><weekDay>Sunday</weekDay>"
                                               "<hour>2</hour><minute>0</minute><second>0</second></AutoReboot>"));
        QVariantMap every = ar;
        every.insert("weekDay", 0);
        QVERIFY(buildAutoReboot(0, every).contains("<weekDay>Everyday</weekDay>"));
        every.insert("weekDay", 7);
        QVERIFY(buildAutoReboot(0, every).contains("<weekDay>Saturday</weekDay>"));
        QVERIFY(find("autoReboot") && find("autoReboot")->getCommand == 101 && find("autoReboot")->setCommand == 100);
        QVERIFY(readBackMatches("autoReboot", {{"hour", 2}}, ar));
        QVERIFY(!readBackMatches("autoReboot", {{"hour", 3}}, ar));

        // Restore (99): every flag as <all>, then keepPassword.
        QVERIFY(buildRestore(true).contains("<body><Restore version=\"1.1\"><all>1</all><keepPassword>1</keepPassword></Restore></body>"));
        QVERIFY(buildRestore(false).contains("<keepPassword>0</keepPassword>"));

        // The Restore screen's range. An NVR (type 3) never gets the
        // recording line; host <wifi>, <user> bit 4 and <AuthorizationType>.
        QHash<QString, int> nvr{{kDeviceTypeKey, 3}, {"wifi", 1}, {"user", 0x10}, {kAuthTypeKey, 2},
                                {kDiskNumKey, 1}, {"recordCfg", 0x60}};
        QVariantMap r = maintenanceRange(&nvr);
        QCOMPARE(r.value("record").toBool(), false);
        QCOMPARE(r.value("wifi").toBool(), true);
        QCOMPARE(r.value("restoreKeepPassword").toBool(), true);
        QCOMPARE(r.value("proximityCheck").toBool(), true);
        QCOMPARE(r.value("homeHub").toBool(), false);
        // A camera with an SD card: <recordCfg> when listed, else !battery.
        QHash<QString, int> cam{{kDeviceTypeKey, 2}, {kSdCardKey, 1}, {"recordCfg", 0x20}};
        QCOMPARE(maintenanceRange(&cam).value("record").toBool(), true);
        cam.insert("recordCfg", 0x100);
        QCOMPARE(maintenanceRange(&cam).value("record").toBool(), false);
        cam.remove("recordCfg");
        QCOMPARE(maintenanceRange(&cam).value("record").toBool(), true);
        cam.insert("battery", 1);
        QCOMPARE(maintenanceRange(&cam).value("record").toBool(), false);
        // No SD card and no disk: none of the record getters.
        QHash<QString, int> bare{{kDeviceTypeKey, 2}};
        QCOMPARE(maintenanceRange(&bare).value("record").toBool(), false);
        QCOMPARE(maintenanceRange(&bare).value("restoreKeepPassword").toBool(), false);
        QCOMPARE(maintenanceRange(&bare).value("proximityCheck").toBool(), false);
        QHash<QString, int> hub{{kDeviceTypeKey, 13}};
        QCOMPARE(maintenanceRange(&hub).value("homeHub").toBool(), true);
        QVERIFY(find("maintenance") && find("maintenance")->getCommand == 0 && find("maintenance")->setCommand == 0);
        // Hub camera reboot: <reboot> when listed, else <battery> < 1, never
        // on a battery device.
        QHash<QString, int> hub2{{kDeviceTypeKey, 13}, {"ch0.reboot", 1}, {"ch1.reboot", 0},
                                 {"ch2.battery", 1}, {"ch3.ledCtrl", 2}};
        QCOMPARE(maintenanceRange(&hub2).value("rebootChannels").toList(), (QVariantList{0, 3}));
        hub2.insert("battery", 1);
        QCOMPARE(maintenanceRange(&hub2).value("rebootChannels").toList(), (QVariantList{0}));
    }

    void timeLapseGallery()
    {
        // partId as <id>, one <taskInfo> per task.
        {
            const QByteArray b = buildBackupTimelapse(
                2, {QVariantMap{{"uid", "U1"}, {"taskId", "7"}, {"type", "mp4"}},
                    QVariantMap{{"uid", ""}, {"taskId", "5"}, {"type", "jpeg"}}});
            QVERIFY(b.contains("<backupTlpsInfo version=\"1.1\"><id>2</id><TlpsTasks>"
                               "<taskInfo><uid>U1</uid><taskId>7</taskId><taskType>mp4</taskType></taskInfo>"
                               "<taskInfo><uid></uid><taskId>5</taskId><taskType>jpeg</taskType></taskInfo>"
                               "</TlpsTasks></backupTlpsInfo>"));
            QHash<QString, int> a{{"timelapse", 4}};
            QVERIFY(timelapseExportSupported(&a));
            a.insert("timelapse", 3);
            QVERIFY(!timelapseExportSupported(&a));
            QVERIFY(!timelapseExportSupported(nullptr));
        }
        // 322: the uid always, even empty.
        QVERIFY(buildTimelapseDateSearch(2, QString(), "77").contains(
            "<timelapseDateTbl version=\"1.1\"><channelId>2</channelId><uid></uid><id>77</id></timelapseDateTbl>"));
        // dateTable: 31 digits per month; Jan 1 and Feb 3 have files.
        QString table(372, QLatin1Char('0'));
        table[0] = QLatin1Char('1');
        table[31 + 2] = QLatin1Char('2');
        const QVariantMap d = parseTimelapseDates(
            QByteArray("<body><timelapseDateTbl><channelId>0</channelId><uid>u</uid><id>77</id><item><year>2026</year>"
                       "<dateTable>") + table.toLatin1() + "</dateTable></item></timelapseDateTbl></body>");
        QCOMPARE(d.value("dates").toStringList(), QStringList({"2026-01-01", "2026-02-03"}));

        // 323 jpeg open: no handle, the window; mp4 open: neither.
        const QDateTime s(QDate(2026, 12, 7), QTime(0, 0, 0)), e(QDate(2026, 12, 7), QTime(23, 59, 59));
        const QByteArray open = buildTimelapseFileSearch(0, "UID1", "77", false, -1, 0, s, e);
        QVERIFY(open.contains("<channelId>0</channelId><uid>UID1</uid><id>77</id><taskType>jpeg</taskType>"
                              "<fromWhere>0</fromWhere><startTime><year>2026</year><month>12</month><day>7</day>"
                              "<hour>0</hour><minute>0</minute><second>0</second></startTime><endTime>"));
        QVERIFY(open.contains("<hour>23</hour><minute>59</minute><second>59</second></endTime></timelapseFileSearch>"));
        QVERIFY(!open.contains("<handle>"));
        const QByteArray mp4 = buildTimelapseFileSearch(0, QString(), "77", true, -1, 0, {}, {});
        QVERIFY(mp4.contains("<id>77</id><taskType>mp4</taskType><fromWhere>0</fromWhere></timelapseFileSearch>"));
        QVERIFY(!mp4.contains("<uid>"));
        // 324 next / 325 close: the handle, no times.
        const QByteArray next = buildTimelapseFileSearch(0, "UID1", "77", false, 5, 16, {}, {});
        QVERIFY(next.contains("<fromWhere>16</fromWhere><handle>5</handle></timelapseFileSearch>"));
        QVERIFY(buildTimelapseFileSearch(0, "UID1", QString(), false, 5, 0, {}, {})
                    .contains("<id></id><taskType>jpeg</taskType><fromWhere>0</fromWhere><handle>5</handle>"));

        // Reply: jpeg pairs and an mp4 item.
        const QVariantMap jp = parseTimelapseFiles(
            "<body><timelapseFileSearch><channelId>0</channelId><id>77</id><handle>5</handle><fromWhere>0</fromWhere>"
            "<totalNum>2</totalNum><finished>0</finished><taskType>jpeg</taskType>"
            "<item><original><id>a1</id><fileName>a1.jpg</fileName><size>120000</size><resoWidth>2560</resoWidth>"
            "<resoHight>1440</resoHight><encrypted>1</encrypted></original><thumbnail><id>t1</id><fileName>t1.jpg</fileName>"
            "</thumbnail></item></timelapseFileSearch></body>");
        QCOMPARE(jp.value("handle").toInt(), 5);
        QCOMPARE(jp.value("totalNum").toInt(), 2);
        const QVariantMap item = jp.value("files").toList().first().toMap();
        QCOMPARE(item.value("original").toMap().value("file").toString(), QString("a1.jpg"));
        QCOMPARE(item.value("original").toMap().value("fileSize").toLongLong(), 120000);
        QCOMPARE(item.value("original").toMap().value("height").toInt(), 1440);
        QCOMPARE(item.value("original").toMap().value("encrypted").toBool(), true);
        QCOMPARE(item.value("thumbnail").toMap().value("id").toString(), QString("t1"));
        const QVariantMap mv = parseTimelapseFiles(
            "<body><timelapseFileSearch><taskType>mp4</taskType><finished>1</finished><item><id>v1</id>"
            "<fileName>v1.mp4</fileName><duration>42</duration><needMuxMp4>1</needMuxMp4><frameRate>25</frameRate>"
            "</item></timelapseFileSearch></body>");
        QCOMPARE(mv.value("finished").toBool(), true);
        const QVariantMap vo = mv.value("files").toList().first().toMap().value("original").toMap();
        QCOMPARE(vo.value("duration").toInt(), 42);
        QCOMPARE(vo.value("needMux").toBool(), true);
        QCOMPARE(vo.value("frameRate").toInt(), 25);

        QVERIFY(buildTimelapseCover("v1").contains("<timelapseCover version=\"1.1\"><id>v1</id></timelapseCover>"));
        QVERIFY(buildTimelapseDownload("v1", 4096, true)
                    .contains("<timelapseDownload><id>v1</id><position>4096</position><taskType>mp4</taskType>"));
        QVERIFY(buildTimelapseTaskDelete("UID1", "77")
                    .contains("<timelapseTaskDel version=\"1.1\"><uid>UID1</uid><id>77</id></timelapseTaskDel>"));
        QVERIFY(buildTimelapseTaskDelete(QString(), "77").contains("<timelapseTaskDel version=\"1.1\"><id>77</id>"));
        QStringList many;
        for (int i = 0; i < 45; ++i)
            many << QString::number(i);
        const QByteArray del = buildTimelapseFileDelete(false, many);
        QVERIFY(del.contains("<timelapseFileDel version=\"1.1\"><taskType>jpeg</taskType><item><id>0</id></item>"));
        QCOMPARE(del.count("<item>"), 40);
        // key = base64(SHA-256("abc")).
        QVERIFY(buildRecDecKey("abc", "f.mp4", 1).contains(
            "<RecDecKey version=\"1.1\"><key>ungWv48Bz+pBQUDeXa4iI7ADYaOWF3qctBD/YfIAFa0=</key>"
            "<fileName>f.mp4</fileName><type>1</type></RecDecKey>"));
        const QVariantMap pr = parseRecordPrompt(
            "<body><RecordPrompt><fileName>f.mp4</fileName><prompt>my hint</prompt></RecordPrompt></body>");
        QCOMPARE(pr.value("prompt").toString(), QString("my hint"));
        QCOMPARE(pr.value("fileName").toString(), QString("f.mp4"));
    }
    // Reply captured from the X16 on an RLN8-410 (NVR ch 6, cmd 549), no rules yet.
    void smartAiParsesEmptyDeviceReply()
    {
        const QByteArray xml = R"(<?xml version="1.0" encoding="UTF-8" ?>
<body>
<LegacyDetect version="1.1">
<channelId>6</channelId>
<maxNum>3</maxNum>
<op>none</op>
<pointMinNum>4</pointMinNum>
<pointMaxNUm>8</pointMaxNUm>
<separateCfg>
<legacy>1</legacy>
</separateCfg>
<supportTargetSize>1</supportTargetSize>
</LegacyDetect>
</body>)";
        const QVariantMap m = parseSmartAiLegacy(xml);
        QCOMPARE(m.value("maxNum").toInt(), 3);
        QCOMPARE(m.value("pointMinNum").toInt(), 4);
        QCOMPARE(m.value("pointMaxNum").toInt(), 8);
        QCOMPARE(m.value("separateCfg").toInt(), 1);
        QVERIFY(m.value("supportTargetSize").toBool());
        QVERIFY(m.value("items").toList().isEmpty());
        QVERIFY(parseSmartAiCrossline(xml).isEmpty()); // other root
    }

    void smartAiParsesRules()
    {
        const QByteArray xml = "<body><CrosslineDetect version=\"1.1\"><channelId>6</channelId><maxNum>3</maxNum>"
                               "<pointMinNum>2</pointMinNum><pointMaxNUm>8</pointMaxNUm>"
                               "<crosslineDetectItem><index>2</index><location>1</location><name>Gate</name>"
                               "<ptzPos><pan>5</pan><tilt>6</tilt><zoom>7</zoom></ptzPos>"
                               "<aiType>people,dog_cat</aiType><sesensitivity>60</sesensitivity>"
                               "<pointList><point><x>2.500000e-01</x><y>5.000000e-01</y></point>"
                               "<point><x>0.75</x><y>0.5</y></point></pointList>"
                               "<direction>antiClockwise</direction></crosslineDetectItem></CrosslineDetect></body>";
        const QVariantList items = parseSmartAiCrossline(xml).value("items").toList();
        QCOMPARE(items.size(), 1);
        const QVariantMap it = items.first().toMap();
        QCOMPARE(it.value("index").toInt(), 2);
        QCOMPARE(it.value("location").toInt(), 1);
        QCOMPARE(it.value("name").toString(), QString("Gate"));
        QCOMPARE(it.value("aiType").toStringList(), QStringList({"people", "dog_cat"}));
        QCOMPARE(it.value("sensitivity").toInt(), 60);
        QCOMPARE(it.value("direction").toString(), QString("antiClockwise"));
        QCOMPARE(it.value("ptzPos").toMap().value("zoom").toInt(), 7);
        QCOMPARE(it.value("points").toList().size(), 2);
        QCOMPARE(it.value("points").toList().first().toMap().value("x").toDouble(), 0.25);
    }

    // One rule, op, no location, floats as %e.
    void smartAiBuildsAppRequests()
    {
        const QVariantList line{QVariantMap{{"x", 0.25}, {"y", 0.5}}, QVariantMap{{"x", 0.75}, {"y", 0.5}}};
        QCOMPARE(buildSmartAiCrossline(6, {{"op", "add"},
                                           {"item", QVariantMap{{"index", 1}, {"location", 0}, {"name", "Fence 1"},
                                                                {"aiType", QStringList{"dog_cat", "people"}},
                                                                {"sensitivity", 50}, {"points", line},
                                                                {"direction", "both"}}}}),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><CrosslineDetect version=\"1.1\">"
                            "<channelId>6</channelId><op>add</op><crosslineDetectItem><index>1</index>"
                            "<name>Fence 1</name><aiType>people,dog_cat</aiType><sesensitivity>50</sesensitivity>"
                            "<pointList><point><x>2.500000e-01</x><y>5.000000e-01</y></point>"
                            "<point><x>7.500000e-01</x><y>5.000000e-01</y></point></pointList>"
                            "<direction>both</direction></crosslineDetectItem></CrosslineDetect></body>\n"));
        const QByteArray in = buildSmartAiIntrusion(
            6, {{"op", "modify"},
                {"item", QVariantMap{{"index", 2}, {"name", "Area 1"}, {"imageName", "a.jpg"},
                                     {"ptzPos", QVariantMap{{"pan", 1}, {"tilt", 2}, {"zoom", 3}}},
                                     {"aiType", QStringList{"vehicle"}}, {"sensitivity", 40}, {"stayTime", 3},
                                     {"points", line}}}});
        QVERIFY(in.contains("<IntrusionDetect version=\"1.1\"><channelId>6</channelId><op>modify</op>"
                            "<intrusionDetectItem><index>2</index><name>Area 1</name><imageName>a.jpg</imageName>"
                            "<ptzPos><pan>1</pan><tilt>2</tilt><zoom>3</zoom></ptzPos><aiType>vehicle</aiType>"
                            "<sesensitivity>40</sesensitivity><stayTime>3</stayTime><pointList>"));
        QVERIFY(!in.contains("<direction>"));
        const QByteArray lg = buildSmartAiLegacy(
            6, {{"op", "delete"}, {"item", QVariantMap{{"index", 3}, {"name", "Area 2"}, {"timeThresh", 3},
                                                       {"sensitivity", 50}, {"maxTargetWidth", 0.5},
                                                       {"points", line}}}});
        QVERIFY(lg.contains("<LegacyDetect version=\"1.1\"><channelId>6</channelId><op>delete</op>"
                            "<legacyDetectItem><index>3</index><name>Area 2</name><timeThresh>3</timeThresh>"
                            "<sesensitivity>50</sesensitivity><minTargetHeight>0.000000e+00</minTargetHeight>"
                            "<maxTargetHeight>0.000000e+00</maxTargetHeight><minTargetWidth>0.000000e+00"
                            "</minTargetWidth><maxTargetWidth>5.000000e-01</maxTargetWidth><pointList>"));
        QVERIFY(!lg.contains("aiType"));
        QVERIFY(buildSmartAiLoss(6, {{"op", "none"}}).isEmpty());
        QVERIFY(buildSmartAiLoitering(6, {{"op", "add"}, {"item", QVariantMap{{"name", "A"}}}})
                    .contains("<aiType>none</aiType>"));
    }

    void smartAiGateAndReadBack()
    {
        QHash<QString, int> a{{"smartAI", 62}};
        QVERIFY(smartAiCrosslineSupported(&a) && smartAiLossSupported(&a));
        a["smartAI"] = 0x4;
        QVERIFY(smartAiIntrusionSupported(&a) && !smartAiLoiteringSupported(&a));
        QVERIFY(!smartAiLegacySupported(nullptr));
        QCOMPARE(smartAiLoiteringRange(nullptr).value("stayTime").toMap().value("min").toInt(), 1);
        QCOMPARE(smartAiLossRange(nullptr).value("timeThresh").toMap().value("min").toInt(), 5);
        const QVariantMap after{{"items", QVariantList{QVariantMap{{"index", 1}, {"name", "Fence 1"}}}}};
        QVERIFY(readBackMatches("smartAiCrossline", {{"op", "add"}, {"item", QVariantMap{{"index", 1}, {"name", "Fence 1"}}}}, after));
        QVERIFY(!readBackMatches("smartAiCrossline", {{"op", "delete"}, {"item", QVariantMap{{"index", 1}}}}, after));
        QVERIFY(readBackMatches("smartAiCrossline", {{"op", "delete"}, {"item", QVariantMap{{"index", 2}}}}, after));
        QVERIFY(find("smartAiLoss") && find("smartAiLoss")->getCommand == 551);
    }
    void autoReplyAndAudioFilesMatchTheSdk()
    {
        const Feature *ar = find("autoReply");
        QVERIFY(ar && ar->getCommand == 427 && ar->setCommand == 428);
        const QByteArray body = ar->build(0, {{"enable", true}, {"timeout", 5}, {"audioId", 3}, {"extId", "x"}, {"fileName", "Hi"}});
        QVERIFY(body.contains("<AutoReply version=\"1.1\"><enable>1</enable><timeout>5</timeout><audioId>3</audioId><fileName>Hi</fileName></AutoReply>"));
        QVERIFY(ar->build(0, {{"audioId", -2}, {"extId", "77"}}).contains("<audioId>-2</audioId><extId>77</extId>"));
        const QVariantMap got = ar->parse("<body><AutoReply version=\"1.1\"><enable>1</enable><timeout>10</timeout><audioId>2</audioId><fileName>a</fileName></AutoReply></body>");
        QCOMPARE(got.value("timeouts").toList().size(), 5);
        QVERIFY(readBackMatches("autoReply", {{"enable", true}, {"audioId", 2}}, got));
        QVERIFY(!readBackMatches("autoReply", {{"timeout", 5}}, got));

        const Feature *fl = find("audioFileList");
        QVERIFY(fl && fl->setCommand == 368);
        const QVariantMap list = fl->parse("<body><audioFileInfoList version=\"1.1\"><audioFileInfo><id>4</id><fileName>Hello</fileName><custom>1</custom><audioLen>3</audioLen></audioFileInfo><maxFileNumber>10</maxFileNumber></audioFileInfoList></body>");
        QCOMPARE(list.value("maxFiles").toInt(), 10);
        QCOMPARE(list.value("files").toList().first().toMap().value("fileName").toString(), QString("Hello"));
        const QVariantMap rename{{"files", QVariantList{QVariantMap{{"id", 4}, {"fileName", "Bye"}}}}};
        QVERIFY(fl->build(1, rename).contains("<audioFileInfoList version=\"1.1\"><audioFileInfo><channelId>1</channelId><id>4</id><fileName>Bye</fileName></audioFileInfo></audioFileInfoList>"));
        QVERIFY(!readBackMatches("audioFileList", rename, list));
        QVERIFY(deleteAudioFileBody(0, 4).contains("<audioFileInfo version=\"1.1\"><channelId>0</channelId><id>4</id></audioFileInfo>"));
        QVERIFY(importAudioFileBody(0, 1234, "adpcm").contains("<channelId>0</channelId><fileSize>1234</fileSize><fileFormat>adpcm</fileFormat>"));
        QVERIFY(saveAudioFileBody(0, "reply", "Hi", "aac").contains("<type>reply</type><fileName>Hi</fileName><channelId>0</channelId><fileFormat>aac</fileFormat>"));
        QHash<QString, int> a{{"audioVersion", (1 << 7) | (1 << 12)}};
        const QVariantMap g = soundGatesRange(&a);
        QVERIFY(g.value("autoReply").toBool() && g.value("aac").toBool());
        QVERIFY(!g.value("powerOnAudio").toBool() && !g.value("exStream").toBool());
        QHash<QString, int> b{{"audioVersion", 1 << 16}, {"encCtrl", 0x8}, {"exStreamCfg", 1}};
        const QVariantMap h = soundGatesRange(&b);
        QVERIFY(h.value("powerOnAudio").toBool() && h.value("audioFrameSep").toBool() && h.value("exStream").toBool());
        QVERIFY(audioAlarmPlayBody(2, 6, 1, 10, 1).contains(
            "<channelId>2</channelId><playMode>6</playMode><playDuration>10</playDuration><playTimes>1</playTimes><onOff>1</onOff>"));
        const Feature *da = find("deviceAudioCfg");
        QVERIFY(da && da->getCommand == 504 && da->setCommand == 505 && da->hostScope);
        QVariantMap dv = parseDeviceAudioCfg(R"(<body><DeiveAudioCfg version="1.1"><alarmVolume>60</alarmVolume><cuesVolume>40</cuesVolume>
<musicIdList><musicId><channel>0</channel><id>2</id><alarmMusicId>3</alarmMusicId></musicId></musicIdList><alarmPauseTime>5</alarmPauseTime></DeiveAudioCfg></body>)");
        QCOMPARE(dv.value("cuesVolume").toInt(), 40);
        dv.insert("alarmVolume", 70);
        QCOMPARE(buildDeviceAudioCfg(-1, dv),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><DeiveAudioCfg version=\"1.1\"><alarmVolume>70</alarmVolume>"
                            "<cuesVolume>40</cuesVolume><musicIdList><musicId><channel>0</channel><id>2</id><alarmMusicId>3</alarmMusicId>"
                            "</musicId></musicIdList><alarmPauseTime>5</alarmPauseTime></DeiveAudioCfg></body>\n"));
        QVERIFY(readBackMatches("deviceAudioCfg", {{"alarmVolume", 70}, {"cuesVolume", 40.0}}, dv));
        // Home Hub ringtones: the channel's ids must read back.
        QVariantMap tone = dv;
        tone.insert("music", QVariantList{QVariantMap{{"channel", 0}, {"id", 2}, {"alarmMusicId", -1}}});
        QVERIFY(!readBackMatches("deviceAudioCfg", tone, dv));
        QVariantMap dv2 = dv;
        dv2.insert("music", tone.value("music"));
        QVERIFY(readBackMatches("deviceAudioCfg", tone, dv2));
        // range.supportAudioFileList = host <audioVersion> bit 6.
        QHash<QString, int> hub{{"audioVersion", 1 << 6}};
        QVERIFY(da->range && da->range(&hub).value("supportAudioFileList").toBool());
        QHash<QString, int> noLib{{"audioVersion", 1 << 7}};
        QVERIFY(!da->range(&noLib).value("supportAudioFileList").toBool());
        QVERIFY(!da->range(nullptr).value("supportAudioFileList").toBool());
        // The hub's own library: channel -1 leaves out <channelId> on import /
        // save, keeps it (-1) on delete and on every renamed item.
        const Feature *hl = find("hubAudioFileList");
        QVERIFY(hl && hl->getCommand == 347 && hl->setCommand == 368 && hl->hostScope);
        QVERIFY(hl->build(0, rename).contains("<audioFileInfo><channelId>-1</channelId><id>4</id><fileName>Bye</fileName></audioFileInfo>"));
        QVERIFY(!readBackMatches("hubAudioFileList", rename, list));
        QVERIFY(importAudioFileBody(-1, 99, QString()).contains("<audioFileInfo version=\"1.1\"><fileSize>99</fileSize></audioFileInfo>"));
        QVERIFY(!hl->build(0, {{"files", QVariantList{QVariantMap{{"id", 10}, {"fileName", "X"}, {"extId", "abc"}}}}}).contains("extId"));
        QVERIFY(saveAudioFileBody(-1, "reply", "Bell", "adpcm").contains("<type>reply</type><fileName>Bell</fileName><fileFormat>adpcm</fileFormat>"));
        QVERIFY(deleteAudioFileBody(-1, 11).contains("<channelId>-1</channelId><id>11</id>"));
        // A hub camera's name: config 2202's body on the camera's channel,
        // write-only.
        const Feature *hn = find("hubCamDeviceName");
        QVERIFY(hn && hn->getCommand == 0 && hn->setCommand == 105 && !hn->hostScope);
        QVERIFY(hn->build(2, {{"deviceName", "Porch"}}).contains(
            "<SystemGeneral version=\"1.1\"><year>0</year><deviceName>Porch</deviceName><deviceNameOnly>1</deviceNameOnly></SystemGeneral>"));
    }
    void adpcmEncodeMatchesTheSdkCoder()
    {
        using namespace rl::audiofile;
        // Whole 2048-byte PCM blocks only, 4 bits a sample, high nibble first.
        QCOMPARE(adpcmEncode(QByteArray(2047, 0)).size(), 0);
        QCOMPARE(adpcmEncode(QByteArray(2048 * 2 + 100, 0)), QByteArray(1024, 0));
        // DVI coder from valpred 0, index 0: 1000 -> delta 7 (step 7), then
        // index 8 (step 16): 1000-11=989 >= 16 -> delta 7: byte 0x77.
        QByteArray pcm(2048, 0);
        auto *s = reinterpret_cast<qint16 *>(pcm.data());
        s[0] = 1000;
        s[1] = 1000;
        QCOMPARE(quint8(adpcmEncode(pcm).at(0)), quint8(0x77));
        QCOMPARE(pcmDurationMs(QByteArray(32000, 0)), qint64(1000));
    }
    void aacEncodeRoundTrips()
    {
        using namespace rl::audiofile;
        QByteArray pcm(32000, 0); // 1 s of a 440 Hz tone
        auto *s = reinterpret_cast<qint16 *>(pcm.data());
        for (int i = 0; i < 16000; ++i)
            s[i] = qint16(8000 * std::sin(2 * M_PI * 440 * i / 16000.0));
        QByteArray aac;
        QString err;
        QVERIFY2(aacEncode(pcm, &aac, &err), qPrintable(err));
        QCOMPARE(quint8(aac.at(0)), quint8(0xFF)); // ADTS sync
        QCOMPARE(quint8(aac.at(1)) & 0xF0, 0xF0);
        QTemporaryDir dir;
        QFile f(dir.filePath("t.aac"));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(aac);
        f.close();
        QByteArray back;
        QVERIFY2(decodeToPcm(f.fileName(), &back, &err), qPrintable(err));
        QVERIFY(qAbs(pcmDurationMs(back) - 1000) < 200);
    }
    // Horizontal tracking range: the X16's real cmd 434 / 433 replies
    // (NVR ch 6, lens 1, 12-10), the 435 writer's order, the image bodies.
    void trackLimit()
    {
        using namespace rl::bcfeatures;
        const QByteArray unset = "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n"
                                 "<trackLimit version=\"1.1\">\n<channelId>6</channelId>\n"
                                 "<leftLimit>-1</leftLimit>\n<leftImageName>left_picture</leftImageName>\n"
                                 "<rightLimit>-1</rightLimit>\n<rightImageName>right_picture</rightImageName>\n"
                                 "</trackLimit>\n</body>\n";
        TrackLimit t = parseTrackLimit(unset);
        QVERIFY(t.ok);
        QCOMPARE(t.left, -1);
        QCOMPARE(t.right, -1);
        QCOMPARE(t.leftImage, QStringLiteral("left_picture"));
        QCOMPARE(t.rightImage, QStringLiteral("right_picture"));
        QVERIFY(!parseTrackLimit(QByteArray()).ok);

        t.left = 120;
        t.right = 2400;
        const QByteArray w = buildTrackLimit(6, t);
        QVERIFY(w.contains("<trackLimit version=\"1.1\"><channelId>6</channelId><leftLimit>120</leftLimit>"
                           "<rightLimit>2400</rightLimit><leftImageName>left_picture</leftImageName>"
                           "<rightImageName>right_picture</rightImageName></trackLimit>"));

        const QByteArray pos = "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n"
                               "<ptzCurPos version=\"1.1\">\n<pPos>727</pPos>\n<tPos>43</tPos>\n"
                               "</ptzCurPos>\n</body>\n";
        QCOMPARE(parsePtzPan(pos).value_or(-99), 727);
        QVERIFY(!parsePtzPan("<body><ptzCurPos><tPos>1</tPos></ptzCurPos></body>").has_value());

        QVERIFY(importImageBody(6, 4321, QStringLiteral("left_picture"))
                    .contains("<imageFileInfo version=\"1.1\"><channelId>6</channelId><fileSize>4321</fileSize>"
                              "<imageName>left_picture</imageName></imageFileInfo>"));
        QVERIFY(exportImageBody(6, QStringLiteral("right_picture"))
                    .contains("<imageFileInfo version=\"1.1\"><channelId>6</channelId>"
                              "<imageName>right_picture</imageName></imageFileInfo>"));
    }

    // YOLO-World (cmd 628/629).
    void yoloWorldParsePatchBuild()
    {
        const QByteArray xml =
            "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<YoloWorldCfgList version=\"1.1\">\n"
            "<YoloWorldCfg><type>person</type><detectCfg><sensitivity>50</sensitivity><stayTime>1</stayTime>"
            "<minTargetHeight>0.1</minTargetHeight><minTargetWidth>0.05</minTargetWidth>"
            "<maxTargetHeight>1</maxTargetHeight><maxTargetWidth>1</maxTargetWidth></detectCfg>"
            "<labelNum>2</labelNum><labelList><id>7</id><id>9</id></labelList></YoloWorldCfg>\n"
            "<YoloWorldCfg><type>non-motor vehicle</type><detectCfg><sensitivity>60</sensitivity>"
            "<stayTime>0</stayTime></detectCfg></YoloWorldCfg>\n"
            "<detectArea><width>120</width><height>68</height><area>AAAA</area></detectArea>\n"
            "<separateCfg><targetSize>1</targetSize></separateCfg><yoloVersion>v2</yoloVersion>"
            "<supportLabel>0</supportLabel>\n</YoloWorldCfgList>\n</body>\n";
        const QVariantMap m = parseYoloWorld(xml);
        const QVariantList items = m.value("items").toList();
        QCOMPARE(items.size(), 2);
        QCOMPARE(items[0].toMap().value("type").toString(), QStringLiteral("person"));
        QCOMPARE(items[0].toMap().value("stayTime").toInt(), 1);
        QCOMPARE(items[0].toMap().value("minTargetWidth").toDouble(), 0.05);
        QCOMPARE(items[0].toMap().value("labels").toStringList(), (QStringList{"7", "9"}));
        QCOMPARE(items[1].toMap().value("type").toString(), QStringLiteral("non-motor vehicle"));
        QCOMPARE(m.value("width").toInt(), 120);
        QVERIFY(m.value("targetSizeSeparate").toBool());
        QVERIFY(!m.value("supportLabel").toBool());
        QVERIFY(parseYoloWorld("<body><AiDetectCfg><type>people</type></AiDetectCfg></body>").isEmpty());

        QVariantMap v = m;
        v.insert("patch", QVariantList{QVariantMap{{"type", "non-motor vehicle"}, {"sensitivity", 75}},
                                       QVariantMap{{"type", "package"}, {"sensitivity", 10}}});
        const QByteArray w = buildYoloWorld(0, v);
        QVERIFY(w.contains("<YoloWorldCfgList version=\"1.1\"><YoloWorldCfg><type>person</type><detectCfg>"
                           "<sensitivity>50</sensitivity><stayTime>1</stayTime>"
                           "<minTargetHeight>1.000000e-01</minTargetHeight>"
                           "<minTargetWidth>5.000000e-02</minTargetWidth>"));
        QVERIFY(w.contains("<type>non-motor vehicle</type><detectCfg><sensitivity>75</sensitivity>"));
        QVERIFY(!w.contains("package"));
        QVERIFY(w.contains("<detectArea><height>68</height><width>120</width><area>AAAA</area></detectArea>"
                           "</YoloWorldCfgList>"));
        QVERIFY(!w.contains("labelList"));

        // X16 behind an RLN8-410 (ch 6, 2026-12-12): no detectArea, no
        // separateCfg; label categories after the five model types.
        const QByteArray x16 =
            "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<YoloWorldCfgList version=\"1.1\">\n"
            "<YoloWorldCfg>\n<type>motor vehicle</type>\n<detectCfg>\n<sensitivity>60</sensitivity>\n"
            "<stayTime>0</stayTime>\n<minTargetHeight>0</minTargetHeight>\n<minTargetWidth>0</minTargetWidth>\n"
            "<maxTargetHeight>1</maxTargetHeight>\n<maxTargetWidth>1</maxTargetWidth>\n</detectCfg>\n</YoloWorldCfg>\n"
            "<YoloWorldCfg>\n<type>personal wear</type>\n<detectCfg>\n<sensitivity>60</sensitivity>\n"
            "<stayTime>0</stayTime>\n</detectCfg>\n</YoloWorldCfg>\n</YoloWorldCfgList>\n</body>\n";
        const QVariantMap xm = parseYoloWorld(x16);
        QCOMPARE(xm.value("items").toList().size(), 2);
        QCOMPARE(xm.value("items").toList()[1].toMap().value("type").toString(), QStringLiteral("personal wear"));
        QVERIFY(!xm.value("targetSizeSeparate").toBool());
        QVERIFY(buildYoloWorld(6, xm).contains("<type>personal wear</type>"));

        const QHash<QString, int> yolo{{"aitype", 0x800001}}, classic{{"aitype", 0x1DFB7}};
        QVERIFY(yoloWorldSupported(&yolo));
        QVERIFY(!yoloWorldSupported(&classic));
    }

    void dataMigrate()
    {
        QVERIFY(switchDeviceFileBody(QStringLiteral("deviceInfo")).contains(
            "<body><deviceSwitchFile version=\"1.1\"><type>deviceInfo</type></deviceSwitchFile></body>"));
        QVERIFY(switchDeviceFileBody(QStringLiteral("deviceConfig"), 4096).contains(
            "<deviceSwitchFile version=\"1.1\"><type>deviceConfig</type><fileSize>4096</fileSize></deviceSwitchFile>"));
        QVERIFY(switchDeviceResultBody(true).contains(
            "<deviceSwitchStatus version=\"1.1\"><status>success</status></deviceSwitchStatus>"));
        QVERIFY(switchDeviceResultBody(false).contains("<status>fail</status>"));
        QCOMPARE(parseSwitchDeviceFileSize("<body><deviceSwitchFile><fileSize>777</fileSize></deviceSwitchFile></body>"), 777);
        QCOMPARE(parseSwitchDeviceFileSize("<body/>"), -1);
        const QVariantMap st = parseSwitchDeviceStatus(
            "<body><deviceSwitchStatus version=\"1.1\"><statusList><item><channelId>0</channelId><uid>95270001</uid>"
            "<name>Door</name><status>online</status></item><item><channelId>1</channelId><uid></uid><name></name>"
            "<status>offline</status></item></statusList><status>running</status></deviceSwitchStatus></body>");
        QCOMPARE(st.value("status").toString(), QStringLiteral("running"));
        const QVariantList items = st.value("statusList").toList();
        QCOMPARE(items.size(), 2);
        QCOMPARE(items.at(0).toMap().value("uid").toString(), QStringLiteral("95270001"));
        QCOMPARE(items.at(1).toMap().value("status").toString(), QStringLiteral("offline"));
        QVERIFY(!parseSwitchDeviceStatus("<body><statusList/></body>").contains("status"));
        QCOMPARE(switchDeviceErrorCode(443), 122);
        QCOMPARE(switchDeviceErrorCode(445), 124);
        QCOMPARE(switchDeviceErrorCode(400), 0);
        const QHash<QString, int> hub{{kDeviceTypeKey, 13}, {"systemAbility", 1}};
        QCOMPARE(maintenanceRange(&hub).value("hubDeviceSwitch").toBool(), true);
        const QHash<QString, int> old{{kDeviceTypeKey, 13}, {"systemAbility", 2}};
        QCOMPARE(maintenanceRange(&old).value("hubDeviceSwitch").toBool(), false);
    }

    void deviceInfoDiagnostics()
    {
        // cmd 848 / 849.
        const QVariantMap c = parseLogFileCfg(
            "<body><logFileCfg version=\"1.1\"><enable>1</enable><fileTypeRange>30</fileTypeRange>"
            "<moduleExceptionList><moduleException>storageMediaAbnormal</moduleException></moduleExceptionList>"
            "</logFileCfg></body>");
        QVERIFY(c.value("enable").toBool());
        QCOMPARE(c.value("fileTypeRange").toStringList(),
                 QStringList({"runtime", "opr", "stat", "system"}));
        QCOMPARE(c.value("moduleExceptionList").toStringList(), QStringList({"storageMediaAbnormal"}));
        QVERIFY(parseLogFileCfg("<body><Other/></body>").isEmpty());
        QVERIFY(buildLogFileCfg(-1, {{"enable", true}}).contains("<logFileCfg version=\"1.1\"><enable>1</enable></logFileCfg>"));
        const QHash<QString, int> on{{"logFileVersion", 3}}, off{{"logFileVersion", 1}};
        QVERIFY(logFileCfgSupported(&on));
        QVERIFY(!logFileCfgSupported(&off));
        QVERIFY(logFileCfgRange(&off).value("exportLogFile").toBool());
        QCOMPARE(logFileTypeBits({"runtime", "system"}), 18);

        // cmd 633: request, reply; the 8-day ranges split by month.
        QVERIFY(logFileListBody(2026, 12, 9, 16, 30).contains(
            "<logFileList version=\"1.1\"><year>2026</year><month>12</month><startDay>9</startDay>"
            "<endDay>16</endDay><type>30</type></logFileList>"));
        const QVariantList files = parseLogFileList(
            "<body><logFileList version=\"1.1\"><logFile><fileName>/mnt/log/runtime.20261216-1.log</fileName>"
            "<fileSize>2048</fileSize><fileType>2</fileType></logFile></logFileList></body>");
        QCOMPARE(files.size(), 1);
        QCOMPARE(files.at(0).toMap().value("filePath").toString(), QStringLiteral("/mnt/log/runtime.20261216-1.log"));
        QCOMPARE(files.at(0).toMap().value("fileType").toString(), QStringLiteral("runtime"));
        const auto ranges = logSearchRanges(QDate(2026, 12, 3));
        QCOMPARE(ranges.size(), 2);
        QCOMPARE(ranges.at(0).value("startDay").toInt(), 1);
        QCOMPARE(ranges.at(0).value("endDay").toInt(), 3);
        QCOMPARE(ranges.at(1).value("month").toInt(), 11);
        QCOMPARE(ranges.at(1).value("startDay").toInt(), 26);
        QCOMPARE(ranges.at(1).value("endDay").toInt(), 30);
        // cmd 634.
        QVERIFY(logFileExportBody("/mnt/log/a.log").contains(
            "<logFileList version=\"1.1\"><logFile><fileName>/mnt/log/a.log</fileName></logFile></logFileList>"));

        // Network Information rows.
        QCOMPARE(parseWifiSignal("<body><WifiSignal><signal>-75</signal></WifiSignal></body>").value("level").toInt(), 2);
        QVERIFY(parseWifiSignal("<body><WifiSignal><signal>100</signal></WifiSignal></body>").value("isWiredConnect").toBool());
        QCOMPARE(parseWifiInfo("<body><Wifi version=\"1.1\"><mode>station</mode><ssid>home</ssid></Wifi></body>")
                     .value("ssid").toString(), QStringLiteral("home"));
        const QHash<QString, int> sim{{"mobComVersion", 2}};
        QVERIFY(simInfoSupported(&sim));
        QCOMPARE(parseSimInfo("<body><SimModuleInfo><iccid>8901</iccid><imei>3567</imei></SimModuleInfo></body>")
                     .value("IMEI").toString(), QStringLiteral("3567"));
        QCOMPARE(parseFirmwareInfo("<body><VersionInfo><cc3200Version>2.1</cc3200Version></VersionInfo></body>")
                     .value("cc3200Ver").toString(), QStringLiteral("2.1"));
    }

    void firmwareUpgrade()
    {
        // Step 0 of wire 67: basename, size, updateParameter, u64 channelBits.
        const QByteArray b = upgradeFileInfoBody(QStringLiteral("/tmp/x/IPC_51516M5M.pak"), 123456, false,
                                                 quint64(1) << 33);
        QVERIFY(b.contains("<ConfigFileInfo version=\"1.1\"><fileName>IPC_51516M5M.pak</fileName>"
                           "<fileSize>123456</fileSize><updateParameter>0</updateParameter>"
                           "<channelBits>8589934592</channelBits></ConfigFileInfo>"));

        const QByteArray ver =
            "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<VersionInfo version=\"1.1\">\n"
            "<name>NVR</name>\n<type>RLN8-410</type>\n<firmwareVersion>v3.5.1.368_24120601</firmwareVersion>\n"
            "<itemNo>N7MB01</itemNo>\n<aiVersion></aiVersion>\n</VersionInfo>\n</body>\n";
        const QVariantMap v = parseFirmwareInfo(ver);
        QCOMPARE(v.value("firmwareVer").toString(), QStringLiteral("v3.5.1.368_24120601"));
        QCOMPARE(v.value("model").toString(), QStringLiteral("RLN8-410"));
        QCOMPARE(v.value("itemNum").toString(), QStringLiteral("N7MB01"));
        QVERIFY(parseFirmwareInfo("<body><Other/></body>").isEmpty());

        const QHash<QString, int> nvr{{kDeviceTypeKey, 3}, {"autoUpdate", 1}, {"upgrade", 2}, {"aiUpdateAbility", 1}};
        const QVariantMap r = firmwareRange(&nvr);
        QVERIFY(r.value("autoUpdate").toBool());
        QVERIFY(!r.value("noAck").toBool());
        QVERIFY(r.value("speedControl").toBool());
        QVERIFY(r.value("aiUpdate").toBool());
        const QHash<QString, int> ipc{{kDeviceTypeKey, 2}, {"aiUpdateAbility", 1}, {"ch0.aiUpdateAbility", 0}};
        QVERIFY(!firmwareRange(&ipc).value("aiUpdate").toBool());
        QVERIFY(!firmwareRange(&ipc).value("autoUpdate").toBool());

        QVERIFY(autoUpdateSupported(&nvr));
        QVERIFY(!autoUpdateSupported(&ipc));
        const QVariantMap au = parseAutoUpdate("<body><AutoUpdate version=\"1.1\"><enable>1</enable></AutoUpdate></body>");
        QVERIFY(au.value("enable").toBool());
        QVERIFY(buildAutoUpdate(-1, {{"enable", false}}).contains("<AutoUpdate version=\"1.1\"><enable>0</enable></AutoUpdate>"));
        QVERIFY(find("autoUpdate") && find("autoUpdate")->hostScope);
        QVERIFY(find("firmware") && find("firmware")->getCommand == 80);

        QCOMPARE(upgradeErrorCode(401), 2001);
        QCOMPARE(upgradeErrorCode(408), 2005);
        QCOMPARE(upgradeErrorCode(410), 2007);
        QCOMPARE(upgradeErrorCode(400), 19);

        const QUrl u = latestRomUrl(QStringLiteral("95270000abcdef"), QStringLiteral("v3.0.0.1"),
                                    QStringLiteral("passive_upgrade"), QStringLiteral("en"));
        QCOMPARE(u.host(), QStringLiteral("apis.reolink.com"));
        QCOMPARE(u.path(), QStringLiteral("/v1.0/devices/roms/latests/"));
        QVERIFY(u.query().contains(QStringLiteral("uid=95270000ABCDEF")));
        QVERIFY(u.query().contains(QStringLiteral("mode=full")));
        QVERIFY(u.query().contains(QStringLiteral("qs=1")));

        const QVariantMap fw = parseLatestRom(
            "{\"needupdate\":1,\"version\":\"v3.1.0.2\",\"changelog\":\"<p>fixes</p>\",\"files\":["
            "{\"type\":\"partial\",\"url\":\"https://x/p.pak\"},{\"type\":\"full\",\"url\":"
            "\"https://x/f.pak\",\"name\":\"f.pak\",\"size\":42,\"crc\":7}]}");
        QCOMPARE(fw.value("url").toString(), QStringLiteral("https://x/f.pak"));
        QCOMPARE(fw.value("ver").toString(), QStringLiteral("v3.1.0.2"));
        QCOMPARE(fw.value("size").toLongLong(), 42LL);
        QCOMPARE(fw.value("changelog").toString(), QStringLiteral("<p>fixes</p>"));
        QVERIFY(parseLatestRom("{\"needupdate\":0,\"version\":\"\",\"files\":[]}").isEmpty());
    }

    void ioAlarms()
    {
        const QVariantMap in = parseIoInCfg(
            "<body><IOInCfg version=\"1.1\"><item><enable>1</enable><IOInName>Door</IOInName></item>"
            "<item><enable>0</enable><IOInName>Gate</IOInName></item></IOInCfg></body>");
        const QVariantList items = in.value("items").toList();
        QCOMPARE(items.size(), 2);
        QVERIFY(items.at(0).toMap().value("status").toBool());
        QCOMPARE(items.at(1).toMap().value("name").toString(), QStringLiteral("Gate"));
        QVERIFY(parseIoInCfg("<body><IOOutCfg/></body>").isEmpty());

        const QVariantMap out = parseIoOutCfg(
            "<body><IOOutCfg version=\"1.1\"><item><state>0</state><IOOutName>Siren</IOOutName></item></IOOutCfg></body>");
        QVERIFY(!out.value("items").toList().at(0).toMap().value("status").toBool());

        const QByteArray b = buildIoOutCfg(-1, {{"items", QVariantList{QVariantMap{{"status", true}, {"name", QString(40, 'x')}}}}});
        QVERIFY(b.contains("<body><IOOutCfg version=\"1.1\"><item><state>1</state><IOOutName>" + QByteArray(31, 'x')
                           + "</IOOutName></item></IOOutCfg></body>"));
        QVERIFY(buildIoInCfg(-1, in).contains("<item><enable>1</enable><IOInName>Door</IOInName></item>"
                                              "<item><enable>0</enable><IOInName>Gate</IOInName></item>"));
        QVERIFY(ioReadBackMatches(in, in));
        QVERIFY(!ioReadBackMatches(in, out));

        const QHash<QString, int> host{{kDeviceTypeKey, 3}, {"IOInputNum", 4}, {"IOOutputNum", 0}};
        QVERIFY(ioInSupported(&host));
        QVERIFY(!ioOutSupported(&host));
        QCOMPARE(ioRange(&host).value("inputs").toInt(), 4);
        QVERIFY(ioRange(&host).value("nvr").toBool());
        QVERIFY(find("ioIn") && find("ioIn")->hostScope && find("ioIn")->getCommand == 401);
        QVERIFY(find("ioOut") && find("ioOut")->setCommand == 404);
    }
    void snmp()
    {
        const QVariantMap v = parseSnmpCfg(
            "<body><snmpCfg version=\"1.1\"><port>161</port><v1Andv2c><v1Enable>0</v1Enable><v2cEnable>1</v2cEnable>"
            "<readCommunity>public</readCommunity><writeCommunity>private</writeCommunity>"
            "<trap><ipAddr>192.168.1.5</ipAddr><port>162</port><community>public</community></trap></v1Andv2c>"
            "<v3><enable>1</enable><read><userName>ro</userName><securityLevel>authAndPrivate</securityLevel>"
            "<authAlgo>sha256</authAlgo><privAlgo>AES</privAlgo><authPasswd>a</authPasswd><privPasswd>p</privPasswd></read>"
            "<write><userName>rw</userName><securityLevel>none</securityLevel><authAlgo>md5</authAlgo>"
            "<privAlgo>DES</privAlgo><authPasswd></authPasswd><privPasswd></privPasswd></write></v3></snmpCfg></body>");
        QCOMPARE(v.value("port").toInt(), 161);
        QVERIFY(!v.value("v1Enable").toBool() && v.value("v2cEnable").toBool() && v.value("v3Enable").toBool());
        QCOMPARE(v.value("trap").toMap().value("ipAddr").toString(), QStringLiteral("192.168.1.5"));
        QCOMPARE(v.value("read").toMap().value("privAlgo").toString(), QStringLiteral("AES"));
        QCOMPARE(v.value("write").toMap().value("securityLevel").toString(), QStringLiteral("none"));
        QVERIFY(parseSnmpCfg("<body><IOInCfg/></body>").isEmpty());

        const QByteArray b = buildSnmpCfg(-1, v);
        QVERIFY(b.contains("<body><snmpCfg version=\"1.1\"><port>161</port><v1Andv2c><v1Enable>0</v1Enable>"
                           "<v2cEnable>1</v2cEnable><readCommunity>public</readCommunity>"
                           "<writeCommunity>private</writeCommunity><trap><ipAddr>192.168.1.5</ipAddr>"
                           "<port>162</port><community>public</community></trap></v1Andv2c><v3><enable>1</enable>"
                           "<read><userName>ro</userName><securityLevel>authAndPrivate</securityLevel>"
                           "<authAlgo>sha256</authAlgo><privAlgo>AES</privAlgo><authPasswd>a</authPasswd>"
                           "<privPasswd>p</privPasswd></read>"));
        QVariantMap auth = v;
        QVariantMap rd = v.value("read").toMap();
        rd["securityLevel"] = "auth";
        auth["read"] = rd;
        QVERIFY(buildSnmpCfg(-1, auth).contains("<securityLevel>auth</securityLevel><authAlgo>sha256</authAlgo>"
                                                "<privAlgo>DES</privAlgo><authPasswd>a</authPasswd><privPasswd></privPasswd>"));
        QVERIFY(snmpReadBackMatches(v, v));
        QVariantMap masked = v;
        rd = v.value("read").toMap();
        rd["authPasswd"] = "******";
        masked["read"] = rd;
        QVERIFY(snmpReadBackMatches(v, masked));
        QVERIFY(!snmpReadBackMatches(auth, v));

        const QHash<QString, int> host{{"SNMPVersion", 2}};
        QVERIFY(snmpSupported(&host));
        const QHash<QString, int> none{{"SNMPVersion", 0}};
        QVERIFY(!snmpSupported(&none));
        QVERIFY(!snmpRange(&host).value("v1v2c").toBool() && snmpRange(&host).value("v3").toBool());
        QCOMPARE(snmpRange(&host).value("authAlgo").toStringList().size(), 6);
        QVERIFY(find("snmp") && find("snmp")->hostScope && find("snmp")->getCommand == 680 && find("snmp")->setCommand == 681);
    }
    // Hub camera Wi-Fi: replies shaped (no hub here).
    void repeaterExpandWifi()
    {
        // At most two <outWifi>; mode / type tables.
        const QVariantMap v = parseExpandWifi(
            "<body><expandWifi version=\"1.1\"><mode>1</mode><meshName></meshName><openDFS>1</openDFS>"
            "<inWifi><ssid>Home</ssid><key>secret12</key><type>1</type></inWifi>"
            "<outWifi><ssid>Ext</ssid><key>k1</key><countryCode>DE</countryCode><type>0</type><channel>6</channel>"
            "<encryptType>WPA2PSK</encryptType></outWifi>"
            "<outWifi><ssid>Ext-5G</ssid><key>k2</key><countryCode>DE</countryCode><type>1</type><channel>36</channel>"
            "<encryptType>MIXED</encryptType></outWifi>"
            "<outWifi><ssid>third</ssid></outWifi></expandWifi></body>");
        QCOMPARE(v.value("mode").toString(), QStringLiteral("repeater"));
        QCOMPARE(v.value("dfs").toInt(), 1);
        const QVariantMap in = v.value("wifiIn").toMap();
        QCOMPARE(in.value("ssid").toString(), QStringLiteral("Home"));
        QCOMPARE(in.value("freq").toString(), QStringLiteral("5g"));
        const QVariantList out = v.value("wifiOut").toList();
        QCOMPARE(out.size(), 2);
        QCOMPARE(out.at(1).toMap().value("freq").toString(), QStringLiteral("5g"));
        QCOMPARE(out.at(1).toMap().value("channel").toInt(), 36);
        QVERIFY(parseExpandWifi("<body><WifiSDB><Wifi/></WifiSDB></body>").isEmpty());

        QVariantMap w = v;
        w.insert("mode", "router");
        const QByteArray x = buildExpandWifi(0, w);
        QVERIFY(x.contains("<expandWifi version=\"1.1\"><mode>0</mode><meshName></meshName><openDFS>1</openDFS>"
                           "<inWifi><ssid>Home</ssid><key>secret12</key><type>1</type></inWifi>"
                           "<outWifi><ssid>Ext</ssid><key>k1</key><countryCode>DE</countryCode><type>0</type>"
                           "<channel>6</channel><encryptType>WPA2PSK</encryptType></outWifi>"
                           "<outWifi><ssid>Ext-5G</ssid><key>k2</key><countryCode>DE</countryCode><type>1</type>"
                           "<channel>36</channel><encryptType>MIXED</encryptType></outWifi></expandWifi>"));
        // An unknown encryption name writes OPEN, as the writer's fallback.
        QVariantList o2 = out;
        QVariantMap e = o2[0].toMap();
        e.insert("encryptType", "bogus");
        o2[0] = e;
        w.insert("wifiOut", o2);
        QVERIFY(buildExpandWifi(0, w).contains("<encryptType>OPEN</encryptType>"));

        QHash<QString, int> a{{kDeviceTypeKey, 14}};
        QVERIFY(repeaterSupported(&a));
        a.insert(kDeviceTypeKey, 13);
        QVERIFY(!repeaterSupported(&a));
        QVERIFY(find("expandWifi") && find("expandWifi")->getCommand == 537);
        QVERIFY(find("expandWifiSet") && find("expandWifiSet")->setCommand == 538);
        QVERIFY(find("rptWifiTestRet") && find("rptWifiTestRet")->getCommand == 553);
        QCOMPARE(parseExpandWifi("<body><expandWifi><inWifi><ssid>a</ssid></inWifi></expandWifi></body>")
                     .value("mode").toString(), QStringLiteral("router"));
        const QVariantMap st = parseRptStations(
            "<body><RptStationList><wifi2DOT4G><station><mac>aa:bb</mac><rssi>-50</rssi></station>"
            "<station><mac>cc:dd</mac></station></wifi2DOT4G><wifi5G></wifi5G></RptStationList></body>");
        QCOMPARE(st.value("stationList24G").toList().size(), 2);
        QCOMPARE(st.value("stationList5G").toList().size(), 0);
    }

    void hubIpcWifi()
    {
        const QVariantMap v = parseHubIpcWifi(
            "<body><Wifi version=\"1.1\"><mode>station</mode><authMode>wpa2psk</authMode><encryptType>aes</encryptType>"
            "<ssid>Home</ssid><key>secret12</key><channel>6</channel><type>2</type><freqPolicy>3</freqPolicy>"
            "<protocol>2</protocol><closeWifi>0</closeWifi><closeDFS>1</closeDFS><ability>3</ability>"
            "<countryCode>US</countryCode>"
            "<udidList><udid><name>weak</name><signal>-85</signal><encrypt>0</encrypt><type>1</type></udid>"
            "<udid><name>strong</name><signal>-40</signal><encrypt>1</encrypt><type>2</type><protocol>3</protocol></udid>"
            "</udidList></Wifi></body>");
        const QVariantMap info = v.value("wifiInfo").toMap();
        QCOMPARE(info.value("ssid").toString(), QStringLiteral("Home"));
        QCOMPARE(info.value("wifiFreq").toString(), QStringLiteral("5g"));
        QCOMPARE(info.value("freqPolicy").toString(), QStringLiteral("5gOnly")); // no supportFreqPolicy list
        QCOMPARE(info.value("protocol").toString(), QStringLiteral("WIFI5"));
        QVERIFY(info.value("disableDFS").toBool());
        QCOMPARE(info.value("ability").toStringList(), (QStringList{"2.4G", "5G"}));
        const QVariantList list = v.value("wifiList").toList();
        QCOMPARE(list.size(), 2);
        QCOMPARE(list.at(0).toMap().value("ssid").toString(), QStringLiteral("strong")); // strongest first
        QCOMPARE(list.at(0).toMap().value("level").toInt(), 4);
        QCOMPARE(list.at(1).toMap().value("encrypt").toString(), QStringLiteral("unEncrypted"));
        QCOMPARE(list.at(1).toMap().value("level").toInt(), 1);
        // With a policy list, 3 reads 5gPreferred; a channel below 1 fails.
        QCOMPARE(parseHubIpcWifi("<body><Wifi><channel>1</channel><freqPolicy>3</freqPolicy><supportFreqPolicy>"
                                 "<policy>1</policy><policy>3</policy></supportFreqPolicy></Wifi></body>")
                     .value("wifiInfo").toMap().value("freqPolicy").toString(),
                 QStringLiteral("5gPreferred"));
        QVERIFY(parseHubIpcWifi("<body><Wifi><channel>0</channel></Wifi></body>").isEmpty());
        QVERIFY(parseHubIpcWifi("<body><WifiSDB/></body>").isEmpty());

        QVariantMap w{{"wifiInfo", QVariantMap{{"mode", "station"}, {"ssid", "New"}, {"password", "pw123456"},
                                               {"countryCode", "DE"}, {"channel", 6}, {"freqPolicy", "2.4gPreferred"},
                                               {"disableDFS", true}, {"disableWifi", 0}}}};
        const QByteArray set = buildHubIpcWifiSet(0, w);
        QVERIFY(set.contains("<Wifi version=\"1.1\"><mode>station</mode><authMode>open</authMode>"
                             "<encryptType>none</encryptType><ssid>New</ssid><key>pw123456</key><channel>6</channel>"
                             "<countryCode>DE</countryCode><freqPolicy>4</freqPolicy><protocol>0</protocol>"
                             "<closeDFS>1</closeDFS><closeWifi>0</closeWifi></Wifi>"));
        const QByteArray test = buildHubIpcWifiTest(0, w);
        QVERIFY(test.contains("<channel>0</channel><countryCode>DE</countryCode></Wifi>"));
        QVERIFY(!test.contains("freqPolicy"));
        QVERIFY(hubIpcWifiQuery(0, {}).contains("<scanAp>1</scanAp>"));
        QVERIFY(hubIpcWifiQuery(0, {{"scanAp", false}}).contains("<scanAp>0</scanAp>"));

        const QVariantMap sdb = parseHubIpcWifiSdb(
            "<body><WifiSDB version=\"1.1\"><Wifi><ssid>Home</ssid><key>k</key><channel>3</channel><type>1</type>"
            "<isNVRSsid>1</isNVRSsid><isCurWifi>1</isCurWifi><assocTendency>2</assocTendency></Wifi></WifiSDB></body>");
        const QVariantMap item = sdb.value("wifiInfo").toList().value(0).toMap();
        QCOMPARE(item.value("freq").toString(), QStringLiteral("2.4g"));
        QCOMPARE(item.value("assocTendency").toInt(), 2);
        QVERIFY(item.value("isCurWifi").toBool());
        QVERIFY(parseHubIpcWifiSdb("<body><WifiSDB><Wifi><channel>14</channel></Wifi></WifiSDB></body>").isEmpty());
        QVERIFY(buildHubIpcWifiSdbSet(0, sdb).contains("<Wifi><ssid>Home</ssid><key>k</key><channel>3</channel>"
                                                       "<type>1</type><assocTendency>2</assocTendency>"
                                                       "<isNVRSsid>1</isNVRSsid><isCurWifi>1</isCurWifi></Wifi>"));

        QHash<QString, int> a{{kDeviceTypeKey, 13}, {"wifi", 1}, {"host.wifi", 1}, {"wifiVersion", 0x14},
                              {"networkVersion", 0xe}, {"wifiTest", 1}, {"host.wifiVersion", 1 << 10}};
        QVERIFY(hubIpcWifiSupported(&a));
        const QVariantMap r = hubIpcWifiRange(&a);
        QVERIFY(r.value("supportWifiSdbCfg").toBool() && r.value("supportFreqPolicy").toBool());
        QVERIFY(r.value("supportWifi5G").toBool() && !r.value("supportWire").toBool());
        QVERIFY(r.value("supportWifiTestAtWireless").toBool() && r.value("supportWifiTest").toBool());
        a.insert(kDeviceTypeKey, 3);
        QVERIFY(!hubIpcWifiSupported(&a));
        QVERIFY(find("hubIpcWifiSet") && !find("hubIpcWifiSet")->hostScope && find("hubIpcWifiSet")->setCommand == 117);
    }
    // No device here answers 481.
    void apCfg()
    {
        const QVariantMap v = parseApCfg(
            "<body><kitApCfg version=\"1.1\">"
            "<apCfg><freq>2.4G</freq><hideSSID>0</hideSSID><ssid> NVR 24 </ssid><key>secret12</key><channel>6</channel>"
            "<encryptType>aes</encryptType><authMode>wpa2psk</authMode><countryCode>US</countryCode>"
            "<enableWifi>1</enableWifi></apCfg>"
            "<apCfg><freq>5G</freq><hideSSID>1</hideSSID><ssid>NVR5</ssid><key>secret55</key><channel>0</channel>"
            "<enableDfs>1</enableDfs><enableWifi>0</enableWifi></apCfg>"
            "<apCfg><freq>6G</freq><ssid>x</ssid></apCfg>"
            "<gateway>192.168.10.1</gateway><wifiAbility>3</wifiAbility><meshFreq>1</meshFreq><meshEnable>1</meshEnable>"
            "<wifi2D4GList>1,6,11</wifi2D4GList><wifi5GList>36,40,x,44</wifi5GList><DFSList></DFSList>"
            "</kitApCfg></body>");
        const QVariantList aps = v.value("apCfg").toList();
        QCOMPARE(aps.size(), 2); // 5 GHz first; the unknown band is dropped
        QCOMPARE(aps.at(0).toMap().value("wifiFreq").toString(), QStringLiteral("5g"));
        QCOMPARE(aps.at(1).toMap().value("ssid").toString(), QStringLiteral(" NVR 24 "));
        QVERIFY(aps.at(0).toMap().value("hideSsid").toBool() && !aps.at(0).toMap().value("enable").toBool());
        QVERIFY(!aps.at(1).toMap().value("enableDfs").toBool()); // absent reads 0
        QCOMPARE(v.value("advance").toMap().value("meshFreq").toString(), QStringLiteral("5g"));
        QVERIFY(v.value("supportWifiEnable").toBool());
        QCOMPARE(v.value("wifi2D4GList").toList().size(), 3);
        QCOMPARE(v.value("wifi5GList").toList(), (QVariantList{36, 40}));
        QVERIFY(parseApCfg("<body><snmpCfg/></body>").isEmpty());

        // wifiAbility bit 1 clear: no lists.
        const QVariantMap noLists = parseApCfg("<body><kitApCfg><wifiAbility>1</wifiAbility>"
                                               "<wifi2D4GList>1,6</wifi2D4GList></kitApCfg></body>");
        QVERIFY(noLists.value("wifi2D4GList").toList().isEmpty());

        QVariantMap w = v;
        QVariantList changed = aps;
        QVariantMap two = changed.at(1).toMap();
        two["channel"] = 11;
        changed[1] = two;
        w["apCfg"] = changed;
        const QByteArray b = buildApCfg(-1, w);
        QVERIFY(b.contains("<body><kitApCfg version=\"1.1\"><apCfg><freq>5G</freq><hideSSID>1</hideSSID><ssid>NVR5</ssid>"
                           "<key>secret55</key><channel>0</channel><enableWifi>0</enableWifi><enableDfs>1</enableDfs></apCfg>"
                           "<apCfg><freq>2.4G</freq><hideSSID>0</hideSSID><ssid> NVR 24 </ssid><key>secret12</key>"
                           "<channel>11</channel><enableWifi>1</enableWifi><enableDfs>0</enableDfs></apCfg>"
                           "<gateway></gateway><meshFreq>1</meshFreq></kitApCfg></body>"));
        QVariantMap noDfs = w;
        QVariantMap first = aps.at(0).toMap();
        first.remove("enableDfs");
        noDfs["apCfg"] = QVariantList{first};
        QVERIFY(!buildApCfg(-1, noDfs).contains("enableDfs"));
        QVERIFY(apCfgReadBackMatches(w, w));
        QVERIFY(!apCfgReadBackMatches(w, v));

        const QHash<QString, int> host{{"wifiVersion", (1 << 3) | (1 << 9) | 1}, {"networkDiagnosis", 1}, {"@eType", 3}};
        QVERIFY(apCfgSupported(&host));
        const QHash<QString, int> none{{"wifiVersion", 1}};
        QVERIFY(!apCfgSupported(&none));
        const QVariantMap r = apCfgRange(&host);
        QCOMPARE(r.value("wifiFreq").toStringList(), (QStringList{"unknown", "2.4g", "5g"}));
        QCOMPARE(r.value("meshFreq").toStringList(), (QStringList{"2.4g", "5g"}));
        QVERIFY(r.value("supportMesh").toBool() && r.value("supportDiagnosisData").toBool() && r.value("nvr").toBool());
        const QHash<QString, int> no5g{{"wifiVersion", 8}, {"ExtensionAbility", 0}, {"newExtensionAbility", 2}};
        QCOMPARE(apCfgRange(&no5g).value("wifiFreq").toStringList(), (QStringList{"unknown", "2.4g"}));
        QVERIFY(!apCfgRange(&no5g).value("supportMesh").toBool());
        QVERIFY(apCfgRange(&no5g).value("meshFreq").toStringList().isEmpty());
        QVERIFY(find("apCfg") && find("apCfg")->hostScope && find("apCfg")->getCommand == 481 && find("apCfg")->setCommand == 482);

        QCOMPARE(diagnosisDataSize("<body><diagnosisData version=\"1.1\"><channelId>0</channelId><size>2048</size>"
                                   "</diagnosisData></body>"),
                 qint64(2048));
        QCOMPARE(diagnosisDataSize("<body/>"), qint64(-1));
    }
    void webhook()
    {
        const QVariantMap c = parseWebhookCfg(
            "<body><webhookCfg version=\"1.1\"><webhookItem><name>Gate</name><url>https://h/x</url>"
            "<icon>co_opendoor_line</icon><schedule><enable>1</enable><week>Sunday,saturday</week><hour>7</hour>"
            "<min>30</min></schedule></webhookItem><webhookMaxNum>10</webhookMaxNum>"
            "<scheduleMaxNum>5</scheduleMaxNum></webhookCfg></body>");
        QCOMPARE(c.value("webhookMaxNum").toInt(), 10);
        const QVariantList items = c.value("items").toList();
        QCOMPARE(items.size(), 1);
        const QVariantMap s = items.at(0).toMap().value("schedules").toList().at(0).toMap();
        QCOMPARE(s.value("week").toStringList(), (QStringList{"sunday", "saturday"}));
        QCOMPARE(s.value("min").toInt(), 30);
        QVERIFY(parseWebhookCfg("<body><snmpCfg/></body>").isEmpty());

        QVariantMap w = c;
        QVariantMap it = items.at(0).toMap();
        it["url"] = "  https://h/y\n";
        w["items"] = QVariantList{it};
        const QByteArray b = buildWebhookCfg(-1, w);
        QVERIFY(b.contains("<webhookCfg version=\"1.1\"><webhookItem><name>Gate</name><url>https://h/y</url>"
                           "<icon>co_opendoor_line</icon><schedule><enable>1</enable><week>Sunday,Saturday</week>"
                           "<hour>7</hour><min>30</min></schedule></webhookItem><webhookMaxNum>0</webhookMaxNum>"
                           "<scheduleMaxNum>0</scheduleMaxNum></webhookCfg>"));
        QVERIFY(webhookReadBackMatches(w, parseWebhookCfg(b)));
        QVERIFY(!webhookReadBackMatches(w, c));
        QVERIFY(buildWebhookTrigger(-1, {{"url", "https://h/y"}})
                    .contains("<webhookTrigger version=\"1.1\"><webhookItem><url>https://h/y</url></webhookItem>"));

        const QVariantMap n = parseWebhookNotifyCfg(
            "<body><WebhookNotificationCfgList version=\"1.1\"><platformList><item>telegram</item><item>discord</item>"
            "</platformList><notificationContentList><item>picture</item><item>gif</item></notificationContentList>"
            "<WebhookNotificationCfg version=\"1.1\"><platform>telegram</platform><enable>1</enable>"
            "<botToken>123:abc</botToken><chatId>42</chatId><notificationContent>picture</notificationContent>"
            "<alarmType>md,people,dog_cat,crossline1</alarmType><channelBits>5</channelBits>"
            "</WebhookNotificationCfg></WebhookNotificationCfgList></body>");
        QCOMPARE(n.value("platforms").toStringList(), (QStringList{"telegram", "discord"}));
        const QVariantMap e = n.value("items").toList().at(0).toMap();
        QCOMPARE(e.value("alarmType").toStringList(), (QStringList{"md", "people", "dogCat", "crossline1"}));
        QCOMPARE(e.value("channelBits").toList(), (QVariantList{0, 2}));
        const QByteArray nb = buildWebhookNotifyCfg(-1, n);
        QVERIFY(nb.contains("<WebhookNotificationCfgList version=\"1.1\"><WebhookNotificationCfg version=\"1.1\">"
                            "<platform>telegram</platform><enable>1</enable><botToken>123:abc</botToken>"
                            "<chatId>42</chatId><notificationContent>picture</notificationContent>"
                            "<alarmType>md,people,dog_cat,crossline1</alarmType><channelBits>5</channelBits>"
                            "</WebhookNotificationCfg></WebhookNotificationCfgList>"));
        QVERIFY(!nb.contains("platformList") && !nb.contains("webhookUrl"));
        QVERIFY(webhookNotifyReadBackMatches(n, parseWebhookNotifyCfg(nb)));
        QVERIFY(buildWebhookTest(-1, {{"platform", "discord"}, {"webhookUrl", " https://d/w "}})
                    .contains("<WebhookNotificationTest version=\"1.1\"><platform>discord</platform>"
                              "<webhookUrl>https://d/w</webhookUrl></WebhookNotificationTest>"));

        const QHash<QString, int> both{{"webhook", 5}};
        QVERIFY(webhookSupported(&both) && webhookNotifySupported(&both));
        const QHash<QString, int> cmdOnly{{"webhook", 1}};
        QVERIFY(webhookSupported(&cmdOnly) && !webhookNotifySupported(&cmdOnly));
        // Host scope (an NVR): per-channel lists from the "ch<N>." leaves.
        const QHash<QString, int> nvr{{"webhook", 4}, {"@eType", 1}, {"ch0.aitype", 0x16}, {"ch0.motion", 1},
                                      {"ch1.aitype", 0x400002}, {"ch1.motion", 0}, {"ch1.smartAI", 0x2}, {"ch1.@channelType", 4}};
        const QVariantMap r = webhookNotifyRange(&nvr);
        QVERIFY(!r.value("ipc").toBool());
        const QVariantMap by = r.value("byChannel").toMap();
        QCOMPARE(by.value("0").toStringList(), (QStringList{"md", "people", "vehicle", "dogCat"}));
        QCOMPARE(by.value("1").toStringList(), (QStringList{"visitor", "people", "crossline", "cry"}));
        QVERIFY(find("webhookNotify")->hostScope && !find("webhookNotifyCh")->hostScope);
        QVERIFY(find("webhookTest")->getCommand == 0 && find("webhookTest")->setCommand == 840);
        QVERIFY(find("webhookTriggerCh")->setCommand == 791 && find("webhook")->getCommand == 787);
    }
    void recEncCfg()
    {
        const QVariantMap v = parseRecEncCfg(
            "<body><RecEncCfg version=\"1.1\"><enable>0</enable><pwdValid>1</pwdValid><mode>0</mode></RecEncCfg></body>");
        QVERIFY(!v.value("enable").toBool() && v.value("pwdValid").toBool());
        QVERIFY(parseRecEncCfg("<body><snmpCfg/></body>").isEmpty());
        QCOMPARE(recEncKeyHash(QString()), QStringLiteral("47DEQpj8HBSa+/TImW+5JCeuQeRkm5NMpJWZG3hSuFU="));
        QCOMPARE(recEncKeyHash("abc"), QStringLiteral("ungWv48Bz+pBQUDeXa4iI7ADYaOWF3qctBD/YfIAFa0="));
        // Set code: mode 3 with the hashed key and the hint.
        QVERIFY(buildRecEncCfg(0, {{"mode", 3}, {"enable", true}, {"key", "abc"}, {"prompt", "hint"}})
                    .contains("<body><RecEncCfg version=\"1.1\"><enable>1</enable><mode>3</mode>"
                              "<key>ungWv48Bz+pBQUDeXa4iI7ADYaOWF3qctBD/YfIAFa0=</key><prompt>hint</prompt></RecEncCfg></body>"));
        // Disable without a code: the zeroed struct's empty key, hashed.
        QVERIFY(buildRecEncCfg(0, {{"mode", 2}, {"enable", false}})
                    .contains("<enable>0</enable><mode>2</mode><key>47DEQpj8HBSa+/TImW+5JCeuQeRkm5NMpJWZG3hSuFU=</key><prompt></prompt>"));
        QVERIFY(recEncReadBackMatches({{"mode", 2}, {"enable", true}}, {{"enable", true}, {"pwdValid", true}}));
        QVERIFY(!recEncReadBackMatches({{"mode", 3}, {"enable", true}}, {{"enable", true}, {"pwdValid", false}}));
        QVERIFY(!recEncReadBackMatches({{"mode", 2}, {"enable", false}}, {{"enable", true}}));

        const QHash<QString, int> nvr{{"encryptRecord", 1}, {kDeviceTypeKey, 3}};
        QVERIFY(recEncSupported(&nvr) && recEncRange(&nvr).value("nvr").toBool());
        const QHash<QString, int> none{{"encryptRecord", 0}, {kDeviceTypeKey, 3}};
        QVERIFY(!recEncSupported(&none));
        // A Home Hub shows the page without the ability.
        const QHash<QString, int> hub{{kDeviceTypeKey, 13}};
        QVERIFY(recEncSupported(&hub) && !recEncRange(&hub).value("supportEncryptRecord").toBool());
        QVERIFY(find("recEncCfg") && find("recEncCfg")->hostScope && find("recEncCfg")->getCommand == 507
                && find("recEncCfg")->setCommand == 506);
    }
    void chimeFollowsTheSdk()
    {
        // No chime here, so these replies are made up.
        const QVariantMap l = parseChimeList(
            "<body><dingdongList version=\"1.1\"><pairedList><dingdongDeviceInfo><id>3</id><name>Hall</name>"
            "<netState>1</netState><deviceType>dingdong</deviceType><type>twoWay</type></dingdongDeviceInfo>"
            "</pairedList><scanList><dingdongDeviceInfo><id>9</id><name>New</name><netState>0</netState>"
            "<type>oneWay</type></dingdongDeviceInfo></scanList></dingdongList></body>");
        QCOMPARE(l.value("maxPairedNum").toInt(), 5);
        QCOMPARE(l.value("dingDong").toList().size(), 1);
        QCOMPARE(l.value("dingDong").toList()[0].toMap().value("id").toLongLong(), 3);
        QCOMPARE(l.value("scanned").toList().size(), 1);
        QCOMPARE(parseChimeList("<body><x><maxPairNumber>3</maxPairNumber></x></body>").value("maxPairedNum").toInt(), 3);

        const QVariantMap o = parseChimeOption(
            "<body><dingdongDeviceOpt version=\"1.1\"><id>3</id><volLevel>4</volLevel><volMin>1</volMin>"
            "<volMax>8</volMax><ledState>0</ledState><name>Hall</name></dingdongDeviceOpt></body>");
        QCOMPARE(o.value("volume").toInt(), 4);
        QCOMPARE(o.value("volumeMax").toInt(), 8);
        QCOMPARE(o.value("ledState").toString(), QStringLiteral("off"));
        QVERIFY(buildChimeOptionQuery(3).contains("<id>3</id><opt>getParam</opt>"));
        QVERIFY(buildChimeOption(3, 5, true, "Hall").contains(
            "<opt>setParam</opt><id>3</id><volLevel>5</volLevel><ledState>1</ledState><name>Hall</name>"));
        QVERIFY(buildChimeRing(3, 2).contains("<opt>ringWithMusic</opt><id>3</id><musicId>2</musicId>"));
        QVERIFY(buildChimePair(true, 9).contains("<opt>addDevice</opt><id>9</id>"));
        QVERIFY(buildChimePair(false, 9).contains("<opt>delDevice</opt>"));

        const QVariantMap c = parseChimeCfg(
            "<body><dingdongCfg version=\"1.1\"><deviceCfg><id>3</id><type>twoWay</type><version>v1.0.2</version>"
            "<alarminCfg><valid>1</valid><musicId>4</musicId><type>visitor</type></alarminCfg></deviceCfg>"
            "</dingdongCfg></body>");
        const QVariantList paired = c.value("paired").toList();
        QCOMPARE(paired.size(), 1);
        QCOMPARE(paired[0].toMap().value("type").toString(), QStringLiteral("twoWay"));
        QCOMPARE(paired[0].toMap().value("version").toString(), QStringLiteral("v1.0.2"));
        QVERIFY(buildChimeCfg(paired).contains(
            "<dingdongCfg version=\"1.1\"><deviceCfg><id>3</id>"
            "<alarminCfg><valid>1</valid><musicId>4</musicId><type>visitor</type></alarminCfg></deviceCfg>"
            "</dingdongCfg>"));

        QVERIFY(buildChimeCtrl("enterPairingMode").contains("<opt>enter</opt>"));
        QVERIFY(buildChimeCtrl("enterOneWayPairingMode").contains("<opt>enterOneWay</opt>"));
        QVERIFY(buildChimeCtrl("getMachineDingDongState").contains("<opt>machineStateGet</opt></dingdongCtrl>"));
        QVERIFY(buildChimeCtrl("setMachineDingDongState", "negativeWave", true).contains(
            "<opt>machineStateSet</opt><type>negativeWave</type><bopen>1</bopen><bsave>1</bsave><time>0</time>"));
        QVERIFY(buildChimeCtrl("bogus").isEmpty());
        const QVariantMap st = parseChimeCtrl(
            "<body><dingdongCtrl version=\"1.1\"><type>machine</type><bopen>1</bopen><result>positiveWave</result>"
            "</dingdongCtrl></body>");
        QCOMPARE(st.value("type").toString(), QStringLiteral("machine"));
        QVERIFY(st.value("open").toBool());
        QCOMPARE(st.value("checkResultType").toString(), QStringLiteral("positiveWave"));

        QVERIFY(buildChimeSilentQuery(3).contains("<dingdongSilentMode version=\"1.1\"><id>3</id></dingdongSilentMode>"));
        QVERIFY(buildChimeSilent(3, true, 3600).contains("<id>3</id><time>3600</time><type>1</type>"));
        const QVariantMap sm = parseChimeSilent(
            "<body><dingdongSilentMode version=\"1.1\"><id>3</id><time>3600</time><type>1</type>"
            "<startTime>100</startTime><remainTime>1200</remainTime></dingdongSilentMode></body>");
        QVERIFY(sm.value("enable").toBool());
        QCOMPARE(sm.value("remainTime").toInt(), 1200);
        QCOMPARE(chimeSilentDurations().size(), 5);

        // <doorbellVersion>: bit 0 two-way, 1 wired, 2 update, 4 silent, 5 one-way.
        const Feature *f = find("chimeGates");
        QVERIFY(f && f->getCommand == 0 && f->range);
        const QHash<QString, int> db{{"@channelType", 4}, {"doorbellVersion", 0x17}};
        QVariantMap g = f->range(&db);
        QVERIFY(g.value("reolinkChime").toBool());
        QVERIFY(g.value("wiredChime").toBool());
        QVERIFY(g.value("update").toBool());
        QVERIFY(g.value("silentMode").toBool());
        QVERIFY(!g.value("oneWay").toBool());
        const QHash<QString, int> one{{"@channelType", 4}, {"doorbellVersion", 0x20}};
        g = f->range(&one);
        QVERIFY(g.value("reolinkChime").toBool() && g.value("oneWay").toBool() && !g.value("wiredChime").toBool());
        const QHash<QString, int> cam{{"@channelType", 1}, {"doorbellVersion", 0x3}};
        QVERIFY(!f->range(&cam).value("reolinkChime").toBool());
    }

    void expansionDevice()
    {
        // No device here has a DK1 kit, so these replies are made up.
        const QVariantList per = parsePeripheralList(
            "<body><PeripheralList version=\"1.1\"><Device><type>4</type><name>DK1</name><id>1</id>"
            "<netState>2</netState></Device><Device><type>5</type><name>BP</name><id>7</id>"
            "<netState>1</netState></Device></PeripheralList></body>");
        QCOMPARE(per.size(), 2);
        QCOMPARE(per[0].toMap().value("deviceType").toString(), QStringLiteral("dongle"));
        QCOMPARE(per[0].toMap().value("netState").toString(), QStringLiteral("online"));
        QCOMPARE(per[1].toMap().value("deviceType").toString(), QStringLiteral("batteryPack"));
        QCOMPARE(per[1].toMap().value("netState").toString(), QStringLiteral("offline"));
        QCOMPARE(per[1].toMap().value("deviceId").toLongLong(), 7);

        // 661 / 663: both lists in one, type 5 when absent, maxPairNumber 10.
        const QVariantMap dl = parseDongleList(
            "<body><dongleList version=\"1.1\"><timeOut>0</timeOut><pairedList><dev><id>7</id><name>BP</name>"
            "<netState>2</netState><type>5</type></dev></pairedList><scanList><dev><id>9</id><name>New</name>"
            "<netState>0</netState></dev></scanList></dongleList></body>");
        QCOMPARE(dl.value("maxPairNumber").toInt(), 10);
        const QVariantList dll = dl.value("dongleList").toList();
        QCOMPARE(dll.size(), 2);
        QCOMPARE(dll[1].toMap().value("deviceType").toString(), QStringLiteral("batteryPack"));
        QCOMPARE(dll[1].toMap().value("netState").toString(), QStringLiteral("unpaired"));
        QCOMPARE(parseDongleList("<body><x><timeOut>30</timeOut><maxPairNumber>4</maxPairNumber></x></body>")
                     .value("timeout").toInt(), 30);

        const QVariantMap si = parseDongleSensorInfo(
            "<body><DongleSensorInfo><temperature>21.5</temperature><humidity>48.2</humidity>"
            "<sub1gFreq>915</sub1gFreq></DongleSensorInfo></body>");
        QCOMPARE(si.value("temperature").toDouble(), 21.5);
        QCOMPARE(si.value("sub1gFreq").toInt(), 915);

        const QVariantMap info = parseLargeBatteryInfo(
            "<body><DongleLargeBatteryInfo version=\"1.1\"><deviceId>7</deviceId><deviceType>5</deviceType>"
            "<name>Pack</name><modelName>RLA-BP1</modelName><boardType>BP1_A</boardType>"
            "<version>v1.0.0.1</version></DongleLargeBatteryInfo></body>");
        QCOMPARE(info.value("modelName").toString(), QStringLiteral("RLA-BP1"));
        QCOMPARE(info.value("deviceName").toString(), QStringLiteral("Pack"));
        QCOMPARE(info.value("deviceType").toString(), QStringLiteral("batteryPack"));

        const QVariantMap st = parseLargeBatteryStatus(
            "<body><DongleLargeBatteryStatus version=\"1.1\"><deviceId>7</deviceId><soc>35</soc>"
            "<cTs1>24</cTs1><cTempState>4</cTempState><lowPowerState>0</lowPowerState>"
            "<chargeStatus>charging</chargeStatus><adapterStatus>solarPanel</adapterStatus>"
            "<bpLight>on</bpLight></DongleLargeBatteryStatus></body>");
        QCOMPARE(st.value("soc").toInt(), 35);
        QCOMPARE(st.value("cts1").toInt(), 24);
        QCOMPARE(st.value("temperature").toString(), QStringLiteral("highDischargeForbid"));
        QCOMPARE(st.value("chargingStatus").toString(), QStringLiteral("charging"));
        QCOMPARE(st.value("adapterStatus").toString(), QStringLiteral("solarPanels"));
        QVERIFY(st.value("supportBpLightStat").toBool() && st.value("bpLightStat").toBool());
        const QVariantMap st2 = parseLargeBatteryStatus(
            "<body><DongleLargeBatteryStatus><deviceId>7</deviceId></DongleLargeBatteryStatus></body>");
        QVERIFY(!st2.value("supportBpLightStat").toBool());
        QCOMPARE(st2.value("temperature").toString(), QStringLiteral("normal"));
        QCOMPARE(st2.value("chargingStatus").toString(), QStringLiteral("none"));

        const QVariantList up = parseDingDongUpgradeState(
            "<body><dingdongUpgradeStat version=\"1.1\"><item><id>7</id><stat>upgrading</stat>"
            "<modelName>RLA-BP1</modelName><name>Pack</name><type>batteryPack</type></item></dingdongUpgradeStat></body>");
        QCOMPARE(up.size(), 1);
        QCOMPARE(up[0].toMap().value("state").toString(), QStringLiteral("upgrading"));
        QCOMPARE(up[0].toMap().value("deviceType").toString(), QStringLiteral("batteryPack"));

        QVERIFY(buildLargeBatteryQuery(1, "dongle").contains(
            "<DongleLargeBatteryInfo version=\"1.1\"><deviceId>1</deviceId><deviceType>4</deviceType></DongleLargeBatteryInfo>"));
        QVERIFY(buildLargeBatteryQuery(1, "dingdong").contains("<deviceId>1</deviceId></DongleLargeBatteryInfo>"));
        QVERIFY(buildLargeBatteryInfo(7, "batteryPack", "A&B").contains(
            "<deviceId>7</deviceId><deviceType>5</deviceType><name>A&amp;B</name></DongleLargeBatteryInfo>"));
        QVERIFY(buildLargeBatteryStatusQuery(7).contains(
            "<DongleLargeBatteryStatus version=\"1.1\"><deviceId>7</deviceId></DongleLargeBatteryStatus>"));
        QVERIFY(buildBpLight(7, false).contains("<deviceId>7</deviceId><bpLight>off</bpLight>"));
        QVERIFY(buildSub1gCtrl("enterPairingMode").contains("<dongleSub1gCtrl version=\"1.1\"><opt>enter</opt>"));
        QVERIFY(buildSub1gCtrl("exitPairingMode").contains("<opt>exit</opt>"));
        QVERIFY(buildSub1gCtrl("reset").contains("<opt>reset</opt>"));
        QVERIFY(buildDongleDevOpt(true, 9).contains(
            "<dongleSub1gDevOpt version=\"1.1\"><opt>addDevice</opt><id>9</id></dongleSub1gDevOpt>"));
        QVERIFY(buildDongleDevOpt(false, 9).contains("<opt>delDevice</opt>"));

        const ExpansionAbility a = expansionAbility({{"IOTLink", 0x108}, {"DK1Version", 1}});
        QVERIFY(a.peripheralList && a.upgradeStat && a.pairBatteryPack);
        const ExpansionAbility b = expansionAbility({{"iotlink", 0x40}});
        QVERIFY(!b.peripheralList && !b.upgradeStat && !b.pairBatteryPack);
    }
    void passengerFlow()
    {
        // No device here has the abilities, so the replies are built from the
        // parsers.
        const QVariantMap c = parseFlowCross(
            "<body><flowCrossCfg version=\"1.1\"><channelId>2</channelId><maxNum>3</maxNum>"
            "<areaPointMinNum>4</areaPointMinNum><areaPointMaxNum>8</areaPointMaxNum>"
            "<crossPointMaxNum>2</crossPointMaxNum><crossPointMinNum>2</crossPointMinNum><enable>1</enable>"
            "<flowCrossItem><location>1</location><index>5</index><name>Door</name><aiType>people,dog</aiType>"
            "<startTime>8</startTime><endTime>20</endTime><uploadEnable>1</uploadEnable><uploadInterval>30</uploadInterval>"
            "<osdEnable>1</osdEnable><osdTypeMap>6</osdTypeMap><direction>anticlockwise</direction>"
            "<uploadType>timer</uploadType><crossPointList><point><x>0.25</x><y>0.5</y></point>"
            "<point><x>0.75</x><y>0.5</y></point></crossPointList><areaPointList><point><x>0.1</x><y>0.1</y></point>"
            "</areaPointList></flowCrossItem><defConfig><flowCrossItem><startTime>0</startTime><endTime>23</endTime>"
            "<uploadInterval>60</uploadInterval></flowCrossItem></defConfig></flowCrossCfg></body>");
        QCOMPARE(c.value("maxNum").toInt(), 3);
        QVERIFY(c.value("enable").toBool());
        QCOMPARE(c.value("crossPointMinNum").toInt(), 2);
        const QVariantMap it = c.value("items").toList().value(0).toMap();
        QCOMPARE(it.value("aiType").toStringList(), QStringList({"people", "dog_cat"}));
        QCOMPARE(it.value("direction").toString(), QStringLiteral("anticlockwise"));
        QCOMPARE(it.value("crossPoints").toList().size(), 2);
        QCOMPARE(it.value("endHour").toInt(), 20);
        QCOMPARE(c.value("initial").toMap().value("uploadInterval").toInt(), 60);
        QVERIFY(c.value("items").toList().size() == 1);
        QVERIFY(parseFlowCross("<body><flowRegionCfg/></body>").isEmpty());

        const QByteArray add = buildFlowCross(2, {{"op", "add"}, {"item", it}});
        QVERIFY(add.contains("<flowCrossCfg version=\"1.1\"><channelId>2</channelId><op>add</op><flowCrossItem>"
                             "<location>1</location><index>5</index><name>Door</name><aiType>people,dog_cat</aiType>"
                             "<startTime>8</startTime><endTime>20</endTime><uploadEnable>1</uploadEnable>"
                             "<uploadInterval>30</uploadInterval><osdEnable>1</osdEnable><osdTypeMap>6</osdTypeMap>"
                             "<direction>anticlockwise</direction><uploadType>timer</uploadType><crossPointList><point>"));
        QVERIFY(!add.contains("<enable>"));
        QVERIFY(buildFlowCrossHost(0, {{"op", "switch"}, {"enable", false}, {"item", it}})
                    .contains("<channelId>-1</channelId><op>switch</op><enable>0</enable><flowCrossItem>"));
        QVERIFY(buildFlowCross(0, {{"op", "bogus"}}).isEmpty());

        const QVariantMap r = parseFlowRegion(
            "<body><flowRegionCfg version=\"1.1\"><maxNum>3</maxNum><pointMinNum>3</pointMinNum><pointMaxNum>8</pointMaxNum>"
            "<enableMap>2</enableMap><flowRegionItem><location>1</location><index>1</index><name>Area 2</name>"
            "<aiType>people</aiType><delayTime>10</delayTime><pointList><point><x>0.1</x><y>0.1</y></point></pointList>"
            "<regionAlarm><enable>1</enable><type>population</type><countThreshold><level>5</level></countThreshold>"
            "<dutyThreshold><level>1</level></dutyThreshold><durationThreshold><level>1</level></durationThreshold>"
            "</regionAlarm></flowRegionItem></flowRegionCfg></body>");
        QCOMPARE(r.value("enableMap").toInt(), 2);
        const QVariantMap ri = r.value("items").toList().value(0).toMap();
        QCOMPARE(ri.value("regionAlarm").toMap().value("countThreshold").toInt(), 5);
        QCOMPARE(ri.value("delayTime").toInt(), 10);
        const QByteArray mod = buildFlowRegion(4, {{"op", "modify"}, {"item", ri}});
        QVERIFY(mod.contains("<channelId>4</channelId><op>modify</op><flowRegionItem><location>1</location>"));
        QVERIFY(mod.contains("<endTime>0</endTime><delayTime>10</delayTime><uploadEnable>0</uploadEnable>"));
        QVERIFY(mod.contains("</pointList><regionAlarm><enable>1</enable><type>population</type><countThreshold>"
                             "<level>5</level></countThreshold><dutyThreshold><level>1</level></dutyThreshold>"
                             "<durationThreshold><level>1</level></durationThreshold></regionAlarm></flowRegionItem>"));
        QVERIFY(buildFlowRegion(0, {{"op", "switch"}, {"enableMap", 0}, {"item", ri}}).contains("<op>switch</op><enableMap>0</enableMap>"));

        QVERIFY(flowReadBackMatches("flowRegion", {{"op", "add"}, {"item", ri}}, r));
        QVERIFY(!flowReadBackMatches("flowRegion", {{"op", "delete"}, {"item", ri}}, r));
        QVERIFY(flowReadBackMatches("flowCross", {{"op", "switch"}, {"enable", true}}, c));

        const QVariantMap h = parseHeatmapCfg(
            "<body><HeatmapEnableCfg version=\"1.1\"><mainEnable>1</mainEnable><enableBitmap>5</enableBitmap></HeatmapEnableCfg></body>");
        QVERIFY(h.value("mainEnable").toBool() && h.value("enableBitmap").toLongLong() == 5);
        QVERIFY(buildHeatmapCfg(0, {{"mainEnable", true}, {"enableBitmap", 9}})
                    .contains("<HeatmapEnableCfg version=\"1.1\"><mainEnable>1</mainEnable><enableBitmap>9</enableBitmap>"));
        QVERIFY(flowReadBackMatches("heatmapCfg", {{"mainEnable", true}, {"enableBitmap", 5}}, h));
        QVERIFY(buildFlowDataDelete(3, {{"type", "cross"}})
                    .contains("<flowDataDelete version=\"1.1\"><channelId>3</channelId><indexMap>0</indexMap><type>cross</type>"));

        const QHash<QString, int> ch{{"smartAI", 0xc0}};
        QVERIFY(flowCrossSupported(&ch) && flowRegionSupported(&ch));
        const QHash<QString, int> cross{{"smartAI", 0x40}};
        QVERIFY(flowCrossSupported(&cross) && !flowRegionSupported(&cross));
        const QHash<QString, int> heat{{"heatMapAbility", 8}, {kChannelNumKey, 8}};
        QVERIFY(heatmapSupported(&heat) && heatmapRange(&heat).value("maxChannels").toInt() == 8);
        const QHash<QString, int> noHeat{{"heatMapAbility", 7}};
        QVERIFY(!heatmapSupported(&noHeat));
        QVERIFY(find("flowCross") && find("flowCross")->getCommand == 716 && !find("flowCross")->hostScope);
        QVERIFY(find("flowRegionHost") && find("flowRegionHost")->setCommand == 719 && find("flowRegionHost")->hostScope);
        QVERIFY(find("heatmapCfg") && find("heatmapCfg")->getCommand == 721 && find("heatmapCfg")->hostScope);
        QVERIFY(find("flowDataDelete") && find("flowDataDelete")->setCommand == 725);
    }
    // 469 <closeLimit>, gate host <previewReplayLimit> bit 0.
    void previewReplayLimit()
    {
        const auto *f = find("previewReplayLimit");
        QVERIFY(f);
        QVERIFY(f->hostScope);
        const QVariantMap v = f->parse("<body><previewReplayLimit version=\"1.1\"><closeLimit>0</closeLimit>"
                                       "</previewReplayLimit></body>");
        QCOMPARE(v.value("isLimit").toBool(), true);
        QCOMPARE(f->parse("<body><previewReplayLimit version=\"1.1\"><closeLimit>1</closeLimit>"
                          "</previewReplayLimit></body>").value("isLimit").toBool(), false);
        const QHash<QString, int> yes{{"previewReplayLimit", 1}}, no{{"previewReplayLimit", 2}};
        QVERIFY(f->supported(&yes));
        QVERIFY(!f->supported(&no));
    }
    void batteryTypeAndPowerSwitch()
    {
        // 767 / 768 battery type.
        const auto *f = find("batteryType");
        QVERIFY(f);
        QCOMPARE(f->getCommand, 767u);
        QCOMPARE(f->setCommand, 768u);
        const QVariantMap v = f->parse("<body><batteryType version=\"1.1\"><dryBatteryType>niMH</dryBatteryType>"
                                       "<supportDryBatteryType>alkaline,niMH,lithium,other</supportDryBatteryType>"
                                       "</batteryType></body>");
        QCOMPARE(v.value("dryBatteryType").toString(), QStringLiteral("niMH"));
        QCOMPARE(v.value("rangeDryBatteryType").toStringList(),
                 QStringList({"alkaline", "other", "niMH", "lithium"}));
        // Absent type = the parser's preset, alkaline.
        QCOMPARE(f->parse("<body><batteryType version=\"1.1\"/></body>").value("dryBatteryType").toString(),
                 QStringLiteral("alkaline"));
        QCOMPARE(QString::fromUtf8(f->build(0, {{"dryBatteryType", "bp10"}})),
                 QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><batteryType version=\"1.1\">"
                                "<dryBatteryType>bp10</dryBatteryType></batteryType></body>\n"));
        QVERIFY(f->build(0, {{"dryBatteryType", "junk"}}).contains("<dryBatteryType>alkaline</dryBatteryType>"));
        QHash<QString, int> a{{kDeviceTypeKey, 2}, {"battery", 1}, {"batteryVersion", 4}};
        QVERIFY(f->supported(&a));
        a["batteryVersion"] = 3;
        QVERIFY(!f->supported(&a));

        // 797 / 798 door lock: one field per write.
        const auto *d = find("doorLock");
        QVERIFY(d);
        const QVariantMap dl = d->parse("<body><DoorLockCfg version=\"1.1\"><lockType>selfReturning</lockType>"
                                        "<unlock>3</unlock><enable>1</enable></DoorLockCfg></body>");
        QCOMPARE(dl.value("selfReturning").toBool(), true);
        QCOMPARE(dl.value("enable").toLongLong(), 1);
        QCOMPARE(d->parse("<body><DoorLockCfg version=\"1.1\"/></body>").value("enable").toLongLong(), -1);
        const QByteArray off = d->build(0, {{"enable", 0}});
        QVERIFY(off.contains("<DoorLockCfg version=\"1.1\"><enable>0</enable></DoorLockCfg>"));
        QVERIFY(!d->build(0, {{"unlock", 2}, {"enable", 1}}).contains("<enable>"));
        const QHash<QString, int> lock{{"doorbellVersion", 0x41}}, noLock{{"doorbellVersion", 0x3f}};
        QVERIFY(d->supported(&lock));
        QVERIFY(!d->supported(&noLock));

        // 805 power switch and its status codes.
        QVERIFY(rl::bcfeatures::buildSwitchBatteryAdapterMode(true, true)
                    .contains("<SwitchBatteryAdapterMode version=\"1.1\"><mode>adapter</mode><dryRun>1</dryRun>"));
        QVERIFY(rl::bcfeatures::buildSwitchBatteryAdapterMode(false, false)
                    .contains("<mode>battery</mode><dryRun>0</dryRun>"));
        QCOMPARE(rl::bcfeatures::switchBatteryAdapterModeCode(426), 130);
        QCOMPARE(rl::bcfeatures::switchBatteryAdapterModeCode(427), 131);
        QCOMPARE(rl::bcfeatures::switchBatteryAdapterModeCode(428), 132);
        QCOMPARE(rl::bcfeatures::switchBatteryAdapterModeCode(400), 0);
    }

    void floodlightTaskV2()
    {
        const QByteArray xml = "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n"
                               "<FloodlightScheduleListV2 version=\"1.1\">\n<maxNum>16</maxNum>\n"
                               "<item>3-2026-12-21-18-30-0-1-1-65-1766361000</item>\n"
                               "<item>5-2026-12-22-6-5-0-0-0-0-1766361001</item>\n"
                               "</FloodlightScheduleListV2>\n</body>\n";
        const QVariantMap v = parseFloodlightTaskV2(xml);
        QCOMPARE(v.value("maxNumber").toInt(), 16);
        const QVariantList l = v.value("scheduleList").toList();
        QCOMPARE(l.size(), 2);
        const QVariantMap a = l.at(0).toMap();
        QCOMPARE(a.value("index").toInt(), 3);
        QCOMPARE(a.value("time").toMap().value("hour").toInt(), 18);
        QCOMPARE(a.value("time").toMap().value("min").toInt(), 30);
        QCOMPARE(a.value("valid").toBool(), true);
        QCOMPARE(a.value("action").toBool(), true);
        QCOMPARE(a.value("dayMap").toList(), (QVariantList{"sunday", "saturday"}));
        QCOMPARE(a.value("timeStamp").toInt(), 1766361000);
        QCOMPARE(l.at(1).toMap().value("valid").toBool(), false);
        QCOMPARE(l.at(1).toMap().value("dayMap").toList().size(), 0);

        QVariantMap item = a;
        item.remove("days");
        item.insert("op", "modify");
        QCOMPARE(buildFloodlightTaskV2(0, item),
                 QByteArray("<FloodlightScheduleListV2 version=\"1.1\"><option>modify</option>"
                            "<item>3-2026-12-21-18-30-0-1-1-65-1766361000</item></FloodlightScheduleListV2>"));
        // No op: the Request's zeroed struct keeps op 0 = add.
        item.remove("op");
        QVERIFY(buildFloodlightTaskV2(0, item).contains("<option>add</option>"));

        QHash<QString, int> ab;
        ab.insert("ledCtrl", 0x10002);
        QVERIFY(floodlightTaskV2Supported(&ab));
        ab.insert("ledCtrl", 0x2);
        QVERIFY(!floodlightTaskV2Supported(&ab));
    }


    void whiteLedRoundTrip()
    {
        const QByteArray xml =
            "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<FloodlightTask version=\"1.1\">\n"
            "<channelId>0</channelId>\n<enable>0</enable>\n<alarmMode>0</alarmMode>\n<lastAlarmMode>5</lastAlarmMode>\n"
            "<preview_auto>1</preview_auto>\n<auto_bright>0</auto_bright>\n<brightness_cur>80</brightness_cur>\n"
            "<brightness_min>10</brightness_min>\n<brightness_max>100</brightness_max>\n<duration>60</duration>\n"
            "<schedule><startHour>18</startHour><startMin>30</startMin><endHour>6</endHour><endMin>0</endMin></schedule>\n"
            "<detectType>people,dog_cat</detectType>\n"
            "<lightSensThreshold><min>0</min><max>100</max><lightCur>40</lightCur><darkCur>20</darkCur>"
            "<lightDef>40</lightDef><darkDef>20</darkDef></lightSensThreshold>\n"
            "<lightAlarmSchedule><startHour>19</startHour><startMin>0</startMin><endHour>7</endHour><endMin>15</endMin></lightAlarmSchedule>\n"
            "<newColorTemperature>35</newColorTemperature>\n"
            "<detectSmartAi><smartAiType><type>crossline</type><index>5</index></smartAiType></detectSmartAi>\n"
            "<configList><configItem><duration>30</duration></configItem><configItem><duration>60</duration></configItem>"
            "<defDuration>30</defDuration></configList>\n"
            "<brightnessAlarmSL>90</brightnessAlarmSL>\n<flickerDurationSL>10</flickerDurationSL>\n"
            "<alarmLightEnabledSL>1</alarmLightEnabledSL>\n<alarmLightModeSL>keepOn</alarmLightModeSL>\n"
            "<flickerDurationListSL><configItem><duration>10</duration></configItem></flickerDurationListSL>\n"
            "<manualLightDuration><duration>180</duration><durationList>0,180,1800</durationList></manualLightDuration>\n"
            "</FloodlightTask>\n</body>\n";
        QVariantMap v = parseWhiteLed(xml);
        QCOMPARE(v.value("enable").toBool(), false);
        QCOMPARE(v.value("mode").toString(), QStringLiteral("smartMode"));
        QCOMPARE(v.value("autoBrightness").toString(), QStringLiteral("manual"));
        QCOMPARE(v.value("brightness").toInt(), 80);
        QCOMPARE(v.value("detectBits").toInt(), 0x9);
        QCOMPARE(v.value("detectSmartAi").toList(), (QVariantList{QStringLiteral("crossline0"), QStringLiteral("crossline2")}));
        QCOMPARE(v.value("durationList").toList(), (QVariantList{30, 60}));
        QCOMPARE(v.value("manualDurationList").toList(), (QVariantList{0, 180, 1800}));
        QCOMPARE(v.value("alarmLightState").toMap().value("mode").toString(), QStringLiteral("keepOn"));

        // Turning the light on in timer mode with the Light page's types.
        v.insert("enable", true);
        v.insert("mode", QStringLiteral("timerMode"));
        v.insert("detectType", QVariantList{QStringLiteral("people"), QStringLiteral("vehicle")});
        const QByteArray b = buildWhiteLed(0, v);
        QVERIFY(b.contains("<FloodlightTask version=\"1.1\"><channelId>0</channelId><enable>3</enable>"
                           "<alarmMode>3</alarmMode><preview_auto>1</preview_auto><auto_bright>0</auto_bright>"
                           "<brightness_cur>80</brightness_cur><duration>60</duration>"
                           "<detectType>people,vehicle</detectType><newColorTemperature>35</newColorTemperature>"));
        QVERIFY(!b.contains("lastAlarmMode"));
        QVERIFY(b.contains("<alarmLightModeSL>keepOn</alarmLightModeSL>"));
        QVERIFY(b.contains("<manualLightDuration><duration>180</duration></manualLightDuration>"));
        QVERIFY(b.contains("<Schedule><startHour>18</startHour><startMin>30</startMin><endHour>6</endHour><endMin>0</endMin></Schedule>"));
        QVERIFY(b.contains("<smartAiType><type>crossline</type><index>5</index></smartAiType>"));
        // Off keeps the mode as lastAlarmMode.
        v.insert("enable", false);
        QVERIFY(buildWhiteLed(0, v).contains("<enable>0</enable><alarmMode>0</alarmMode>"));
        QVERIFY(buildWhiteLed(0, v).contains("<lastAlarmMode>3</lastAlarmMode>"));

        // Gates: <ledCtrl> bits 1 (white light), 2, 5, 13, 18, 19.
        const QHash<QString, int> a{{"ledCtrl", 0x2 | 0x4 | 0x20 | 0x2000 | 0x40000 | 0x80000}, {"aitype", 0x6}};
        QVERIFY(whiteLedSupported(&a));
        const QVariantMap r = whiteLedRange(&a);
        QCOMPARE(r.value("mode").toList(), (QVariantList{QStringLiteral("nightSmartMode"), QStringLiteral("timerMode"),
                                                          QStringLiteral("smartMode")}));
        QCOMPARE(r.value("supportFloodlightAutoIndependent").toBool(), true);
        QCOMPARE(r.value("detectType").toList(), (QVariantList{QStringLiteral("people"), QStringLiteral("vehicle")}));
        QVERIFY(r.value("typeDurationList").toList().isEmpty());

        // A sparse reply: no auto_bright (tag omitted, brightness kept), no
        // newColorTemperature (-1), no alarmLightModeSL (flicker), detectType none (omitted).
        const QByteArray sparse =
            "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<FloodlightTask version=\"1.1\">\n"
            "<channelId>0</channelId>\n<enable>5</enable>\n<brightness_cur>40</brightness_cur>\n"
            "<detectType>none</detectType>\n</FloodlightTask>\n</body>\n";
        QVariantMap sv = parseWhiteLed(sparse);
        QVERIFY(!sv.contains("autoBrightness"));
        QCOMPARE(sv.value("colorTemperature").toInt(), -1);
        QCOMPARE(sv.value("alarmLightState").toMap().value("mode").toString(), QStringLiteral("flicker"));
        sv.insert("brightness", 50);
        const QByteArray sb = buildWhiteLed(0, sv);
        QVERIFY(sb.contains("<preview_auto>0</preview_auto><brightness_cur>50</brightness_cur>"));
        QVERIFY(!sb.contains("auto_bright"));
        QVERIFY(!sb.contains("detectType"));
        QVERIFY(sb.contains("<newColorTemperature>-1</newColorTemperature>"));
        QVERIFY(sb.contains("<alarmLightModeSL>flicker</alarmLightModeSL>"));
        // Device type 11 gets the fixed duration list.
        const QHash<QString, int> t11{{"ledCtrl", 0x2}, {kDeviceTypeKey, 11}};
        QCOMPARE(whiteLedRange(&t11).value("typeDurationList").toList().size(), 11);
    }

    void unknownFeature() { QVERIFY(!find("nope")); QVERIFY(find("privacyMask")); }

    // <replayVersion> bit 15.
    void replaySpeedCaps()
    {
        // <replayVersion> bit 0; the RLN8-410 host answers 0x3af7.
        const QHash<QString, int> host{{"replayVersion", 0x3af7}};
        QCOMPARE(rl::bcfeatures::replaySpeedCaps({}, host), 1);
        const QHash<QString, int> item{{"replayVersion", 0x1}};
        QCOMPARE(rl::bcfeatures::replaySpeedCaps(item, {{"replayVersion", 0x3af6}}), 2);
        QCOMPARE(rl::bcfeatures::replaySpeedCaps({}, {}), 0);
    }

    void evtFileFasterCaps()
    {
        QHash<QString, int> host{{QStringLiteral("replayVersion"), 15095}};   // RLN8-410: off
        QHash<QString, int> item{{QStringLiteral("replayVersion"), 0x8004}};
        QCOMPARE(rl::bcfeatures::evtFileFasterCaps(item, host), 2);
        host[QStringLiteral("replayVersion")] = 0x8000;
        QCOMPARE(rl::bcfeatures::evtFileFasterCaps({}, host), 1);
    }

    // Smart Linking.
    void iotBindBodies()
    {
        const QByteArray bind = iotBindBody(QStringLiteral("Light"), QStringLiteral("UID1"), QStringLiteral("admin"),
                                            QStringLiteral("pw"), 11, true);
        QVERIFY(bind.contains("<IOTBindUnBind version=\"1.1\"><uid>UID1</uid><name>Light</name><user>admin</user>"
                              "<password>pw</password><deviceType>11</deviceType></IOTBindUnBind>"));
        const QByteArray unbind = iotBindBody(QStringLiteral("Light"), QStringLiteral("UID1"), QStringLiteral("admin"),
                                              QStringLiteral("pw"), 11, false);
        QVERIFY(unbind.contains("<IOTBindUnBind version=\"1.1\"><uid>UID1</uid><name>Light</name></IOTBindUnBind>"));
        QVERIFY(!unbind.contains("password"));
        const QByteArray longName = iotBindBody(QString(40, u'a'), QStringLiteral("U"), {}, {}, 2, true);
        QVERIFY(longName.contains("<name>" + QByteArray(31, 'a') + "</name>"));
    }
    void iotActionSetBody()
    {
        const QVariantMap v{{QStringLiteral("op"), QStringLiteral("add")},
                            {QStringLiteral("deviceType"), QStringLiteral("floodlight")},
                            {QStringLiteral("channelBits"), 1},
                            {QStringLiteral("uid"), QStringLiteral("U")},
                            {QStringLiteral("timeTable"), QString(168, u'1')},
                            {QStringLiteral("alarmType"), QStringList{QStringLiteral("pir"), QStringLiteral("md"),
                                                                       QStringLiteral("dogCat")}},
                            {QStringLiteral("content"),
                             QVariantMap{{QStringLiteral("light"),
                                          QVariantMap{{QStringLiteral("state"), true},
                                                      {QStringLiteral("duration"), 15},
                                                      {QStringLiteral("type"), QStringLiteral("alwaysOn")}}}}}};
        const QByteArray b = buildIotActionSet(0, v);
        QVERIFY(b.contains("<IOTAction version=\"1.1\"><setState>1</setState><actionID>0</actionID>"
                           "<deviceType>11</deviceType><channelBits>1</channelBits><uid>U</uid><timeTable>"
                           + QByteArray(168, '1') + "</timeTable><alarmType>md,dog_cat,pir</alarmType><content>"
                           + QByteArray("{\"light\":{\"S\":1,\"D\":15,\"T\":0}}").toBase64()
                           + "</content></IOTAction>"));
        QVariantMap empty = v;
        empty.insert(QStringLiteral("alarmType"), QStringList());
        QVERIFY(buildIotActionSet(0, empty).contains("<alarmType>none</alarmType>"));
    }
    void iotActionParse()
    {
        const QByteArray content = QByteArray("{\"light\":{\"S\":1,\"D\":30,\"T\":0,\"F\":3},"
                                              "\"bell\":{\"S\":1,\"T\":2,\"I\":4}}").toBase64();
        const QByteArray xml = "<body><IOTActionList version=\"1.1\"><item><actionID>7</actionID><name>L</name>"
                               "<uid>U</uid><deviceType>11</deviceType><channelBits>1</channelBits>"
                               "<alarmType>md,dog_cat</alarmType><content>" + content + "</content>"
                               "<timeTable>101</timeTable></item></IOTActionList></body>";
        const QVariantList l = parseIotAction(xml).value(QStringLiteral("actionList")).toList();
        QCOMPARE(l.size(), 1);
        const QVariantMap a = l.first().toMap();
        QCOMPARE(a.value(QStringLiteral("id")).toInt(), 7);
        QCOMPARE(a.value(QStringLiteral("deviceType")).toString(), QStringLiteral("floodlight"));
        QCOMPARE(a.value(QStringLiteral("alarmType")).toStringList(), (QStringList{QStringLiteral("md"), QStringLiteral("dogCat")}));
        const QVariantMap c = a.value(QStringLiteral("content")).toMap();
        const QVariantMap light = c.value(QStringLiteral("light")).toMap();
        QCOMPARE(light.value(QStringLiteral("duration")).toInt(), 30);
        QVERIFY(!light.contains(QStringLiteral("flashFreq"))); // only with T == 1
        QVERIFY(!c.value(QStringLiteral("bell")).toMap().contains(QStringLiteral("type"))); // T > 1 dropped
        QCOMPARE(a.value(QStringLiteral("timeTable")).toString().size(), 168);
    }
    // Event History (replies from an RLN8-410 probe 12-21).
    void eventLogOpenBody()
    {
        const QVariantMap f{{QStringLiteral("devices"), QVariantList{QVariantMap{{QStringLiteral("channel"), 0}},
                                                                     QVariantMap{{QStringLiteral("channel"), 6}}}},
                            {QStringLiteral("alarmTypes"),
                             QStringList{QStringLiteral("md"), QStringLiteral("loitering"), QStringLiteral("customAi"),
                                         QStringLiteral("sound"), QStringLiteral("timer"), QStringLiteral("DOGCAT")}},
                            {QStringLiteral("start"), QStringLiteral("2026-12-21 00:00:00")},
                            {QStringLiteral("end"), QStringLiteral("2026-12-21 23:59:59")}};
        const QByteArray b = rl::bcfeatures::buildEventLogOpen(f);
        // desc (default): startTime = the later bound.
        QVERIFY(b.contains("<findEventLog version=\"1.1\"><logTypeBits>1</logTypeBits><notSearchVideo>1</notSearchVideo>"
                           "<desc>1</desc><chnbits>0</chnbits><alarmType>md,dog_cat,loitering</alarmType>"
                           "<eventAlarmType><i>md</i><i>dog_cat</i><i>customAi</i></eventAlarmType>"
                           "<startTime><year>2026</year><month>12</month><day>21</day><hour>23</hour><minute>59</minute>"
                           "<second>59</second></startTime><endTime><year>2026</year><month>12</month><day>21</day>"
                           "<hour>0</hour>"));
        QVERIFY(b.contains("</endTime><devices><deviceInfo><channelID>0</channelID></deviceInfo><deviceInfo>"
                           "<channelID>6</channelID></deviceInfo></devices></findEventLog>"));
        QVariantMap hub = f;
        hub.insert(QStringLiteral("desc"), false);
        hub.insert(QStringLiteral("end"), QString());
        hub.insert(QStringLiteral("devices"), QVariantList{QVariantMap{{QStringLiteral("uid"), QStringLiteral("U1")},
                                                                       {QStringLiteral("logicChnBitmap"), 1}}});
        const QByteArray h = rl::bcfeatures::buildEventLogOpen(hub);
        QVERIFY(h.contains("<desc>0</desc>"));
        QVERIFY(h.contains("<hour>0</hour><minute>0</minute><second>0</second></startTime><devices>"));
        QVERIFY(!h.contains("endTime"));
        QVERIFY(h.contains("<deviceInfo><uid>U1</uid><logicChnBitmap>1</logicChnBitmap></deviceInfo>"));
        QCOMPARE(rl::bcfeatures::eventLogAlarmText(0), QStringLiteral("none"));
        QCOMPARE(rl::bcfeatures::eventLogAlarmText((1ull << 27) | (1ull << 16)), QStringLiteral("manual,sched"));
        QVERIFY(rl::bcfeatures::buildEventLogNext(138, 50).contains(
            "<findEventLog version=\"1.1\"><handle>138</handle><maxEventCount>50</maxEventCount></findEventLog>"));
        QVERIFY(rl::bcfeatures::buildEventLogClose(138).contains("<handle>138</handle></findEventLog>"));
    }
    // Cross-camera mode and the cluster merge.
    void eventLogCrossCamera()
    {
        QVariantMap f{{QStringLiteral("devices"), QVariantList{QVariantMap{{QStringLiteral("channel"), 0}}}},
                      {QStringLiteral("alarmTypes"), QStringList{QStringLiteral("people")}},
                      {QStringLiteral("mode"), 4},
                      {QStringLiteral("onlySearchCluster"), true}};
        QVERIFY(rl::bcfeatures::buildEventLogOpen(f).contains(
            "<eventAlarmType><i>people</i></eventAlarmType><mode>4</mode><needReCluster>0</needReCluster>"
            "<onlySearchCluster>1</onlySearchCluster><devices>"));
        f.insert(QStringLiteral("mode"), 0);
        QVERIFY(!rl::bcfeatures::buildEventLogOpen(f).contains("<mode>"));

        const auto ev = [](const QString &name, const QVariantList &tracks) {
            QVariantMap m{{QStringLiteral("fileName"), name}};
            if (!tracks.isEmpty())
                m.insert(QStringLiteral("trackList"), tracks);
            return m;
        };
        const auto tr = [](const QString &id, bool start) {
            return QVariantMap{{QStringLiteral("trackId"), id},
                               {QStringLiteral("targetId"), QStringLiteral("t") + id},
                               {QStringLiteral("startFlag"), start}};
        };
        rl::bcfeatures::EventLogClusters c;
        // Newest first: track 7 seen mid-way (listed), then its earlier
        // event (filed only), then its opening one (finished); a plain event
        // is listed as it is; a singleton track (opening only) is listed
        // once even with two started tracks.
        QVariantList rows = c.merge({ev("a", {tr("7", false)}), ev("plain", {}), ev("b", {tr("7", false)})});
        QCOMPARE(rows.size(), 2);
        QCOMPARE(rows.at(0).toMap().value("trackInfo").toMap().value("trackId").toString(), QStringLiteral("7"));
        QCOMPARE(rows.at(0).toMap().value("trackInfo").toMap().value("targetId").toString(), QStringLiteral("t7"));
        QVERIFY(!rows.at(0).toMap().value("trackInfo").toMap().value("isSingleTrackEvent").toBool());
        QVERIFY(!rows.at(1).toMap().contains("trackInfo"));
        QVERIFY(!c.byTrack.value("7").finished);
        rows = c.merge({ev("c", {tr("7", true)}), ev("d", {tr("8", true), tr("9", true)})});
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows.at(0).toMap().value("fileName").toString(), QStringLiteral("d"));
        QVERIFY(rows.at(0).toMap().value("trackInfo").toMap().value("isSingleTrackEvent").toBool());
        QVERIFY(c.byTrack.value("7").finished);
        QCOMPARE(c.byTrack.value("7").events.size(), 3);
        QCOMPARE(c.byTrack.value("9").events.size(), 1);
        // A new track not opening here, on an event also carrying two
        // fresh tracks: one copy per fresh unstarted track.
        rows = c.merge({ev("e", {tr("10", false), tr("11", false)})});
        QCOMPARE(rows.size(), 2);
        c.finishAll();
        QVERIFY(c.byTrack.value("10").finished);
        QVERIFY(rl::bcfeatures::isClusterEvent(ev("x", {tr("1", false)})));
        QVERIFY(!rl::bcfeatures::isClusterEvent(ev("x", {})));
        QVERIFY(rl::bcfeatures::isSingletonClusterEvent(ev("x", {tr("1", true), tr("2", true)})));
        QVERIFY(!rl::bcfeatures::isSingletonClusterEvent(ev("x", {tr("1", true), tr("2", false)})));
    }

    // Cross-camera cluster detail (wire 759), its clipInfo tags, the max
    // cluster span and the device-level image export (421).
    void eventLogClusterDetail()
    {
        using namespace rl::bcfeatures;
        QVERIFY(buildEventLogDetail(QStringLiteral("d1")).contains(
            "<EventLogDetail version=\"1.1\"><detailId>d1</detailId></EventLogDetail>"));
        QVERIFY(buildEventLogDetail(QString(40, QLatin1Char('x'))).contains(
            "<detailId>" + QByteArray(32, 'x') + "</detailId>"));

        QByteArray items;
        for (int i = 0; i < 18; ++i)
            items += "<structInfo><targetId>t" + QByteArray::number(i) + "</targetId><clipInfo>c</clipInfo>"
                     "<imageName>/mnt/img/" + QByteArray::number(i) + ".jpg</imageName></structInfo>";
        const QByteArray reply = "<?xml version=\"1.0\" encoding=\"UTF-8\" ?><body><EventLogDetail version=\"1.1\">"
                                 "<detailId>d1</detailId><eventLogDesc>a person</eventLogDesc><structInfoList>"
                                 + items + "</structInfoList></EventLogDetail></body>";
        QVariantMap d = parseEventLogDetail(reply);
        QCOMPARE(d.value("detailId").toString(), QStringLiteral("d1"));
        QCOMPARE(d.value("descStr").toString(), QStringLiteral("a person"));
        const QVariantList list = d.value("structInfoList").toList();
        QCOMPARE(list.size(), 16);
        QCOMPARE(list.at(3).toMap().value("targetId").toString(), QStringLiteral("t3"));
        QCOMPARE(list.at(3).toMap().value("imageName").toString(), QStringLiteral("/mnt/img/3.jpg"));
        d = parseEventLogDetail("<body><detailId>d2</detailId><structInfoList><structInfo><targetId>"
                                + QByteArray(40, 'z') + "</targetId></structInfo></structInfoList></body>");
        QCOMPARE(d.value("detailId").toString(), QStringLiteral("d2"));
        QCOMPARE(d.value("structInfoList").toList().at(0).toMap().value("targetId").toString().size(), 32);
        QVERIFY(parseEventLogDetail("not xml").value("structInfoList").toList().isEmpty());

        const auto b64 = [](const char *json) { return QString::fromLatin1(QByteArray(json).toBase64()); };
        QVariantList tags = clipInfoFeatureTags(b64(
            "{\"person\":{\"accessories\":{\"type\":\"hat\"},\"cloth\":{\"sleeve\":\"sleeveLong\"},"
            "\"hair\":\"hairShort\",\"age\":\"senior\"}}"));
        QCOMPARE(tags.size(), 4);
        QCOMPARE(tags.at(0).toMap().value("type").toString(), QStringLiteral("age"));
        QCOMPARE(tags.at(0).toMap().value("age").toString(), QStringLiteral("senior"));
        QCOMPARE(tags.at(1).toMap().value("hair").toString(), QStringLiteral("hairShort"));
        QCOMPARE(tags.at(2).toMap().value("type").toString(), QStringLiteral("cloth"));
        QCOMPARE(tags.at(2).toMap().value("sleeve").toString(), QStringLiteral("sleeveLong"));
        QVERIFY(tags.at(2).toMap().value("color").toString().isEmpty());
        QCOMPARE(tags.at(3).toMap().value("accessoryType").toString(), QStringLiteral("hat"));
        tags = clipInfoFeatureTags(b64("{\"person\":{\"cloth\":{}}}"));
        QVERIFY(tags.isEmpty()); // cloth only when color or sleeve
        QVERIFY(clipInfoFeatureTags(b64("{\"vehicle\":{\"color\":\"red\"}}")).isEmpty());
        QVERIFY(clipInfoFeatureTags(QStringLiteral("!!not base64 json")).isEmpty());
        QVERIFY(clipInfoFeatureTags(QString()).isEmpty());

        const QString a = QStringLiteral("2026-12-20 10:00:00");
        QVERIFY(!clusterSpanExceeded(a, QStringLiteral("2026-12-20 12:00:00"), 0)); // 0: no limit
        QVERIFY(!clusterSpanExceeded(a, QStringLiteral("2026-12-20 10:30:00"), 1800)); // not more than
        QVERIFY(clusterSpanExceeded(a, QStringLiteral("2026-12-20 09:29:59"), 1800));  // either order
        QVERIFY(!clusterSpanExceeded(a, QString(), 1800));

        QVERIFY(exportImageBody(-1, QStringLiteral("/mnt/img/3.jpg"))
                    .contains("<imageFileInfo version=\"1.1\"><imageName>/mnt/img/3.jpg</imageName></imageFileInfo>"));
        QVERIFY(exportImageBody(0, QStringLiteral("p")).contains("<channelId>0</channelId>"));

        // The tag texts (key maps).
        const auto text = [](const QVariantMap &m) { return rl::EventManager::featureTagText(m); };
        QCOMPARE(text({{"type", "age"}, {"age", "middleAged"}}), QStringLiteral("adult"));
        QCOMPARE(text({{"type", "age"}, {"age", "baby"}}), QStringLiteral("baby")); // raw when unknown
        QCOMPARE(text({{"type", "hair"}, {"hair", "hairLong"}}), QStringLiteral("long-hair"));
        QCOMPARE(text({{"type", "accessory"}, {"accessoryType", "onBodyBag"}}), QStringLiteral("strapped bag"));
        QCOMPARE(text({{"type", "cloth"}, {"color", "grey"}, {"sleeve", "sleeveLong"}}),
                 QStringLiteral("gray long-sleeve"));
        QCOMPARE(text({{"type", "cloth"}, {"color", "red"}, {"sleeve", ""}}), QStringLiteral("red"));
        QCOMPARE(text({{"type", "cloth"}, {"color", ""}, {"sleeve", "sleeveShort"}}), QStringLiteral("short-sleeve"));
        QCOMPARE(text({{"type", "cloth"}, {"color", "teal"}, {"sleeve", "sleeveShort"}}),
                 QStringLiteral("tealshort-sleeve")); // No combo: run together
        QVERIFY(text({{"type", "other"}}).isEmpty());
    }

    void eventLogImageNameAndAccessUser()
    {
        using namespace rl::bcfeatures;
        QCOMPARE(exportImageFileName(QStringLiteral("/mnt/img/3.jpg")), QStringLiteral("3.jpg"));
        QCOMPARE(exportImageFileName(QStringLiteral("a\\b\\c.jpg")), QStringLiteral("c.jpg"));
        QCOMPARE(exportImageFileName(QStringLiteral("dir/")), QStringLiteral("dir"));
        QCOMPARE(exportImageFileName(QStringLiteral("plain.jpg")), QStringLiteral("plain.jpg"));
        QCOMPARE(exportImageFileName(QStringLiteral("//")), QStringLiteral("//")); // nothing left: the name

        QByteArray users;
        for (int i = 0; i < 22; ++i)
            users += "<user><userId>u" + QByteArray::number(i) + "</userId><userLevel>0</userLevel>"
                     "<ability>0</ability></user>";
        const QByteArray reply = "<?xml version=\"1.0\" encoding=\"UTF-8\" ?><body><AccessUserList version=\"1.1\">"
                                 "<maxAccessUserNum>20</maxAccessUserNum><availableAbility>7</availableAbility>"
                                 "<user><userId>guest</userId><userLevel>0</userLevel><ability>5</ability></user>"
                                 "<user><userId>viewer</userId><userLevel>0</userLevel><ability>2</ability></user>"
                                 "<user><userId>boss</userId><userLevel>1</userLevel><ability>0</ability></user>"
                                 + users + "</AccessUserList></body>";
        const QVariantMap cfg = parseAccessUserCfg(reply);
        QCOMPARE(cfg.value("maxAccessUserNum").toInt(), 20);
        const QVariantList list = cfg.value("accessUser").toList();
        QCOMPARE(list.size(), 20);
        QCOMPARE(list.at(2).toMap().value("userLevel").toString(), QStringLiteral("admin"));
        QVERIFY(!accessUserPlaybackAllowed(cfg, QStringLiteral("guest")));  // ability 5: no bit 1
        QVERIFY(accessUserPlaybackAllowed(cfg, QStringLiteral("viewer")));  // bit 1
        QVERIFY(accessUserPlaybackAllowed(cfg, QStringLiteral("boss")));    // auth-admin
        QVERIFY(accessUserPlaybackAllowed(cfg, QStringLiteral("nobody")));  // not listed
        QVERIFY(parseAccessUserCfg("<body><Other/></body>").isEmpty());

        QHash<QString, int> a{{kAuthModeKey, 2}};
        QVERIFY(accessUserCfgSupported(&a));
        a.insert(kAuthModeKey, 0);
        QVERIFY(!accessUserCfgSupported(&a));
    }
    void aiSummaryWire()
    {
        using namespace rl::bcfeatures;
        // 750 reply: boostAbility comma list.
        const QVariantMap boost = parseAiBoostInfo(
            "<body><AiBoostInfo version=\"1.1\"><AiBox><totalCapacity>8</totalCapacity><usedCapacity>2</usedCapacity>"
            "</AiBox><chnbits>15</chnbits><boostAbility>alarmTask, summaryReport,bogus,eventLog</boostAbility>"
            "</AiBoostInfo></body>");
        const QVariantMap br = boost.value("range").toMap();
        QCOMPARE(br.value("boostAbility").toStringList(),
                 QStringList({"alarmTask", "summaryReport", "eventLog"}));
        QCOMPARE(br.value("chnbits").toULongLong(), 15ull);
        QCOMPARE(br.value("aiBox").toMap().value("totalCapacity").toInt(), 8);
        QVERIFY(parseAiBoostInfo("<body><Other/></body>").isEmpty());
        const QVariantMap sri = parseSummaryReportInfo(
            "<body><SummaryReport version=\"1.1\"><ability>alarmSummary, alarmTypes</ability>"
            "<ability>alarmTrend,x</ability></SummaryReport></body>");
        QCOMPARE(sri.value("range").toMap().value("ability").toStringList(),
                 QStringList({"alarmSummary", "alarmTypes", "alarmTrend"}));
        QVERIFY(summaryReportStructured(sri));
        QVERIFY(!summaryReportStructured(parseSummaryReportInfo(
            "<body><SummaryReport><ability>alarmTrend</ability></SummaryReport></body>")));
        QHash<QString, int> a{{"AiBoost", 3}};
        QVERIFY(aiBoostSupported(&a));
        a.insert("AiBoost", 2);
        QVERIFY(!aiBoostSupported(&a));

        const QVariantMap f{{"queryParam", "alarmTypes"},
                            {"chnbits", 5},
                            {"start", "2026-12-14 00:00:00"},
                            {"end", "2026-12-20 23:59:59"},
                            {"devices", QVariantList{QVariantMap{{"uid", "U1"}, {"logicChnBitmap", 3}, {"channel", 0}},
                                                     QVariantMap{{"uid", ""}, {"logicChnBitmap", 1}, {"channel", 2}},
                                                     QVariantMap{{"uid", "U3"}, {"logicChnBitmap", 0}}}}};
        QCOMPARE(buildSummaryReportQuery(f),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><SummaryReport version=\"1.1\">"
                            "<queryParam>alarmTypes</queryParam><chnbits>5</chnbits>"
                            "<startTime>2026-12-14 00:00:00</startTime><endTime>2026-12-20 23:59:59</endTime>"
                            "<devices><deviceInfo><uid>U1</uid><logicChnBitmap>3</logicChnBitmap></deviceInfo>"
                            "<deviceInfo><channelID>2</channelID></deviceInfo></devices></SummaryReport></body>\n"));
        QVariantMap g = f;
        g.insert("devices", QVariantList{});
        QVERIFY(!buildSummaryReportQuery(g).contains("<devices>"));
        g.insert("queryParam", "weekly");
        QVERIFY(buildSummaryReportQuery(g).isEmpty());

        // 758 reply + merge.
        const QVariantMap q = parseSummaryReportQuery(
            "<body><alarmTypes><alarmInfo><type>people</type><dayStatistics>"
            "<dayInfo><day>2026-12-14</day><count>3</count><clipInfo>abc</clipInfo>"
            "<yoloLabels><label><id>1</id><count>2</count></label></yoloLabels></dayInfo>"
            "<dayInfo><day>2026-12-15</day><count>1</count></dayInfo></dayStatistics></alarmInfo>"
            "<alarmInfo><type>crossline1</type><dayStatistics><dayInfo><day>2026-12-14</day><count>2</count>"
            "</dayInfo></dayStatistics></alarmInfo>"
            "<alarmInfo><type>crossline2</type><dayStatistics><dayInfo><day>2026-12-14</day><count>4</count>"
            "<clipInfo>c2</clipInfo></dayInfo><dayInfo><day>2026-12-16</day><count>1</count></dayInfo>"
            "</dayStatistics></alarmInfo><alarmInfo><type></type></alarmInfo></alarmTypes></body>");
        const QVariantList raw = q.value("alarmTypes").toList();
        QCOMPARE(raw.size(), 4);
        QCOMPARE(raw.at(0).toMap().value("dayStatistics").toList().at(0).toMap().value("count").toInt(), 3);
        const QVariantList merged = mergeSummaryAlarmTypes(raw);
        // crossline1 / crossline2 both read "crossline0" (substring bit 26),
        // the empty type "none"; the crosslines fold after the plain ones.
        QCOMPARE(raw.at(1).toMap().value("type").toString(), QStringLiteral("crossline0"));
        QCOMPARE(raw.at(3).toMap().value("type").toString(), QStringLiteral("none"));
        QCOMPARE(merged.size(), 3);
        QCOMPARE(merged.at(2).toMap().value("type").toString(), QStringLiteral("crossline"));
        const QVariantList days = merged.at(2).toMap().value("dayStatistics").toList();
        QCOMPARE(days.size(), 2);
        QCOMPARE(days.at(0).toMap().value("count").toInt(), 6);
        QCOMPARE(days.at(0).toMap().value("clipInfo").toString(), QStringLiteral("c2")); // first non-empty
        QVERIFY(parseSummaryReportQuery("<body><x/></body>").isEmpty());
        QCOMPARE(summaryAlarmTypeName(QStringLiteral("dog_cat")), QStringLiteral("dogCat"));
        QCOMPARE(summaryAlarmTypeName(QStringLiteral("MD")), QStringLiteral("md"));
        QCOMPARE(summaryAlarmTypeName(QStringLiteral("intrude")), QStringLiteral("intrusion0"));
        QCOMPARE(summaryAlarmTypeName(QStringLiteral("nonmotorveh")), QStringLiteral("nonMotorVehicle"));
        QCOMPARE(summaryAlarmTypeName(QStringLiteral("face")), QStringLiteral("none"));      // no sdk name
        QCOMPARE(summaryAlarmTypeName(QStringLiteral("periodicClip")), QStringLiteral("none")); // "IO" hits too
        QCOMPARE(summaryAlarmTypeName(QStringLiteral("cry,sound")), QStringLiteral("sound"));

        // Labels from a base64 clipInfo.
        const QString clip = QString::fromLatin1(
            QByteArray(R"({"person":{"age":[{"value":"senior","count":2}],"hair":[{"value":"hairLong","count":"1"}],)"
                       R"("accessories":[{"value":"hat","count":1},{"value":"x"}],)"
                       R"("cloth":{"sleeveShort":{"red":3},"sleeveLong":{"red":0}}}})")
                .toBase64());
        const QVariantList labels = summaryClipLabels(clip);
        QCOMPARE(labels.size(), 4);
        QCOMPARE(labels.at(0).toMap().value("key").toString(), QStringLiteral("age:senior"));
        QCOMPARE(labels.at(1).toMap().value("count").toInt(), 1);
        QCOMPARE(labels.at(3).toMap().value("key").toString(), QStringLiteral("cloth:red:sleeveShort"));
        QVERIFY(summaryClipLabels(QStringLiteral("not base64 json")).isEmpty());

        const QVariantList slotList{QVariantMap{{"channel", 0}, {"uid", "A"}, {"state", "connect"}, {"subChannels", 2}},
                                    QVariantMap{{"channel", 1}, {"uid", ""}, {"state", "disconnect"}},
                                    QVariantMap{{"channel", 2}, {"uid", "C"}, {"state", "none"}, {"subChannels", 1}}};
        const QVariantList devs = summaryDeviceList(slotList, true);
        QCOMPARE(devs.size(), 2);
        QCOMPARE(devs.at(0).toMap().value("logicChnBitmap").toInt(), 3);
        QCOMPARE(devs.at(1).toMap().value("channel").toInt(), 2);
        QVERIFY(!summaryDeviceList(slotList, false).at(0).toMap().contains("channel"));
        QCOMPARE(summaryChannelBits(slotList), 3ull); // channel 2 is "none"

        // 516 with chnBit.
        QVariantMap open{{"mode", 4}, {"chnBit", 6}, {"desc", false}, {"alarmTypes", QVariantList{"people"}}};
        QVERIFY(buildEventLogOpen(open).contains("<chnbits>6</chnbits>"));
    }

    void accessUserChannelFilter()
    {
        using namespace rl::bcfeatures;
        const QVariantMap cfg = parseAccessUserCfg(
            "<body><AccessUserList><user><userId>v</userId><userLevel>0</userLevel><channelAbility>5</channelAbility>"
            "<ability>2</ability></user><user><userId>z</userId><channelAbility>0</channelAbility></user>"
            "</AccessUserList></body>");
        QCOMPARE(accessUserChannelAbility(cfg, QStringLiteral("v")), QStringLiteral("5"));
        QCOMPARE(accessUserChannelAbility(cfg, QStringLiteral("z")), QStringLiteral("0"));
        QVERIFY(accessUserChannelAbility(cfg, QStringLiteral("nobody")).isEmpty());
        // "101" padded to 4: channel 0 and 2.
        QVERIFY(channelAbilityAllows(QStringLiteral("5"), 4, 0));
        QVERIFY(!channelAbilityAllows(QStringLiteral("5"), 4, 1));
        QVERIFY(channelAbilityAllows(QStringLiteral("5"), 4, 2));
        QVERIFY(!channelAbilityAllows(QStringLiteral("5"), 4, 3));
        QVERIFY(!channelAbilityAllows(QStringLiteral("5"), 4, 4)); // p[-1]
        QVERIFY(!channelAbilityAllows(QStringLiteral("0"), 4, 0)); // "0" still filters
        // Longer than S: "10000" with S = 2 -> p[1] for channel 0 = '0'.
        QVERIFY(!channelAbilityAllows(QStringLiteral("16"), 2, 0));
        QVERIFY(channelAbilityAllows(QStringLiteral("16"), 2, 1));
    }

    void eventLogTypes()
    {
        // <eventLogVersion> bits -> range.alarmType.
        QHash<QString, int> a{{QStringLiteral("eventLogVersion"), (1 << 0) | (1 << 1) | (1 << 3) | (1 << 7)
                                                                     | (1 << 8) | (1 << 14) | (1 << 18)}};
        QCOMPARE(rl::bcfeatures::eventLogAlarmTypes(&a),
                 (QStringList{"md", "people", "animal", "nonMotorVehicle", "tamper"}));
        QVERIFY(!rl::bcfeatures::eventTypeListSupported(&a));
        a.insert(QStringLiteral("eventLogVersion"), 1 << 16);
        QVERIFY(rl::bcfeatures::eventTypeListSupported(&a));
        QVERIFY(rl::bcfeatures::eventLogAlarmTypes(nullptr).isEmpty());
        // Wire names -> JSON names, in the shared writer's order.
        QCOMPARE(rl::bcfeatures::eventLogRnTypes(QStringLiteral("people,MD")), (QStringList{"md", "people"}));
        QCOMPARE(rl::bcfeatures::eventLogRnTypes(QStringLiteral("dog_cat")), QStringList{"dogCat"});
        QCOMPARE(rl::bcfeatures::eventLogRnTypes(QStringLiteral("intrude,nonmotorveh")),
                 (QStringList{"nonMotorVehicle", "intrusion"}));
        QVERIFY(rl::bcfeatures::eventLogRnTypes(QStringLiteral("periodicClip")).isEmpty());
        QCOMPARE(rl::bcfeatures::parseEventTypeList(
                     "<body><ChannelEventTypeList><item><channelId>0</channelId><eventType><i>MD</i><i>people</i>"
                     "</eventType></item><item><channelId>1</channelId><eventType><i>people</i><i>vehicle</i>"
                     "</eventType></item></ChannelEventTypeList></body>"),
                 (QStringList{"md", "people", "vehicle"}));
        // Event log cover: desc 1, frames 1, 2, 3.
        const QDateTime t0(QDate(2026, 12, 21), QTime(10, 0, 0)), t1(QDate(2026, 12, 21), QTime(10, 0, 30));
        const QByteArray c = rl::bcfeatures::buildCoverPreview(3, -1, QStringLiteral("U1"), 1, t0, t1, true, {1, 2, 3});
        QVERIFY(c.contains("<channelId>3</channelId><uid>U1</uid><desc>1</desc><streamType>subStream</streamType>"));
        QVERIFY(c.contains("<frameList><frameNo>1</frameNo><frameNo>2</frameNo><frameNo>3</frameNo></frameList>"));
        QVERIFY(rl::bcfeatures::buildCoverPreview(3, -1, {}, 1, t0, t1).contains("<desc>0</desc>"));
    }
    void eventLogReplies()
    {
        const QVariantMap open = rl::bcfeatures::parseEventLogOpen(
            "<body><findEventLog version=\"1.1\"><handle>138</handle><maxEventCount>50</maxEventCount></findEventLog></body>");
        QCOMPARE(open.value(QStringLiteral("handle")).toInt(), 138);
        QCOMPARE(open.value(QStringLiteral("maxEventCount")).toInt(), 50);
        const QByteArray ev = "<eventLog><channelID>3</channelID><bHasRecFile>1</bHasRecFile><bEncrypted>0</bEncrypted>"
                              "<alarmType>md</alarmType><startTime><year>2026</year><month>12</month><day>21</day>"
                              "<hour>20</hour><minute>22</minute><second>55</second></startTime><endTime><year>2026</year>"
                              "<month>12</month><day>21</day><hour>20</hour><minute>23</minute><second>6</second>"
                              "</endTime></eventLog>";
        const QVariantMap page = rl::bcfeatures::parseEventLogPage(
            "<body><eventLogInfo version=\"1.1\"><handle>138</handle><bFinished>0</bFinished><eventLogList>" + ev
            + "</eventLogList></eventLogInfo></body>");
        QCOMPARE(page.value(QStringLiteral("finished")).toBool(), false);
        const QVariantList events = page.value(QStringLiteral("events")).toList();
        QCOMPARE(events.size(), 1);
        const QVariantMap e = events.first().toMap();
        QCOMPARE(e.value(QStringLiteral("channel")).toInt(), 3);
        QCOMPARE(e.value(QStringLiteral("alarmType")).toString(), QStringLiteral("md"));
        QCOMPARE(e.value(QStringLiteral("start")).toString(), QStringLiteral("2026-12-21 20:22:55"));
        QCOMPARE(e.value(QStringLiteral("end")).toString(), QStringLiteral("2026-12-21 20:23:06"));
        QVERIFY(e.value(QStringLiteral("hasRecFile")).toBool());
        QVERIFY(!e.contains(QStringLiteral("trackList")));
        // newStartTime is text and replaces startTime; no bFinished = not finished.
        const QVariantMap moved = rl::bcfeatures::parseEventLogPage(
            "<body><eventLogInfo version=\"1.1\"><eventLogList><eventLog><channelID>1</channelID>"
            "<startTime><year>2026</year><month>1</month><day>2</day><hour>3</hour><minute>4</minute><second>5</second>"
            "</startTime><newStartTime>2026-1-2 3:4:1</newStartTime></eventLog></eventLogList></eventLogInfo></body>");
        QCOMPARE(moved.value(QStringLiteral("finished")).toBool(), false);
        QCOMPARE(moved.value(QStringLiteral("events")).toList().first().toMap().value(QStringLiteral("start")).toString(),
                 QStringLiteral("2026-01-02 03:04:01"));

        // The lz4 + base64 form: literals only, then a back-reference.
        const QByteArray raw = "<eventLogList>" + ev + "</eventLogList>";
        QByteArray block;
        block.append(char(0xF0));
        for (qsizetype n = raw.size() - 15;; n -= 255) {
            block.append(char(qMin<qsizetype>(n, 255)));
            if (n < 255)
                break;
        }
        block.append(raw);
        QCOMPARE(rl::bcfeatures::lz4BlockDecode(block, int(raw.size())), raw);
        const QByteArray rep = QByteArray::fromHex("1f610100ff04"); // "a", then 4+15+255+4 copies 1 back
        QCOMPARE(rl::bcfeatures::lz4BlockDecode(rep + QByteArray::fromHex("10") + "b", 1 + 278 + 1),
                 QByteArray(279, 'a') + "b");
        const QVariantMap c = rl::bcfeatures::parseEventLogPage(
            "<body><eventLogInfo version=\"1.1\"><handle>1</handle><bFinished>1</bFinished><compressedEventLog "
            "algorithm=\"lz4\" encoding=\"base64\"><rawSize>" + QByteArray::number(raw.size()) + "</rawSize><data>"
            + block.toBase64() + "</data></compressedEventLog></eventLogInfo></body>");
        QCOMPARE(c.value(QStringLiteral("events")).toList().size(), 1);
        QVERIFY(c.value(QStringLiteral("finished")).toBool());
    }
    void eventLogBrief()
    {
        QVERIFY(rl::bcfeatures::buildEventLogBrief({{QStringLiteral("start"), QStringLiteral("2026-12-19 00:00:00")},
                                                    {QStringLiteral("end"), QStringLiteral("2026-12-21 23:59:59")}})
                    .contains("<EventLogBrief version=\"1.1\"><logType>1</logType><startTime><year>2026</year>"));
        QVERIFY(rl::bcfeatures::buildEventLogBrief({}).contains("<endTime><year>0</year>"));
        const QVariantMap b = rl::bcfeatures::parseEventLogBrief(
            "<body><EventLogBrief version=\"1.1\"><mdCount>48</mdCount><peopleCount>69</peopleCount>"
            "<nonmotorvehCount>3</nonmotorvehCount><unlockCount>9</unlockCount>"
            "<deviceStatistics><device><channelID>0</channelID><eventCount>30</eventCount></device>"
            "<device><channelID>6</channelID><eventCount>306</eventCount></device></deviceStatistics>"
            "<dailyEventCounts><eventCount>196</eventCount><eventCount>133</eventCount></dailyEventCounts>"
            "</EventLogBrief></body>");
        QCOMPARE(b.value(QStringLiteral("counts")).toMap().value(QStringLiteral("peopleCount")).toInt(), 69);
        QCOMPARE(b.value(QStringLiteral("counts")).toMap().value(QStringLiteral("nonMotorVehicleCount")).toInt(), 3);
        QVERIFY(!b.value(QStringLiteral("counts")).toMap().contains(QStringLiteral("unlockCount")));
        QCOMPARE(b.value(QStringLiteral("counts")).toMap().size(), 3);
        QCOMPARE(b.value(QStringLiteral("devices")).toList().size(), 2);
        QCOMPARE(b.value(QStringLiteral("daily")).toList().value(1).toInt(), 133);
        QHash<QString, int> a{{QStringLiteral("logVersion"), 15}};
        QVERIFY(rl::bcfeatures::eventLogSupported(&a));
        QVERIFY(rl::bcfeatures::eventLogBriefSupported(&a));
        a[QStringLiteral("logVersion")] = 1;
        QVERIFY(!rl::bcfeatures::eventLogBriefSupported(&a));
        a[QStringLiteral("logversion")] = 14;
        a.remove(QStringLiteral("logVersion"));
        QVERIFY(!rl::bcfeatures::eventLogSupported(&a));
    }
};

QTEST_MAIN(TestFeatures)
#include "test_features.moc"
