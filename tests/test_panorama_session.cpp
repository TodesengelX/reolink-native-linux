#include "device/PanoramaSession.h"
#include "device/PanoramaStore.h"
#include "protocol/BaichuanPtz.h"

#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using namespace rl;

namespace {

QByteArray sweepParam(int n)
{
    QJsonArray imgs;
    for (int i = 0; i < n; ++i) {
        imgs.append(QJsonObject{
            { QStringLiteral("width"), 320 },
            { QStringLiteral("height"), 240 },
            { QStringLiteral("filename"), QStringLiteral("pano_%1_7.jpg").arg(100 * i) },
            { QStringLiteral("sequence"), i + 1 },
            { QStringLiteral("p_steps"), 100 * i },
            { QStringLiteral("t_steps"), 7 },
            { QStringLiteral("hfov"), 60.0 },
            { QStringLiteral("yaw"), -15.0 * (n - 1) + 30.0 * i },
            { QStringLiteral("pitch"), 0.0 },
            { QStringLiteral("roll"), 0.0 },
        });
    }
    QJsonObject root{ { QStringLiteral("images"), imgs }, { QStringLiteral("mirror"), 0 },
                      { QStringLiteral("flip"), 0 } };
    return QJsonDocument(root).toJson();
}

QString writeFile(const QString &path, const QByteArray &bytes)
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly))
        return {};
    f.write(bytes);
    return path;
}

QString writePicture(const QString &dir, int i)
{
    QImage img(320, 240, QImage::Format_RGB32);
    img.fill(QColor::fromHsv((i * 70) % 360, 200, 220));
    QPainter p(&img);
    for (int x = 0; x < 320; x += 40)
        p.drawLine(x, 0, x, 239);
    p.end();
    const QString path = dir + QStringLiteral("/pano_%1_7.jpg").arg(100 * i);
    img.save(path, "JPG", 90);
    return path;
}

QVariantMap fileReport(const QString &type, int seq, const QString &path)
{
    return { { QStringLiteral("seqNo"), seq },
             { QStringLiteral("fileType"), type },
             { QStringLiteral("fileSize"), int(QFileInfo(path).size()) },
             { QStringLiteral("savedFilePath"), path },
             { QStringLiteral("status"), QStringLiteral("success") },
             { QStringLiteral("finished"), false } };
}

QVariantMap finishedReport(const QString &status = QStringLiteral("success"))
{
    return { { QStringLiteral("seqNo"), -1 }, { QStringLiteral("status"), status },
             { QStringLiteral("finished"), true } };
}

// Jobs inline: the session's answers still come through the event loop.
PanoramaSessions::Executor inlineExecutor()
{
    return [](std::function<void()> job) { job(); };
}

QStringList eventTypes(const QSignalSpy &spy)
{
    QStringList out;
    for (const auto &args : spy)
        out << args.at(3).toString();
    return out;
}

} // namespace

class TestPanoramaSession : public QObject
{
    Q_OBJECT
private slots:
    void storageLayout()
    {
        QTemporaryDir dir;
        PanoramaStore store(dir.path());
        QCOMPARE(PanoramaStore::safeDeviceName(QStringLiteral("  ")), QStringLiteral("unknown_device"));
        QCOMPARE(PanoramaStore::safeDeviceName(QStringLiteral("ab:c/d e.f-g_h")), QStringLiteral("ab_c_d_e.f-g_h"));
        const PanoramaKey key{ QStringLiteral("host7"), 3, 1 };
        QCOMPARE(store.resultSessionDir(key), dir.path() + QStringLiteral("/panorama/host7/3/1"));
        QCOMPARE(store.processSessionBaseDir(key), dir.path() + QStringLiteral("/panorama_process/host7/3/1"));
        QCOMPARE(panoramaDeviceName(7), QStringLiteral("host7"));

        const QString p1 = store.prepareProcessSessionDir(key, 1);
        QCOMPARE(p1, dir.path() + QStringLiteral("/panorama_process/host7/3/1/1"));
        QVERIFY(QFileInfo(p1).isDir());
        writeFile(p1 + QStringLiteral("/a.jpg"), "x");
        // A new token clears the session's old folders.
        const QString p2 = store.prepareProcessSessionDir(key, 2);
        QVERIFY(!QFileInfo::exists(p1));
        QVERIFY(store.isProcessSessionDir(key, p2));
        QVERIFY(!store.isProcessSessionDir(key, store.processSessionBaseDir(key))); // strictly below
        QVERIFY(store.isProcessFile(key, p2, p2 + QStringLiteral("/x.jpg")));
        QVERIFY(!store.isProcessFile(key, p2, p2 + QStringLiteral("/../../x.jpg")));
        QVERIFY(!store.isProcessFile(key, p2, dir.path() + QStringLiteral("/x.jpg")));
        QVERIFY(!store.deleteProcessSessionDir(key, dir.path())); // rejected
        QVERIFY(store.deleteProcessSessionDir(key, p2));
        QVERIFY(!QFileInfo::exists(p2));
    }

    void resultStore()
    {
        QTemporaryDir dir;
        PanoramaStore store(dir.path());
        const PanoramaKey key{ QStringLiteral("host1"), 0, 0 };
        QVERIFY(!store.read(key));
        const QString proc = store.prepareProcessSessionDir(key, 5);
        QImage img(64, 16, QImage::Format_RGB32);
        img.fill(Qt::red);
        const QString jpg = proc + QStringLiteral("/panorama_stream_1.jpg");
        QVERIFY(img.save(jpg, "JPG"));
        const QString meta = writeFile(proc + QStringLiteral("/panorama_stream_1.metadata.json"), "{\"a\":1}");

        // Outside the work folder: refused.
        const QString outside = writeFile(dir.path() + QStringLiteral("/o.jpg"), "x");
        QString error;
        QVERIFY(!store.commit(key, proc, { outside, 64, 16, {}, 0, 0, 0 }, &error));
        QCOMPARE(error, QStringLiteral("generated panorama result is outside process directory"));

        const auto r = store.commit(key, proc, { jpg, 64, 16, meta, 7, 20, 16 }, &error);
        QVERIFY2(r, qPrintable(error));
        QVERIFY(r->imagePath.startsWith(store.resultSessionDir(key) + QStringLiteral("/panorama_result_")));
        QVERIFY(r->imagePath.endsWith(QStringLiteral(".jpg")));
        QVERIFY(r->metadataPath.contains(QStringLiteral("/panorama_metadata_")));
        QCOMPARE(r->metadataFileSize, 7); // the copy's size
        const auto back = store.read(key);
        QVERIFY(back);
        QCOMPARE(back->imagePath, r->imagePath);
        QCOMPARE(back->roiWidth, 20);
        QCOMPARE(back->width, 64);

        // A second commit replaces the first and deletes its files.
        const auto r2 = store.commit(key, proc, { jpg, 0, 0, {}, 0, 0, 0 }, &error);
        QVERIFY(r2);
        QVERIFY(!QFileInfo::exists(r->imagePath));
        QVERIFY(!QFileInfo::exists(r->metadataPath));
        const auto back2 = store.read(key);
        QVERIFY(back2);
        QCOMPARE(back2->metadataPath, QString());
        QCOMPARE(back2->width, 64); // size <= 0: read from the picture
        QCOMPARE(back2->height, 16);

        // Gone picture: no result.
        QFile::remove(r2->imagePath);
        QVERIFY(!store.read(key));
        QVERIFY(store.deleteSession(key));
        QVERIFY(!QFileInfo::exists(store.resultSessionDir(key)));
    }

    void displayLayout()
    {
        // Wider than the view by more than 150 px: scrolls.
        auto l = panoramaDisplayLayout(280, 80, 4000, 400);
        QVERIFY(l.valid && l.scrollable);
        QCOMPARE(l.displayWidth, 800.0);
        QCOMPARE(l.displayHeight, 80.0);
        QCOMPARE(l.maxScroll, 520.0);
        QCOMPARE(l.baseLeft, 0.0);
        // Over by 0 < d <= 150: fitted to the width, centred vertically.
        l = panoramaDisplayLayout(280, 80, 1000, 200); // 400 at height, over by 120
        QVERIFY(!l.scrollable);
        QCOMPARE(l.displayWidth, 280.0);
        QCOMPARE(l.displayHeight, 56.0);
        QCOMPARE(l.baseTop, 12.0);
        // Narrower: centred.
        l = panoramaDisplayLayout(280, 80, 200, 200);
        QCOMPARE(l.displayWidth, 80.0);
        QCOMPARE(l.baseLeft, 100.0);
        QVERIFY(!panoramaDisplayLayout(0, 80, 10, 10).valid);
    }

    void tapMapping()
    {
        // Pixel = round(x / displayW * width), clamped; box = the ROI centred
        // there.
        auto p = panoramaLocationPoint(400, 40, 800, 80, QSize(4000, 400), QSize(600, 400));
        QVERIFY(p);
        QCOMPARE(p->x, 2000 - 300);
        QCOMPARE(p->y, 200 - 200);
        QCOMPARE(p->width, 600);
        QCOMPARE(p->height, 400);
        // No ROI: both sides fall back to the picture's height.
        p = panoramaLocationPoint(0, 0, 800, 80, QSize(4000, 400), QSize());
        QCOMPARE(p->width, 400);
        QCOMPARE(p->height, 400);
        QCOMPARE(p->x, -200);
        QCOMPARE(p->y, -200);
        // Past the edge: clamped to the last pixel.
        p = panoramaLocationPoint(900, 90, 800, 80, QSize(4000, 400), QSize(100, 50));
        QCOMPARE(p->x, 3999 - 50);
        QCOMPARE(p->y, 399 - 25);
        // Rounding half up.
        p = panoramaLocationPoint(1, 0, 8, 80, QSize(4, 400), QSize(2, 2)); // 0.5 -> 1
        QCOMPARE(p->x, 1 - 1);
        QVERIFY(!panoramaLocationPoint(1, 1, 0, 80, QSize(4, 4), QSize()));
    }

    void busyState()
    {
        QCOMPARE(panoramaBusyState(bcptz::TaskPanoramaSelfChecking, true), QStringLiteral("selfChecking"));
        QCOMPARE(panoramaBusyState(bcptz::TaskPanoramaSelfChecking, false), QStringLiteral("thirdParty"));
        QCOMPARE(panoramaBusyState(bcptz::TaskPanoramaGenerating, true), QStringLiteral("generating"));
        QCOMPARE(panoramaBusyState(bcptz::TaskPanoramaGenerating, false), QStringLiteral("thirdParty"));
        QCOMPARE(panoramaBusyState(bcptz::TaskNone, true), QStringLiteral("generating"));
        QCOMPARE(panoramaBusyState(bcptz::TaskNone, false), QString());
        QCOMPARE(panoramaBusyState(bcptz::TaskSelfChecking, true), QString());
    }

    void progressPercent()
    {
        QCOMPARE((PanoramaSessions::Progress{ 0, 0 }.percent()), 0);
        QCOMPARE((PanoramaSessions::Progress{ 1, 3 }.percent()), 33);
        QCOMPARE((PanoramaSessions::Progress{ 3, 3 }.percent()), 99); // 100 only on completion
    }

    void fullSession()
    {
        QTemporaryDir dir;
        PanoramaSessions sessions(PanoramaStore(dir.path()), nullptr, inlineExecutor());
        QSignalSpy spy(&sessions, &PanoramaSessions::sessionEvent);
        const PanoramaKey key{ QStringLiteral("host2"), 1, 0 };
        const auto token = sessions.startLocal(key);
        QVERIFY(token.value > 0);
        QVERIFY(sessions.isLocalSession(key));
        QVERIFY(sessions.isCurrent(key, token.value));
        QCOMPARE(*sessions.state(key), PanoramaSessions::WaitingDeviceReport);

        // A picture before the stitch parameters waits (progress 0 / 0).
        QStringList pics;
        for (int i = 0; i < 3; ++i)
            pics << writePicture(token.processDir, i);
        sessions.consumeReport(key, fileReport(QStringLiteral("image"), 1, pics[0]));
        QCOMPARE(*sessions.state(key), PanoramaSessions::ReceivingDeviceReport);
        QCOMPARE(sessions.progress(key)->expected, 0);
        const QString cfg = writeFile(token.processDir + QStringLiteral("/panorama_stitchParam_1.json"),
                                      sweepParam(3));
        sessions.consumeReport(key, fileReport(QStringLiteral("stitchParam"), -1, cfg));
        sessions.consumeReport(key, fileReport(QStringLiteral("image"), 2, pics[1]));
        sessions.consumeReport(key, fileReport(QStringLiteral("image"), 2, pics[1])); // duplicate
        sessions.consumeReport(key, fileReport(QStringLiteral("image"), 3, pics[2]));
        QTRY_COMPARE(sessions.progress(key)->submitted, 3);
        QCOMPARE(sessions.progress(key)->expected, 3);
        QVERIFY(!sessions.hasCompletedDeviceReport(key)); // the device hasn't finished
        sessions.consumeReport(key, finishedReport());
        QTRY_VERIFY(eventTypes(spy).contains(QStringLiteral("completed")));
        QVERIFY(!sessions.state(key)); // destroyed
        QVERIFY(!QFileInfo::exists(token.processDir));
        const auto stored = sessions.store().read(key);
        QVERIFY(stored);
        QVERIFY(stored->width > 0 && stored->height > 0);
        QVERIFY(!stored->metadataPath.isEmpty());
        QVERIFY(stored->roiWidth > 0);
        const QVariantMap done = spy.last().at(4).toMap();
        QCOMPARE(done.value(QStringLiteral("imagePath")).toString(), stored->imagePath);
        QCOMPARE(eventTypes(spy).first(), QStringLiteral("started"));
    }

    void failures()
    {
        QTemporaryDir dir;
        PanoramaSessions sessions(PanoramaStore(dir.path()), nullptr, inlineExecutor());
        QSignalSpy spy(&sessions, &PanoramaSessions::sessionEvent);
        const PanoramaKey key{ QStringLiteral("host3"), 0, 1 };

        // A failed report.
        auto t = sessions.startLocal(key);
        sessions.consumeReport(key, finishedReport(QStringLiteral("failed")));
        QCOMPARE(spy.last().at(3).toString(), QStringLiteral("failed"));
        QCOMPARE(spy.last().at(4).toMap().value(QStringLiteral("message")).toString(),
                 QStringLiteral("device panorama stitch failed"));
        QVERIFY(!sessions.state(key));

        // A file outside the work folder.
        t = sessions.startLocal(key);
        const QString outside = writeFile(dir.path() + QStringLiteral("/x.json"), sweepParam(2));
        sessions.consumeReport(key, fileReport(QStringLiteral("stitchParam"), -1, outside));
        QCOMPARE(spy.last().at(4).toMap().value(QStringLiteral("message")).toString(),
                 QStringLiteral("panorama report file is outside process directory"));

        // A missing picture once the config is known.
        t = sessions.startLocal(key);
        const QString cfg = writeFile(t.processDir + QStringLiteral("/p.json"), sweepParam(2));
        sessions.consumeReport(key, fileReport(QStringLiteral("stitchParam"), -1, cfg));
        sessions.consumeReport(key, fileReport(QStringLiteral("image"), 1, t.processDir + QStringLiteral("/no.jpg")));
        QCOMPARE(spy.last().at(4).toMap().value(QStringLiteral("message")).toString(),
                 QStringLiteral("image file is missing"));

        // A picture the stitcher rejects (no such sequence).
        t = sessions.startLocal(key);
        const QString cfg2 = writeFile(t.processDir + QStringLiteral("/p.json"), sweepParam(2));
        sessions.consumeReport(key, fileReport(QStringLiteral("stitchParam"), -1, cfg2));
        sessions.consumeReport(key, fileReport(QStringLiteral("image"), 9, writePicture(t.processDir, 0)));
        QTRY_COMPARE(spy.last().at(3).toString(), QStringLiteral("failed"));
        QVERIFY(spy.last().at(4).toMap().value(QStringLiteral("message")).toString().startsWith(
            QStringLiteral("submit image failed: ")));
    }

    void stopAndTokens()
    {
        QTemporaryDir dir;
        PanoramaSessions sessions(PanoramaStore(dir.path()), nullptr, inlineExecutor());
        QSignalSpy spy(&sessions, &PanoramaSessions::sessionEvent);
        const PanoramaKey a{ QStringLiteral("host4"), 0, 0 };
        const PanoramaKey b{ QStringLiteral("host4"), 1, 0 };
        const auto ta = sessions.startLocal(a);
        // One session per device: b's start ends a's.
        const auto tb = sessions.startLocal(b);
        QVERIFY(!sessions.isLocalSession(a));
        QVERIFY(sessions.isLocalSession(b));
        QVERIFY(!QFileInfo::exists(ta.processDir));
        // Stale token: nothing.
        QVERIFY(!sessions.stopLocalIfCurrent(b, ta.value));
        QVERIFY(sessions.stopLocalIfCurrent(b, tb.value));
        QCOMPARE(spy.last().at(3).toString(), QStringLiteral("stopped"));
        QVERIFY(!sessions.isLocalSession(b));
        // Reports without a session are ignored.
        sessions.consumeReport(b, finishedReport(QStringLiteral("failed")));
        QCOMPARE(spy.last().at(3).toString(), QStringLiteral("stopped"));

        // The device report completes once finished and every picture is in;
        // then hasCompletedDeviceReport (stop skips the device's stop).
        const auto tc = sessions.startLocal(a);
        const QString cfg = writeFile(tc.processDir + QStringLiteral("/p.json"), sweepParam(1));
        sessions.consumeReport(a, fileReport(QStringLiteral("stitchParam"), -1, cfg));
        sessions.consumeReport(a, finishedReport(QStringLiteral("unknown")));
        QCOMPARE(*sessions.state(a), PanoramaSessions::ReceivingDeviceReport);
        sessions.clearDevice(QStringLiteral("host4"));
        QVERIFY(!sessions.state(a));
        QCOMPARE(spy.last().at(3).toString(), QStringLiteral("stopped"));
        QVERIFY(spy.last().at(4).toMap().value(QStringLiteral("cleared")).toBool());
    }

    void stitchParamMissing()
    {
        // consumeStitchParamLocked: a stitchParam report whose file is not
        // there ends the session ("stitchParam file is missing").
        QTemporaryDir dir;
        PanoramaSessions sessions(PanoramaStore(dir.path()), nullptr, inlineExecutor());
        QSignalSpy spy(&sessions, &PanoramaSessions::sessionEvent);
        const PanoramaKey key{ QStringLiteral("host5"), 0, 0 };
        const auto t = sessions.startLocal(key);
        sessions.consumeReport(key, fileReport(QStringLiteral("stitchParam"), -1,
                                               t.processDir + QStringLiteral("/gone.json")));
        QCOMPARE(spy.last().at(3).toString(), QStringLiteral("failed"));
        QCOMPARE(spy.last().at(4).toMap().value(QStringLiteral("message")).toString(),
                 QStringLiteral("stitchParam file is missing"));
        QVERIFY(!sessions.state(key));
    }

    void replayStopsAtFinalize()
    {
        // The pending pictures are consumed in order until one makes the
        // finalize request; the rest are dropped. The third picture (sequence
        // 3 of a two-picture sweep) would fail the stitcher if it were
        // submitted.
        QTemporaryDir dir;
        PanoramaSessions sessions(PanoramaStore(dir.path()), nullptr, inlineExecutor());
        QSignalSpy spy(&sessions, &PanoramaSessions::sessionEvent);
        const PanoramaKey key{ QStringLiteral("host6"), 0, 0 };
        const auto t = sessions.startLocal(key);
        for (int i = 0; i < 3; ++i)
            sessions.consumeReport(key, fileReport(QStringLiteral("image"), i + 1, writePicture(t.processDir, i)));
        sessions.consumeReport(key, finishedReport());
        QVERIFY(!eventTypes(spy).contains(QStringLiteral("completed")));
        const QString cfg = writeFile(t.processDir + QStringLiteral("/p.json"), sweepParam(2));
        sessions.consumeReport(key, fileReport(QStringLiteral("stitchParam"), -1, cfg));
        QTRY_VERIFY(eventTypes(spy).contains(QStringLiteral("completed")));
        QVERIFY(!eventTypes(spy).contains(QStringLiteral("failed")));
    }

    void startAnswers()
    {
        // An older call's failure leaves the newer session alone and counts
        // as a success; the current call's failure stops its session.
        QTemporaryDir dir;
        PanoramaSessions sessions(PanoramaStore(dir.path()), nullptr, inlineExecutor());
        QSignalSpy spy(&sessions, &PanoramaSessions::sessionEvent);
        const PanoramaKey key{ QStringLiteral("host7"), 0, 0 };
        const auto first = sessions.startLocal(key);
        const auto second = sessions.startLocal(key);
        QVERIFY(sessions.startAnswered(key, first.value, false, QStringLiteral("busy")));
        QVERIFY(sessions.isCurrent(key, second.value));
        QVERIFY(sessions.startAnswered(key, second.value, true, {}));
        QVERIFY(sessions.isCurrent(key, second.value));
        const int before = spy.size();
        QVERIFY(!sessions.startAnswered(key, second.value, false, QStringLiteral("refused")));
        QVERIFY(!sessions.isLocalSession(key));
        QCOMPARE(spy.size(), before + 1);
        QCOMPARE(spy.last().at(3).toString(), QStringLiteral("stopped"));
    }

    void channelClear()
    {
        // Ends only that channel's sessions; drops <device>/<channel> in both
        // roots and keeps the other channels.
        QTemporaryDir dir;
        PanoramaStore store(dir.path());
        QCOMPARE(store.resultChannelDir(QStringLiteral("host8"), 2),
                 dir.path() + QStringLiteral("/panorama/host8/2"));
        QCOMPARE(store.processChannelDir(QStringLiteral("host8"), 2),
                 dir.path() + QStringLiteral("/panorama_process/host8/2"));
        QVERIFY(QDir().mkpath(store.resultSessionDir({ QStringLiteral("host8"), 2, 1 })));
        QVERIFY(QDir().mkpath(store.resultSessionDir({ QStringLiteral("host8"), 3, 0 })));
        QVERIFY(store.deleteChannel(QStringLiteral("host8"), 2));
        QVERIFY(!QFileInfo::exists(store.resultChannelDir(QStringLiteral("host8"), 2)));
        QVERIFY(QFileInfo::exists(store.resultChannelDir(QStringLiteral("host8"), 3)));

        PanoramaSessions sessions(store, nullptr, inlineExecutor());
        QSignalSpy spy(&sessions, &PanoramaSessions::sessionEvent);
        const PanoramaKey a{ QStringLiteral("host8"), 2, 0 };
        const PanoramaKey other{ QStringLiteral("host9"), 2, 0 };
        sessions.startLocal(a);
        sessions.startLocal(other);
        sessions.clearChannel(QStringLiteral("host8"), 3);
        QVERIFY(sessions.isLocalSession(a));
        sessions.clearChannel(QStringLiteral("host8"), 2);
        QVERIFY(!sessions.isLocalSession(a));
        QVERIFY(sessions.isLocalSession(other));
        QCOMPARE(spy.last().at(3).toString(), QStringLiteral("stopped"));
        QVERIFY(spy.last().at(4).toMap().value(QStringLiteral("cleared")).toBool());
    }
};

QTEST_MAIN(TestPanoramaSession)
#include "test_panorama_session.moc"
