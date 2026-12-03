#include "core/Language.h"
#include "core/Log.h"

#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

// The log window and log file (issue #63) are meant to be pasted into public
// bug reports, so scrubbing is the part that must not regress.
class TestLogging : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        // QSettings must not touch the real profile.
        QVERIFY(m_config.isValid());
        qputenv("XDG_CONFIG_HOME", m_config.path().toUtf8());
        QCoreApplication::setOrganizationName(QStringLiteral("reolink-linux-test"));
    }

    void scrubsUrlCredentials()
    {
        const QString out = rl::scrubSecrets(
            QStringLiteral("opening rtsp://admin:hunter2@192.168.1.20:554/h264Preview_01_main"));
        QVERIFY(!out.contains(QLatin1String("hunter2")));
        QVERIFY(!out.contains(QLatin1String("admin:")));
        QVERIFY(out.contains(QLatin1String("192.168.1.20:554/h264Preview_01_main"))); // kept for diagnosis
    }

    void scrubsQueryParameters()
    {
        const QString out = rl::scrubSecrets(QStringLiteral(
            "GET https://10.0.0.5/flv?port=1935&app=bcs&user=admin&password=s3cret&token=abc123 done"));
        QVERIFY(!out.contains(QLatin1String("s3cret")));
        QVERIFY(!out.contains(QLatin1String("abc123")));
        QVERIFY(!out.contains(QLatin1String("user=admin")));
        QVERIFY(out.contains(QLatin1String("port=1935&app=bcs")));
        QVERIFY(out.endsWith(QLatin1String(" done")));
    }

    void scrubsJsonAndXml()
    {
        const QString json = rl::scrubSecrets(
            QStringLiteral(R"(login {"userName":"admin","password":"p@ss word","Token":"t0k"})"));
        QVERIFY(!json.contains(QLatin1String("p@ss word")));
        QVERIFY(!json.contains(QLatin1String("t0k")));
        QVERIFY(json.contains(QLatin1String(R"("userName":"admin")")));

        const QString xml = rl::scrubSecrets(
            QStringLiteral("<LoginUser><userName>admin</userName><password>xyz</password></LoginUser>"));
        QVERIFY(!xml.contains(QLatin1String(">xyz<")));
        QVERIFY(xml.contains(QLatin1String("<password><redacted></password>")));
    }

    void leavesOrdinaryLinesAlone()
    {
        const QString line = QStringLiteral("rl.proto I 192.168.1.20 Baichuan search page 0 ok true segments 12");
        QCOMPARE(rl::scrubSecrets(line), line);
    }

    void storeKeepsOnlyTheLatestLines()
    {
        rl::LogStore *store = rl::LogStore::instance();
        store->clear();
        for (int i = 0; i < rl::LogStore::kMaxLines + 50; ++i)
            store->append(QStringLiteral("line %1").arg(i));
        const QStringList lines = store->text().split(QLatin1Char('\n'));
        QCOMPARE(lines.size(), rl::LogStore::kMaxLines);
        QCOMPARE(lines.first(), QStringLiteral("line 50"));
        QCOMPARE(lines.last(), QStringLiteral("line %1").arg(rl::LogStore::kMaxLines + 49));
        store->clear();
        QVERIFY(store->text().isEmpty());
    }

    void logFileKeepsThePreviousRun()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("reolink-client.log"));
        {
            QFile old(path);
            QVERIFY(old.open(QIODevice::WriteOnly));
            old.write("last run\n");
        }
        rl::installLogging();
        rl::startLogFile(path);
        qCInfo(lcCore) << "this run, password=topsecret";

        QFile previous(path + QStringLiteral(".1"));
        QVERIFY(previous.open(QIODevice::ReadOnly));
        QCOMPARE(previous.readAll(), QByteArray("last run\n"));

        QFile current(path);
        QVERIFY(current.open(QIODevice::ReadOnly));
        const QByteArray written = current.readAll();
        QVERIFY(written.contains("this run"));
        QVERIFY(!written.contains("topsecret"));
        QCOMPARE(rl::LogStore::instance()->logDir(), dir.path());
    }

    void detailedSwitchGatesDebugLines()
    {
        rl::installLogging();
        rl::LogStore *store = rl::LogStore::instance();
        store->setDetailed(false);
        store->clear();
        qCDebug(lcProto) << "hidden detail";
        qCInfo(lcProto) << "shown summary";
        QVERIFY(!store->text().contains(QLatin1String("hidden detail")));
        QVERIFY(store->text().contains(QLatin1String("shown summary")));

        store->uiDebug(QStringLiteral("live: layout 4 panes"));
        QVERIFY(!store->text().contains(QLatin1String("live: layout")));

        store->setDetailed(true);
        qCDebug(lcProto) << "visible detail";
        QVERIFY(store->text().contains(QLatin1String("visible detail")));
        store->uiDebug(QStringLiteral("live: layout 4 panes"));
        QVERIFY(store->text().contains(QLatin1String("rl.ui D live: layout 4 panes")));
        store->setDetailed(false);
    }

    void languageChoiceMapsToLocale()
    {
        const QLocale us(QLocale::English, QLocale::UnitedStates);
        QCOMPARE(rl::uiLocale(QString(), us), us);                       // system default
        QCOMPARE(rl::uiLocale(QStringLiteral("ru"), us).language(), QLocale::Russian);
        QCOMPARE(rl::uiLocale(QStringLiteral("de"), us).language(), QLocale::German);
        const QLocale germany(QLocale::German, QLocale::Germany);
        const QLocale en = rl::uiLocale(QStringLiteral("en"), germany);
        QCOMPARE(en.language(), QLocale::English);
        QCOMPARE(en.territory(), QLocale::Germany);                      // pairing Qt has
        QCOMPARE(rl::uiLocale(QStringLiteral("zz-bogus"), us), us);      // unknown code
    }

private:
    QTemporaryDir m_config;
};

QTEST_MAIN(TestLogging)
#include "test_logging.moc"
