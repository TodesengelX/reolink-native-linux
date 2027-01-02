// Regression test for the media path's TLS posture.
// Reolink devices serve HTTPS with a SELF-SIGNED certificate; the app accepts
// that everywhere (the HTTP-CGI transport sets CURLOPT_SSL_VERIFYPEER 0). The
// media path used to rely on FFmpeg's old tls_verify=0 default instead of
// saying so — and FFmpeg 8.0 flipped that default to 1, which broke playback
// with "Peer certificate failed verification" on any system with a modern
// FFmpeg (Arch/AUR today; the bundled builds whenever their base image
// moves).
// The assertion deliberately does NOT look at error strings or decode
// success: it serves HTTPS from a self-signed cert and checks whether the
// server ever receives the HTTP request. If certificate verification is on,
// FFmpeg aborts during the TLS handshake and no request arrives. If it is
// off, the request lands. That is a direct, wording-independent probe of the
// regression.
#include "core/CredentialStore.h"
#include "core/Database.h"
#include "device/DeviceManager.h"
#include "media/StreamPlayer.h"
#include "protocol/BcLoginGuard.h"
#include "protocol/ReolinkHttpClient.h"

#include <QSettings>
#include <QSslKey>
#include <QSslServer>
#include <QSslSocket>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QTcpSocket>
#include <QThread>
#include <QtConcurrent/QtConcurrent>
#include <QtTest>

#include <memory>

static const char *kTestCertPem =
    "-----BEGIN CERTIFICATE-----\n"
    "MIIDJzCCAg+gAwIBAgIUdL5PP6GuEi2lYdgNaumHk/ifX1AwDQYJKoZIhvcNAQEL\n"
    "BQAwFDESMBAGA1UEAwwJbG9jYWxob3N0MCAXDTI2MDgxMjE0MjIyMFoYDzIxMjYw\n"
    "NzE5MTQyMjIwWjAUMRIwEAYDVQQDDAlsb2NhbGhvc3QwggEiMA0GCSqGSIb3DQEB\n"
    "AQUAA4IBDwAwggEKAoIBAQC7HaBhhwu5L5vOsnyfTlnlUYaJQBeHexZ5QHaAGLI1\n"
    "Qr9t299CNK/bd12dVa101WMl7i0r2yH0a+0Z48im8ibzkIFrHQ182az3GQrMLo7s\n"
    "8vIpIgc0IsSRVVGpRzLXJJOihej3eSXNkMVff3zmhK6UgzfXRrh5o3BUbAMMDwBh\n"
    "m5q52GSbVGeLV8SIaOLWWH+hsmIv6t3XUJBUfEbugGLeX0HqNagKsA3RU18/jWXC\n"
    "lTMKeORsUXRXIaFmI1GIL4FVNGRJr5vGj5aVfd3yJtvd+5DhJDF6kvuvOBXplEA+\n"
    "9yu+SbJzPbVHJ4+/DidnimIJ08mB2o5Hh0dSW1/8cdfTAgMBAAGjbzBtMB0GA1Ud\n"
    "DgQWBBRGMqQ9HSpHVviBzTUSEfkPTXdqdzAfBgNVHSMEGDAWgBRGMqQ9HSpHVviB\n"
    "zTUSEfkPTXdqdzAPBgNVHRMBAf8EBTADAQH/MBoGA1UdEQQTMBGHBH8AAAGCCWxv\n"
    "Y2FsaG9zdDANBgkqhkiG9w0BAQsFAAOCAQEAYIpn1xG8rs3Ll8qc22R5EKm1p0oS\n"
    "xUVQOP9DDXcx52BpZTu6stq7aZ5zKH+yuTHHi7gQq011ArK9hKVoE1LkFKdKgE8q\n"
    "0BHb/Jwlplg8rp4YKOPSL5R/6FxvYV6ELYt3MFubSaoKUtc9FFmoy6wPTn2t++0A\n"
    "ofazHMmnFVfNs126tXY7Foxq+EisV5bLwmWCuLSDUsunGzKSXOX9RDnusyRzSqIQ\n"
    "Qn8er/9se1j4vEHjgp0tS7uZhpDLvZXalA2TPsJgm0foseOH3EmvooBTqCRBcsCt\n"
    "1V+YSrFtRJAGQrD1jT3L9Gs/v45eFQBDuAPfRwX0FnB3Ww+At4TeO0lfsA==\n"
    "-----END CERTIFICATE-----\n";

static const char *kTestKeyPem =
    "-----BEGIN PRIVATE KEY-----\n"
    "MIIEvQIBADANBgkqhkiG9w0BAQEFAASCBKcwggSjAgEAAoIBAQC7HaBhhwu5L5vO\n"
    "snyfTlnlUYaJQBeHexZ5QHaAGLI1Qr9t299CNK/bd12dVa101WMl7i0r2yH0a+0Z\n"
    "48im8ibzkIFrHQ182az3GQrMLo7s8vIpIgc0IsSRVVGpRzLXJJOihej3eSXNkMVf\n"
    "f3zmhK6UgzfXRrh5o3BUbAMMDwBhm5q52GSbVGeLV8SIaOLWWH+hsmIv6t3XUJBU\n"
    "fEbugGLeX0HqNagKsA3RU18/jWXClTMKeORsUXRXIaFmI1GIL4FVNGRJr5vGj5aV\n"
    "fd3yJtvd+5DhJDF6kvuvOBXplEA+9yu+SbJzPbVHJ4+/DidnimIJ08mB2o5Hh0dS\n"
    "W1/8cdfTAgMBAAECggEARrym/memu23vmX7pVPIyUtp0oVtc6cdTEiiYA8oSSMdA\n"
    "hiAKcUVou++OsOWMavAmiNbXNc6kMfpBCroNh2tg5VAaVOuJR0slM87AQbtSJeqc\n"
    "OIeYMJH6PLUD55o2cpXtyBGWpkOi0mkp7HXOOnkrZJKMoDIomDd8xjWFG2BqdPtP\n"
    "9+yv66taZ9y97H+kHfyWjlJYD5WuvrpIvt4ZE+cfJXwYUmjWzs2Kr/PnGHL/eOFF\n"
    "CyBonKNsli2awRblkadPpPQinpOheAUxTOOKZ+qahuhJK1lZYYGWMl0HVHMWyc34\n"
    "M9ddH7bIaoUcaRoTKyW2eeuW0+PE0yLR9FrSnj14OQKBgQDppCQZeqIHpMVH5ab2\n"
    "HHaIXurwFmRvQHzEiao8bHlgRVlJl3kLM4zbBeYPq7JiMUsepy2p7439+tvE1nLn\n"
    "coXIe3kZJwI1sLnPHBrXyY915pm068kzEpu6Fny+QA4ku9ozSBPNUw9uzOqujgj1\n"
    "FQhEh9i7Ts1FBxmy+WOLS700aQKBgQDNBa6COpKJ3CJzXWHr7IrO8CYYYtF4b+81\n"
    "j/Ij8n4YU5Wg9u72S4cPS+DMyA+bz+X965gba90nCiv34mQlfWkbqlex6y65NgUh\n"
    "jKYWAm6sFaN7YbHNZN8bPed+EHHGds3c1skGIgv6vCp3o81e8oNBeYxnfDpLJhKh\n"
    "HKR0sV2y2wKBgC1MF3uhHPziYyU3TxF0Hz79OAtoK/ytwgLQteKVHUse5tqvtVYI\n"
    "noxwLlRnc2Q6Llg5DU9fFGZjVmxpL0nUGD/wQGAyAemq47tVtZaUi23OUYqUFCQE\n"
    "vZBsf67a+GMC0KEUnlI2gk13CSDihLYPZ9TxiYF3G7EAWWkrlLMS8hHRAoGBAIlV\n"
    "kPvzOE3Yg8s7dmiO3ryX6SzUpPREJrx+W/jwar7o3oYgYxngpev9K+yA5tO8g5d/\n"
    "xTg5HL8V9TXrFKJ4S3wYsv2fSIEQSoeaq3Z60p+7LvNrEatAMqMQ6Ixtf4kt8+BG\n"
    "kAnnrJacjOXvd5ZuZLXrMb3wXSwRqND7Wr5AQT+ZAoGADlFrdYBOZ2w+3lUozsgS\n"
    "+SCQOVmjMamog+nWj65A860m+ehHXo26ikaVnEItUAJmAeTICyr7hx0OtzCQA4nr\n"
    "zP/kM7BXCpsMjnFPSt63IM6Gzw3swCreIacPnuoXI9RvBbkAjt2FQ8K0Ql6KJ4OP\n"
    "v8+at7q8QCgeeLyLaUKtSxI=\n"
    "-----END PRIVATE KEY-----\n";

using namespace rl;

class TestTls : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        if (!QSslSocket::supportsSsl())
            QSKIP("no TLS backend available in this Qt build");
    }

    // Serve HTTPS with a self-signed cert; the media path must get past the
    // handshake and actually issue its GET.
    void mediaPathAcceptsSelfSignedCertificate()
    {
        const QSslCertificate cert(QByteArray(kTestCertPem), QSsl::Pem);
        const QSslKey key(QByteArray(kTestKeyPem), QSsl::Rsa, QSsl::Pem);
        QVERIFY(!cert.isNull());
        QVERIFY(!key.isNull());

        QSslConfiguration cfg = QSslConfiguration::defaultConfiguration();
        cfg.setLocalCertificate(cert);
        cfg.setPrivateKey(key);
        cfg.setPeerVerifyMode(QSslSocket::VerifyNone); // don't ask the client for one

        QSslServer server;
        server.setSslConfiguration(cfg);
        QVERIFY2(server.listen(QHostAddress::LocalHost), qPrintable(server.errorString()));

        bool sawRequest = false;
        connect(&server, &QSslServer::pendingConnectionAvailable, this, [&] {
            while (QTcpSocket *s = server.nextPendingConnection()) {
                connect(s, &QTcpSocket::readyRead, this, [&sawRequest, s] {
                    if (s->readAll().contains("GET"))
                        sawRequest = true; // handshake completed and FFmpeg spoke HTTP
                });
                connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
            }
        });

        StreamPlayer player;
        player.setSource(QStringLiteral("https://127.0.0.1:%1/playback.flv").arg(server.serverPort()));
        player.start();

        // Poll rather than assert immediately: the open runs on a worker thread.
        QTRY_VERIFY_WITH_TIMEOUT(sawRequest, 15000);
        player.stop();
    }

    // A camera with HTTPS on answers plain HTTP with a redirect (#93). The
    // client reports the HTTPS port, only for a redirect to the same host.
    void httpLoginReportsTheHttpsRedirect_data()
    {
        QTest::addColumn<QByteArray>("answer");
        QTest::addColumn<int>("port");
        const QByteArray moved = "HTTP/1.1 302 Found\r\nContent-Length: 0\r\nConnection: close\r\n";
        QTest::newRow("default port") << moved + "Location: https://127.0.0.1/cgi-bin/api.cgi\r\n\r\n" << 443;
        QTest::newRow("own port") << moved + "Location: https://127.0.0.1:8443/\r\n\r\n" << 8443;
        QTest::newRow("another host") << moved + "Location: https://192.0.2.1/\r\n\r\n" << 0;
        QTest::newRow("still http") << moved + "Location: /login.html\r\n\r\n" << 0;
        QTest::newRow("no redirect")
            << QByteArray("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n") << 0;
    }
    void httpLoginReportsTheHttpsRedirect()
    {
        QFETCH(QByteArray, answer);
        QFETCH(int, port);
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        connect(&server, &QTcpServer::newConnection, this, [&] {
            QTcpSocket *s = server.nextPendingConnection();
            connect(s, &QTcpSocket::readyRead, s, [s, answer] {
                if (!s->readAll().contains("Login"))
                    return;
                s->write(answer);
                s->disconnectFromHost();
            });
            connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
        });
        ReolinkHttpClient client(QStringLiteral("127.0.0.1"), server.serverPort(), false,
                                 QStringLiteral("admin"), QStringLiteral("x"));
        bool ok = true;
        std::unique_ptr<QThread> worker(QThread::create([&] { ok = client.ensureLogin(); }));
        worker->start();
        QTRY_VERIFY_WITH_TIMEOUT(worker->isFinished(), 10000);
        QVERIFY(!ok);
        QCOMPARE(client.lastFailKind(), ReolinkHttpClient::FailKind::Transport);
        QCOMPARE(client.httpsRedirectPort(), port);
    }

    // The Add device check with "Use HTTPS" off, on a camera that has it on:
    // it goes on over HTTPS and says so, for the dialog to save.
    void addDeviceFollowsTheHttpsRedirect()
    {
        QSslConfiguration cfg = QSslConfiguration::defaultConfiguration();
        cfg.setLocalCertificate(QSslCertificate(QByteArray(kTestCertPem), QSsl::Pem));
        cfg.setPrivateKey(QSslKey(QByteArray(kTestKeyPem), QSsl::Rsa, QSsl::Pem));
        cfg.setPeerVerifyMode(QSslSocket::VerifyNone);
        QSslServer camera;
        camera.setSslConfiguration(cfg);
        QVERIFY(camera.listen(QHostAddress::LocalHost));
        connect(&camera, &QSslServer::pendingConnectionAvailable, this, [&] {
            while (QTcpSocket *s = camera.nextPendingConnection()) {
                connect(s, &QTcpSocket::readyRead, s, [s] {
                    const QByteArray request = s->readAll();
                    QByteArray body;
                    if (request.contains("cmd=Login"))
                        body = R"([{"cmd":"Login","code":0,"value":{"Token":{"leaseTime":3600,"name":"abc"}}}])";
                    else if (request.contains("GetDevInfo"))
                        body = R"([{"cmd":"GetDevInfo","code":0,"value":{"DevInfo":{"name":"Yard","model":"W760"}}}])";
                    else if (request.contains("Logout"))
                        body = R"([{"cmd":"Logout","code":0,"value":{"rspCode":200}}])";
                    else
                        return;
                    s->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: "
                             + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                    s->disconnectFromHost();
                });
                connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
            }
        });
        QTcpServer plain;
        QVERIFY(plain.listen(QHostAddress::LocalHost));
        connect(&plain, &QTcpServer::newConnection, this, [&] {
            QTcpSocket *s = plain.nextPendingConnection();
            connect(s, &QTcpSocket::readyRead, s, [s, port = camera.serverPort()] {
                s->readAll();
                s->write("HTTP/1.1 302 Found\r\nContent-Length: 0\r\nConnection: close\r\nLocation: https://127.0.0.1:"
                         + QByteArray::number(port) + "/\r\n\r\n");
                s->disconnectFromHost();
            });
            connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
        });

        QTemporaryDir dir;
        Database db(dir.filePath(QStringLiteral("t.db")));
        QVERIFY(db.open());
        CredentialStore credentials;
        DeviceManager devices(&db, &credentials);
        QSignalSpy https(&devices, &DeviceManager::testDeviceUsesHttps);
        QSignalSpy result(&devices, &DeviceManager::testDeviceResult);
        devices.testDevice(QStringLiteral("127.0.0.1"), QStringLiteral("admin"), QStringLiteral("x"),
                           false, plain.serverPort());
        QTRY_COMPARE_WITH_TIMEOUT(result.size(), 1, 15000);
        QVERIFY2(result.first().at(0).toBool(), qPrintable(result.first().at(1).toString()));
        QCOMPARE(result.first().at(3).toString(), QStringLiteral("W760"));
        QCOMPARE(https.size(), 1);
        QCOMPARE(https.first().at(0).toInt(), int(camera.serverPort()));
    }

    // A Home Hub's camera IDs over HTTP (#108): a web port that doesn't work is
    // passed over, and a refused login there doesn't block the account.
    void channelUidsOverHttp()
    {
        bool refuse = false;
        int logins = 0;
        QTcpServer hub;
        QVERIFY(hub.listen(QHostAddress::LocalHost));
        connect(&hub, &QTcpServer::newConnection, this, [&] {
            while (QTcpSocket *s = hub.nextPendingConnection()) {
                connect(s, &QTcpSocket::readyRead, s, [s, &refuse, &logins] {
                    const QByteArray request = s->readAll();
                    QByteArray body = "[]";
                    if (request.contains("cmd=Login")) {
                        ++logins;
                        body = refuse
                            ? R"([{"cmd":"Login","code":1,"error":{"detail":"password wrong","rspCode":-7}}])"
                            : R"([{"cmd":"Login","code":0,"value":{"Token":{"leaseTime":3600,"name":"abc"}}}])";
                    } else if (request.contains("GetChannelstatus")) {
                        body = R"([{"cmd":"GetChannelstatus","code":0,"value":{"count":2,"status":[)"
                               R"({"channel":0,"name":"A","online":1,"uid":"95270000AAAA"},)"
                               R"({"channel":2,"name":"B","online":1,"uid":"95270000BBBB"}]}}])";
                    }
                    s->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: "
                             + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                    s->disconnectFromHost();
                });
                connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
            }
        });
        const QString host = QStringLiteral("127.0.0.1"), user = QStringLiteral("hubuser");
        const int port = hub.serverPort();
        const auto ask = [&](const QList<std::pair<int, bool>> &ports) {
            auto job = QtConcurrent::run([=] { return fetchChannelUids(host, user, QStringLiteral("x"), ports); });
            [&] { QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 20000); }();
            return job.result();
        };
        const QHash<int, QString> uids = ask({{1, true}, {port, false}}); // nothing listens on port 1
        QCOMPARE(uids.size(), 2);
        QCOMPARE(uids.value(2), QStringLiteral("95270000BBBB"));

        refuse = true;
        logins = 0;
        QVERIFY(ask({{port, false}, {port, false}}).isEmpty());
        QCOMPARE(logins, 1);
        QCOMPARE(bc::LoginGuard::of(host, user)->blocked(), bc::LoginRefusal::None);
    }

    // An open keyring without an entry: the app says so and sends no login
    // until the user asks. A blank password that worked is used again.
    void missingPasswordSendsNoLogin()
    {
        struct NoEntry : CredentialStore {
            bool opened = true;
            bool store(qint64, const QString &, QString *) override { return true; }
            QString lookup(qint64, bool *ok, bool *unavailable, QString *, bool *open) override
            {
                if (ok) *ok = false;
                if (unavailable) *unavailable = false;
                if (open) *open = opened;
                return {};
            }
            bool remove(qint64) override { return true; }
        } credentials;

        int logins = 0;
        QTcpServer camera;
        QVERIFY(camera.listen(QHostAddress::LocalHost));
        connect(&camera, &QTcpServer::newConnection, this, [&] {
            while (QTcpSocket *s = camera.nextPendingConnection()) {
                connect(s, &QTcpSocket::readyRead, s, [s, &logins] {
                    const QByteArray request = s->readAll();
                    QByteArray body = "[]";
                    if (request.contains("cmd=Login")) {
                        ++logins;
                        body = R"([{"cmd":"Login","code":0,"value":{"Token":{"leaseTime":3600,"name":"abc"}}}])";
                    } else if (request.contains("GetDevInfo")) {
                        body = R"([{"cmd":"GetDevInfo","code":0,"value":{"DevInfo":{"name":"Yard","model":"W760"}}}])";
                    }
                    s->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: "
                             + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                    s->disconnectFromHost();
                });
                connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
            }
        });

        QTemporaryDir dir;
        QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, dir.path());
        QCoreApplication::setOrganizationName(QStringLiteral("rl-test"));
        Database db(dir.filePath(QStringLiteral("t.db")));
        QVERIFY(db.open());
        HostRecord rec;
        rec.kind = QStringLiteral("camera");
        rec.name = QStringLiteral("Yard");
        rec.addr = QStringLiteral("127.0.0.1");
        rec.username = QStringLiteral("admin");
        rec.https = false;
        rec.port = camera.serverPort();
        QVERIFY(db.addHost(rec) > 0);
        const auto status = [](DeviceManager &d) { return d.data(d.index(0), DeviceManager::StatusRole).toString(); };
        {
            credentials.opened = false; // not unlocked yet: wait for it
            DeviceManager devices(&db, &credentials);
            QTRY_VERIFY_WITH_TIMEOUT(status(devices).contains(QStringLiteral("waiting")), 3000);
            QCOMPARE(logins, 0);
        }
        credentials.opened = true;
        {
            DeviceManager devices(&db, &credentials);
            QTRY_VERIFY_WITH_TIMEOUT(status(devices).contains(QStringLiteral("no saved password")), 3000);
            QTest::qWait(300);
            QCOMPARE(logins, 0);
            devices.reconnect(0); // the user asks
            QTRY_COMPARE_WITH_TIMEOUT(status(devices), QStringLiteral("online"), 10000);
            QVERIFY(logins > 0);
        }
        logins = 0;
        {
            DeviceManager devices(&db, &credentials);
            QTRY_COMPARE_WITH_TIMEOUT(status(devices), QStringLiteral("online"), 10000);
            QVERIFY(logins > 0);
        }
    }
};

QTEST_MAIN(TestTls)
#include "test_tls.moc"
