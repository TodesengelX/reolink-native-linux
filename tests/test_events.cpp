#include "core/CredentialStore.h"
#include "core/Database.h"
#include "device/DeviceManager.h"
#include "device/EventManager.h"

#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

using namespace rl;

class TestEvents : public QObject
{
    Q_OBJECT

    QTemporaryDir m_config;

private slots:
    void initTestCase()
    {
        // Settings go to a throwaway directory, never the user's own.
        QStandardPaths::setTestModeEnabled(true);
        QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, m_config.path());
        QCoreApplication::setOrganizationName(QStringLiteral("reolink-test"));
        QCoreApplication::setApplicationName(QStringLiteral("test_events"));
    }

    void offRecordsNothingAndPersists()
    {
        QTemporaryDir dir;
        Database db(dir.filePath("t.db"), QStringLiteral("test_events_off"));
        QVERIFY(db.open());
        CredentialStore credentials;
        DeviceManager devices(&db, &credentials);
        {
            EventManager events(&db, &devices);
            QVERIFY(events.enabled()); // default
            events.setPopupsEnabled(false); // no desktop notifications from a test

            emit devices.detectionEvent(1, 0, QStringLiteral("person"), QStringLiteral("Door"));
            QCOMPARE(events.rowCount(), 1);
            QCOMPARE(events.unread(), 1);

            events.setEnabled(false);
            QCOMPARE(events.unread(), 0);
            emit devices.detectionEvent(1, 0, QStringLiteral("vehicle"), QStringLiteral("Door"));
            emit devices.connectivityChanged(1, 0, QStringLiteral("Door"), false);
            QCOMPARE(events.rowCount(), 1); // the earlier event is kept
            QCOMPARE(db.recentEvents(10).size(), 1);
        }

        EventManager again(&db, &devices);
        QVERIFY(!again.enabled());
        again.setEnabled(true);
        emit devices.detectionEvent(1, 0, QStringLiteral("vehicle"), QStringLiteral("Door"));
        QCOMPARE(again.rowCount(), 2);
    }
};

QTEST_GUILESS_MAIN(TestEvents)
#include "test_events.moc"
