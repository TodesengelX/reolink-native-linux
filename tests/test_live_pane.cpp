#include <QAbstractListModel>
#include <QDirIterator>
#include <QFile>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QSettings>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

#include "core/Log.h"
#include "media/StreamPlayer.h"
#include "ui/SoftwarePicture.h"

// When a live pane opens its native (Baichuan) streams, and which lens of a
// dual-lens camera it steers: the real LivePane.qml
// over a stand-in for DeviceManager. At start-up the pane exists before the
// camera's password is loaded, and a native start does nothing until then.

namespace {

// The part of DeviceManager a plain live pane calls. One camera, row 0.
class FakeDevices : public QAbstractListModel
{
    Q_OBJECT

public:
    bool ready = false;    // the password is loaded (DeviceManager's `primed`)
    QString rtspUrl;       // a Reolink camera's RTSP, beside its native stream
    QString kind = QStringLiteral("camera");
    QString streamUrl;     // set: added by stream URL, which has no native stream
    int ptzLenses = 1;     // cameraInfo lensCount: 2 = each lens has its own PTZ
    QStringList started;   // the native streams that opened: "main:0", "sub:1", ...

    int rowCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : 1; }
    QVariant data(const QModelIndex &, int) const override { return {}; }

    void setReady(bool on)
    {
        ready = on;
        change();
    }
    // Any status change of the camera (validation, battery, light, ...).
    void change() { emit dataChanged(index(0), index(0)); }

    Q_INVOKABLE bool nativeReady(int row) const { return row == 0 && ready && streamUrl.isEmpty(); }
    Q_INVOKABLE void startBaichuanLive(int row, rl::StreamPlayer *player, bool mainStream, int lens = 0)
    {
        if (!nativeReady(row) || !player)
            return; // as DeviceManager: nothing opens and the caller isn't told
        started << QStringLiteral("%1:%2").arg(mainStream ? QStringLiteral("main") : QStringLiteral("sub")).arg(lens);
    }
    Q_INVOKABLE QString transportAt(int) const { return QStringLiteral("http"); }
    Q_INVOKABLE QString liveUrl(int, bool) const { return streamUrl.isEmpty() ? rtspUrl : streamUrl; }
    Q_INVOKABLE int streamAuthState(int) const { return 0; }
    Q_INVOKABLE QSize declaredSize(int, bool) const { return {}; }
    Q_INVOKABLE QString lensName(int, int lens) const { return QString::number(lens); }
    Q_INVOKABLE QVariantMap cameraInfo(int) const
    {
        return {{QStringLiteral("hostId"), 1}, {QStringLiteral("channel"), 0}, {QStringLiteral("online"), ready},
                {QStringLiteral("lensCount"), ptzLenses},
                {QStringLiteral("kind"), streamUrl.isEmpty() ? kind : QStringLiteral("stream")}};
    }
    Q_INVOKABLE void watchPrivacyMode(int, bool) {}
    Q_INVOKABLE void onlineStream(int, const QString &, bool) {}

signals:
    void onlineTimingDue(qint64 hostId, const QString &key);
    void onlineTipChanged(qint64 hostId, int row, bool showing);
    void onlineTimedOut(qint64 hostId, bool closeAll);
    void featureLoaded(int row, const QString &name, const QVariant &value, bool supported);
    void loginAccepted(qint64 hostId);
    void privacyModeChanged(int row);
    void talkStateChanged(int row, int state, const QString &error);
    void ptzPosCalibrationChecked(int row, bool supported, bool calibrated, bool needRecalib);
    void ptzCommandDone(int row, const QString &command, bool ok, const QString &error);
    void pinpointMarkerChanged(int row, int lens);
    void ptzTaskStatusChanged(int row);
    void sportStatusChanged(int row);
    void settingApplied(int row, const QString &name, bool ok, const QString &error);
};

} // namespace

class TestLivePane : public QObject
{
    Q_OBJECT

    QTemporaryDir m_tmp;
    std::unique_ptr<FakeDevices> m_devices;
    std::unique_ptr<QQmlEngine> m_engine;

    // A pane as the 1-camera layout shows it: on screen, in HD.
    std::unique_ptr<QObject> pane(const QByteArray &extra = {})
    {
        QQmlComponent c(m_engine.get());
        c.setData("import QtQuick\nimport ReolinkApp\n"
                  "LivePane { width: 1280; height: 720; deviceRow: 0; label: \"Camera\"; fewPaneMain: true\n"
                      + extra + "\n}",
                  QUrl());
        std::unique_ptr<QObject> o(c.create());
        if (!o)
            qWarning().noquote() << c.errorString();
        return o;
    }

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
        m_devices = std::make_unique<FakeDevices>();
        m_engine = std::make_unique<QQmlEngine>();
        m_engine->addImportPath(m_tmp.path());
        qmlRegisterType<rl::StreamPlayer>("ReolinkApp.Core", 1, 0, "StreamPlayer");
        qmlRegisterType<rl::SoftwarePicture>("ReolinkApp.Core", 1, 0, "SoftwarePicture");
        qmlRegisterSingletonInstance("ReolinkApp.Core", 1, 0, "Devices", m_devices.get());
        qmlRegisterSingletonInstance("ReolinkApp.Core", 1, 0, "Logs", rl::LogStore::instance());
    }

    void cleanup()
    {
        m_engine.reset();
        m_devices.reset();
    }

    // Start-up: the pane is on screen before the password is loaded. It used
    // to note the refused stream as open and stay black until another page had
    // been shown.
    void opensOnceTheLoginIsReady()
    {
        const auto p = pane();
        QVERIFY(p);
        QVERIFY(p->property("primaryMain").toBool());
        m_devices->change(); // "connecting…": still no password
        QCoreApplication::processEvents();
        QCOMPARE(m_devices->started, QStringList());
        QCOMPARE(p->property("streamKey").toString(), QString());

        m_devices->setReady(true);
        QCOMPARE(m_devices->started, QStringList{QStringLiteral("main:0")});

        m_devices->change(); // later changes leave the running stream alone
        QCoreApplication::processEvents();
        QCOMPARE(m_devices->started.size(), 1);
    }

    // A camera added by stream URL plays that URL on its own too. HD used to
    // wait for a native login it never has, and the pane stayed black.
    void playsAStreamUrlOnItsOwn()
    {
        m_devices->ready = true;
        m_devices->streamUrl = QStringLiteral("rtsp://127.0.0.1:1/live"); // nothing answers
        const auto p = pane();
        QVERIFY(p);
        QVERIFY(p->property("primaryMain").toBool());
        QCOMPARE(p->property("streamKey").toString(), m_devices->streamUrl);
        QCOMPARE(m_devices->started, QStringList());
    }

    // An NVR with RTSP switched off: its port is closed. SD used to retry
    // there forever (#101, #104).
    void sdGoesNativeWhenTheNvrHasNoRtsp()
    {
        m_devices->ready = true;
        m_devices->kind = QStringLiteral("nvr");
        m_devices->rtspUrl = QStringLiteral("rtsp://127.0.0.1:1/h264Preview_01_sub"); // closed
        const auto p = pane("mainAllowed: false");
        QVERIFY(p);
        QCOMPARE(p->property("streamKey").toString(), m_devices->rtspUrl);
        QTRY_COMPARE(m_devices->started, QStringList{QStringLiteral("sub:0")});
        QCOMPARE(p->property("streamKey").toString(), QStringLiteral("bcsub:0"));
    }

    // HD that fell back to RTSP there goes back to the native stream.
    void hdStaysNativeWhenTheNvrHasNoRtsp()
    {
        m_devices->ready = true;
        m_devices->kind = QStringLiteral("nvr");
        m_devices->rtspUrl = QStringLiteral("rtsp://127.0.0.1:1/h264Preview_01_main");
        const auto p = pane("qualityFor: (big) => true"); // HD as picked, not the automatic one
        QVERIFY(p);
        QCOMPARE(m_devices->started, QStringList{QStringLiteral("main:0")});
        p->setProperty("bcFallback", true);
        QMetaObject::invokeMethod(p.get(), "updateSource");
        QCOMPARE(p->property("streamKey").toString(), m_devices->rtspUrl);
        QTRY_COMPARE(m_devices->started, (QStringList{QStringLiteral("main:0"), QStringLiteral("main:0")}));
        QVERIFY(p->property("rtspRefused").toBool());
        QCOMPARE(p->property("streamKey").toString(), QStringLiteral("bc:0"));
    }

    // Any other RTSP error of an NVR channel stays on RTSP, which tries again.
    void sdStaysOnRtspAfterAnotherError()
    {
        QTcpServer busy; // takes the connection and hangs up
        QVERIFY(busy.listen(QHostAddress::LocalHost));
        connect(&busy, &QTcpServer::newConnection, &busy, [&] { busy.nextPendingConnection()->abort(); });
        m_devices->ready = true;
        m_devices->kind = QStringLiteral("nvr");
        m_devices->rtspUrl = QStringLiteral("rtsp://127.0.0.1:%1/h264Preview_01_sub").arg(busy.serverPort());
        const auto p = pane("mainAllowed: false");
        QVERIFY(p);
        QTRY_VERIFY(!p->property("lastError").toString().isEmpty());
        QTest::qWait(200);
        QCOMPARE(m_devices->started, QStringList());
        QCOMPARE(p->property("streamKey").toString(), m_devices->rtspUrl);
    }

    // The same for a dual-lens camera's second picture.
    void opensBothLensesOnceTheLoginIsReady()
    {
        const auto p = pane("lensCount: 2; dualMode: \"side\"");
        QVERIFY(p);
        m_devices->change();
        QCoreApplication::processEvents();
        QCOMPARE(m_devices->started, QStringList());

        m_devices->setReady(true);
        QStringList started = m_devices->started;
        started.sort();
        // The automatic HD choice keeps the other lens on the sub stream.
        QCOMPARE(started, (QStringList{QStringLiteral("main:0"), QStringLiteral("sub:1")}));
    }

    // Signing in again unloads the password for a moment: what is playing
    // stays, and isn't opened a second time afterwards.
    void keepsARunningStreamWhileSigningInAgain()
    {
        m_devices->ready = true;
        const auto p = pane("lensCount: 2; dualMode: \"side\"");
        QVERIFY(p);
        QCOMPARE(m_devices->started.size(), 2);
        const QString key = p->property("streamKey").toString();
        const QString key2 = p->property("stream2Key").toString();
        QVERIFY(!key.isEmpty() && !key2.isEmpty());

        m_devices->setReady(false);
        QCOMPARE(p->property("streamKey").toString(), key);
        QCOMPARE(p->property("stream2Key").toString(), key2);
        m_devices->setReady(true);
        QCOMPARE(m_devices->started.size(), 2);
    }

    // A dual-lens camera on its own (TrackMix) moves as one: whichever lens
    // is shown big or clicked, PTZ stays the camera's, and 3D positioning
    // aims in the first lens's picture only.
    void steersTheCameraWhenLensesMoveTogether()
    {
        m_devices->ready = true;
        const auto p = pane("lensCount: 2");
        QVERIFY(p);
        QVERIFY(!p->property("perLensPtz").toBool());
        QCOMPARE(p->property("ptzLens").toInt(), 0);
        QVERIFY(p->property("canAim3D").toBool());

        p->setProperty("threeD", true);
        p->setProperty("pipSwap", true); // the second lens is the big picture
        QCOMPARE(p->property("bigLens").toInt(), 1);
        QCOMPARE(p->property("ptzLens").toInt(), 0);
        QVERIFY(!p->property("canAim3D").toBool());
        QVERIFY(!p->property("threeD").toBool());

        p->setProperty("dualMode", QStringLiteral("side"));
        p->setProperty("sidePtzLens", 1);
        QCOMPARE(p->property("ptzLens").toInt(), 0);
        QVERIFY(p->property("canAim3D").toBool());
    }

    // Behind an NVR each lens has its own PTZ: the one shown big is steered.
    void steersTheShownLensWhenEachHasPtz()
    {
        m_devices->ready = true;
        m_devices->ptzLenses = 2;
        const auto p = pane("lensCount: 2");
        QVERIFY(p);
        QVERIFY(p->property("perLensPtz").toBool());
        QCOMPARE(p->property("ptzLens").toInt(), 0);
        p->setProperty("pipSwap", true);
        QCOMPARE(p->property("ptzLens").toInt(), 1);
        QVERIFY(p->property("canAim3D").toBool());
        p->setProperty("dualMode", QStringLiteral("side"));
        p->setProperty("sidePtzLens", 0);
        QCOMPARE(p->property("ptzLens").toInt(), 0);
    }
};

int main(int argc, char **argv)
{
    QStandardPaths::setTestModeEnabled(true); // LivePane.qml has a Settings
    QGuiApplication app(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("reolink-linux-test"));
    QCoreApplication::setApplicationName(QStringLiteral("test_live_pane"));
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    TestLivePane t;
    return QTest::qExec(&t, argc, argv);
}

#include "test_live_pane.moc"
