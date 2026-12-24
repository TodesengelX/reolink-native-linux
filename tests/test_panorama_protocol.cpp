#include "protocol/BaichuanPanorama.h"
#include "protocol/BaichuanPtz.h"
#include "protocol/ReolinkApi.h"

#include <QTemporaryDir>
#include <QtTest>

using namespace rl::bcpano;

namespace {
QByteArray report(const QByteArray &inner)
{
    return "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<panoramaStitchControl version=\"1.1\">\n"
           + inner + "</panoramaStitchControl>\n</body>\n";
}

QByteArray readAll(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}
} // namespace

class TestPanoramaProtocol : public QObject
{
    Q_OBJECT

private slots:
    void gate()
    {
        // <ptzControl> bit 18, lens records first.
        const QHash<QString, int> item{ { "ptzControl", 0x40000 },
                                        { "@subItems", 2 },
                                        { "@sub1.ptzControl", 0x100000 } };
        const auto a = rl::bcptz::calibrationAbilities(item, {}, false);
        QVERIFY(a.panoramaStitch);
        QCOMPARE(a.lensPanoramaStitch, (QVector<bool>{ true, false })); // lens 0 inherits
        rl::api::ChannelCaps caps;
        caps.lensPtz.resize(2);
        rl::bcptz::applyCalibrationAbilities(item, {}, false, caps);
        QVERIFY(caps.ptzPanoramaStitch);
        QVERIFY(caps.lensPtz[0].panoramaStitch && !caps.lensPtz[1].panoramaStitch);
        QVERIFY(!rl::bcptz::calibrationAbilities({ { "ptzControl", 229504 } }, {}, false).panoramaStitch);
        // The lens's record behind an NVR, the channel's for -1, a lens with
        // no sub channel, or any lens of a standalone IPC.
        caps.ptzPanoramaStitch = false;
        caps.lensPtz[0].panoramaStitch = true;
        QVERIFY(stitchSupported(caps, 0));
        QVERIFY(!stitchSupported(caps, 1));
        QVERIFY(!stitchSupported(caps, -1));
        QVERIFY(!stitchSupported(caps, 2));
        // Lens 2 and up read the channel record (only sub channels 0/1 have one).
        caps.lensPtz.resize(3);
        caps.lensPtz[2].panoramaStitch = true;
        QVERIFY(!stitchSupported(caps, 2));
        caps.ptzPanoramaStitch = true;
        caps.lensPtz[2].panoramaStitch = false;
        QVERIFY(stitchSupported(caps, 2));
        caps.ptzPanoramaStitch = false;
        caps.lensPtz.resize(2);
        caps.hostIsIpc = true;
        QVERIFY(!stitchSupported(caps, 0));
        caps.ptzPanoramaStitch = true;
        QVERIFY(stitchSupported(caps, 1));
    }

    void requests()
    {
        QCOMPARE(controlXml(Action::Start),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n"
                            "<panoramaStitchControl version=\"1.1\">\n<action>start</action>\n"
                            "</panoramaStitchControl>\n</body>\n"));
        QVERIFY(controlXml(Action::Stop).contains("\n<action>stop</action>\n"));
        QVERIFY(controlXml(Action::SetLocation).isEmpty());
        QCOMPARE(setLocationXml({ 10, 20, 3000, 400 }, "/data/pano/meta&1.json", 77),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n"
                            "<panoramaStitchControl version=\"1.1\">\n<action>setLocation</action>\n"
                            "<location>\n<xpos>10</xpos>\n<ypos>20</ypos>\n<height>400</height>\n"
                            "<width>3000</width>\n</location>\n<stitchParam>\n"
                            "<fileName>meta&amp;1.json</fileName>\n<fileSize>77</fileSize>\n"
                            "</stitchParam>\n</panoramaStitchControl>\n</body>\n"));
        QVERIFY(setLocationXml({}, "C:\\x\\m.json", 1).contains("<fileName>m.json</fileName>"));
        // "&#x...;" stays an entity, other '&' / quotes encode.
        QVERIFY(setLocationXml({}, "/a/p&#x41;'q&r.json", 1)
                    .contains("<fileName>p&#x41;&apos;q&amp;r.json</fileName>"));
        QVERIFY(setLocationXml({}, "/a/p&#x", 1).contains("<fileName>p&#x</fileName>"));
        QVERIFY(setLocationXml({}, "/data/pano/", 1).isEmpty()); // no base name
        QVERIFY(setLocationXml({}, "", 1).isEmpty());
        // <inputId> = subChannel.
        QCOMPARE(extensionXml(3, 1, true),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<Extension version=\"1.1\">\n"
                            "    <binaryData>1</binaryData>\n    <channelId>3</channelId>\n"
                            "    <inputId>1</inputId>\n</Extension>\n"));
        QCOMPARE(extensionXml(0, -1, false),
                 QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<Extension version=\"1.1\">\n"
                            "    <channelId>0</channelId>\n</Extension>\n"));
        const QByteArray ext = extensionXml(0, -1, true);
        QCOMPARE(uploadPieceBytes(int(ext.size())), 11976 - int(ext.size()));
        QCOMPARE(uploadPieceBytes(11976), 0);
    }

    void reportParsing()
    {
        auto r = parseFileReport(report("<fileType>image</fileType>\n<fileSize>1234</fileSize>\n"
                                        "<seqNo>3</seqNo>\n<fileName>p3.jpg</fileName>\n"));
        QVERIFY(r);
        QCOMPARE(r->fileType, int(FileImage));
        QCOMPARE(r->fileSize, 1234);
        QCOMPARE(r->seqNo, 3);
        QCOMPARE(r->fileName, QStringLiteral("p3.jpg"));
        QCOMPARE(r->status, int(StatusNone));
        // The element at the top works too; tags and words by prefix, any case.
        r = parseFileReport("<PanoramaStitchControl><FILETYPE>stitchParamX</FILETYPE><fileSize>0</fileSize>"
                            "</PanoramaStitchControl>");
        QVERIFY(r && r->fileType == FileStitchParam && r->fileSize == 0);
        r = parseFileReport(report("<status>Failed</status>"));
        QVERIFY(r && r->status == StatusFailed && r->finished);
        r = parseFileReport(report("<status>success</status>"));
        QVERIFY(r && r->status == StatusSuccess);
        // Trimmed, inner runs as one space.
        r = parseFileReport(report("<fileType> image </fileType><fileSize>1</fileSize>"
                                   "<fileName>  pano   1.jpg </fileName>"));
        QVERIFY(r);
        QCOMPARE(r->fileName, QStringLiteral("pano 1.jpg"));
        QVERIFY(parseFileReport(report("<seqNo>0</seqNo>")));       // a seqNo alone
        QVERIFY(!parseFileReport(report("<seqNo>-1</seqNo>")));     // nothing usable
        QVERIFY(!parseFileReport(report("<fileName>a</fileName>")));
        QVERIFY(!parseFileReport(report("<fileType>image</fileType>")));    // no size
        QVERIFY(!parseFileReport(report("<fileSize>5</fileSize>")));        // no type
        QVERIFY(!parseFileReport(report("<fileType>image</fileType><fileSize>-1</fileSize>")));
        QVERIFY(!parseFileReport(report("<fileType>video</fileType><fileSize>5</fileSize>")));
        QVERIFY(!parseFileReport(report("<status>done</status>")));
        QVERIFY(!parseFileReport(report("<fileType>image</fileType><fileSize>5x</fileSize>")));
        QVERIFY(!parseFileReport(report("<fileType>image</fileType><fileSize>1234567890123</fileSize>")));
        QVERIFY(!parseFileReport("<body><other/></body>"));
        QVERIFY(!parseFileReport("<reply/>"));
        // JSON shape.
        const QVariantMap fin = reportJson(FileNone, -1, -1, StatusFailed, true, {});
        QCOMPARE(fin.value("status").toString(), QStringLiteral("failed"));
        QVERIFY(fin.value("finished").toBool());
        QCOMPARE(fin.value("seqNo").toInt(), -1);
        QVERIFY(!fin.contains("fileType") && !fin.contains("fileSize") && !fin.contains("savedFilePath"));
        QCOMPARE(reportJson(FileNone, -1, -1, 7, true, {}).value("status").toString(), QStringLiteral("unknown"));
    }

    void textRules()
    {
        // On the raw text: only 0x20 and 0x09-0x0d count, entities decode
        // after condensing, CDATA stays verbatim.
        QCOMPARE(tinyXmlText(QStringLiteral(" \t a \n\r b \v")), QStringLiteral("a b"));
        QCOMPARE(tinyXmlText(QStringLiteral("a\u00a0\u00a0b")), QStringLiteral("a\u00a0\u00a0b"));
        QCOMPARE(tinyXmlText(QStringLiteral("a&#32;&#32;b")), QStringLiteral("a  b"));
        QCOMPARE(tinyXmlText(QStringLiteral("&lt;x&gt; &amp;")), QStringLiteral("<x> &"));
        QCOMPARE(tinyXmlText(QStringLiteral("<![CDATA[  a   b ]]>")), QStringLiteral("  a   b "));
        auto r = parseFileReport(report("<fileType>image</fileType><fileSize>1</fileSize>"
                                        "<fileName> a&#32;&#32;b.jpg </fileName>"));
        QVERIFY(r);
        QCOMPARE(r->fileName, QStringLiteral("a  b.jpg"));
        QVERIFY(kotlinIsBlank(QString()));
        QVERIFY(kotlinIsBlank(QStringLiteral(" \t\n\u00a0\u2007\u3000\u001f")));
        QVERIFY(!kotlinIsBlank(QStringLiteral(" a ")));
        QVERIFY(!kotlinIsBlank(QStringLiteral("\u200b"))); // ZWSP is Cf, not a space
        // The top-level "images" array size.
        QTemporaryDir dir;
        const auto write = [&](const char *name, const QByteArray &data) {
            QFile f(dir.filePath(name));
            f.open(QIODevice::WriteOnly);
            f.write(data);
            return f.fileName();
        };
        QCOMPARE(expectedImageCount(write("a.json", R"({"images":[{},{},{}],"x":1})")), 3);
        QCOMPARE(expectedImageCount(write("b.json", R"({"images":{}})")), 0);
        QCOMPARE(expectedImageCount(write("c.json", "not json")), 0);
        QCOMPARE(expectedImageCount(dir.filePath("missing.json")), 0);
    }

    void receiverFiles()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString save = dir.path() + "/pano";
        Receiver rx(save);
        // The start's empty 200: taken (once).
        rx.feedXml(200, {});
        rx.feedXml(200, {});
        auto ev = rx.takeEvents();
        QCOMPARE(ev.size(), 1);
        QCOMPARE(ev[0].kind, Receiver::Event::Started);
        QVERIFY(rx.acked());
        // An image of 10 bytes in two binary chunks; bytes past the size drop.
        rx.feedXml(300, report("<fileType>image</fileType><fileSize>10</fileSize><seqNo>0</seqNo>"
                               "<fileName>img0.jpg</fileName>"));
        QVERIFY(rx.takeEvents().isEmpty());
        rx.feedBinary(300, "01234");
        QVERIFY(rx.takeEvents().isEmpty());
        rx.feedBinary(300, "56789XYZ");
        ev = rx.takeEvents();
        QCOMPARE(ev.size(), 1);
        QCOMPARE(ev[0].kind, Receiver::Event::Report);
        const QString img = save + "/img0.jpg";
        QCOMPARE(ev[0].report.value("savedFilePath").toString(), img);
        QCOMPARE(ev[0].report.value("fileType").toString(), QStringLiteral("image"));
        QCOMPARE(ev[0].report.value("fileSize").toInt(), 10);
        QCOMPARE(ev[0].report.value("seqNo").toInt(), 0);
        QCOMPARE(ev[0].report.value("status").toString(), QStringLiteral("success"));
        QVERIFY(!ev[0].report.value("finished").toBool());
        QCOMPARE(readAll(img), QByteArray("0123456789"));
        // Binary with no open file (a file boundary): nothing happens.
        rx.feedBinary(300, "junk");
        QVERIFY(rx.takeEvents().isEmpty());
        // Unnamed stitch parameters: generated name, always .json; a path
        // in the name stays inside saveDir (our deviation).
        rx.feedXml(300, report("<fileType>stitchParam</fileType><fileSize>2</fileSize><seqNo>4</seqNo>"));
        rx.feedBinary(200, "{}");
        ev = rx.takeEvents();
        QCOMPARE(ev.size(), 1);
        QCOMPARE(ev[0].report.value("savedFilePath").toString(), save + "/panorama_stitchParam_4.json");
        QCOMPARE(ev[0].report.value("fileType").toString(), QStringLiteral("stitchParam"));
        rx.feedXml(300, report("<fileType>stitchParam</fileType><fileSize>1</fileSize>"
                               "<fileName>../../etc/cfg.txt</fileName>"));
        rx.feedBinary(300, "x");
        ev = rx.takeEvents();
        QCOMPARE(ev.size(), 1);
        QCOMPARE(ev[0].report.value("savedFilePath").toString(), save + "/cfg.json");
        // No seqNo, no name: the counter numbers it.
        rx.feedXml(300, report("<fileType>image</fileType><fileSize>0</fileSize>"));
        ev = rx.takeEvents();
        QCOMPARE(ev.size(), 1); // an empty file is reported at once
        QCOMPARE(ev[0].report.value("savedFilePath").toString(), save + "/panorama_image_1.jpg");
        QVERIFY(QFile::exists(save + "/panorama_image_1.jpg"));
        // The terminal 301 marker ends it with success.
        rx.feedXml(301, {});
        ev = rx.takeEvents();
        QCOMPARE(ev.size(), 1);
        QVERIFY(ev[0].report.value("finished").toBool());
        QCOMPARE(ev[0].report.value("status").toString(), QStringLiteral("success"));
        QVERIFY(rx.done());
        rx.feedXml(300, report("<status>failed</status>")); // stale now
        QVERIFY(rx.takeEvents().isEmpty());
    }

    void receiverEnds()
    {
        QTemporaryDir dir;
        // A status report ends the session with that status.
        {
            Receiver rx(dir.path());
            rx.feedXml(200, {});
            rx.takeEvents();
            rx.feedXml(300, report("<status>failed</status>"));
            const auto ev = rx.takeEvents();
            QCOMPARE(ev.size(), 1);
            QCOMPARE(ev[0].report.value("status").toString(), QStringLiteral("failed"));
            QVERIFY(ev[0].report.value("finished").toBool() && rx.done());
        }
        // 301 with the last (empty) file: its report, then the finish.
        {
            Receiver rx(dir.path());
            rx.feedXml(301, report("<fileType>image</fileType><fileSize>0</fileSize><seqNo>9</seqNo>"));
            const auto ev = rx.takeEvents();
            QCOMPARE(ev.size(), 2);
            QVERIFY(!ev[0].report.value("finished").toBool());
            QVERIFY(ev[1].report.value("finished").toBool());
        }
        // 301 with an unreadable report, or a seqNo alone: finished success.
        {
            Receiver rx(dir.path());
            rx.feedXml(301, "<body><x/></body>");
            QCOMPARE(rx.takeEvents().value(0).report.value("status").toString(), QStringLiteral("success"));
        }
        {
            Receiver rx(dir.path());
            rx.feedXml(300, report("<seqNo>2</seqNo>"));
            QVERIFY(rx.takeEvents().isEmpty() && !rx.done());
            rx.feedXml(301, report("<seqNo>3</seqNo>"));
            QVERIFY(rx.done());
        }
        // Before the start was taken, a bad reply fails the start itself.
        {
            Receiver rx(dir.path());
            rx.feedXml(400, {});
            const auto ev = rx.takeEvents();
            QCOMPARE(ev.size(), 1);
            QCOMPARE(ev[0].kind, Receiver::Event::StartFailed);
            QCOMPARE(ev[0].code, 400);
        }
        {
            Receiver rx(dir.path());
            rx.feedXml(300, {}); // empty 300 before the ack: 400
            QCOMPARE(rx.takeEvents().value(0).code, 400);
        }
        {
            Receiver rx(dir.path());
            rx.feedXml(300, "<body><junk/></body>");
            QCOMPARE(rx.takeEvents().value(0).kind, Receiver::Event::StartFailed);
        }
        // After it was taken, the same ends the stream with failed.
        {
            Receiver rx(dir.path());
            rx.feedXml(200, {});
            rx.takeEvents();
            rx.feedXml(300, {});
            const auto ev = rx.takeEvents();
            QCOMPARE(ev.size(), 1);
            QCOMPARE(ev[0].report.value("status").toString(), QStringLiteral("failed"));
        }
        {
            Receiver rx(dir.path());
            rx.feedXml(200, {});
            rx.feedXml(500, {});
            const auto ev = rx.takeEvents();
            QCOMPARE(ev.size(), 2);
            QCOMPARE(ev[1].report.value("status").toString(), QStringLiteral("failed"));
        }
        // A bad binary status in the middle of a file: failed.
        {
            Receiver rx(dir.path());
            rx.feedXml(300, report("<fileType>image</fileType><fileSize>4</fileSize><seqNo>1</seqNo>"));
            rx.feedBinary(404, "ab");
            const auto ev = rx.takeEvents();
            QCOMPARE(ev.size(), 1);
            QVERIFY(ev[0].report.value("finished").toBool());
            QCOMPARE(ev[0].report.value("status").toString(), QStringLiteral("failed"));
        }
        // No saveDir: failed at the first file.
        {
            Receiver rx(QString{});
            rx.feedXml(300, report("<fileType>image</fileType><fileSize>4</fileSize>"));
            QCOMPARE(rx.takeEvents().value(0).report.value("status").toString(), QStringLiteral("failed"));
        }
    }
};

QTEST_GUILESS_MAIN(TestPanoramaProtocol)
#include "test_panorama_protocol.moc"
