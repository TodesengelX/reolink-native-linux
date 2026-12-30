#include <QAbstractListModel>
#include <QDirIterator>
#include <QFile>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

#include "core/Log.h"
#include "media/StreamPlayer.h"
#include "ui/SoftwarePicture.h"
#include "ui/TimelineTrack.h"

// Which lenses of a dual-lens camera the playback page searches and plays:
// the real PlaybackPage.qml over a stand-in for DeviceManager.

namespace {

// The part of DeviceManager the page calls. One camera, row 0.
class FakeDevices : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(int count READ count CONSTANT)

public:
    bool ready = false;      // logged in: searches answer
    QVariantMap lenses;      // what cameraInfo says about the lenses
    QStringList searched;    // day searches: "lens 0", "lens 1"
    QStringList started;     // playback opened: "sub:0", "main:1", "dual:main", ...

    int count() const { return 1; }
    int rowCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : 1; }
    QVariant data(const QModelIndex &, int role) const override
    {
        return role == Qt::UserRole + 1 ? QVariant(QStringLiteral("Camera")) : QVariant(0);
    }
    QHash<int, QByteArray> roleNames() const override
    {
        return {{Qt::UserRole + 1, "name"}, {Qt::UserRole + 2, "rotationOverride"}, {Qt::UserRole + 3, "status"},
                {Qt::UserRole + 4, "online"}};
    }

    // The login finished, and told which lenses the camera has.
    void logIn(const QVariantMap &l)
    {
        ready = true;
        lenses = l;
        emit dataChanged(index(0), index(0));
    }

    Q_INVOKABLE QVariantMap cameraInfo(int row) const
    {
        if (row != 0)
            return {};
        QVariantMap m{{QStringLiteral("hostId"), 1}, {QStringLiteral("channel"), 0}, {QStringLiteral("name"), QStringLiteral("Camera")},
                      {QStringLiteral("kind"), QStringLiteral("camera")}, {QStringLiteral("standalone"), true},
                      {QStringLiteral("lensCount"), 1}, {QStringLiteral("viewLensCount"), 1},
                      {QStringLiteral("lens2Channel"), -1}};
        m.insert(lenses);
        return m;
    }
    Q_INVOKABLE void searchRecordings(int row, int y, int m, int d, int lens = 0, bool = false, bool = false, bool = false)
    {
        searched << QStringLiteral("lens %1").arg(lens);
        const QVariantList day{QVariantMap{{QStringLiteral("start"), 0.0}, {QStringLiteral("end"), 86400.0},
                                           {QStringLiteral("type"), QStringLiteral("timer")}}};
        QMetaObject::invokeMethod(this, [=, this] {
            if (!ready)
                lens == 1 ? emit lensRecordingsFailed(row, 1, QStringLiteral("device not ready"), y, m, d)
                          : emit recordingsFailed(row, QStringLiteral("device not ready"), y, m, d);
            else
                lens == 1 ? emit lensRecordingsFound(row, 1, day, y, m, d) : emit recordingsFound(row, day, y, m, d);
        }, Qt::QueuedConnection);
    }
    Q_INVOKABLE void startBaichuanPlayback(int, qint64, rl::StreamPlayer *, bool mainStream, int lens = 0)
    {
        started << QStringLiteral("%1:%2").arg(mainStream ? QStringLiteral("main") : QStringLiteral("sub")).arg(lens);
    }
    Q_INVOKABLE void startBaichuanPlaybackDual(int, qint64, rl::StreamPlayer *, rl::StreamPlayer *, bool mainStream)
    {
        started << (mainStream ? QStringLiteral("dual:main") : QStringLiteral("dual:sub"));
    }
    Q_INVOKABLE bool seekBaichuanPlayback(int, qint64, int = 0) { return false; }
    Q_INVOKABLE bool baichuanPlaybackSeeking(int) const { return false; }
    Q_INVOKABLE qint64 baichuanPlaybackTime(int, int = 0) const { return 0; }
    Q_INVOKABLE bool playbackOverBaichuan(int) const { return true; }
    Q_INVOKABLE bool playbackTrackStream(int, int = 0) const { return false; }
    Q_INVOKABLE bool playbackFeatureTrack(int) const { return false; }
    Q_INVOKABLE bool playbackSdCard(int) const { return false; }
    Q_INVOKABLE bool privacyModeOn(int) const { return false; }
    Q_INVOKABLE bool motionTrackSupported(int) const { return false; }
    Q_INVOKABLE bool isAdminAt(int) const { return true; }
    Q_INVOKABLE QVariantMap fishEyeLocalTypes(int) const { return {}; }
    Q_INVOKABLE QString lensName(int, int lens) const { return QStringLiteral("Camera %1").arg(lens + 1); }
    Q_INVOKABLE QString defaultExportFolder() const { return {}; }
    Q_INVOKABLE QSize declaredSize(int, bool) const { return {}; }
    Q_INVOKABLE void fetchFeature(int, const QString &) {}
    Q_INVOKABLE void searchAlarmEvents(int, int, int, int, int = 0, bool = false) {}
    Q_INVOKABLE void searchRecordingDays(int, int, int) {}
    Q_INVOKABLE void clearRecordingDayCache(int) {}
    Q_INVOKABLE void clearPlaybackCovers() {}
    Q_INVOKABLE void preloadPlaybackCovers(int, const QVariantList &) {}
    Q_INVOKABLE void setPlaybackFiles(int, const QVariantList &) {}
    Q_INVOKABLE void setSecondPlaybackFiles(int, const QVariantList &) {}
    Q_INVOKABLE void setPlaybackSdCard(int, bool) {}

signals:
    void recordingsFound(int row, const QVariantList &segments, int year, int month, int day);
    void recordingsFailed(int row, const QString &error, int year, int month, int day);
    void lensRecordingsFound(int row, int lens, const QVariantList &segments, int year, int month, int day);
    void lensRecordingsFailed(int row, int lens, const QString &error, int year, int month, int day);
    // Listened to, never sent here.
    void recordingDaysFound(int row, int year, int month, const QVariantList &days);
    void recordingDayFound(int row, int lens, int year, int month, int day, const QVariantList &segments);
    void recordingDayFailed(int row, int lens, int year, int month, int day, const QString &error);
    void alarmEventsFound(int row, int year, int month, int day, const QVariantList &events);
    void alarmEventsFailed(int row, int year, int month, int day, const QString &error);
    void lensAlarmEventsFound(int row, int lens, int year, int month, int day, const QVariantList &events);
    void lensAlarmEventsFailed(int row, int lens, int year, int month, int day, const QString &error);
    void clipExported(int row, const QString &path, const QStringList &morePaths = {});
    void clipExportFailed(int row, const QString &error);
    void clipExportProgress(int row, double fraction);
    void featureLoaded(int row, const QString &name, const QVariantMap &value, bool supported);
    void settingApplied(int row, const QString &command, bool ok, const QString &error);
    void motionTrackProgress(int row, double fraction);
    void motionTrackDone(int row, const QString &path);
    void motionTrackFailed(int row, const QString &error, bool noTrack);
    void onlineTimedOut(qint64 hostId, bool closeAll);
    void playbackTokenRefreshed(int row, bool ok);
    void privacyModeChanged(int row);
    void recordingDecryptDone(int row, bool ok, bool mismatch);
    void playbackCoverDone(const QString &key, bool ok, bool locked);
    void countChanged();
};

class FakeEvents : public QObject
{
    Q_OBJECT

public:
    Q_INVOKABLE QVariantList eventMarkersFor(qint64, int, qint64) const { return {}; }
};

// A camera added directly whose second lens is channel 1 (a TrackMix).
const QVariantMap kOwnChannel{{QStringLiteral("viewLensCount"), 2}, {QStringLiteral("lens2Channel"), 1},
                              {QStringLiteral("replayV2"), 1}};
// A dual-lens channel of an NVR that replays both lenses in one session.
const QVariantMap kRecorder{{QStringLiteral("kind"), QStringLiteral("nvr")}, {QStringLiteral("standalone"), false},
                            {QStringLiteral("lensCount"), 2}, {QStringLiteral("viewLensCount"), 2},
                            {QStringLiteral("multiStreamReplay"), true}, {QStringLiteral("replayExternStream"), true},
                            {QStringLiteral("replayV2"), 1}};
const QStringList kBothSearched{QStringLiteral("lens 0"), QStringLiteral("lens 1")};

} // namespace

class TestPlaybackPage : public QObject
{
    Q_OBJECT

    QTemporaryDir m_tmp;
    std::unique_ptr<FakeDevices> m_devices;
    FakeEvents m_events;
    std::unique_ptr<QQmlEngine> m_engine;

    std::unique_ptr<QObject> page(const QByteArray &extra = {})
    {
        QQmlComponent c(m_engine.get());
        c.setData("import QtQuick\nimport ReolinkApp\nPlaybackPage { width: 1280; height: 800\n" + extra + "\n}", QUrl());
        std::unique_ptr<QObject> o(c.create());
        if (!o)
            qWarning().noquote() << c.errorString();
        return o;
    }
    static void playAt(QObject *page, int sec) { QMetaObject::invokeMethod(page, "playAt", QVariant(sec)); }
    QStringList takeSearched() { return std::exchange(m_devices->searched, {}); }

private slots:
    void initTestCase()
    {
        // The ReolinkApp module from the source tree, laid out as it is there.
        QVERIFY(m_tmp.isValid());
        const QDir src(QStringLiteral(RL_QML_DIR));
        const QDir mod(m_tmp.path() + QStringLiteral("/ReolinkApp"));
        QByteArray qmldir = "module ReolinkApp\n";
        QDirIterator it(src.path(), {QStringLiteral("*.qml"), QStringLiteral("*.js")}, QDir::Files,
                        QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QFileInfo f(it.next());
            const QString rel = src.relativeFilePath(f.filePath());
            QVERIFY(mod.mkpath(QFileInfo(rel).path()));
            QVERIFY(QFile::copy(f.filePath(), mod.filePath(rel)));
            if (f.suffix() == QLatin1String("qml"))
                qmldir += (f.baseName() == QLatin1String("Theme") ? "singleton " : "") + f.baseName().toUtf8()
                    + " 1.0 " + rel.toUtf8() + '\n';
        }
        QFile qd(mod.filePath(QStringLiteral("qmldir")));
        QVERIFY(qd.open(QIODevice::WriteOnly));
        qd.write(qmldir);
    }

    void init()
    {
        QSettings().clear();
        m_devices = std::make_unique<FakeDevices>();
        m_engine = std::make_unique<QQmlEngine>();
        m_engine->addImportPath(m_tmp.path());
        qmlRegisterType<rl::StreamPlayer>("ReolinkApp.Core", 1, 0, "StreamPlayer");
        qmlRegisterType<rl::TimelineTrack>("ReolinkApp.Core", 1, 0, "TimelineTrack");
        qmlRegisterType<rl::SoftwarePicture>("ReolinkApp.Core", 1, 0, "SoftwarePicture");
        qmlRegisterSingletonInstance("ReolinkApp.Core", 1, 0, "Devices", m_devices.get());
        qmlRegisterSingletonInstance("ReolinkApp.Core", 1, 0, "Events", &m_events);
        qmlRegisterSingletonInstance("ReolinkApp.Core", 1, 0, "Logs", rl::LogStore::instance());
    }

    void cleanup()
    {
        m_engine.reset();
        m_devices.reset();
    }

    // The page exists before the login says there is a second lens: it follows,
    // searches both and plays each over a session of its own.
    void playsBothLensesOnTheirOwnChannels()
    {
        const auto p = page();
        QVERIFY(p);
        QVERIFY(!p->property("dualLens").toBool());
        takeSearched();

        m_devices->logIn(kOwnChannel);
        QVERIFY(p->property("binocular").toBool());
        QVERIFY(!p->property("binocularV2").toBool());
        QTRY_COMPARE(p->property("lens2Segs").toList().size(), 1);
        QCOMPARE(takeSearched(), kBothSearched);

        playAt(p.get(), 3600);
        QCOMPARE(m_devices->started, (QStringList{QStringLiteral("sub:0"), QStringLiteral("sub:1")}));
        m_devices->started.clear();
        p->setProperty("hdMode", true); // the second lens has HD too
        playAt(p.get(), 3600);
        QCOMPARE(m_devices->started, (QStringList{QStringLiteral("main:0"), QStringLiteral("main:1")}));
    }

    // The second lens turns up after the day was searched for the first.
    void searchesALensFoundLater()
    {
        const auto p = page();
        QVERIFY(p);
        m_devices->logIn({});
        QTRY_COMPARE(p->property("dayStateNow").toString(), QStringLiteral("loaded"));
        takeSearched();
        m_devices->logIn({}); // any other change searches nothing again
        QCOMPARE(takeSearched(), QStringList());

        m_devices->logIn(kOwnChannel);
        QCOMPARE(takeSearched(), kBothSearched);
    }

    void playsTheSecondLensAlone()
    {
        const auto p = page();
        QVERIFY(p);
        m_devices->logIn(kOwnChannel);
        QTRY_COMPARE(p->property("dayStateNow").toString(), QStringLiteral("loaded"));
        p->setProperty("bothLenses", false);
        p->setProperty("lens", 1);
        takeSearched();
        QMetaObject::invokeMethod(p.get(), "switchTimelineLens");
        QCOMPARE(takeSearched(), QStringList{QStringLiteral("lens 1")});
        QTRY_COMPARE(p->property("dayStateNow").toString(), QStringLiteral("loaded"));
        playAt(p.get(), 3600);
        QCOMPARE(m_devices->started, QStringList{QStringLiteral("sub:1")});
    }

    // In the grid the second lens gets a cell (pane id 1000 + row).
    void givesTheSecondLensAGridCell()
    {
        const auto p = page();
        QVERIFY(p);
        QMetaObject::invokeMethod(p.get(), "setPaneCount", QVariant(4));
        m_devices->logIn(kOwnChannel);
        const QVariantList rows = p->property("gridRows").toList();
        QCOMPARE(rows.value(0).toInt(), 0);
        QCOMPARE(rows.value(1).toInt(), 1000);
        QTRY_VERIFY(p->property("gridSegs").toMap().contains(QStringLiteral("1000")));
    }

    // Behind an NVR one session keeps carrying both lenses.
    void keepsOneSessionBehindARecorder()
    {
        const auto p = page();
        QVERIFY(p);
        m_devices->logIn(kRecorder);
        QVERIFY(p->property("binocularV2").toBool());
        QTRY_COMPARE(p->property("dayStateNow").toString(), QStringLiteral("loaded"));
        playAt(p.get(), 3600);
        QCOMPARE(m_devices->started, QStringList{QStringLiteral("dual:sub")});
    }

    // A deletion covers both lenses, whichever one the timeline shows: a
    // request for channel 0 alone would delete the other lens's recording.
    void deletesBothLensesTogether()
    {
        const auto p = page();
        QVERIFY(p);
        const QVariantMap seg{{QStringLiteral("fileStart"), QStringLiteral("2026-12-27T10:00:00")},
                              {QStringLiteral("fileEnd"), QStringLiteral("2026-12-27T10:05:00")}};
        const auto request = [&] {
            QVariant v;
            QMetaObject::invokeMethod(p.get(), "deleteRequest", Q_RETURN_ARG(QVariant, v),
                                      Q_ARG(QVariant, QVariant(seg)));
            return v.value<QJSValue>().toVariant().toMap();
        };
        m_devices->logIn({}); // one lens
        QCOMPARE(request().value(QStringLiteral("chnbits")).toInt(), 1);
        QVERIFY(!request().value(QStringLiteral("merge")).toBool());

        m_devices->logIn(kOwnChannel);
        for (const int lens : {0, 1}) {
            p->setProperty("lens", lens);
            QCOMPARE(request().value(QStringLiteral("chnbits")).toInt(), 3);
            QVERIFY(request().value(QStringLiteral("merge")).toBool());
        }

        m_devices->logIn(kRecorder); // both lenses on the recorder's channel
        QCOMPARE(request().value(QStringLiteral("chnbits")).toInt(), 1);
        QVERIFY(request().value(QStringLiteral("merge")).toBool());
    }

    void leavesAOneLensCameraAlone()
    {
        const auto p = page();
        QVERIFY(p);
        m_devices->logIn({});
        QTRY_COMPARE(p->property("dayStateNow").toString(), QStringLiteral("loaded"));
        QVERIFY(!p->property("dualLens").toBool());
        QVERIFY(!takeSearched().contains(QStringLiteral("lens 1")));
        playAt(p.get(), 3600);
        QCOMPARE(m_devices->started, QStringList{QStringLiteral("sub:0")});
    }
};

int main(int argc, char **argv)
{
    QStandardPaths::setTestModeEnabled(true); // PlaybackPage.qml has a Settings
    QGuiApplication app(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("reolink-linux-test"));
    QCoreApplication::setApplicationName(QStringLiteral("test_playback_page"));
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    TestPlaybackPage t;
    return QTest::qExec(&t, argc, argv);
}

#include "test_playback_page.moc"
