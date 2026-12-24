#include "device/EventCameraFilter.h"

#include <QtTest>

// The Events page's camera filter matches by host id + channel, never by
// the camera's name (audit events-9).
class TestEventFilter : public QObject
{
    Q_OBJECT

private slots:
    void keyRoundTrips()
    {
        const QString key = eventfilter::cameraKey(38, 6);
        QCOMPARE(key, QStringLiteral("38:6"));
        qint64 host = 0;
        int channel = -1;
        QVERIFY(eventfilter::parseCameraKey(key, &host, &channel));
        QCOMPARE(host, qint64(38));
        QCOMPARE(channel, 6);
    }

    void emptyKeyMatchesEverything()
    {
        QVERIFY(eventfilter::cameraMatches(QString(), 1, 0));
        QVERIFY(eventfilter::cameraMatches(QString(), -1, -1));
    }

    void matchesOnlyThatHostAndChannel()
    {
        const QString key = eventfilter::cameraKey(7, 2);
        QVERIFY(eventfilter::cameraMatches(key, 7, 2));
        QVERIFY(!eventfilter::cameraMatches(key, 7, 3)); // same host, other camera
        QVERIFY(!eventfilter::cameraMatches(key, 8, 2)); // same channel, other host
    }

    void hostWideRecordsOnlyUnderAllCameras()
    {
        // An NVR / Hub went offline: not CH1's event.
        const QString ch1 = eventfilter::cameraKey(5, 0);
        QVERIFY(!eventfilter::cameraMatches(ch1, 5, -1, true, false));
        QVERIFY(!eventfilter::cameraMatches(ch1, 5, 0, true, false)); // older rows stored channel 0
        QVERIFY(eventfilter::cameraMatches(QString(), 5, -1, true, false));
        // A standalone camera: the host is the camera on channel 0.
        QVERIFY(eventfilter::cameraMatches(ch1, 5, -1, true, true));
        QVERIFY(!eventfilter::cameraMatches(eventfilter::cameraKey(6, 0), 5, -1, true, true));
        // A camera's own record still matches its channel.
        QVERIFY(eventfilter::cameraMatches(ch1, 5, 0, false, false));
    }

    void oldNameFilterIsNotAKey()
    {
        // A camera name (the old filter value) is no key: it reads as "all".
        QVERIFY(!eventfilter::parseCameraKey(QStringLiteral("Front Door"), nullptr, nullptr));
        QVERIFY(!eventfilter::parseCameraKey(QStringLiteral("Cam: Garage"), nullptr, nullptr));
        QVERIFY(!eventfilter::parseCameraKey(QStringLiteral("1:2:3"), nullptr, nullptr));
        QVERIFY(eventfilter::cameraMatches(QStringLiteral("Front Door"), 3, 0));
    }
};

QTEST_GUILESS_MAIN(TestEventFilter)
#include "test_event_filter.moc"
