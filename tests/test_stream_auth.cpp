// A stream the device refuses for its login is not retried by the player:
// the retry rule, an RTSP camera answering 401, and a native (Baichuan)
// login rejected or locked. Other failures keep reconnecting.
#include "media/StreamPlayer.h"
#include "media/StreamRetry.h"
#include "protocol/BaichuanClient.h"
#include "protocol/BaichuanControl.h"
#include "protocol/BcCrypto.h"
#include "protocol/BcLoginGuard.h"
#include "protocol/BcLoginStatus.h"
#include "protocol/ReolinkHttpClient.h"

#include <QtTest>
#include <QTcpServer>
#include <QTcpSocket>
#include <QPointer>
#include <QTimer>

#include <algorithm>
#include <thread>

extern "C" {
#include <libavutil/error.h>
}

using namespace rl;

namespace {

// An RTSP "camera" on localhost that answers every request with `status`
// (401 with a Digest challenge, or e.g. 404). Counts connections and
// requests, and requests that carried credentials.
class FakeRtsp : public QObject
{
public:
    // `delayMs`: each answer goes that long after its request.
    explicit FakeRtsp(int status, int delayMs = 0) : m_status(status), m_delayMs(delayMs)
    {
        m_server.listen(QHostAddress::LocalHost);
        connect(&m_server, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket *c = m_server.nextPendingConnection()) {
                ++connections;
                auto *buf = new QByteArray;
                connect(c, &QTcpSocket::readyRead, c, [this, c, buf] {
                    *buf += c->readAll();
                    int end;
                    while ((end = buf->indexOf("\r\n\r\n")) >= 0) {
                        const QByteArray req = buf->left(end + 4);
                        buf->remove(0, end + 4);
                        if (m_delayMs > 0)
                            QTimer::singleShot(m_delayMs, c, [this, c, req] { answer(c, req); });
                        else
                            answer(c, req);
                    }
                });
                connect(c, &QTcpSocket::disconnected, c, [c, buf] { delete buf; c->deleteLater(); });
            }
        });
    }
    quint16 port() const { return m_server.serverPort(); }
    int connections = 0;
    int requests = 0;
    int withCredentials = 0;

private:
    void answer(QTcpSocket *c, const QByteArray &req)
    {
        ++requests;
        if (req.toLower().contains("\nauthorization:"))
            ++withCredentials;
        QByteArray cseq;
        for (const QByteArray &line : req.split('\n'))
            if (line.toLower().startsWith("cseq:"))
                cseq = line.mid(5).trimmed();
        QByteArray head = "RTSP/1.0 " + QByteArray::number(m_status)
            + (m_status == 401 ? " Unauthorized" : " Not Found") + "\r\nCSeq: " + cseq + "\r\n";
        if (m_status == 401)
            head += "WWW-Authenticate: Digest realm=\"cam\", nonce=\"0123456789abcdef\"\r\n";
        c->write(head + "Content-Length: 0\r\n\r\n");
        c->flush();
    }

    QTcpServer m_server;
    int m_status;
    int m_delayMs;
};

void putLE32(QByteArray &b, quint32 v)
{
    for (int i = 0; i < 4; ++i)
        b.append(char((v >> (8 * i)) & 0xFF));
}

// A modern-class Baichuan reply (24-byte header, no extension).
QByteArray bcReply(quint32 id, quint16 code, const QByteArray &body)
{
    QByteArray m;
    putLE32(m, 0x0ABCDEF0);
    putLE32(m, id);
    putLE32(m, quint32(body.size()));
    m.append(char(0));
    m.append(char(0));
    m.append(char(1));
    m.append(char(0));
    m.append(char(code & 0xFF));
    m.append(char(code >> 8));
    m.append(char(0x14));
    m.append(char(0x64));
    putLE32(m, 0);
    return m + body;
}

// A Baichuan device on localhost that hands out a nonce, then answers the
// n-th login with statuses[n] (the last one repeats), after `delayMs`.
// Counts connections and login messages, and when each login came.
class FakeBaichuan : public QObject
{
public:
    explicit FakeBaichuan(quint16 status) : FakeBaichuan(QList<quint16>{status}) {}
    explicit FakeBaichuan(QList<quint16> statuses, int delayMs = 0)
        : m_statuses(std::move(statuses)), m_delayMs(delayMs)
    {
        m_server.listen(QHostAddress::LocalHost);
        connect(&m_server, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket *c = m_server.nextPendingConnection()) {
                ++connections;
                auto *step = new int(0);
                connect(c, &QTcpSocket::readyRead, c, [this, c, step] {
                    c->readAll(); // one message per read is enough here
                    if (*step == 0) {
                        c->write(bcReply(1, 200, bc::xorCrypt(
                            "<body><Encryption><nonce>abc</nonce></Encryption></body>", 0)));
                        c->flush();
                    } else if (*step == 1) {
                        const quint16 status = m_statuses.value(logins, m_statuses.last());
                        ++logins;
                        loginTimes.append(m_clock.elapsed());
                        QPointer<QTcpSocket> sock(c);
                        QTimer::singleShot(m_delayMs, this, [sock, status] {
                            if (!sock)
                                return;
                            sock->write(bcReply(1, status, QByteArray()));
                            sock->flush();
                        });
                    }
                    ++*step;
                });
                connect(c, &QTcpSocket::disconnected, c, [c, step] { delete step; c->deleteLater(); });
            }
        });
        m_clock.start();
    }
    quint16 port() const { return m_server.serverPort(); }
    int connections = 0;
    int logins = 0;
    QList<qint64> loginTimes; // ms since the device started

private:
    QTcpServer m_server;
    QList<quint16> m_statuses;
    int m_delayMs;
    QElapsedTimer m_clock;
};

// Each fake device gets its own account: the guard is per (address,
// username), and every fake device is 127.0.0.1. Forgets an earlier test's
// block on a reused port.
QString userOf(quint16 port)
{
    const QString user = QStringLiteral("admin%1").arg(port);
    bc::LoginGuard::of(QStringLiteral("127.0.0.1"), user)->reset();
    return user;
}

BaichuanClient::Params clientParams(const FakeBaichuan &dev, const QString &user, const QString &password)
{
    BaichuanClient::Params p;
    p.host = QStringLiteral("127.0.0.1");
    p.port = dev.port();
    p.username = user;
    p.password = password;
    return p;
}

BaichuanControl::Params controlParams(const FakeBaichuan &dev, const QString &user, const QString &password)
{
    BaichuanControl::Params p;
    p.host = QStringLiteral("127.0.0.1");
    p.port = dev.port();
    p.username = user;
    p.password = password;
    return p;
}

} // namespace

class TestStreamAuth : public QObject
{
    Q_OBJECT

private slots:
    void retryRule()
    {
        using namespace streamretry;
        QVERIFY(isAuthFailure(AVERROR_HTTP_UNAUTHORIZED));
        QVERIFY(isAuthFailure(AVERROR_HTTP_FORBIDDEN));
        QVERIFY(!isAuthFailure(AVERROR_HTTP_NOT_FOUND));
        QVERIFY(!isAuthFailure(AVERROR(ECONNREFUSED)));
        QVERIFY(!isAuthFailure(AVERROR_EOF));
        // A rejected login is never retried, whatever the source.
        for (bool live : {false, true})
            for (bool packet : {false, true})
                for (bool retryOnError : {false, true}) {
                    QVERIFY(!retryAfterOpenFailure(AVERROR_HTTP_UNAUTHORIZED, live, packet, retryOnError));
                    QVERIFY(!retryAfterOpenFailure(AVERROR_HTTP_FORBIDDEN, live, packet, retryOnError));
                }
        // Everything else keeps the old rule.
        QVERIFY(retryAfterOpenFailure(AVERROR(ECONNREFUSED), true, false, false));
        QVERIFY(retryAfterOpenFailure(AVERROR_HTTP_NOT_FOUND, true, false, false));
        QVERIFY(!retryAfterOpenFailure(AVERROR(ECONNREFUSED), false, false, false));
        QVERIFY(retryAfterOpenFailure(AVERROR(ECONNREFUSED), false, false, true));
        QVERIFY(!retryAfterOpenFailure(AVERROR(ECONNREFUSED), true, true, true));
        // The password text names no status: 414 and 419 read the same.
        QVERIFY(!nativeLoginFailureText(AVERROR_HTTP_UNAUTHORIZED).contains(QLatin1String("401")));
        QVERIFY(nativeLoginFailureText(kLoginLocked).contains(QLatin1String("407")));
        QVERIFY(nativeLoginFailureText(kLoginDenied).contains(QLatin1String("406")));
        QCOMPARE(authKind(kLoginLocked), int(AuthLocked));
        QCOMPARE(authKind(kLoginDenied), int(AuthDenied));
        QCOMPARE(authKind(kLoginRefused), int(AuthRefused));
        QCOMPARE(authKind(AVERROR_HTTP_UNAUTHORIZED), int(AuthPassword));
        QCOMPARE(authKind(AVERROR_HTTP_FORBIDDEN), int(AuthForbidden));
        QCOMPARE(authKind(AVERROR_EOF), int(AuthNone));
        // Only a refusal of the login itself holds the whole host; an
        // RTSP/HTTP 403 stops its own stream.
        for (int k : {1, 2, 3, 4})
            QVERIFY(hostWideAuth(k));
        QVERIFY(!hostWideAuth(AuthNone));
        QVERIFY(!hostWideAuth(AuthForbidden));
        // 401/414/419 = password error, 407 = locked, 406 = denied (not
        // retried), the rest = open failed (retried a few times).
        QCOMPARE(bc::loginRefusal(200), bc::LoginRefusal::None);
        for (int st : {401, 414, 419})
            QCOMPARE(bc::loginRefusal(quint16(st)), bc::LoginRefusal::Password);
        QCOMPARE(bc::loginRefusal(407), bc::LoginRefusal::Locked);
        QCOMPARE(bc::loginRefusal(406), bc::LoginRefusal::Denied);
        for (int st : {400, 403, 408, 409, 410, 412, 501})
            QCOMPARE(bc::loginRefusal(quint16(st)), bc::LoginRefusal::Other);
    }

    // RTSP 401: one connection, FFmpeg's own Digest answer to the challenge,
    // then nothing more (the player used to reconnect with backoff forever).
    void rtspUnauthorizedIsNotRetried()
    {
        FakeRtsp cam(401);
        const QString user = userOf(cam.port());
        const QString url = QStringLiteral("rtsp://%1:wrong@127.0.0.1:%2/h264Preview_01_sub").arg(user).arg(cam.port());
        StreamPlayer player;
        QSignalSpy rejected(&player, &StreamPlayer::authRejectedChanged);
        player.setSource(url);
        player.start();
        QTRY_VERIFY_WITH_TIMEOUT(player.authRejected(), 5000);
        QCOMPARE(player.state(), StreamPlayer::State::Error);
        QVERIFY(player.errorString().contains(QLatin1String("401")));
        QTest::qWait(4000); // well past the first reconnect backoff (1 s)
        QCOMPARE(player.state(), StreamPlayer::State::Error);
        qInfo() << "RTSP 401:" << cam.connections << "connection(s)," << cam.requests
                << "request(s)," << cam.withCredentials << "with credentials";
        QCOMPARE(cam.connections, 1);
        QCOMPARE(cam.withCredentials, 1);
        // The 401 blocked the account on the player's thread: another pane
        // with the same login opens nothing.
        QCOMPARE(bc::LoginGuard::of(QStringLiteral("127.0.0.1"), user)->blocked(), bc::LoginRefusal::Password);
        {
            StreamPlayer other;
            other.setSource(url);
            other.start();
            QTRY_VERIFY_WITH_TIMEOUT(other.authRejected(), 3000);
            QCOMPARE(cam.connections, 1);
            other.stop();
        }
        // Retry (a validated login, or resetStreamLogin for a plain URL)
        // clears it, and a new start() tries exactly once more.
        bc::LoginGuard::of(QStringLiteral("127.0.0.1"), user)->reset();
        player.start();
        QVERIFY(!player.authRejected());
        QTRY_VERIFY_WITH_TIMEOUT(player.authRejected(), 5000);
        QTest::qWait(2500);
        QCOMPARE(cam.connections, 2);
        QCOMPARE(cam.withCredentials, 2);
        player.stop();
        QVERIFY(StreamPlayer::waitForWorkers(5000));
    }

    // Other errors keep the reconnect backoff.
    void rtspOtherErrorStillRetries()
    {
        FakeRtsp cam(404);
        StreamPlayer player;
        player.setSource(QStringLiteral("rtsp://127.0.0.1:%1/none").arg(cam.port()));
        player.start();
        QTRY_VERIFY_WITH_TIMEOUT(cam.connections >= 2, 6000);
        QVERIFY(!player.authRejected());
        player.stop();
        QVERIFY(StreamPlayer::waitForWorkers(5000));
    }

    // Native login rejected (401/414/419), locked (407) or denied (406): one login, the
    // player stays in Error with authRejected, nothing reconnects.
    void nativeLoginRejected_data()
    {
        QTest::addColumn<int>("status");
        QTest::addColumn<QString>("text");
        QTest::addColumn<int>("kind");
        QTest::newRow("401") << 401 << QStringLiteral("wrong username or password") << int(streamretry::AuthPassword);
        QTest::newRow("414") << 414 << QStringLiteral("wrong username or password") << int(streamretry::AuthPassword);
        QTest::newRow("419") << 419 << QStringLiteral("wrong username or password") << int(streamretry::AuthPassword);
        QTest::newRow("407 locked") << 407 << QStringLiteral("407") << int(streamretry::AuthLocked);
        QTest::newRow("406 denied") << 406 << QStringLiteral("406") << int(streamretry::AuthDenied);
    }
    void nativeLoginRejected()
    {
        QFETCH(int, status);
        QFETCH(QString, text);
        QFETCH(int, kind);
        FakeBaichuan dev{quint16(status)};
        const QString user = userOf(dev.port());
        BaichuanClient::Params p;
        p.host = QStringLiteral("127.0.0.1");
        p.port = dev.port();
        p.username = user;
        p.password = QStringLiteral("wrong");
        auto client = std::make_shared<BaichuanClient>(p);
        client->start();
        StreamPlayer player;
        QSignalSpy states(&player, &StreamPlayer::stateChanged);
        player.setPacketSource([client](unsigned char *buf, int size) { return client->read(buf, size); },
                               QStringLiteral("h264"), [client] { client->stop(); },
                               QStringLiteral("test native"));
        player.start();
        QTRY_VERIFY_WITH_TIMEOUT(player.authRejected(), 8000);
        QCOMPARE(player.state(), StreamPlayer::State::Error);
        QCOMPARE(player.authKind(), kind);
        QVERIFY2(player.errorString().contains(text), qPrintable(player.errorString()));
        QTest::qWait(4000); // the pane's native reconnect waits 3 s after Stopped
        QCOMPARE(player.state(), StreamPlayer::State::Error); // never Stopped
        qInfo() << "native" << status << ":" << dev.connections << "connection(s)," << dev.logins
                << "login(s)";
        QCOMPARE(dev.connections, 1);
        QCOMPARE(dev.logins, 1);
        player.stop();
        QVERIFY(StreamPlayer::waitForWorkers(5000));
    }

    // Any other refusal (403, 409, ...) is an open failure, not a rejected
    // login: the stream just ends and the owner's reconnect stays allowed.
    void nativeOtherRefusalIsNotAuth_data()
    {
        QTest::addColumn<int>("status");
        QTest::newRow("403") << 403;
        QTest::newRow("409") << 409;
    }
    void nativeOtherRefusalIsNotAuth()
    {
        QFETCH(int, status);
        FakeBaichuan dev{quint16(status)};
        const QString user = userOf(dev.port());
        BaichuanClient::Params p;
        p.host = QStringLiteral("127.0.0.1");
        p.port = dev.port();
        p.username = user;
        p.password = QStringLiteral("x");
        auto client = std::make_shared<BaichuanClient>(p);
        client->start();
        StreamPlayer player;
        player.setPacketSource([client](unsigned char *buf, int size) { return client->read(buf, size); },
                               QStringLiteral("h264"), [client] { client->stop(); },
                               QStringLiteral("test native"));
        player.start();
        QTRY_VERIFY_WITH_TIMEOUT(player.state() == StreamPlayer::State::Stopped
                                     || player.state() == StreamPlayer::State::Error, 8000);
        QVERIFY(!player.authRejected());
        QCOMPARE(dev.logins, 1);
        player.stop();
        QVERIFY(StreamPlayer::waitForWorkers(5000));
    }

    // The login guard on its own: one stream login at a time; the waiters go
    // once it is accepted, fail fast when it got no answer, and give up
    // without logging in once the account is blocked.
    void loginGuardTurns()
    {
        const auto guard = bc::LoginGuard::of(QStringLiteral("guard.test"), QStringLiteral("u1"));
        std::atomic<bool> abort{false};
        bc::LoginRefusal why;
        auto waitFor = [&](std::atomic<int> &out) {
            return std::thread([&] {
                bc::LoginRefusal w;
                out = int(guard->enter(abort, &w));
            });
        };
        QCOMPARE(guard->enter(abort, &why), bc::LoginGuard::Pass::Owner);
        std::atomic<int> second{-1};
        std::thread waiter = waitFor(second);
        QTest::qWait(200);
        QCOMPARE(second.load(), -1); // waiting for the owner's answer
        guard->report(bc::LoginRefusal::None, true, guard->generation(), QStringLiteral("p"));
        guard->leave(true, true);
        waiter.join();
        QCOMPARE(second.load(), int(bc::LoginGuard::Pass::Go));
        // No answer at all: the waiters are released, nothing is counted.
        QCOMPARE(guard->enter(abort, &why), bc::LoginGuard::Pass::Owner);
        std::atomic<int> third{-1};
        waiter = waitFor(third);
        QTest::qWait(200);
        guard->leave(true, false);
        waiter.join();
        QCOMPARE(third.load(), int(bc::LoginGuard::Pass::Released));
        QCOMPARE(guard->blocked(), bc::LoginRefusal::None);
        // A refusal for good blocks everyone, until reset().
        QCOMPARE(guard->enter(abort, &why), bc::LoginGuard::Pass::Owner);
        guard->report(bc::LoginRefusal::Denied, true, guard->generation(), QStringLiteral("p"));
        guard->leave(true, true);
        QCOMPARE(guard->enter(abort, &why), bc::LoginGuard::Pass::Ended);
        QCOMPARE(why, bc::LoginRefusal::Denied);
        // Locked is never replaced by a weaker answer.
        guard->block(bc::LoginRefusal::Locked);
        guard->block(bc::LoginRefusal::Password);
        QCOMPARE(guard->blocked(), bc::LoginRefusal::Locked);
        guard->reset();
        QCOMPARE(guard->blocked(), bc::LoginRefusal::None);
    }

    // An old login's answer can't block a good account: not one from before
    // the last reset (a validated login), nor one with another password.
    void loginGuardIgnoresStaleAnswers()
    {
        const auto guard = bc::LoginGuard::of(QStringLiteral("guard.test"), QStringLiteral("u2"));
        guard->setPassword(QStringLiteral("new"));
        const quint64 before = guard->generation();
        guard->reset();
        guard->report(bc::LoginRefusal::Password, true, before, QStringLiteral("new"));
        QCOMPARE(guard->blocked(), bc::LoginRefusal::None);
        guard->report(bc::LoginRefusal::Password, true, guard->generation(), QStringLiteral("old"));
        QCOMPARE(guard->blocked(), bc::LoginRefusal::None);
        guard->report(bc::LoginRefusal::Password, true, guard->generation(), QStringLiteral("new"));
        QCOMPARE(guard->blocked(), bc::LoginRefusal::Password);
    }

    // Nothing logs in before the saved password is known, nor with an empty
    // password once there is one: those refusals count on the device.
    void loginGuardAwaitsPassword()
    {
        const QString user = QStringLiteral("u-await");
        const QString host = QStringLiteral("guard.test");
        const auto guard = bc::LoginGuard::of(host, user);
        using Pass = bc::LoginGuard::Pass;
        guard->awaitPassword();
        QCOMPARE(bc::LoginTurn(host, user, QString()).pass(), Pass::Released);
        QCOMPARE(bc::LoginTurn(host, user, QStringLiteral("old")).pass(), Pass::Released);
        guard->reset(); // a validated login elsewhere doesn't tell the password
        QCOMPARE(bc::LoginTurn(host, user, QString()).pass(), Pass::Released);
        guard->setPassword(QStringLiteral("pw"));
        QCOMPARE(bc::LoginTurn(host, user, QString()).pass(), Pass::Released);
        QCOMPARE(guard->blocked(), bc::LoginRefusal::None);
        {
            bc::LoginTurn turn(host, user, QStringLiteral("pw"));
            QCOMPARE(turn.pass(), Pass::Owner);
            turn.answer(bc::LoginRefusal::None);
        }
        // A device without a password: the validation says so.
        guard->awaitPassword();
        guard->setPassword(QString());
        QCOMPARE(bc::LoginTurn(host, user, QString()).pass(), Pass::Owner);
    }

    // Other refusals: the account is blocked on the kRefusalAttempts-th.
    void loginGuardRefusalCount()
    {
        const auto guard = bc::LoginGuard::of(QStringLiteral("guard.test"), QStringLiteral("u3"));
        auto refuse = [&] {
            guard->report(bc::LoginRefusal::Other, true, guard->generation(), QStringLiteral("p"));
        };
        for (int i = 0; i < bc::kRefusalAttempts - 1; ++i)
            refuse();
        QCOMPARE(guard->blocked(), bc::LoginRefusal::None);
        refuse();
        QCOMPARE(guard->blocked(), bc::LoginRefusal::Other);
    }

    // Eight panes opening at once with a wrong password: one login, and every
    // stream ends as rejected.
    void nativeGuardOneLoginForMany()
    {
        FakeBaichuan dev{401};
        const QString user = userOf(dev.port());
        QList<std::shared_ptr<BaichuanClient>> clients;
        for (int i = 0; i < 8; ++i) {
            BaichuanClient::Params p;
            p.host = QStringLiteral("127.0.0.1");
            p.port = dev.port();
            p.username = user;
            p.password = QStringLiteral("wrong");
            clients.append(std::make_shared<BaichuanClient>(p));
            clients.last()->start();
        }
        QTRY_VERIFY_WITH_TIMEOUT(std::all_of(clients.begin(), clients.end(),
                                             [](const auto &c) { return c->finished(); }),
                                 8000);
        unsigned char buf[16];
        for (const auto &c : clients)
            QCOMPARE(c->read(buf, sizeof buf), int(AVERROR_HTTP_UNAUTHORIZED));
        qInfo() << "8 streams, wrong password:" << dev.connections << "connection(s),"
                << dev.logins << "login(s)";
        QCOMPARE(dev.logins, 1);
        QCOMPARE(dev.connections, 1);
        QCOMPARE(bc::LoginGuard::of(QStringLiteral("127.0.0.1"), user)->blocked(),
                 bc::LoginRefusal::Password);
        for (const auto &c : clients)
            c->stop();
    }

    // Another refusal (409): 3 logins in all, 3 s apart, then the account is
    // blocked as refused; later streams don't log in.
    void nativeGuardRefusalAttempts()
    {
        FakeBaichuan dev{409};
        const QString user = userOf(dev.port());
        QElapsedTimer t;
        t.start();
        QList<std::shared_ptr<BaichuanClient>> clients;
        for (int i = 0; i < 6; ++i) {
            BaichuanClient::Params p;
            p.host = QStringLiteral("127.0.0.1");
            p.port = dev.port();
            p.username = user;
            p.password = QStringLiteral("x");
            clients.append(std::make_shared<BaichuanClient>(p));
            clients.last()->start();
        }
        QTRY_VERIFY_WITH_TIMEOUT(std::all_of(clients.begin(), clients.end(),
                                             [](const auto &c) { return c->finished(); }),
                                 20000);
        const qint64 ms = t.elapsed();
        unsigned char buf[16];
        int refused = 0, plain = 0;
        for (const auto &c : clients) {
            const int rc = c->read(buf, sizeof buf);
            if (rc == streamretry::kLoginRefused)
                ++refused;
            else if (rc == AVERROR_EOF)
                ++plain;
        }
        qInfo() << "409 x6 streams:" << dev.logins << "login(s) in" << ms << "ms;" << plain
                << "plain end(s)," << refused << "refused for good";
        QCOMPARE(dev.logins, bc::kRefusalAttempts);
        QVERIFY(ms >= (bc::kRefusalAttempts - 1) * bc::kRefusalRetryMs - 200);
        QCOMPARE(plain, bc::kRefusalAttempts - 1);
        QCOMPARE(refused, 6 - (bc::kRefusalAttempts - 1));
        QCOMPARE(bc::LoginGuard::of(QStringLiteral("127.0.0.1"), user)->blocked(),
                 bc::LoginRefusal::Other);
        for (const auto &c : clients)
            c->stop();
    }

    // A session is open (a stream logged in), then the device answers 409
    // (too many users): still 3 refused logins in all, then none.
    void refusalsCountWithSessionOpen()
    {
        FakeBaichuan dev(QList<quint16>{200, 409});
        const QString user = userOf(dev.port());
        auto open = std::make_shared<BaichuanClient>(clientParams(dev, user, QStringLiteral("x")));
        open->start();
        QTRY_COMPARE_WITH_TIMEOUT(dev.logins, 1, 5000);
        QList<std::shared_ptr<BaichuanClient>> more;
        for (int i = 0; i < 6; ++i) {
            more.append(std::make_shared<BaichuanClient>(clientParams(dev, user, QStringLiteral("x"))));
            more.last()->start();
        }
        QTRY_VERIFY_WITH_TIMEOUT(std::all_of(more.begin(), more.end(),
                                             [](const auto &c) { return c->finished(); }),
                                 20000);
        QTest::qWait(500);
        qInfo() << "session open, then 409:" << dev.logins - 1 << "refused login(s)";
        QCOMPARE(dev.logins, 1 + bc::kRefusalAttempts);
        QCOMPARE(bc::LoginGuard::of(QStringLiteral("127.0.0.1"), user)->blocked(), bc::LoginRefusal::Other);
        open->stop();
        for (const auto &c : more)
            c->stop();
    }

    // After a password change, a stream, a settings session and a settings
    // read start together: one login goes, the others wait for its answer
    // and send nothing.
    void oneLoginAcrossPaths()
    {
        FakeBaichuan dev{401};
        const QString user = userOf(dev.port());
        auto stream = std::make_shared<BaichuanClient>(clientParams(dev, user, QStringLiteral("old")));
        std::atomic<int> failures{0};
        auto control = [&] {
            BaichuanControl bc(controlParams(dev, user, QStringLiteral("old")));
            if (!bc.open() && bc.lastFailure() == BaichuanControl::FailureKind::Auth)
                ++failures;
        };
        stream->start();
        std::thread settings(control), read(control);
        QTRY_VERIFY_WITH_TIMEOUT(failures.load() == 2 && stream->finished(), 10000);
        settings.join();
        read.join();
        unsigned char buf[16];
        QCOMPARE(stream->read(buf, sizeof buf), int(AVERROR_HTTP_UNAUTHORIZED));
        qInfo() << "stream + 2 settings sessions, wrong password:" << dev.logins << "login(s)";
        QCOMPARE(dev.logins, 1);
        stream->stop();
    }

    // Settings sessions refused (409): 3 logins in all, never two less than
    // 3 s apart; the 4th open sends nothing.
    void refusalGapForEveryPath()
    {
        FakeBaichuan dev{409};
        const QString user = userOf(dev.port());
        auto control = [&] {
            BaichuanControl bc(controlParams(dev, user, QStringLiteral("x")));
            bc.open();
        };
        std::thread a(control), b(control), c(control);
        QTRY_VERIFY_WITH_TIMEOUT(dev.logins == bc::kRefusalAttempts, 15000);
        a.join();
        b.join();
        c.join();
        BaichuanControl late(controlParams(dev, user, QStringLiteral("x")));
        QVERIFY(!late.open());
        QCOMPARE(late.lastFailure(), BaichuanControl::FailureKind::Refused);
        QVERIFY(late.openBlocked());
        QTest::qWait(300);
        qInfo() << "3 settings sessions, 409: logins at" << dev.loginTimes << "ms";
        QCOMPARE(dev.logins, bc::kRefusalAttempts);
        for (int i = 1; i < dev.loginTimes.size(); ++i)
            QVERIFY2(dev.loginTimes[i] - dev.loginTimes[i - 1] >= bc::kRefusalRetryMs - 100,
                     qPrintable(QStringLiteral("gap %1 ms").arg(dev.loginTimes[i] - dev.loginTimes[i - 1])));
    }

    // The owner's login got no answer: the RTSP panes waiting behind it are
    // released and connect to nothing (as native and HTTP). Their reconnect
    // takes a fresh turn: one login goes, its 401 blocks, the rest stop.
    void rtspReleasedSendsNothing()
    {
        FakeRtsp cam(401);
        const QString user = userOf(cam.port());
        const auto guard = bc::LoginGuard::of(QStringLiteral("127.0.0.1"), user);
        const QString url = QStringLiteral("rtsp://%1:wrong@127.0.0.1:%2/h264Preview_01_sub").arg(user).arg(cam.port());
        std::atomic<bool> never{false};
        bc::LoginRefusal why;
        QCOMPARE(guard->enter(never, &why), bc::LoginGuard::Pass::Owner); // a login in flight
        QList<std::shared_ptr<StreamPlayer>> players;
        for (int i = 0; i < 3; ++i) {
            players.append(std::make_shared<StreamPlayer>());
            players.last()->setSource(url);
            players.last()->start();
        }
        QTest::qWait(500);
        QCOMPARE(cam.connections, 0); // waiting for the owner's answer
        guard->leave(true, false);    // ...which never came
        QTest::qWait(300);            // inside the first reconnect backoff
        QCOMPARE(cam.connections, 0);
        QTRY_VERIFY_WITH_TIMEOUT(std::all_of(players.begin(), players.end(),
                                             [](const auto &p) { return p->authRejected(); }),
                                 8000);
        qInfo() << "released RTSP x3, then a fresh turn:" << cam.connections << "connection(s)";
        QCOMPARE(cam.connections, 1);
        QCOMPARE(guard->blocked(), bc::LoginRefusal::Password);
        for (const auto &p : players)
            p->stop();
        QVERIFY(StreamPlayer::waitForWorkers(5000));
    }

    // One account however a path spells its host: an RTSP URL's QUrl::host()
    // is lowercase, a device entry keeps the address as typed.
    void guardKeyIgnoresHostSpelling()
    {
        const QString user = QStringLiteral("case-user");
        const auto a = bc::LoginGuard::of(QStringLiteral("NVR.Local"), user);
        QCOMPARE(bc::LoginGuard::of(QStringLiteral("nvr.local"), user), a);
        QCOMPARE(bc::LoginGuard::of(QStringLiteral(" nvr.LOCAL "), user), a);
        QCOMPARE(bc::LoginGuard::of(QStringLiteral("[FE80::1]"), user), bc::LoginGuard::of(QStringLiteral("fe80::1"), user));
        QVERIFY(bc::LoginGuard::of(QStringLiteral("nvr.local"), QStringLiteral("other")) != a);
        QVERIFY(bc::LoginGuard::sameHost(QStringLiteral("NVR.local"), QUrl(QStringLiteral("rtsp://u:p@NVR.local/x")).host()));
        // The hook names the normalised host; a reset by the typed address
        // clears what the RTSP 401 blocked.
        a->reset();
        bc::LoginGuard::Blocked seen;
        bc::LoginGuard::setBlockedHook([&](const bc::LoginGuard::Blocked &b) { seen = b; });
        const auto viaUrl = bc::LoginGuard::of(QUrl(QStringLiteral("rtsp://u:p@NVR.Local/x")).host(), user);
        viaUrl->report(bc::LoginRefusal::Password, true, viaUrl->generation(), QStringLiteral("p"));
        bc::LoginGuard::setBlockedHook({});
        QVERIFY(bc::LoginGuard::sameHost(seen.host, QStringLiteral("NVR.Local")));
        QCOMPARE(a->blocked(), bc::LoginRefusal::Password);
        bc::LoginGuard::of(QStringLiteral("NVR.Local"), user)->reset();
        QCOMPARE(viaUrl->blocked(), bc::LoginRefusal::None);
    }

    // A wait for the turn is bounded, ends on abort, and never happens on
    // the GUI thread.
    void turnWaitBounded()
    {
        const auto guard = bc::LoginGuard::of(QStringLiteral("guard.test"), QStringLiteral("u-wait"));
        guard->reset();
        std::atomic<bool> abort{false};
        bc::LoginRefusal why;
        QCOMPARE(guard->enter(abort, &why), bc::LoginGuard::Pass::Owner);
        QElapsedTimer t;
        t.start();
        QCOMPARE(guard->enter(abort, &why), bc::LoginGuard::Pass::Released); // GUI thread
        QVERIFY(t.elapsed() < 100);
        std::atomic<int> bounded{-1};
        std::thread w([&] {
            bc::LoginRefusal ww;
            bounded = int(guard->enter(abort, &ww, 400));
        });
        t.restart();
        w.join();
        QCOMPARE(bounded.load(), int(bc::LoginGuard::Pass::Released));
        QVERIFY(t.elapsed() >= 350 && t.elapsed() < 1500);
        std::atomic<int> aborted{-1};
        std::thread a([&] {
            bc::LoginRefusal ww;
            aborted = int(guard->enter(abort, &ww));
        });
        QTest::qWait(200);
        t.restart();
        abort = true;
        a.join();
        QVERIFY(t.elapsed() < 1000);
        QCOMPARE(aborted.load(), int(bc::LoginGuard::Pass::Ended));
        guard->leave(true, true);
    }

    // A pane that waited ~8 s for another login still gets its whole open
    // timeout (10 s): the camera here answers 3 s after each request, which
    // would have run past a deadline started before the wait. A pane stopped
    // while waiting ends at once.
    void turnWaitKeepsOpenTimeout()
    {
        FakeRtsp cam(401, 3000);
        const QString user = userOf(cam.port());
        const auto guard = bc::LoginGuard::of(QStringLiteral("127.0.0.1"), user);
        const QString url = QStringLiteral("rtsp://%1:wrong@127.0.0.1:%2/h264Preview_01_sub").arg(user).arg(cam.port());
        std::atomic<bool> never{false};
        bc::LoginRefusal why;
        QCOMPARE(guard->enter(never, &why), bc::LoginGuard::Pass::Owner);
        StreamPlayer player, stopped;
        player.setSource(url);
        stopped.setSource(url);
        player.start();
        stopped.start();
        QTest::qWait(1000);
        QElapsedTimer t;
        t.start();
        stopped.stop();
        QTest::qWait(7000); // the owner's login takes ~8 s, then is accepted
        QCOMPARE(cam.connections, 0);
        guard->report(bc::LoginRefusal::None, true, guard->generation(), QStringLiteral("good"));
        guard->leave(true, true);
        QElapsedTimer open;
        open.start();
        QTRY_VERIFY_WITH_TIMEOUT(player.authRejected() || player.state() == StreamPlayer::State::Error, 15000);
        qInfo() << "waited ~8 s, then after" << open.elapsed() << "ms:" << player.errorString()
                << cam.requests << "request(s)";
        QVERIFY(player.authRejected());
        QVERIFY(player.errorString().contains(QLatin1String("401")));
        // The first open got its answer: no timeout and reconnect first.
        QCOMPARE(cam.connections, 1);
        QVERIFY(open.elapsed() < 8000);
        QCOMPARE(guard->blocked(), bc::LoginRefusal::Password);
        player.stop();
        QVERIFY(StreamPlayer::waitForWorkers(5000));
        QVERIFY(t.elapsed() < 30000);
    }

    // token() (the GUI thread's playback URLs) never waits for a login: not
    // for its turn, not for the request.
    void tokenNeverWaitsForLogin()
    {
        const QString user = QStringLiteral("http-wait");
        const auto guard = bc::LoginGuard::of(QStringLiteral("127.0.0.1"), user);
        guard->reset();
        std::atomic<bool> never{false};
        bc::LoginRefusal why;
        QCOMPARE(guard->enter(never, &why), bc::LoginGuard::Pass::Owner); // a native login in flight
        ReolinkHttpClient client(QStringLiteral("127.0.0.1"), 9, false, user, QStringLiteral("p"));
        std::atomic<int> result{-1};
        std::thread poll([&] { result = client.ensureLogin() ? 1 : 0; });
        QTest::qWait(300);
        QCOMPARE(result.load(), -1); // waiting for the turn
        QElapsedTimer t;
        t.start();
        QVERIFY(client.token().isEmpty());
        QVERIFY(t.elapsed() < 50);
        guard->leave(true, false); // no answer: released, nothing sent
        poll.join();
        QCOMPARE(result.load(), 0);
    }

    // A validated login (reset) while a 401 is on its way: the old answer
    // holds nothing, and the stream ends as a plain end, not as rejected.
    void resetDuringLoginIgnoresOldAnswer()
    {
        FakeBaichuan dev(QList<quint16>{401}, 1000);
        const QString user = userOf(dev.port());
        auto client = std::make_shared<BaichuanClient>(clientParams(dev, user, QStringLiteral("x")));
        client->start();
        QTRY_COMPARE_WITH_TIMEOUT(dev.logins, 1, 5000);
        bc::LoginGuard::of(QStringLiteral("127.0.0.1"), user)->reset();
        QTRY_VERIFY_WITH_TIMEOUT(client->finished(), 5000);
        unsigned char buf[16];
        QCOMPARE(client->read(buf, sizeof buf), int(AVERROR_EOF));
        QCOMPARE(bc::LoginGuard::of(QStringLiteral("127.0.0.1"), user)->blocked(), bc::LoginRefusal::None);
        client->stop();
    }
};

QTEST_MAIN(TestStreamAuth)
#include "test_stream_auth.moc"
