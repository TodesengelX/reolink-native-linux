#include "protocol/BaichuanClient.h"
#include "protocol/BaichuanControl.h"
#include "protocol/BcFrame.h"
#include "protocol/BcCrypto.h"

#include <QtTest>
#include <QTcpServer>
#include <QTcpSocket>
#include <QElapsedTimer>

#include <future>

extern "C" {
#include <libavutil/error.h>
}

using namespace rl;

namespace {

void putLE32(QByteArray &b, quint32 v)
{
    b.append(char(v & 0xFF));
    b.append(char((v >> 8) & 0xFF));
    b.append(char((v >> 16) & 0xFF));
    b.append(char((v >> 24) & 0xFF));
}

// A modern-class (0x6414) BC reply: 24-byte header, no Extension.
QByteArray reply(quint32 id, quint16 msgNum, quint16 code, const QByteArray &body)
{
    QByteArray m;
    putLE32(m, 0x0ABCDEF0);
    putLE32(m, id);
    putLE32(m, static_cast<quint32>(body.size()));
    m.append(char(0)); // channel
    m.append(char(0)); // stream type
    m.append(char(msgNum & 0xFF));
    m.append(char(msgNum >> 8));
    m.append(char(code & 0xFF));
    m.append(char(code >> 8));
    m.append(char(0x14));
    m.append(char(0x64));
    putLE32(m, 0); // payload offset
    m.append(body);
    return m;
}

// Wait until the client has sent at least one more complete-looking message.
bool awaitRequest(QTcpSocket *conn)
{
    if (conn->bytesAvailable() == 0 && !conn->waitForReadyRead(5000))
        return false;
    conn->readAll();
    return true;
}

// A header claiming `bodyLen` bytes, with no body after it.
QByteArray headerOnly(quint32 id, quint32 bodyLen)
{
    QByteArray m = reply(id, 0, 200, QByteArray());
    m[8] = char(bodyLen & 0xFF);
    m[9] = char((bodyLen >> 8) & 0xFF);
    m[10] = char((bodyLen >> 16) & 0xFF);
    m[11] = char((bodyLen >> 24) & 0xFF);
    return m;
}

// Runs BaichuanControl::open() against `server`, answering the hello with
// `beforeNonce` + the nonce reply, and the login with 200. Returns the
// accepted connection (the control is open when *opened is true).
QTcpSocket *fakeLogin(QTcpServer &server, const QByteArray &beforeNonce)
{
    if (!server.waitForNewConnection(5000))
        return nullptr;
    QTcpSocket *conn = server.nextPendingConnection();
    if (!conn || !awaitRequest(conn))
        return nullptr;
    conn->write(beforeNonce
                + reply(1, 0, 200, bc::xorCrypt("<body><Encryption><nonce>abc</nonce></Encryption></body>", 0)));
    conn->flush();
    if (!awaitRequest(conn))
        return nullptr;
    conn->write(reply(1, 0, 200, QByteArray()));
    conn->flush();
    return conn;
}

BaichuanControl::Params controlParams(quint16 port)
{
    BaichuanControl::Params p;
    p.host = QStringLiteral("127.0.0.1");
    p.port = port;
    p.username = QStringLiteral("admin");
    p.password = QStringLiteral("pw");
    p.replyTimeoutMs = 2000;
    return p;
}

} // namespace

class TestBaichuan : public QObject
{
    Q_OBJECT

private slots:
    // The device dropping a live stream must end it (EOF to the reader) instead
    // of leaving the network loop spinning on a dead socket forever.
    void liveStreamEndsWhenDeviceDisconnects()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));

        BaichuanClient::Params p;
        p.host = QStringLiteral("127.0.0.1");
        p.port = server.serverPort();
        p.username = QStringLiteral("admin");
        p.password = QStringLiteral("pw");
        auto client = std::make_shared<BaichuanClient>(p);
        client->start();

        QVERIFY(server.waitForNewConnection(5000));
        QTcpSocket *conn = server.nextPendingConnection();
        QVERIFY(conn);

        // Legacy upgrade -> nonce; modern login -> 200; preview request -> hang up.
        QVERIFY(awaitRequest(conn));
        conn->write(reply(1, 1, 200,
                          bc::xorCrypt("<body><Encryption><nonce>abc</nonce></Encryption></body>", 0)));
        conn->flush();
        QVERIFY(awaitRequest(conn));
        conn->write(reply(1, 1, 200, QByteArray()));
        conn->flush();
        QVERIFY(awaitRequest(conn));
        conn->abort();

        auto reader = std::async(std::launch::async, [client] {
            unsigned char buf[4096];
            return client->read(buf, sizeof(buf));
        });
        const bool ended = reader.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
        if (!ended)
            client->stop(); // unblock the reader so the test can finish
        QVERIFY2(ended, "read() still blocked 5s after the device hung up");
        QCOMPARE(reader.get(), AVERROR_EOF);
    }
    // The resync rule: skip to the next magic; with none, keep only a
    // possible magic start split across reads.
    void resyncFindsNextMagic()
    {
        QByteArray buf = QByteArray("junk!") + reply(10, 0, 200, "x");
        QCOMPARE(bc::resyncFrame(buf), qsizetype(5));
        QVERIFY(bc::startsWithMagic(buf));

        QByteArray none("abcdefgh");
        QCOMPARE(bc::resyncFrame(none), qsizetype(5));
        QCOMPARE(none, QByteArray("fgh"));

        // From offset 1: drop this frame's header, keep the next frame.
        QByteArray two = headerOnly(5, 0xFFFFFFE8u) + reply(6, 0, 200, QByteArray());
        QCOMPARE(bc::resyncFrame(two, 1), qsizetype(24));
        QVERIFY(bc::startsWithMagic(two));

        QByteArray tiny("ab");
        QCOMPARE(bc::resyncFrame(tiny), qsizetype(0));
    }

    // The reverse magic starts a frame only on cmd 109.
    void reverseMagicOnlyForCmd109()
    {
        auto reversed = [](quint32 id, quint16 code) {
            QByteArray m = reply(id, 0, code, QByteArray());
            m[0] = char(0xA0);
            m[1] = char(0xCB);
            m[2] = char(0xED);
            m[3] = char(0x0F);
            return m;
        };
        QCOMPARE(bc::checkFrameStart(reversed(109, 200)), bc::FrameStart::Valid);
        QCOMPARE(bc::checkFrameStart(reversed(80, 200)), bc::FrameStart::Invalid);
        QCOMPARE(bc::checkFrameStart(reversed(80, 200).left(6)), bc::FrameStart::NeedMore);
        QByteArray buf = reversed(80, 200) + reversed(109, 200);
        QCOMPARE(bc::resyncFrame(buf, 1), qsizetype(24));

        // On the wire: a reverse-magic cmd 80 reply (status 500) is skipped,
        // the normal one after it (200) is the answer.
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        auto status = std::async(std::launch::async, [port = server.serverPort()] {
            BaichuanControl bc(controlParams(port));
            if (!bc.open())
                return -1;
            quint16 st = 0;
            bc.transact(80, -1, QByteArray(), &st);
            return int(st);
        });
        QTcpSocket *conn = fakeLogin(server, QByteArray());
        QVERIFY(conn);
        QVERIFY(awaitRequest(conn));
        conn->write(reversed(80, 500) + reply(80, 1, 200, QByteArray()));
        conn->flush();
        QVERIFY(status.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        QCOMPARE(status.get(), 200);
    }

    // Bytes that are not a message before the hello's reply: the reader
    // skips them instead of waiting out the timeout.
    void openSkipsGarbageBeforeNonce()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        auto opened = std::async(std::launch::async, [port = server.serverPort()] {
            BaichuanControl bc(controlParams(port));
            return bc.open();
        });
        QTcpSocket *conn = fakeLogin(server, QByteArray("\x01\x02garbage-not-a-frame", 22));
        QVERIFY(conn);
        QVERIFY(opened.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        QVERIFY(opened.get());
    }

    // A corrupt length used to make the parser consume nothing and loop
    // forever. Now the header is dropped and the valid reply after it is
    // found.
    void corruptLengthIsDropped()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        auto status = std::async(std::launch::async, [port = server.serverPort()] {
            BaichuanControl bc(controlParams(port));
            if (!bc.open())
                return -1;
            quint16 st = 0;
            bc.transact(80, -1, QByteArray(), &st);
            return int(st);
        });
        QTcpSocket *conn = fakeLogin(server, QByteArray());
        QVERIFY(conn);
        QVERIFY(awaitRequest(conn)); // the cmd 80 request
        conn->write(headerOnly(33, 0xFFFFFFE8u) + reply(80, 1, 200, QByteArray()));
        conn->flush();
        QVERIFY2(status.wait_for(std::chrono::seconds(5)) == std::future_status::ready,
                 "transact still running 5 s after a corrupt length");
        QCOMPARE(status.get(), 200);
    }

    void logoutFrame()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        auto answered = std::async(std::launch::async, [port = server.serverPort()] {
            BaichuanControl bc(controlParams(port));
            if (!bc.open())
                return -1;
            return bc.logout(2000) ? 1 : 0;
        });
        QTcpSocket *conn = fakeLogin(server, QByteArray());
        QVERIFY(conn);
        QByteArray frame;
        QElapsedTimer t;
        t.start();
        while (frame.size() < 24 && t.elapsed() < 5000)
            if (conn->waitForReadyRead(200))
                frame += conn->readAll();
        QVERIFY(frame.size() >= 24);
        const auto le32 = [&](int at) {
            return quint32(quint8(frame[at])) | quint32(quint8(frame[at + 1])) << 8
                   | quint32(quint8(frame[at + 2])) << 16 | quint32(quint8(frame[at + 3])) << 24;
        };
        QCOMPARE(le32(0), 0x0ABCDEF0u);
        QCOMPARE(le32(4), 2u);
        QCOMPARE(quint8(frame[18]), quint8(0x14)); // class 0x6414
        QCOMPARE(quint8(frame[19]), quint8(0x64));
        QCOMPARE(le32(20), 0u);                  // payload offset: no Extension
        const quint32 len = le32(8);
        while (quint32(frame.size()) < 24 + len && t.elapsed() < 5000)
            if (conn->waitForReadyRead(200))
                frame += conn->readAll();
        const QByteArray body = bc::open(bc::Cipher::Aes, frame.mid(24, int(len)),
                                         bc::aesKey(QStringLiteral("abc"), QStringLiteral("pw")),
                                         quint8(frame[12]));
        QCOMPARE(body, QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n"
                                  "<LoginUser version=\"1.1\">\n<userVer>1</userVer>\n</LoginUser>\n</body>\n"));
        conn->write(reply(2, 0, 200, QByteArray()));
        conn->flush();
        QVERIFY(answered.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        QCOMPARE(answered.get(), 1);
    }

    // An oversized length (over the 16 MiB cap) and a truncated message:
    // transact gives up at its reply timeout, it doesn't hang or buffer.
    void oversizedAndTruncatedTimeOut()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        auto result = std::async(std::launch::async, [port = server.serverPort()] {
            BaichuanControl bc(controlParams(port));
            if (!bc.open())
                return qint64(-1);
            QElapsedTimer t;
            t.start();
            quint16 st = 0;
            bc.transact(80, -1, QByteArray(), &st);
            return st == 0 ? t.elapsed() : qint64(-2);
        });
        QTcpSocket *conn = fakeLogin(server, QByteArray());
        QVERIFY(conn);
        QVERIFY(awaitRequest(conn));
        // 32 MiB claimed, then a message cut off after half its body.
        conn->write(headerOnly(80, 32u * 1024u * 1024u) + reply(80, 1, 200, QByteArray(100, 'x')).left(74));
        conn->flush();
        QVERIFY(result.wait_for(std::chrono::seconds(6)) == std::future_status::ready);
        const qint64 ms = result.get();
        QVERIFY2(ms >= 1500 && ms < 4000, qPrintable(QString::number(ms)));
    }

    // The device hanging up mid-reply ends the wait at once, not at the timeout.
    void closedSocketEndsWait()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        auto result = std::async(std::launch::async, [port = server.serverPort()] {
            BaichuanControl::Params p = controlParams(port);
            p.replyTimeoutMs = 10000;
            BaichuanControl bc(p);
            if (!bc.open())
                return qint64(-1);
            QElapsedTimer t;
            t.start();
            bc.transact(80, -1, QByteArray());
            return t.elapsed();
        });
        QTcpSocket *conn = fakeLogin(server, QByteArray());
        QVERIFY(conn);
        QVERIFY(awaitRequest(conn));
        conn->abort();
        QVERIFY(result.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        QVERIFY(result.get() < 3000);
    }
};

QTEST_GUILESS_MAIN(TestBaichuan)
#include "test_baichuan.moc"
