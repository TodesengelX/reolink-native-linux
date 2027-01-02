// The shared per-device Baichuan control session (BcHostSession / BcLease)
// against a fake device on a local QTcpServer.
#include "device/BcHostSession.h"
#include "device/BcJobSession.h"
#include "device/BcSearch.h"
#include "device/HostReadQueue.h"
#include "device/HostSessionLimit.h"
#include "device/PendingJobs.h"
#include "device/ReadFailure.h"
#include "protocol/BaichuanControl.h"
#include "protocol/BaichuanFeatures.h"
#include "protocol/BaichuanRecording.h"
#include "protocol/BcCrypto.h"

#include <QElapsedTimer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QtTest>

#include <atomic>
#include <future>
#include <thread>
#include <tuple>

#include <netinet/in.h>
#include <sys/socket.h>

using namespace rl;

namespace {

void putLE32(QByteArray &b, quint32 v)
{
    for (int i = 0; i < 4; ++i)
        b.append(char((v >> (8 * i)) & 0xFF));
}
quint32 le32(const QByteArray &b, int at)
{
    return quint32(quint8(b[at])) | quint32(quint8(b[at + 1])) << 8 | quint32(quint8(b[at + 2])) << 16
           | quint32(quint8(b[at + 3])) << 24;
}

// The client's end of `conn`, which is in this process too; -1 if not found.
static int clientSocket(const QTcpSocket *conn)
{
    for (int fd = 0; fd < 1024; ++fd) {
        sockaddr_in local{}, peer{};
        socklen_t n = sizeof local, m = sizeof peer;
        if (getsockname(fd, reinterpret_cast<sockaddr *>(&local), &n) == 0 && local.sin_family == AF_INET
            && getpeername(fd, reinterpret_cast<sockaddr *>(&peer), &m) == 0
            && ntohs(local.sin_port) == conn->peerPort() && ntohs(peer.sin_port) == conn->localPort())
            return fd;
    }
    return -1;
}

// Waits until a reset has reached the socket, without taking the error from
// whoever reads it: a reset socket has no peer any more.
static bool resetArrived(int fd, int ms = 1000)
{
    QElapsedTimer t;
    t.start();
    do {
        sockaddr_storage peer{};
        socklen_t n = sizeof peer;
        if (getpeername(fd, reinterpret_cast<sockaddr *>(&peer), &n) != 0)
            return true;
        std::this_thread::yield();
    } while (t.elapsed() < ms);
    return false;
}

// A fake Reolink device: one connection at a time, the AES login (nonce
// "abc", password "pw"), then requests read and answered by the test.
struct FakeDevice {
    struct Req {
        quint32 cmd = 0;
        quint8 chId = 0;
        quint32 messId = 0;
        QByteArray ext;  // decrypted
        QByteArray body; // decrypted
        QByteArray raw;  // the whole frame as sent
    };

    QTcpServer server;
    QTcpSocket *conn = nullptr;
    QByteArray buf;
    const QByteArray key = bc::aesKey(QStringLiteral("abc"), QStringLiteral("pw"));
    quint16 loginStatus = 200;
    // The hello's status picks the cipher (0xDD01: XOR, BcCrypto).
    quint16 nonceStatus = 200;
    bc::Cipher cipher = bc::Cipher::Aes;
    QByteArray deviceInfo = "<body><DeviceInfo version=\"1.1\"><type>nvr</type><channelNum>8</channelNum>"
                            "</DeviceInfo></body>";

    FakeDevice() { server.listen(QHostAddress::LocalHost); }

    static QByteArray frame(quint32 cmd, quint8 chId, quint32 messId, quint16 status, const QByteArray &ext,
                            const QByteArray &body)
    {
        QByteArray m;
        putLE32(m, 0x0ABCDEF0);
        putLE32(m, cmd);
        putLE32(m, quint32(ext.size() + body.size()));
        m.append(char(chId));
        m.append(char(messId & 0xFF));
        m.append(char((messId >> 8) & 0xFF));
        m.append(char((messId >> 16) & 0xFF));
        m.append(char(status & 0xFF));
        m.append(char(status >> 8));
        m.append(char(0x14));
        m.append(char(0x64));
        putLE32(m, quint32(ext.size()));
        return m + ext + body;
    }

    // One whole message from the client (raw), waiting up to ms.
    bool readFrame(QByteArray *out, int ms = 5000)
    {
        QElapsedTimer t;
        t.start();
        for (;;) {
            if (buf.size() >= 20) {
                const quint16 cls = quint16(quint8(buf[18])) | quint16(quint8(buf[19])) << 8;
                const int header = cls == 0x6514 ? 20 : 24;
                const qsizetype len = header + qsizetype(le32(buf, 8));
                if (buf.size() >= len) {
                    *out = buf.left(len);
                    buf.remove(0, len);
                    return true;
                }
            }
            const int left = ms - int(t.elapsed());
            if (!conn || left <= 0)
                return false;
            if (conn->waitForReadyRead(qMin(left, 100)))
                buf += conn->readAll();
            else if (conn->state() != QAbstractSocket::ConnectedState)
                return false;
        }
    }

    // Takes the next connection and answers its hello and login.
    bool accept(int ms = 5000)
    {
        if (!server.waitForNewConnection(ms))
            return false;
        conn = server.nextPendingConnection();
        buf.clear();
        QByteArray f;
        if (!readFrame(&f)) // hello
            return false;
        conn->write(frame(1, 0, 0, nonceStatus, {}, bc::xorCrypt("<body><Encryption><nonce>abc</nonce></Encryption></body>", 0)));
        conn->flush();
        if (!readFrame(&f)) // login
            return false;
        conn->write(frame(1, 0, 0, loginStatus, {}, loginStatus == 200 ? bc::xorCrypt(deviceInfo, 0) : QByteArray()));
        conn->flush();
        return true;
    }

    bool next(Req *r, int ms = 5000)
    {
        QByteArray f;
        if (!readFrame(&f, ms))
            return false;
        r->raw = f;
        r->cmd = le32(f, 4);
        r->chId = quint8(f[12]);
        r->messId = quint32(quint8(f[13])) | quint32(quint8(f[14])) << 8 | quint32(quint8(f[15])) << 16;
        const quint32 off = le32(f, 20);
        const QByteArray payload = f.mid(24);
        r->ext = off ? bc::open(cipher, payload.left(int(off)), key, r->chId) : QByteArray();
        r->body = payload.size() > int(off) ? bc::open(cipher, payload.mid(int(off)), key, r->chId)
                                             : QByteArray();
        return true;
    }

    void reply(const Req &r, quint16 status, const QByteArray &xml)
    {
        conn->write(frame(r.cmd, r.chId, r.messId, status, {}, bc::seal(cipher, xml, key, r.chId)));
        conn->flush();
    }
    void push(quint32 cmd, const QByteArray &xml)
    {
        conn->write(frame(cmd, 0, 0, 200, {}, bc::seal(cipher, xml, key, 0)));
        conn->flush();
    }
};

QByteArray xml(const QByteArray &inner)
{
    return "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>" + inner + "</body>\n";
}

// Each test logs in as its own user: bc::LoginGuard is per (address, user)
// for the whole process, and one test's refusal must not block the next.
BaichuanControl::Params params(quint16 port, const char *user)
{
    BaichuanControl::Params p;
    p.host = QStringLiteral("127.0.0.1");
    p.port = port;
    p.username = QString::fromLatin1(user);
    p.password = QStringLiteral("pw");
    p.replyTimeoutMs = 3000;
    return p;
}

// A session whose logout at the end waits briefly: the fake device has
// usually stopped answering by then.
std::shared_ptr<BcHostSession> quickSession(quint16 port, const char *user,
                                            BcHostSession::Options o = BcHostSession::Options())
{
    if (o.logoutWaitMs == BcHostSession::Options().logoutWaitMs)
        o.logoutWaitMs = 300;
    return std::make_shared<BcHostSession>(params(port, user), o);
}

template <typename T>
bool ready(std::future<T> &f, int ms = 5000)
{
    return f.wait_for(std::chrono::milliseconds(ms)) == std::future_status::ready;
}

// Runs the fake device's side (logins, answers 200) until `f` is ready.
template <typename T>
bool serveUntil(FakeDevice &dev, std::future<T> &f, int ms)
{
    QElapsedTimer t;
    t.start();
    while (f.wait_for(std::chrono::milliseconds(10)) != std::future_status::ready) {
        if (t.elapsed() > ms)
            return false;
        dev.accept(0);
        FakeDevice::Req r;
        while (dev.conn && dev.next(&r, 5))
            dev.reply(r, 200, xml("<ok/>"));
    }
    return true;
}

} // namespace

class TestBcSession : public QObject
{
    Q_OBJECT

private slots:
    // Two requests in flight; the device answers the second first. Each
    // caller gets its own reply (matched by message number), on one login.
    void outOfOrderReplies()
    {
        FakeDevice dev;
        auto s = quickSession(dev.server.serverPort(), "ooo");
        auto a = std::async(std::launch::async, [s] { return s->request(100, 100, -1, {}, {}, 3000, true); });
        QVERIFY(dev.accept());
        FakeDevice::Req r1;
        QVERIFY(dev.next(&r1));
        auto b = std::async(std::launch::async, [s] { return s->request(101, 101, -1, {}, {}, 3000, true); });
        FakeDevice::Req r2;
        QVERIFY(dev.next(&r2));
        QCOMPARE(r1.cmd, 100u);
        QCOMPARE(r2.cmd, 101u);
        QVERIFY(r1.messId != r2.messId);
        dev.reply(r2, 200, xml("<b/>"));
        dev.reply(r1, 200, xml("<a/>"));
        QVERIFY(ready(a) && ready(b));
        const auto ra = a.get(), rb = b.get();
        QCOMPARE(ra.status, quint16(200));
        QVERIFY(ra.xml.contains("<a/>"));
        QVERIFY(rb.xml.contains("<b/>"));
        QCOMPARE(s->loginCount(), 1);
    }

    // Two requests of the same command: with serialising off both are in
    // flight and the replies (reversed) still reach the right caller; with
    // it on (the default) the second goes only after the first's reply.
    void duplicateSameCommand()
    {
        {
            FakeDevice dev;
            BcHostSession::Options o;
            o.serialiseSameCommand = false;
            auto s = quickSession(dev.server.serverPort(), "dup1", o);
            auto a = std::async(std::launch::async, [s] { return s->request(200, 200, 0, {}, "<x>1</x>", 3000, true); });
            QVERIFY(dev.accept());
            FakeDevice::Req r1, r2;
            QVERIFY(dev.next(&r1));
            auto b = std::async(std::launch::async, [s] { return s->request(200, 200, 0, {}, "<x>2</x>", 3000, true); });
            QVERIFY(dev.next(&r2));
            QVERIFY(r1.body.contains("<x>1</x>"));
            QVERIFY(r2.body.contains("<x>2</x>"));
            dev.reply(r2, 200, xml("<r>2</r>"));
            dev.reply(r1, 200, xml("<r>1</r>"));
            QVERIFY(ready(a) && ready(b));
            QVERIFY(a.get().xml.contains("<r>1</r>"));
            QVERIFY(b.get().xml.contains("<r>2</r>"));
        }
        {
            FakeDevice dev;
            auto s = quickSession(dev.server.serverPort(), "dup2");
            auto a = std::async(std::launch::async, [s] { return s->request(200, 200, 0, {}, "<x>1</x>", 3000, true); });
            QVERIFY(dev.accept());
            FakeDevice::Req r1, r2;
            QVERIFY(dev.next(&r1));
            auto b = std::async(std::launch::async, [s] { return s->request(200, 200, 0, {}, "<x>2</x>", 3000, true); });
            QVERIFY(!dev.next(&r2, 400)); // held back while the first is in flight
            dev.reply(r1, 200, xml("<r>1</r>"));
            QVERIFY(dev.next(&r2));
            QVERIFY(r2.body.contains("<x>2</x>"));
            dev.reply(r2, 200, xml("<r>2</r>"));
            QVERIFY(ready(a) && ready(b));
            QVERIFY(a.get().xml.contains("<r>1</r>"));
            QVERIFY(b.get().xml.contains("<r>2</r>"));
        }
    }

    // The device drops the connection with a read in flight: the read goes
    // again on a fresh login and gets its answer.
    void reconnectAfterDrop()
    {
        FakeDevice dev;
        auto s = quickSession(dev.server.serverPort(), "drop");
        auto a = std::async(std::launch::async, [s] { return s->request(300, 300, -1, {}, {}, 3000, true); });
        QVERIFY(dev.accept());
        FakeDevice::Req r;
        QVERIFY(dev.next(&r));
        dev.conn->abort();
        QVERIFY(dev.accept());
        QVERIFY(dev.next(&r));
        QCOMPARE(r.cmd, 300u);
        dev.reply(r, 200, xml("<ok/>"));
        QVERIFY(ready(a));
        const auto ra = a.get();
        QCOMPARE(ra.status, quint16(200));
        QVERIFY(!ra.sessionLost);
        QCOMPARE(s->loginCount(), 2);
        // A write in flight when the session drops is not sent again.
        auto w = std::async(std::launch::async, [s] { return s->request(301, 301, -1, {}, "<w/>", 3000, false); });
        QVERIFY(dev.next(&r));
        dev.conn->abort();
        QVERIFY(ready(w));
        QVERIFY(w.get().sessionLost);
        QVERIFY(!dev.server.waitForNewConnection(300));
    }

    // A request unanswered in time fails alone: no logout, no new login,
    // nothing re-sent, and the requests beside it carry on.
    void timeoutFailsAlone()
    {
        FakeDevice dev;
        auto s = quickSession(dev.server.serverPort(), "timeout");
        auto w = std::async(std::launch::async, [s] { return s->request(600, 600, -1, {}, "<w/>", 500, false); });
        QVERIFY(dev.accept());
        FakeDevice::Req rw, rr;
        QVERIFY(dev.next(&rw));
        auto r = std::async(std::launch::async, [s] { return s->request(601, 601, -1, {}, {}, 5000, true); });
        QVERIFY(dev.next(&rr));
        QVERIFY(ready(w, 3000));
        const auto rep = w.get();
        QVERIFY(rep.sent);
        QVERIFY(rep.timedOut);
        QVERIFY(!rep.sessionLost);
        QCOMPARE(rep.status, quint16(0));
        dev.reply(rr, 200, xml("<ok/>"));
        QVERIFY(ready(r));
        QCOMPARE(r.get().status, quint16(200));
        FakeDevice::Req extra;
        QVERIFY(!dev.next(&extra, 400)); // the write is not sent again, no logout
        QVERIFY(!dev.server.waitForNewConnection(100));
        QCOMPARE(s->loginCount(), 1);
        QVERIFY(s->isOpen());
        // The late answer of the timed-out write reaches nobody.
        dev.reply(rw, 200, xml("<late/>"));
        auto r2 = std::async(std::launch::async, [s] { return s->request(602, 602, -1, {}, {}, 3000, true); });
        QVERIFY(dev.next(&extra));
        dev.reply(extra, 200, xml("<two/>"));
        QVERIFY(ready(r2));
        QVERIFY(r2.get().xml.contains("<two/>"));
    }

    // The 145 rule (BcHostSession::ChannelTable): abilityChanged 1, or none
    // and a changed state, on any of the 64 slots, listed or not; a
    // never-seen channel was state 0; a missing <state> is 0; only a list
    // whose last element is <ChannelInfo> counts.
    void channelAbilityRule()
    {
        using T = BcHostSession::ChannelTable;
        using U = T::Update;
        const auto list = [](const QByteArray &rows) {
            return xml("<ChannelInfoList>" + rows + "</ChannelInfoList>");
        };
        const auto row = [](int ch, const char *state, int changed = -1, const char *el = "ChannelInfo") {
            QByteArray r = QByteArray("<") + el + "><channelId>" + QByteArray::number(ch) + "</channelId>";
            if (state)
                r += QByteArray("<state>") + state + "</state>";
            if (changed >= 0)
                r += "<abilityChanged>" + QByteArray::number(changed) + "</abilityChanged>";
            return r + "</" + el + ">";
        };
        const auto run = [](const QList<QByteArray> &reports) {
            T t;
            U last = U::Ignored;
            for (const QByteArray &x : reports)
                last = t.apply(x);
            return last;
        };
        // ch0 disconnect / ch1 disconnect: both first seen at state 0.
        const QByteArray base = list(row(0, "disconnect") + row(1, "disconnect"));
        QCOMPARE(run({base}), U::Stored); // the first report is compared with nothing
        QCOMPARE(run({base, base}), U::Stored);
        QCOMPARE(run({base, list(row(0, "disconnect") + row(1, "connect"))}), U::Refetch);
        QCOMPARE(run({base, list(row(0, "disconnect") + row(1, "none"))}), U::Refetch);
        QCOMPARE(run({base, list(row(0, "disconnect") + row(1, "connect", 0))}), U::Stored);
        QCOMPARE(run({base, list(row(0, "disconnect", 1) + row(1, "disconnect"))}), U::Refetch);
        // none <-> disconnect is a change.
        const QByteArray none = list(row(0, "none") + row(1, "none"));
        QCOMPARE(run({none, none, list(row(0, "disconnect") + row(1, "none"))}), U::Refetch);
        // F1: a channel the last report didn't have compares with state 0.
        QCOMPARE(run({base, list(row(0, "disconnect") + row(1, "disconnect") + row(2, "connect"))}), U::Refetch);
        QCOMPARE(run({base, list(row(0, "disconnect") + row(1, "disconnect") + row(2, "disconnect"))}),
                 U::Stored);
        // F2: a slot keeps its flags while its channel is absent.
        const QByteArray r1 = list(row(0, "connect") + row(1, "none"));
        const QByteArray r2 = list(row(0, "connect"));
        const QByteArray r3 = list(row(0, "connect") + row(1, "connect"));
        QCOMPARE(run({r1, r2, r3}), U::Refetch);
        QCOMPARE(run({r1, r2}), U::Refetch); // ch1 went 0 -> none on r1, and stays flagged
        QCOMPARE(run({r1, r1, r2}), U::Stored); // seen unchanged on the second r1: flag cleared
        QCOMPARE(run({list(row(0, "connect") + row(1, "connect", 1)), r2, r2}), U::Refetch);
        // F3: no <state>, or an unknown one, reads as 0.
        QCOMPARE(run({list(row(0, "connect")), list(row(0, nullptr))}), U::Refetch);
        QCOMPARE(run({list(row(0, "disconnect")), list(row(0, "bogus"))}), U::Stored);
        // Storing stops at the first missing channel.
        QCOMPARE(run({base, list(row(0, "disconnect") + row(2, "connect"))}), U::Stored);
        // F4: the list is filed by its last element.
        QCOMPARE(run({base, list(row(0, "disconnect") + row(1, "connect") + row(0, "connect", 1, "IOTInfo"))}),
                 U::Ignored);
        {
            T t;
            QCOMPARE(t.apply(base), U::Stored);
            QCOMPARE(t.apply(list(row(1, "connect") + row(0, "connect", 1, "IOTInfo"))), U::Ignored);
            QCOMPARE(t.entries[1].state, 0); // untouched
            QCOMPARE(t.apply(base), U::Stored);
        }
        // A row field that can't be read drops the whole report.
        const QByteArray one = list(row(0, "connect"));
        const QByteArray gone = list(row(0, "disconnect"));
        QCOMPARE(run({one, gone}), U::Refetch);
        QCOMPARE(run({one, list("<ChannelInfo><channelId>0</channelId><state>disconnect</state>"
                                "<abilityChanged></abilityChanged></ChannelInfo>")}),
                 U::Ignored);
        QCOMPARE(run({one, list("<ChannelInfo><channelId>1x</channelId><state>connect</state></ChannelInfo>"
                                "<ChannelInfo><channelId>0</channelId><state>disconnect</state></ChannelInfo>")}),
                 U::Ignored);
        QCOMPARE(run({one, list("<ChannelInfo><channelId>x</channelId><state>disconnect</state></ChannelInfo>")}),
                 U::Ignored);
        QCOMPARE(run({one, list("<ChannelInfo><channelId>0</channelId><state>disconnect</state>"
                                "<channelId>1234567890123</channelId></ChannelInfo>")}),
                 U::Ignored); // 13 characters
        QCOMPARE(run({one, list("<ChannelInfo><channelId>-0</channelId><state>disconnect</state></ChannelInfo>")}),
                 U::Refetch); // an optional '-'
        // Comments and text are child nodes too: one in a row that matches a
        // field name fails it, one last in the list makes the list type -1.
        // Either way the table is left alone.
        QCOMPARE(run({one, list("<ChannelInfo><channelId>0</channelId><state>disconnect</state><!--c-->"
                                "</ChannelInfo>")}),
                 U::Ignored);
        {
            T t;
            QCOMPARE(t.apply(one), U::Stored);
            QCOMPARE(t.apply(list(row(0, "disconnect") + "<!--x-->")), U::Ignored);
            QCOMPARE(t.entries[0].state, 1); // untouched
        }
        // Tags match as prefixes, without case.
        QCOMPARE(run({one, list("<ChannelInfo><CHANNELID>0</CHANNELID><stat>disconnect</stat></ChannelInfo>")}),
                 U::Refetch);
        // IOTInfo rows before a last ChannelInfo are taken by channel too.
        QCOMPARE(run({base, list(row(1, "connect", -1, "IOTInfo") + row(0, "disconnect"))}), U::Refetch);
    }

    // An open session holds one slot of the host's session budget, and
    // gives it back when it closes; reads then have one slot fewer.
    void sessionHoldsOneSlot()
    {
        FakeDevice dev;
        HostSessionLimit limit(4);
        BcHostSession::Options o;
        o.limit = &limit;
        o.hostId = 7;
        o.idleCloseMs = 300;
        o.logoutWaitMs = 200;
        auto s = quickSession(dev.server.serverPort(), "slot", o);
        auto a = std::async(std::launch::async, [s] { return s->open(); });
        QVERIFY(dev.accept());
        QVERIFY(ready(a));
        QCOMPARE(limit.used(7), 1);
        QVERIFY(limit.tryAcquire(7, HostSessionLimit::Kind::Read));
        QVERIFY(limit.tryAcquire(7, HostSessionLimit::Kind::Read));
        QVERIFY(!limit.tryAcquire(7, HostSessionLimit::Kind::Read)); // 2 reads + the session
        QVERIFY(limit.tryAcquire(7, HostSessionLimit::Kind::Write)); // the write slot stays free
        QCOMPARE(limit.used(7), 4);
        limit.release(7, HostSessionLimit::Kind::Read);
        limit.release(7, HostSessionLimit::Kind::Read);
        limit.release(7, HostSessionLimit::Kind::Write);
        QTRY_COMPARE(limit.used(7), 0); // idle close
        // With every read slot taken the session's slot can't be had: no
        // wait, the open fails at once (Retry) and nothing connects.
        for (int i = 0; i < 3; ++i)
            QVERIFY(limit.tryAcquire(7, HostSessionLimit::Kind::Read));
        QVERIFY(!s->reserveSlot());
        QElapsedTimer t;
        t.start();
        const auto refused = s->open();
        QVERIFY(!refused.ok);
        QCOMPARE(refused.failure, BcRpc::FailureKind::Transport);
        QVERIFY(t.elapsed() < 2000);
        QVERIFY(!dev.server.waitForNewConnection(200));
        limit.release(7, HostSessionLimit::Kind::Read);
        QVERIFY(s->reserveSlot());
        QCOMPARE(limit.used(7), 3);
        auto b = std::async(std::launch::async, [s] { return s->open(); });
        QVERIFY(dev.accept());
        QVERIFY(ready(b));
        QVERIFY(b.get().ok);
        QCOMPARE(limit.used(7), 3);
        s->stop();
        QCOMPARE(limit.used(7), 2);
        limit.release(7, HostSessionLimit::Kind::Read);
        limit.release(7, HostSessionLimit::Kind::Read);
    }

    // The audit's deadlock (3 hosts, an 8-thread pool): per host 3 slot
    // reads that hold every read slot, then 3 reads over the host's shared
    // session, then 6 more slot reads. Shared reads wait in the queue (not
    // on a pool thread) until their session has its slot, so every job
    // finishes, no host ever holds more than its 4 sessions, and the jobs
    // drain at once for quit.
    void threeHostsNoDeadlock()
    {
        QThreadPool pool;
        pool.setMaxThreadCount(8);
        HostSessionLimit limit(4);
        PendingJobs jobs;
        HostReadQueue q(&jobs, &pool, &limit);
        FakeDevice devs[3];
        std::shared_ptr<BcHostSession> s[3];
        const char *users[3] = {"dl1", "dl2", "dl3"};
        for (int i = 0; i < 3; ++i) {
            BcHostSession::Options o;
            o.limit = &limit;
            o.hostId = i + 1;
            o.logoutWaitMs = 200;
            s[i] = quickSession(devs[i].server.serverPort(), users[i], o);
        }
        std::atomic<int> done{0}, answered{0};
        int total = 0;
        const auto slotRead = [&](qint64 h) {
            q.enqueue(h, [&] {
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
                ++done;
            });
            ++total;
        };
        const auto sharedRead = [&](qint64 h) {
            const auto ses = s[h - 1];
            q.enqueue(
                h,
                [&, ses] {
                    if (ses->request(100, 100, -1, {}, {}, 5000, true).status == 200)
                        ++answered;
                    ++done;
                },
                QString(), [ses] { return ses->reserveSlot(); }, [ses] { ses->releaseReservation(); });
            ++total;
        };
        for (int h = 1; h <= 3; ++h)
            for (int i = 0; i < 3; ++i)
                slotRead(h);
        for (int h = 1; h <= 3; ++h)
            for (int i = 0; i < 3; ++i)
                sharedRead(h);
        for (int h = 1; h <= 3; ++h)
            for (int i = 0; i < 6; ++i)
                slotRead(h);
        QElapsedTimer t;
        t.start();
        int peak = 0;
        while (done.load() < total && t.elapsed() < 20000) {
            for (int i = 0; i < 3; ++i) {
                FakeDevice &d = devs[i];
                d.accept(0);
                FakeDevice::Req r;
                while (d.conn && d.next(&r, 5))
                    d.reply(r, 200, xml("<ok/>"));
                peak = qMax(peak, limit.used(i + 1));
            }
        }
        QCOMPARE(done.load(), total);
        QCOMPARE(answered.load(), 9);
        QVERIFY(peak <= 4);
        QElapsedTimer quit;
        quit.start();
        jobs.waitForFinished();
        for (auto &ses : s)
            ses->requestStop(200);
        for (auto &ses : s)
            ses.reset();
        QVERIFY(quit.elapsed() < 3000);
        for (int h = 1; h <= 3; ++h)
            QCOMPARE(limit.used(h), 0);
    }

    // A lease that couldn't get the session and sent nothing may be
    // replaced by a session of its own (writeFeature); one whose login was
    // sent and refused may not.
    void leaseUnusedFailure()
    {
        quint16 deadPort = 0;
        {
            QTcpServer tmp;
            tmp.listen(QHostAddress::LocalHost);
            deadPort = tmp.serverPort();
        }
        auto dead = quickSession(deadPort, "deadhost");
        BcLease a(dead);
        QVERIFY(!a.open());
        QVERIFY(a.unusedFailure());

        FakeDevice dev;
        dev.loginStatus = 401;
        auto s = quickSession(dev.server.serverPort(), "refused");
        BcLease b(s);
        auto o = std::async(std::launch::async, [&b] { return b.open(); });
        QVERIFY(dev.accept());
        QVERIFY(ready(o));
        QVERIFY(!o.get());
        QVERIFY(!b.unusedFailure());
    }

    // Jobs share one login, a write as well as a read, and send the bytes a
    // session of their own would (lens and channel in the Extension).
    void jobsShareTheSession()
    {
        FakeDevice dev;
        auto s = quickSession(dev.server.serverPort(), "jobs");
        BaichuanControl::Params p = params(dev.server.serverPort(), "jobs");
        p.subChannel = 1;
        const auto job = [p](std::shared_ptr<BcHostSession> on, BcJobSession::Kind kind) {
            BcJobSession bc(on, p, kind);
            quint16 st = 0;
            if (bc.open())
                bc.transact(345, 2, "<a/>", &st);
            return QPair<quint16, bool>(st, bc.shared());
        };
        QList<FakeDevice::Req> seen;
        for (const auto kind : {BcJobSession::Kind::Write, BcJobSession::Kind::Read}) {
            auto f = std::async(std::launch::async, job, s, kind);
            if (seen.isEmpty())
                QVERIFY(dev.accept());
            FakeDevice::Req r;
            QVERIFY(dev.next(&r));
            seen << r;
            dev.reply(r, 200, xml("<ok/>"));
            const auto got = f.get();
            QCOMPARE(got.first, quint16(200));
            QVERIFY(got.second);
        }
        QCOMPARE(s->loginCount(), 1);
        QCOMPARE(s->reservations(), 0);
        // No shared session for the row: one of its own.
        auto f = std::async(std::launch::async, job, nullptr, BcJobSession::Kind::Write);
        QVERIFY(dev.accept());
        FakeDevice::Req r;
        QVERIFY(dev.next(&r));
        dev.reply(r, 200, xml("<ok/>"));
        QCOMPARE(f.get(), (QPair<quint16, bool>(200, false)));
        for (const auto &q : std::as_const(seen)) {
            QCOMPARE(q.cmd, r.cmd);
            QCOMPARE(q.chId, r.chId);
            QCOMPARE(q.ext, r.ext);
            QCOMPARE(q.body, r.body);
        }
    }

    // A write that can't have the shared session's slot doesn't wait for
    // it: it uses a session of its own.
    void jobWriteWithoutSlot()
    {
        HostSessionLimit limit(4);
        // Three reads on sessions of their own leave only the write's slot.
        while (limit.tryAcquire(1, HostSessionLimit::Kind::Read)) {
        }
        QCOMPARE(limit.used(1), 3);
        FakeDevice dev;
        BcHostSession::Options o;
        o.limit = &limit;
        o.hostId = 1;
        auto s = quickSession(dev.server.serverPort(), "noslot", o);
        auto f = std::async(std::launch::async, [&] {
            BcJobSession bc(s, params(dev.server.serverPort(), "noslot"), BcJobSession::Kind::Write);
            quint16 st = 0;
            if (bc.open())
                bc.transact(23, -1, {}, &st);
            return st == 200 && !bc.shared();
        });
        QVERIFY(dev.accept());
        FakeDevice::Req r;
        QVERIFY(dev.next(&r));
        dev.reply(r, 200, {});
        QVERIFY(f.get());
        QCOMPARE(s->loginCount(), 0);
        QCOMPARE(s->reservations(), 0);
    }

    // A refused login isn't tried again on a session of the job's own.
    void jobRefusedLoginNotRepeated()
    {
        FakeDevice dev;
        dev.loginStatus = 401;
        auto s = quickSession(dev.server.serverPort(), "jobrefused");
        auto f = std::async(std::launch::async, [&] {
            BcJobSession bc(s, params(dev.server.serverPort(), "jobrefused"), BcJobSession::Kind::Write);
            return !bc.open() && bc.lastFailure() == BcRpc::FailureKind::Auth && !bc.requestSent();
        });
        QVERIFY(dev.accept());
        QVERIFY(ready(f));
        QVERIFY(f.get());
        QVERIFY(!dev.server.waitForNewConnection(300));
    }

    // A reply that is a run of messages (a cover, a picture) while another
    // request is answered in between; what comes after its end is dropped,
    // and the next stream of the same command isn't disturbed by it.
    void streamAlongsideRequests()
    {
        FakeDevice dev;
        auto s = quickSession(dev.server.serverPort(), "stream");
        const auto get = [s](const QByteArray &body) {
            BcLease l(s);
            QByteArray got;
            const bool ok = l.open() && l.transactStream(298, -1, body, [&](const BcRpc::StreamReply &r) {
                got += r.xml.contains("<p") ? r.xml.mid(r.xml.indexOf("<p") + 2, 1) : QByteArray();
                return r.status == 200;
            }, 3000);
            return ok && l.isOpen() ? got : QByteArray("failed");
        };
        auto a = std::async(std::launch::async, get, QByteArray("<a/>"));
        QVERIFY(dev.accept());
        FakeDevice::Req first;
        QVERIFY(dev.next(&first));
        QCOMPARE(first.cmd, 298u);
        auto b = std::async(std::launch::async, get, QByteArray("<b/>")); // waits its turn
        dev.reply(first, 200, xml("<p1/>"));
        auto other = std::async(std::launch::async, [s] { return s->request(80, 80, -1, {}, {}, 3000, true); });
        FakeDevice::Req q;
        QVERIFY(dev.next(&q));
        QCOMPARE(q.cmd, 80u);
        dev.reply(q, 200, xml("<name/>"));
        QVERIFY(ready(other));
        QCOMPARE(other.get().status, quint16(200));
        dev.reply(first, 200, xml("<p2/>"));
        dev.reply(first, 300, {});
        QVERIFY(ready(a));
        QCOMPARE(a.get(), QByteArray("12"));
        FakeDevice::Req second;
        QVERIFY(dev.next(&second));
        QVERIFY(second.messId != first.messId);
        QVERIFY(second.body.contains("<b/>"));
        dev.reply(first, 200, xml("<p9/>")); // late: dropped
        dev.reply(first, 200, xml("<p9/>"));
        dev.reply(second, 200, xml("<p3/>"));
        dev.reply(second, 300, {});
        QVERIFY(ready(b));
        QCOMPARE(b.get(), QByteArray("3"));
        QCOMPARE(s->loginCount(), 1);
    }

    // A stream is asked for again after a drop only while nothing of it
    // had come; one that goes silent ends alone, and the session carries on.
    void streamDropAndSilence()
    {
        FakeDevice dev;
        auto s = quickSession(dev.server.serverPort(), "streamdrop");
        std::atomic<int> parts{0};
        const auto get = [s, &parts](int idleMs) {
            parts = 0;
            BcLease l(s);
            const bool ok = l.open() && l.transactStream(421, 0, "<a/>", [&](const BcRpc::StreamReply &r) {
                ++parts;
                return r.status == 200;
            }, idleMs);
            return std::make_tuple(ok, l.isOpen(), l.timedOut());
        };
        auto a = std::async(std::launch::async, get, 3000);
        QVERIFY(dev.accept());
        FakeDevice::Req r;
        QVERIFY(dev.next(&r));
        QVERIFY(r.ext.contains("<channelId>0</channelId>"));
        dev.conn->abort(); // nothing came yet: once more
        QVERIFY(dev.accept());
        QVERIFY(dev.next(&r));
        QCOMPARE(r.cmd, 421u);
        dev.reply(r, 200, xml("<p1/>"));
        QTRY_COMPARE(parts.load(), 1);
        dev.conn->abort(); // part of it came: lost
        QVERIFY(ready(a));
        QCOMPARE(a.get(), std::make_tuple(false, false, false));
        QCOMPARE(parts.load(), 1);

        auto b = std::async(std::launch::async, get, 400);
        QVERIFY(dev.accept());
        QVERIFY(dev.next(&r));
        dev.reply(r, 200, xml("<p1/>"));
        QVERIFY(ready(b));
        QCOMPARE(b.get(), std::make_tuple(false, true, true));
        auto c = std::async(std::launch::async, [s] { return s->request(80, 80, -1, {}, {}, 3000, true); });
        QVERIFY(dev.next(&r));
        dev.reply(r, 200, {});
        QVERIFY(ready(c));
        QCOMPARE(c.get().status, quint16(200));
    }

    // One message of a picture over 1 MiB, in as many pieces as TCP likes.
    void streamLargeMessage()
    {
        FakeDevice dev;
        auto s = quickSession(dev.server.serverPort(), "streambig");
        const QByteArray big(1500 * 1024, 'x');
        auto a = std::async(std::launch::async, [s] {
            BcLease l(s);
            qsizetype got = 0;
            l.open() && l.transactStream(421, 0, "<a/>", [&](const BcRpc::StreamReply &r) {
                got += r.binary.size();
                return r.status == 200;
            }, 5000);
            return got;
        });
        QVERIFY(dev.accept());
        FakeDevice::Req r;
        QVERIFY(dev.next(&r));
        dev.conn->write(FakeDevice::frame(r.cmd, r.chId, r.messId, 200, {}, big));
        dev.conn->write(FakeDevice::frame(r.cmd, r.chId, r.messId, 201, {}, {}));
        while (dev.conn->bytesToWrite() > 0)
            QVERIFY(dev.conn->waitForBytesWritten(5000));
        QVERIFY(ready(a, 8000));
        QCOMPARE(a.get(), big.size());
    }

    // A cancelled stream, and one the session's stop ends, return promptly.
    void streamCancelAndStop()
    {
        FakeDevice dev;
        auto s = quickSession(dev.server.serverPort(), "streamstop");
        std::atomic<bool> cancel{false};
        const auto get = [s, &cancel] {
            BcLease l(s);
            return l.open() && l.transactStream(298, -1, {}, [](const BcRpc::StreamReply &) { return true; }, 20000,
                                                &cancel);
        };
        auto a = std::async(std::launch::async, get);
        QVERIFY(dev.accept());
        FakeDevice::Req r;
        QVERIFY(dev.next(&r));
        cancel = true;
        QVERIFY(ready(a, 1500));
        QVERIFY(a.get());
        cancel = false;
        auto b = std::async(std::launch::async, get);
        QVERIFY(dev.next(&r));
        s->requestStop(100);
        QVERIFY(ready(b, 1500));
        QVERIFY(!b.get());
    }

    // The shared session stops after the job opened it, before anything of
    // the job went out: the write goes once, on a session of its own.
    void jobFallsBackAtFirstRequest()
    {
        FakeDevice dev;
        auto s = quickSession(dev.server.serverPort(), "jobfall");
        std::promise<void> opened, go;
        auto goF = go.get_future();
        auto f = std::async(std::launch::async, [&] {
            BcJobSession bc(s, params(dev.server.serverPort(), "jobfall"), BcJobSession::Kind::Write);
            const bool ok = bc.open() && bc.shared();
            opened.set_value();
            goF.wait();
            quint16 st = 0;
            bc.transact(36, -1, "<w/>", &st);
            return ok && st == 200 && !bc.shared() && bc.requestSent();
        });
        QVERIFY(dev.accept());
        opened.get_future().wait();
        s->requestStop(100);
        go.set_value();
        QVERIFY(dev.accept());
        FakeDevice::Req r;
        QVERIFY(dev.next(&r));
        QCOMPARE(r.cmd, 36u);
        dev.reply(r, 200, {});
        QVERIFY(ready(f));
        QVERIFY(f.get());
    }

    // A device that doesn't take the connection is tried once, not again
    // on a session of the job's own.
    void jobConnectFailureTriedOnce()
    {
        QTcpServer closing; // drops every connection before its hello's answer
        closing.listen(QHostAddress::LocalHost);
        int connections = 0;
        auto s = quickSession(closing.serverPort(), "jobdead");
        auto f = std::async(std::launch::async, [&] {
            BcJobSession bc(s, params(closing.serverPort(), "jobdead"), BcJobSession::Kind::Write);
            return bc.open();
        });
        QElapsedTimer t;
        t.start();
        while (f.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready && t.elapsed() < 8000)
            if (closing.waitForNewConnection(50)) {
                ++connections;
                delete closing.nextPendingConnection();
            }
        QVERIFY(ready(f, 100));
        QVERIFY(!f.get());
        QCOMPARE(connections, 1);
    }

    // A write whose connection drops before the reply is never sent again,
    // and counts as sent (restoreDevice: it may have taken effect).
    void jobWriteSentOnce()
    {
        FakeDevice dev;
        auto s = quickSession(dev.server.serverPort(), "jobonce");
        auto f = std::async(std::launch::async, [&] {
            BcJobSession bc(s, params(dev.server.serverPort(), "jobonce"), BcJobSession::Kind::Write);
            quint16 st = 0;
            if (!bc.open() || bc.requestSent())
                return false;
            bc.transact(99, -1, "<r/>", &st);
            return st == 0 && bc.requestSent() && bc.shared();
        });
        QVERIFY(dev.accept());
        FakeDevice::Req r;
        QVERIFY(dev.next(&r));
        dev.conn->abort();
        dev.conn = nullptr;
        QVERIFY(ready(f));
        QVERIFY(f.get());
        QVERIFY(!dev.server.waitForNewConnection(300));
    }

    // The audit's race A: the gate reserves the slot, then the job waits
    // more than 3 s for a pool thread while slot reads queue behind it. The
    // reservation lasts until the job ends, so its login finds the slot.
    void reservationOutlastsPoolWait()
    {
        QThreadPool pool;
        pool.setMaxThreadCount(8);
        HostSessionLimit limit(4);
        PendingJobs jobs;
        HostReadQueue q(&jobs, &pool, &limit);
        FakeDevice dev;
        BcHostSession::Options o;
        o.limit = &limit;
        o.hostId = 1;
        o.logoutWaitMs = 200;
        auto s = quickSession(dev.server.serverPort(), "raceA", o);
        for (int i = 0; i < 8; ++i)
            pool.start([] { std::this_thread::sleep_for(std::chrono::milliseconds(4500)); });
        std::promise<BcHostSession::Reply> pr;
        auto fut = pr.get_future();
        q.enqueue(
            1, [&, s] { pr.set_value(s->request(100, 100, -1, {}, {}, 3000, true)); }, QString(),
            [s] { return s->reserveSlot(); }, [s] { s->releaseReservation(); });
        for (int i = 0; i < 3; ++i)
            q.enqueue(1, [] { std::this_thread::sleep_for(std::chrono::milliseconds(200)); });
        QVERIFY(serveUntil(dev, fut, 15000));
        const auto r = fut.get();
        QVERIFY(r.open.ok);
        QCOMPARE(r.status, quint16(200));
        jobs.waitForFinished();
        pool.waitForDone();
        QCOMPARE(s->reservations(), 0);
        s->requestStop(100);
        s.reset();
        QCOMPARE(limit.used(1), 0);
    }

    // The audit's race B: a reservation made while the idle close's logout
    // runs keeps the slot, and the request logs in again after the close.
    void reservationDuringIdleClose()
    {
        QThreadPool pool;
        pool.setMaxThreadCount(8);
        HostSessionLimit limit(4);
        PendingJobs jobs;
        HostReadQueue q(&jobs, &pool, &limit);
        FakeDevice dev;
        BcHostSession::Options o;
        o.limit = &limit;
        o.hostId = 2;
        o.logoutWaitMs = 2000;
        o.idleCloseMs = 300;
        auto s = std::make_shared<BcHostSession>(params(dev.server.serverPort(), "raceB"), o);
        auto a = std::async(std::launch::async, [s] { return s->open(); });
        QVERIFY(dev.accept());
        QVERIFY(a.get().ok);
        QVERIFY(limit.tryAcquire(2, HostSessionLimit::Kind::Read));
        QVERIFY(limit.tryAcquire(2, HostSessionLimit::Kind::Read));
        FakeDevice::Req lo;
        QVERIFY(dev.next(&lo, 8000)); // the idle close's logout, left unanswered
        QCOMPARE(lo.cmd, 2u);
        QVERIFY(!s->isOpen()); // closed as soon as the close began
        std::promise<BcHostSession::Reply> pr;
        auto fut = pr.get_future();
        q.enqueue(
            2, [&, s] { pr.set_value(s->request(100, 100, -1, {}, {}, 3000, true)); }, QString(),
            [s] { return s->reserveSlot(); }, [s] { s->releaseReservation(); });
        q.enqueue(2, [] { std::this_thread::sleep_for(std::chrono::milliseconds(3000)); });
        QVERIFY(serveUntil(dev, fut, 15000));
        const auto r = fut.get();
        QVERIFY(r.open.ok);
        QCOMPARE(r.status, quint16(200));
        QCOMPARE(s->loginCount(), 2);
        limit.release(2, HostSessionLimit::Kind::Read);
        limit.release(2, HostSessionLimit::Kind::Read);
        jobs.waitForFinished();
        pool.waitForDone();
        s->requestStop(100);
        s.reset();
        QCOMPARE(limit.used(2), 0);
    }

    // The audit's race2: three slow hosts fill the pool; the shared read
    // waits over 3 s for a thread and still finds its slot.
    void reservationBehindSlowHosts()
    {
        QThreadPool pool;
        pool.setMaxThreadCount(8);
        HostSessionLimit limit(4);
        PendingJobs jobs;
        HostReadQueue q(&jobs, &pool, &limit);
        FakeDevice dev;
        BcHostSession::Options o;
        o.limit = &limit;
        o.hostId = 1;
        o.logoutWaitMs = 200;
        auto s = quickSession(dev.server.serverPort(), "race2", o);
        for (int h = 2; h <= 4; ++h)
            for (int i = 0; i < 3; ++i)
                q.enqueue(h, [] { std::this_thread::sleep_for(std::chrono::milliseconds(4500)); });
        std::promise<BcHostSession::Reply> pr;
        auto fut = pr.get_future();
        q.enqueue(
            1, [&, s] { pr.set_value(s->request(100, 100, -1, {}, {}, 3000, true)); }, QString(),
            [s] { return s->reserveSlot(); }, [s] { s->releaseReservation(); });
        for (int i = 0; i < 3; ++i)
            q.enqueue(1, [] { std::this_thread::sleep_for(std::chrono::milliseconds(200)); });
        QVERIFY(serveUntil(dev, fut, 20000));
        const auto r = fut.get();
        QVERIFY(r.open.ok);
        QCOMPARE(r.status, quint16(200));
        jobs.waitForFinished();
        s->requestStop(100);
        s.reset();
    }

    // A request that can't go out (another of its command is in flight)
    // gives up after its own timeout, unsent.
    void waitingRequestTimesOut()
    {
        FakeDevice dev;
        auto s = quickSession(dev.server.serverPort(), "waitto");
        auto a = std::async(std::launch::async, [s] { return s->request(700, 700, -1, {}, {}, 4000, true); });
        QVERIFY(dev.accept());
        FakeDevice::Req r;
        QVERIFY(dev.next(&r));
        auto b = std::async(std::launch::async, [s] { return s->request(700, 700, -1, {}, {}, 300, true); });
        QVERIFY(ready(b, 3000));
        const auto rb = b.get();
        QVERIFY(rb.timedOut);
        QVERIFY(!rb.sent);
        dev.reply(r, 200, xml("<ok/>"));
        QVERIFY(ready(a));
        QCOMPARE(a.get().status, quint16(200));
        FakeDevice::Req extra;
        QVERIFY(!dev.next(&extra, 300));
    }

    // With the XOR cipher, a lease's frame is byte-identical to
    // BaichuanControl's for the same request, message numbers past 255
    // included (both seal with the channel byte as the XOR offset).
    void xorBytesMatchControl()
    {
        constexpr int kWarmup = 260;
        QByteArray rawDirect, rawLeased;
        {
            FakeDevice dev;
            dev.nonceStatus = 0xDD01;
            dev.cipher = bc::Cipher::Xor;
            auto direct = std::async(std::launch::async, [port = dev.server.serverPort()] {
                BaichuanControl::Params p = params(port, "xor1");
                p.subChannel = 0;
                BaichuanControl bc(p);
                if (!bc.open())
                    return -1;
                quint16 st = 0;
                for (int i = 0; i <= kWarmup; ++i)
                    bc.transact(26, 1, "<body><x>1</x></body>", &st);
                return int(st);
            });
            QVERIFY(dev.accept());
            FakeDevice::Req r;
            for (int i = 0; i <= kWarmup; ++i) {
                QVERIFY(dev.next(&r));
                dev.reply(r, 200, xml("<y/>"));
            }
            QVERIFY(r.messId > 255);
            QVERIFY(r.body.contains("<x>1</x>"));
            rawDirect = r.raw;
            QVERIFY(ready(direct));
            QCOMPARE(direct.get(), 200);
        }
        {
            FakeDevice dev;
            dev.nonceStatus = 0xDD01;
            dev.cipher = bc::Cipher::Xor;
            auto s = quickSession(dev.server.serverPort(), "xor2");
            auto leased = std::async(std::launch::async, [s] {
                BcLease bc(s, 0);
                if (!bc.open())
                    return -1;
                quint16 st = 0;
                for (int i = 0; i <= kWarmup; ++i)
                    bc.transact(26, 1, "<body><x>1</x></body>", &st);
                return int(st);
            });
            QVERIFY(dev.accept());
            FakeDevice::Req r;
            for (int i = 0; i <= kWarmup; ++i) {
                QVERIFY(dev.next(&r));
                dev.reply(r, 200, xml("<y/>"));
            }
            rawLeased = r.raw;
            QVERIFY(ready(leased));
            QCOMPARE(leased.get(), 200);
        }
        QCOMPARE(rawLeased, rawDirect);
    }

    // A wrong password stops logins: later requests fail at once without
    // connecting, until a login validates elsewhere.
    void authFailureStops()
    {
        FakeDevice dev;
        dev.loginStatus = 401;
        auto s = quickSession(dev.server.serverPort(), "auth");
        auto a = std::async(std::launch::async, [s] { return s->request(400, 400, -1, {}, {}, 3000, true); });
        QVERIFY(dev.accept());
        QVERIFY(ready(a));
        const auto ra = a.get();
        QVERIFY(!ra.open.ok);
        QVERIFY(!ra.sent);
        QCOMPARE(ra.open.failure, BcRpc::FailureKind::Auth);
        auto b = std::async(std::launch::async, [s] { return s->open(); });
        QVERIFY(ready(b));
        const auto rb = b.get();
        QVERIFY(!rb.ok);
        QVERIFY(rb.blocked);
        QVERIFY(!rb.loginSent);
        QVERIFY(!dev.server.waitForNewConnection(500)); // no second login
        QCOMPARE(s->loginCount(), 0);
    }

    // A message that answers no request goes to the push signal; the
    // heartbeat (234) is answered with a bare header instead.
    void pushGoesToSignal()
    {
        FakeDevice dev;
        auto s = quickSession(dev.server.serverPort(), "push");
        QList<quint32> got;
        QObject ctx;
        connect(s.get(), &BcHostSession::pushed, &ctx,
                [&got](quint32 cmd, quint16, const QByteArray &x) {
                    if (x.contains("<alarm/>") || cmd != 33)
                        got.append(cmd);
                }, Qt::QueuedConnection);
        auto o = std::async(std::launch::async, [s] { return s->open(); });
        QVERIFY(dev.accept());
        QVERIFY(ready(o));
        QVERIFY(o.get().ok);
        dev.push(33, xml("<alarm/>"));
        QTRY_COMPARE(got.size(), 1);
        QCOMPARE(got.first(), 33u);
        dev.conn->write(FakeDevice::frame(234, 0, 0, 200, {}, {}));
        dev.conn->flush();
        FakeDevice::Req r;
        QVERIFY(dev.next(&r));
        QCOMPARE(r.cmd, 234u);
        QVERIFY(r.body.isEmpty());
        QCOMPARE(got.size(), 1);
    }

    // Unused for idleCloseMs: the session logs out (wire 2) and closes.
    void idleCloseLogsOut()
    {
        FakeDevice dev;
        BcHostSession::Options o;
        o.idleCloseMs = 200;
        auto s = quickSession(dev.server.serverPort(), "idle", o);
        auto a = std::async(std::launch::async, [s] { return s->request(500, 500, -1, {}, {}, 3000, true); });
        QVERIFY(dev.accept());
        FakeDevice::Req r;
        QVERIFY(dev.next(&r));
        dev.reply(r, 200, xml("<ok/>"));
        QVERIFY(ready(a));
        QVERIFY(dev.next(&r, 3000));
        QCOMPARE(r.cmd, 2u);
        QVERIFY(r.body.contains("<LoginUser version=\"1.1\">"));
        dev.reply(r, 200, {});
        QTRY_VERIFY(!s->isOpen());
    }

    // cmd 199 once per login, shared by concurrent callers; asked again
    // after invalidate() and after a cmd-145 report that changes which
    // channels are connected. The 145 list itself is the pushed one.
    void abilityCacheAndChannelList()
    {
        FakeDevice dev;
        auto s = quickSession(dev.server.serverPort(), "cache");
        auto o = std::async(std::launch::async, [s] { return s->open(); });
        QVERIFY(dev.accept());
        QVERIFY(ready(o));
        const QByteArray list1 = xml("<ChannelInfoList><ChannelInfo><channelId>0</channelId><state>connect</state>"
                                     "</ChannelInfo><ChannelInfo><channelId>1</channelId><state>none</state>"
                                     "</ChannelInfo></ChannelInfoList>");
        dev.push(145, list1);
        auto l = std::async(std::launch::async, [s] { return s->channelList(2000); });
        QVERIFY(ready(l));
        QVERIFY(l.get().contains("<channelId>1</channelId>"));

        const QByteArray support = xml("<Support><item><chnID>0</chnID><ptzType>2</ptzType></item></Support>");
        auto a = std::async(std::launch::async, [s] { return s->abilities(3000); });
        FakeDevice::Req r;
        QVERIFY(dev.next(&r));
        QCOMPARE(r.cmd, 199u);
        auto b = std::async(std::launch::async, [s] { return s->abilities(3000); });
        QTest::qWait(100);
        dev.reply(r, 200, support);
        QVERIFY(ready(a) && ready(b));
        QCOMPARE(a.get()->status, quint16(200));
        QCOMPARE(b.get()->xml, support);
        QVERIFY(!dev.next(&r, 300)); // one request for both
        auto c = std::async(std::launch::async, [s] { return s->abilities(3000); });
        QVERIFY(ready(c));
        QVERIFY(!dev.next(&r, 300)); // cached

        s->invalidate();
        auto d = std::async(std::launch::async, [s] { return s->abilities(3000); });
        QVERIFY(dev.next(&r));
        QCOMPARE(r.cmd, 199u);
        dev.reply(r, 200, support);
        QVERIFY(ready(d));

        // Channel 1 connects: the abilities are asked again.
        QByteArray list2 = list1;
        list2.replace("<state>none</state>", "<state>connect</state>");
        dev.push(145, list2);
        QTRY_VERIFY(s->channelList(0).contains("<channelId>1</channelId><state>connect</state>"));
        auto e = std::async(std::launch::async, [s] { return s->abilities(3000); });
        QVERIFY(dev.next(&r));
        QCOMPARE(r.cmd, 199u);
        dev.reply(r, 200, support);
        QVERIFY(ready(e));
        QCOMPARE(s->loginCount(), 1);
    }

    // A lease's requests carry the same bytes as BaichuanControl's (cmd,
    // channel byte, Extension with the lens, body); only the message
    // number differs.
    void leaseBytesMatchControl()
    {
        FakeDevice dev;
        auto direct = std::async(std::launch::async, [port = dev.server.serverPort()] {
            BaichuanControl::Params p = params(port, "bytes1");
            p.subChannel = 1;
            BaichuanControl bc(p);
            if (!bc.open())
                return -1;
            quint16 st = 0;
            bc.transact(26, 2, "<body><x/></body>", &st);
            return int(st);
        });
        QVERIFY(dev.accept());
        FakeDevice::Req a;
        QVERIFY(dev.next(&a));
        dev.reply(a, 200, xml("<y/>"));
        QVERIFY(ready(direct));
        QCOMPARE(direct.get(), 200);
        dev.conn->abort();

        auto s = quickSession(dev.server.serverPort(), "bytes2");
        auto leased = std::async(std::launch::async, [s] {
            BcLease bc(s, 1);
            if (!bc.open())
                return -1;
            quint16 st = 0;
            bc.transact(26, 2, "<body><x/></body>", &st);
            return int(st);
        });
        QVERIFY(dev.accept());
        FakeDevice::Req b;
        QVERIFY(dev.next(&b));
        dev.reply(b, 200, xml("<y/>"));
        QVERIFY(ready(leased));
        QCOMPARE(leased.get(), 200);
        QCOMPARE(b.cmd, a.cmd);
        QCOMPARE(b.chId, a.chId);
        QCOMPARE(b.chId, quint8(3));
        QCOMPARE(b.ext, a.ext);
        QVERIFY(b.ext.contains("<subChannel>1</subChannel>"));
        QCOMPARE(b.body, a.body);
    }
    // Record searches on the shared session: every wire 14 that gave a
    // handle is closed with 16 (memory nvr-search-handle-leak), whatever
    // happens to its pages.

    // A page the device rejects: the handle is still closed, with the
    // handle body the pages used.
    void recordSearchClosedOnError()
    {
        FakeDevice dev;
        auto s = quickSession(dev.server.serverPort(), "rs-err");
        auto f = std::async(std::launch::async, [s] {
            BcLease lease(s);
            if (!lease.open())
                return RecordSearchRun{};
            return runRecordSearch(lease, -1, 2, {}, "<open/>");
        });
        QVERIFY(dev.accept());
        FakeDevice::Req r;
        QVERIFY(dev.next(&r));
        QCOMPARE(r.cmd, 14u);
        dev.reply(r, 200, xml("<FileInfoList><FileInfo><handle>7</handle></FileInfo></FileInfoList>"));
        QVERIFY(dev.next(&r));
        QCOMPARE(r.cmd, 15u);
        const QByteArray pageBody = r.body;
        dev.reply(r, 400, QByteArray());
        QVERIFY(dev.next(&r));
        QCOMPARE(r.cmd, 16u);
        QCOMPARE(r.body, pageBody);
        QVERIFY(r.body.contains("<handle>7</handle>"));
        dev.reply(r, 200, QByteArray());
        QVERIFY(ready(f));
        const RecordSearchRun run = f.get();
        QVERIFY(run.handle);
        QCOMPARE(run.closeStatus, quint16(200));
        QCOMPARE(s->loginCount(), 1);
    }

    // A page unanswered in time: 16 goes right after its timeout, on the
    // same login. A 14 unanswered in time and answered later: the session
    // closes the handle that late reply names (nobody waits for it).
    void recordSearchClosedOnTimeout()
    {
        FakeDevice dev;
        auto s = quickSession(dev.server.serverPort(), "rs-timeout");
        auto f = std::async(std::launch::async, [s] {
            BcLease lease(s, -1, 500);
            if (!lease.open())
                return RecordSearchRun{};
            return runRecordSearch(lease, 1, 1, {}, "<open/>");
        });
        QVERIFY(dev.accept());
        FakeDevice::Req r;
        QVERIFY(dev.next(&r));
        QCOMPARE(r.cmd, 14u);
        dev.reply(r, 200, xml("<FileInfoList><FileInfo><handle>9</handle></FileInfo></FileInfoList>"));
        QVERIFY(dev.next(&r));
        QCOMPARE(r.cmd, 15u); // never answered
        QVERIFY(dev.next(&r, 3000));
        QCOMPARE(r.cmd, 16u);
        QVERIFY(r.body.contains("<handle>9</handle>"));
        QVERIFY(r.ext.contains("<channelId>1</channelId>"));
        dev.reply(r, 200, QByteArray());
        QVERIFY(ready(f));
        QVERIFY(f.get().handle);

        auto g = std::async(std::launch::async, [s] {
            BcLease lease(s, -1, 400);
            if (!lease.open())
                return RecordSearchRun{};
            return runRecordSearch(lease, 1, 1, {}, "<open/>");
        });
        FakeDevice::Req open;
        QVERIFY(dev.next(&open));
        QCOMPARE(open.cmd, 14u);
        QVERIFY(ready(g, 3000)); // timed out: no handle known
        const RecordSearchRun late = g.get();
        QVERIFY(!late.handle);
        QVERIFY(late.noReply);
        FakeDevice::Req none;
        QVERIFY(!dev.next(&none, 200)); // nothing else went out
        dev.reply(open, 200, xml("<FileInfoList><FileInfo><handle>11</handle></FileInfo></FileInfoList>"));
        QVERIFY(dev.next(&r));
        QCOMPARE(r.cmd, 16u);
        QVERIFY(r.body.contains("<handle>11</handle>"));
        QCOMPARE(r.ext, open.ext); // the same channel as the open
        QTRY_COMPARE_WITH_TIMEOUT(s->followUpsSent(), 1, 2000); // counted just after the send
        dev.reply(r, 200, QByteArray());
        // A late 14 that names no handle sends nothing.
        auto h = std::async(std::launch::async, [s] {
            BcLease lease(s, -1, 400);
            if (!lease.open())
                return RecordSearchRun{};
            return runRecordSearch(lease, -1, 0, {}, "<open/>");
        });
        QVERIFY(dev.next(&open));
        QVERIFY(ready(h, 3000));
        dev.reply(open, 200, xml("<FileInfoList/>"));
        QVERIFY(!dev.next(&none, 300));
        QCOMPARE(s->followUpsSent(), 1);
        QCOMPARE(s->loginCount(), 1);
    }

    // A newer day while an older day's search runs (PlaybackSearchGate
    // only drops the older result): both run to their end on the one
    // session, and each handle gets its own 16.
    void recordSearchClosedWhenSuperseded()
    {
        FakeDevice dev;
        auto s = quickSession(dev.server.serverPort(), "rs-super");
        const auto search = [s](const QByteArray &day) {
            return std::async(std::launch::async, [s, day] {
                BcLease lease(s);
                if (!lease.open())
                    return RecordSearchRun{};
                return runRecordSearch(lease, -1, 0, {}, day);
            });
        };
        auto older = search("<day>1</day>");
        QVERIFY(dev.accept());
        auto newer = search("<day>2</day>");
        QHash<QByteArray, int> opened, closed;
        int handles = 0;
        QElapsedTimer t;
        t.start();
        while (!(older.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready
                 && newer.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready)) {
            QVERIFY(t.elapsed() < 10000);
            FakeDevice::Req r;
            if (!dev.next(&r, 50))
                continue;
            if (r.cmd == 14) {
                const QByteArray h = QByteArray::number(++handles);
                opened[h]++;
                dev.reply(r, 200, xml("<FileInfoList><FileInfo><handle>" + h + "</handle></FileInfo></FileInfoList>"));
            } else if (r.cmd == 15) {
                dev.reply(r, 200, xml("<FileInfoList><FileInfo><bFinished>1</bFinished></FileInfo></FileInfoList>"));
            } else if (r.cmd == 16) {
                const int a = r.body.indexOf("<handle>") + 8;
                closed[r.body.mid(a, r.body.indexOf("</handle>") - a)]++;
                dev.reply(r, 200, QByteArray());
            }
        }
        QVERIFY(older.get().handle && newer.get().handle);
        QCOMPARE(handles, 2);
        QCOMPARE(closed, opened);
        QCOMPARE(s->loginCount(), 1);
    }

    // Three searches at once on one login, against a device that (like an
    // RLN8-410) gives each the handle 0 and drops the open search when
    // another is opened: they take turns, and all get their pages.
    void recordSearchesTakeTurns()
    {
        FakeDevice dev;
        auto s = quickSession(dev.server.serverPort(), "rs-turns");
        std::vector<std::future<RecordSearchRun>> runs;
        for (int i = 0; i < 3; ++i) {
            runs.push_back(std::async(std::launch::async, [s, i] {
                BcLease lease(s);
                if (!lease.open())
                    return RecordSearchRun{};
                return runRecordSearch(lease, -1, i, {}, "<open/>");
            }));
        }
        QVERIFY(dev.accept());
        QList<quint32> order;
        FakeDevice::Req r;
        while (order.size() < 9 && dev.next(&r)) {
            order.append(r.cmd);
            // Time for another search's open to get in between.
            QTest::qWait(30);
            if (r.cmd == 14)
                dev.reply(r, 200, xml("<FileInfoList><FileInfo><handle>0</handle></FileInfo></FileInfoList>"));
            else if (r.cmd == 15)
                dev.reply(r, 200, xml("<FileInfoList><FileInfo><bFinished>1</bFinished></FileInfo></FileInfoList>"));
            else
                dev.reply(r, 200, QByteArray());
        }
        QCOMPARE(order, (QList<quint32>{14, 15, 16, 14, 15, 16, 14, 15, 16}));
        for (auto &f : runs) {
            QVERIFY(ready(f));
            const RecordSearchRun run = f.get();
            QVERIFY(run.parsed.ok);
            QCOMPARE(run.closeStatus, quint16(200));
        }
        QCOMPARE(s->loginCount(), 1);
    }

    // The session drops between the open and the pages: the handle is
    // closed on the session's next login.
    void recordSearchClosedAfterDrop()
    {
        FakeDevice dev;
        auto s = quickSession(dev.server.serverPort(), "rs-drop");
        auto f = std::async(std::launch::async, [s] {
            BcLease lease(s);
            if (!lease.open())
                return RecordSearchRun{};
            return runRecordSearch(lease, -1, 3, {}, "<open/>");
        });
        QVERIFY(dev.accept());
        FakeDevice::Req r;
        QVERIFY(dev.next(&r));
        QCOMPARE(r.cmd, 14u);
        dev.reply(r, 200, xml("<FileInfoList><FileInfo><handle>5</handle></FileInfo></FileInfoList>"));
        QVERIFY(dev.next(&r));
        QCOMPARE(r.cmd, 15u);
        dev.conn->abort();
        QVERIFY(dev.accept());
        QVERIFY(dev.next(&r));
        QCOMPARE(r.cmd, 16u); // the page was not sent again
        QVERIFY(r.body.contains("<handle>5</handle>"));
        dev.reply(r, 200, QByteArray());
        QVERIFY(ready(f));
        const RecordSearchRun run = f.get();
        QVERIFY(run.handle);
        QCOMPARE(run.closeStatus, quint16(200));
        QCOMPARE(s->loginCount(), 2);
    }

    // BcSearchHandle closes an armed handle once, also from its destructor.
    void searchHandleClosesOnce()
    {
        FakeDevice dev;
        auto s = quickSession(dev.server.serverPort(), "rs-once");
        auto f = std::async(std::launch::async, [s] {
            BcLease lease(s);
            if (!lease.open())
                return 0;
            {
                BcSearchHandle unarmed(lease, 518, -1);
            }
            BcSearchHandle h(lease, 518, -1);
            h.arm("<close/>");
            return 1; // h's destructor closes it
        });
        QVERIFY(dev.accept());
        FakeDevice::Req r;
        QVERIFY(dev.next(&r));
        QCOMPARE(r.cmd, 518u);
        QVERIFY(r.body.contains("<close/>"));
        dev.reply(r, 200, QByteArray());
        QVERIFY(ready(f));
        QCOMPARE(f.get(), 1);
        QVERIFY(!dev.next(&r, 300));
    }
    // An event-log open (516) answered after its timeout: the session
    // closes the handle it names with 518 (the body the search would send).
    void eventLogLateOpenClosed()
    {
        FakeDevice dev;
        auto s = quickSession(dev.server.serverPort(), "el-late");
        auto f = std::async(std::launch::async, [s] {
            BcCarrier carrier;
            carrier.session = s;
            if (!carrier.open(params(0, "unused")))
                return quint16(1);
            if (!carrier.lease)
                return quint16(2);
            carrier.lease->setReplyTimeout(400);
            carrier.lease->setLateReply(eventLogLateClose());
            quint16 st = 0;
            carrier.rpc->transact(516, -1, "<open/>", &st);
            return st;
        });
        QVERIFY(dev.accept());
        FakeDevice::Req open;
        QVERIFY(dev.next(&open));
        QCOMPARE(open.cmd, 516u);
        QVERIFY(ready(f, 3000));
        QCOMPARE(f.get(), quint16(0)); // timed out
        dev.reply(open, 200, xml("<findEventLog version=\"1.1\"><handle>42</handle><maxEventCount>20</maxEventCount>"
                                 "</findEventLog>"));
        FakeDevice::Req r;
        QVERIFY(dev.next(&r));
        QCOMPARE(r.cmd, 518u);
        QCOMPARE(r.body, bcfeatures::buildEventLogClose(42));
        QVERIFY(r.ext.isEmpty());
        dev.reply(r, 200, QByteArray());
        QTRY_COMPARE_WITH_TIMEOUT(s->followUpsSent(), 1, 2000);
    }

    // BcCarrier: the shared session while its slot can be had (reserved
    // until the carrier ends); else a session of its own.
    void carrierFallsBackWithoutSlot()
    {
        HostSessionLimit limit(1);
        FakeDevice dev;
        BcHostSession::Options o;
        o.limit = &limit;
        o.hostId = 7;
        auto s = quickSession(dev.server.serverPort(), "carrier", o);
        QVERIFY(limit.tryAcquire(7, HostSessionLimit::Kind::Read)); // the host's only slot
        auto f = std::async(std::launch::async, [s, port = dev.server.serverPort()] {
            BcCarrier carrier;
            carrier.session = s;
            const bool ok = carrier.open(params(port, "carrier"));
            return ok && carrier.own && !carrier.lease && !carrier.reserved;
        });
        QVERIFY(dev.accept()); // the carrier's own login
        QVERIFY(ready(f));
        QVERIFY(f.get());
        QCOMPARE(s->loginCount(), 0);
        limit.release(7, HostSessionLimit::Kind::Read);
        auto g = std::async(std::launch::async, [s, port = dev.server.serverPort()] {
            BcCarrier carrier;
            carrier.session = s;
            const bool ok = carrier.open(params(port, "carrier"));
            const int held = s->reservations();
            return ok && carrier.lease && !carrier.own && held == 1;
        });
        QVERIFY(dev.accept());
        QVERIFY(ready(g));
        QVERIFY(g.get());
        QCOMPARE(s->reservations(), 0);
        QCOMPARE(s->loginCount(), 1);
    }
    // Audit harness A: three closes of one command on a slow device (the
    // first two never answered, each past its 1 s timeout). The third waits
    // behind them longer than its timeout, and still goes out.
    void queuedCloseNeverExpires()
    {
        FakeDevice dev;
        auto s = quickSession(dev.server.serverPort(), "q-close");
        const auto closeOne = [s](int h, int delayMs) {
            return std::async(std::launch::async, [s, h, delayMs] {
                std::this_thread::sleep_for(std::chrono::milliseconds(delayMs));
                BcLease lease(s, -1, 1000);
                if (!lease.open())
                    return quint16(9999);
                BcSearchHandle c(lease, 16, -1);
                c.arm("<handle>" + QByteArray::number(h) + "</handle>");
                return c.close();
            });
        };
        auto a = closeOne(1, 0);
        QVERIFY(dev.accept());
        auto b = closeOne(2, 100);
        auto c = closeOne(3, 200);
        QStringList seen;
        QElapsedTimer t;
        t.start();
        while (seen.size() < 3 && t.elapsed() < 6000) {
            FakeDevice::Req r;
            if (!dev.next(&r, 100) || r.cmd != 16)
                continue;
            seen << QString::fromUtf8(r.body);
            if (seen.size() == 3)
                dev.reply(r, 200, QByteArray()); // the first two stall
        }
        QCOMPARE(seen.size(), 3);
        QVERIFY(ready(a) && ready(b) && ready(c));
        QCOMPARE(a.get(), quint16(0));
        QCOMPARE(b.get(), quint16(0));
        QCOMPARE(c.get(), quint16(200));
        QCOMPARE(s->armedCloses(), 0);

        // A third search open queued behind two slow ones is sent too, and
        // its timeout counts from then.
        const auto openOne = [s](int delayMs) {
            return std::async(std::launch::async, [s, delayMs] {
                std::this_thread::sleep_for(std::chrono::milliseconds(delayMs));
                BcLease lease(s, -1, 1000);
                if (!lease.open())
                    return quint16(9999);
                quint16 st = 0;
                lease.transact(14, -1, "<open/>", &st);
                return st;
            });
        };
        auto o1 = openOne(0), o2 = openOne(50), o3 = openOne(100);
        int answered = 0;
        t.restart();
        while (answered < 3 && t.elapsed() < 6000) {
            FakeDevice::Req r;
            if (!dev.next(&r, 100) || r.cmd != 14)
                continue;
            std::this_thread::sleep_for(std::chrono::milliseconds(700)); // slow, inside the timeout
            dev.reply(r, 200, xml("<ok/>"));
            ++answered;
        }
        QCOMPARE(answered, 3);
        QVERIFY(ready(o1) && ready(o2) && ready(o3));
        QCOMPARE(o1.get(), quint16(200));
        QCOMPARE(o2.get(), quint16(200));
        QCOMPARE(o3.get(), quint16(200));
    }

    // Audit harness B: the session is stopped while a search waits for a
    // page (dropNativeSessions, a new login). The open handle's close goes
    // out on this login before its logout; no new login is made for it.
    void stopMidSearchSendsClose()
    {
        FakeDevice dev;
        auto s = quickSession(dev.server.serverPort(), "stop-search");
        auto f = std::async(std::launch::async, [s] {
            BcLease lease(s);
            if (!lease.open())
                return RecordSearchRun{};
            return runRecordSearch(lease, -1, 0, {}, "<x/>");
        });
        QVERIFY(dev.accept());
        FakeDevice::Req r;
        QVERIFY(dev.next(&r));
        QCOMPARE(r.cmd, 14u);
        dev.reply(r, 200, xml("<FileInfoList><FileInfo><handle>5</handle></FileInfo></FileInfoList>"));
        QVERIFY(dev.next(&r));
        QCOMPARE(r.cmd, 15u);
        QCOMPARE(s->armedCloses(), 1);
        s->requestStop();
        QList<quint32> cmds;
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < 2000) {
            FakeDevice::Req q;
            if (!dev.next(&q, 100))
                continue;
            cmds << q.cmd;
            if (q.cmd == 16) {
                QVERIFY(q.body.contains("<handle>5</handle>"));
                dev.reply(q, 200, QByteArray());
            }
            if (q.cmd == 2)
                break;
        }
        QCOMPARE(cmds, (QList<quint32>{16, 2})); // the close, then the logout
        QVERIFY(ready(f));
        QVERIFY(f.get().handle);
        QVERIFY(!dev.server.waitForNewConnection(300)); // no login for it
        QCOMPARE(s->loginCount(), 1);
    }
    // Audit harness C: a search calls close() only after the session was
    // told to stop, with another request unanswered (busy) or not (idle).
    // Its close goes out exactly once before the logout, whichever comes
    // first: the session's own pass or the search's close().
    void closeAfterStopSentOnce_data()
    {
        QTest::addColumn<bool>("busy");
        QTest::newRow("busy") << true;
        QTest::newRow("idle") << false;
    }
    void closeAfterStopSentOnce()
    {
        QFETCH(bool, busy);
        FakeDevice dev;
        auto s = quickSession(dev.server.serverPort(), busy ? "c-busy" : "c-idle");
        std::promise<void> armedP;
        auto armed = armedP.get_future();
        std::promise<void> goP;
        auto go = goP.get_future().share();
        auto w = std::async(std::launch::async, [s, &armedP, go] {
            BcLease lease(s, -1, 3000);
            if (!lease.open()) {
                armedP.set_value();
                return quint16(9999);
            }
            BcSearchHandle c(lease, 16, -1);
            c.arm("<handle>7</handle>");
            armedP.set_value();
            go.wait();
            return c.close();
        });
        QVERIFY(dev.accept());
        QVERIFY(ready(armed));
        std::future<BcHostSession::Reply> other;
        if (busy) {
            other = std::async(std::launch::async, [s] { return s->request(99, 99, -1, {}, {}, 5000, false); });
            FakeDevice::Req r;
            QVERIFY(dev.next(&r)); // never answered
        }
        s->requestStop();
        goP.set_value();
        int closes = 0;
        bool logout = false;
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < 2000 && !logout) {
            FakeDevice::Req q;
            if (!dev.next(&q, 100))
                continue;
            if (q.cmd == 16) {
                ++closes;
                QVERIFY(q.body.contains("<handle>7</handle>"));
                dev.reply(q, 200, QByteArray());
            }
            logout = q.cmd == 2;
        }
        QVERIFY(ready(w));
        w.get();
        if (busy) {
            QVERIFY(ready(other));
            QVERIFY(other.get().sessionLost); // failed at the stop, unanswered
        }
        QCOMPARE(closes, 1);
        QVERIFY(logout);
        QCOMPARE(s->armedCloses(), 0);
    }

    // invalidate(true) while a search holds a handle: the close goes on the
    // old login before its logout, and the search's next page fails on the
    // new login (its handle isn't that login's) instead of being sent.
    void reconnectClosesArmedHandle()
    {
        FakeDevice dev;
        auto s = quickSession(dev.server.serverPort(), "reconnect-armed");
        std::promise<void> armedP;
        auto armed = armedP.get_future();
        std::promise<void> goP;
        auto go = goP.get_future().share();
        auto w = std::async(std::launch::async, [s, &armedP, go] {
            BcLease lease(s, -1, 3000);
            lease.setLoginBound(true);
            lease.setIdempotent(false);
            if (!lease.open()) {
                armedP.set_value();
                return std::make_pair(false, false);
            }
            BcSearchHandle c(lease, 16, -1);
            c.arm("<handle>4</handle>");
            armedP.set_value();
            go.wait();
            quint16 st = 0;
            lease.transact(15, -1, "<page/>", &st);
            const bool pageFailed = st == 0 && !lease.isOpen();
            c.close();
            return std::make_pair(true, pageFailed);
        });
        QVERIFY(dev.accept());
        QVERIFY(ready(armed));
        s->invalidate(true);
        FakeDevice::Req q;
        QVERIFY(dev.next(&q));
        QCOMPARE(q.cmd, 16u);
        QVERIFY(q.body.contains("<handle>4</handle>"));
        dev.reply(q, 200, QByteArray());
        QVERIFY(dev.next(&q));
        QCOMPARE(q.cmd, 2u); // the logout
        goP.set_value();
        // The page logs in again (a new login) but isn't sent on it.
        QVERIFY(dev.accept());
        QVERIFY(ready(w));
        const auto res = w.get();
        QVERIFY(res.first);
        QVERIFY(res.second);
        QVERIFY(!dev.next(&q, 300)); // neither the page nor a second close
        QCOMPARE(s->armedCloses(), 0);
    }

    // While a stopping session waits for its closes' answers: a handle armed
    // again (a page named a new one) and a late reply's follow-up still go
    // out before the logout.
    void flushTakesRearmAndFollowUps()
    {
        FakeDevice dev;
        auto s = quickSession(dev.server.serverPort(), "flush-late");
        // A 14 that times out; its late reply comes during the stop.
        auto late = std::async(std::launch::async, [s] {
            BcLease lease(s, -1, 300);
            if (!lease.open())
                return RecordSearchRun{};
            return runRecordSearch(lease, -1, 0, {}, "<open/>");
        });
        QVERIFY(dev.accept());
        FakeDevice::Req open;
        QVERIFY(dev.next(&open));
        QCOMPARE(open.cmd, 14u);
        QVERIFY(ready(late, 3000));
        std::promise<void> armedP;
        auto armed = armedP.get_future();
        std::promise<void> rearmP;
        auto rearm = rearmP.get_future().share();
        auto w = std::async(std::launch::async, [s, &armedP, rearm] {
            BcLease lease(s, -1, 3000);
            if (!lease.open()) {
                armedP.set_value();
                return;
            }
            BcSearchHandle c(lease, 16, -1);
            c.arm("<handle>1</handle>");
            armedP.set_value();
            rearm.wait();
            c.arm("<handle>2</handle>"); // after the session sent handle 1's
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        });
        QVERIFY(ready(armed));
        s->requestStop();
        QStringList seen;
        FakeDevice::Req q;
        QVERIFY(dev.next(&q));
        QCOMPARE(q.cmd, 16u);
        seen << QString::fromUtf8(q.body); // handle 1, left unanswered for now
        rearmP.set_value();
        dev.reply(open, 200, xml("<FileInfoList><FileInfo><handle>11</handle></FileInfo></FileInfoList>"));
        QElapsedTimer t;
        t.start();
        bool logout = false;
        while (t.elapsed() < 2000 && !logout) {
            FakeDevice::Req r;
            if (!dev.next(&r, 100))
                continue;
            if (r.cmd == 16) {
                seen << QString::fromUtf8(r.body);
                dev.reply(r, 200, QByteArray());
            }
            logout = r.cmd == 2;
        }
        dev.reply(q, 200, QByteArray());
        QVERIFY(ready(w));
        QVERIFY(logout);
        const QString all = seen.join(QLatin1Char('|'));
        QVERIFY2(all.contains(QLatin1String("<handle>1</handle>")), qPrintable(all));
        QVERIFY2(all.contains(QLatin1String("<handle>2</handle>")), qPrintable(all));
        QVERIFY2(all.contains(QLatin1String("<handle>11</handle>")), qPrintable(all));
        QCOMPARE(seen.size(), 3);
    }
    // Audit harness F: invalidate(true) while the reconnect's close waits for
    // its answer; meanwhile the search names a new handle and closes it. Each
    // handle is closed once. Here both closes come while the flush runs, so
    // both go on the old login; one asked for after its logout goes on the
    // next login instead (declared deviation, harness K).
    void reconnectRearmClosedOnce()
    {
        FakeDevice dev;
        auto s = quickSession(dev.server.serverPort(), "reconnect-rearm");
        std::promise<void> armedP;
        auto armed = armedP.get_future();
        std::promise<void> goP;
        auto go = goP.get_future().share();
        auto w = std::async(std::launch::async, [s, &armedP, go] {
            BcLease lease(s, -1, 3000);
            if (!lease.open()) {
                armedP.set_value();
                return quint16(9999);
            }
            BcSearchHandle c(lease, 16, -1);
            c.arm("<handle>1</handle>");
            armedP.set_value();
            go.wait();
            c.arm("<handle>2</handle>");
            return c.close();
        });
        QVERIFY(dev.accept());
        QVERIFY(ready(armed));
        s->invalidate(true);
        FakeDevice::Req q;
        QVERIFY(dev.next(&q));
        QCOMPARE(q.cmd, 16u);
        QVERIFY(q.body.contains("<handle>1</handle>"));
        goP.set_value();
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        dev.reply(q, 200, QByteArray());
        QStringList oldLogin, newLogin;
        bool loggedOut = false;
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < 2500) {
            FakeDevice::Req r;
            if (!dev.next(&r, 50)) {
                if (loggedOut && dev.accept(0))
                    loggedOut = false; // a new login (nothing should need one)
                continue;
            }
            (loggedOut ? newLogin : oldLogin) << QString::number(r.cmd) + QString::fromUtf8(r.body);
            if (r.cmd == 16)
                dev.reply(r, 200, QByteArray());
            if (r.cmd == 2)
                loggedOut = true;
        }
        QVERIFY(ready(w));
        w.get();
        const QString old = oldLogin.join(QLatin1Char('|'));
        QCOMPARE(old.count(QLatin1String("<handle>2</handle>")), 1);
        QVERIFY(!oldLogin.isEmpty());
        QVERIFY2(oldLogin.constLast().startsWith(QLatin1String("2<")), qPrintable(old)); // then the logout
        QVERIFY2(newLogin.isEmpty(), qPrintable(newLogin.join(QLatin1Char('|'))));
        QCOMPARE(s->armedCloses(), 0);
    }

    // Audit harnesses J, K and M (rounds 4-5): a stop while a search open
    // (14, 272, 516) is unanswered; the device answers it with a handle 0-80
    // ms later, inside the session's 20 ms read or after it, or after the
    // open timed out (14). The caller arms the handle, reads a page and
    // closes. The handle is closed exactly once, before the logout, and
    // nothing logs in again.
    void stopClosesOpenHandle_data()
    {
        QTest::addColumn<quint32>("openCmd");
        QTest::addColumn<int>("delayMs");
        QTest::addColumn<bool>("timedOut");
        for (quint32 cmd : {14u, 272u, 516u})
            for (int d : {0, 1, 5, 10, 15, 80})
                QTest::addRow("%u after %d ms", cmd, d) << cmd << d << false;
        QTest::newRow("14 timed out") << 14u << 30 << true;
    }
    void stopClosesOpenHandle()
    {
        QFETCH(quint32, openCmd);
        QFETCH(int, delayMs);
        QFETCH(bool, timedOut);
        static int run = 0;
        const QByteArray user = "stop-open-" + QByteArray::number(++run);
        FakeDevice dev;
        auto s = quickSession(dev.server.serverPort(), user.constData());
        const quint32 closeCmd = openCmd == 14 ? 16 : openCmd == 272 ? 274 : 518;
        auto f = std::async(std::launch::async, [s, openCmd, timedOut] {
            BcLease lease(s, -1, timedOut ? 500 : 3000);
            if (!lease.open())
                return;
            if (openCmd == 14) {
                runRecordSearch(lease, -1, 0, {}, "<x/>");
                return;
            }
            lease.setIdempotent(false);
            lease.setLoginBound(true);
            quint16 st = 0;
            if (openCmd == 272) { // DeviceManager::searchAlarmEvents
                lease.setLateReply(lateSearchClose(274, 2, lease.subChannel(), [](const QByteArray &x) {
                    return bcrecording::alarmSearchHandle(x).isEmpty() ? QByteArray()
                                                                      : bcrecording::alarmSearchFetchXml(2, x);
                }));
                const QByteArray open = lease.transact(272, 2, "<open/>", &st);
                lease.setLateReply({});
                if (bcrecording::alarmSearchHandle(open).isEmpty())
                    return;
                const QByteArray fetch = bcrecording::alarmSearchFetchXml(2, open);
                BcSearchHandle closer(lease, 274, 2);
                closer.arm(fetch);
                lease.transact(273, 2, fetch, &st);
                closer.close();
            } else { // DeviceManagerEventLog
                lease.setLateReply(eventLogLateClose());
                const QVariantMap opened = bcfeatures::parseEventLogOpen(lease.transact(516, -1, "<open/>", &st));
                lease.setLateReply({});
                if (st != 200 || opened.isEmpty())
                    return;
                const qint64 handle = opened.value(QStringLiteral("handle")).toLongLong();
                BcSearchHandle closer(lease, 518, -1);
                closer.arm(bcfeatures::buildEventLogClose(handle));
                lease.transact(517, -1, bcfeatures::buildEventLogNext(handle, 10), &st);
                closer.close();
            }
        });
        QVERIFY(dev.accept());
        FakeDevice::Req r;
        QVERIFY(dev.next(&r));
        QCOMPARE(r.cmd, openCmd);
        if (timedOut)
            QVERIFY(ready(f));
        s->requestStop();
        if (delayMs)
            std::this_thread::sleep_for(std::chrono::milliseconds(delayMs));
        if (openCmd == 14)
            dev.reply(r, 200, xml("<FileInfoList><FileInfo><handle>5</handle></FileInfo></FileInfoList>"));
        else if (openCmd == 272)
            dev.reply(r, 200, xml("<AlarmVideoInfo version=\"1.1\"><channelId>2</channelId>"
                                  "<fileHandle>77</fileHandle></AlarmVideoInfo>"));
        else
            dev.reply(r, 200, xml("<findEventLog version=\"1.1\"><handle>88</handle>"
                                  "<maxEventCount>10</maxEventCount></findEventLog>"));
        const QByteArray mark = openCmd == 14 ? "<handle>5</handle>" : openCmd == 272 ? "77" : "88";
        QList<quint32> cmds;
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < 2000) {
            FakeDevice::Req q;
            if (!dev.next(&q, 50))
                continue;
            if (q.cmd == closeCmd) {
                QVERIFY2(q.body.contains(mark), q.body.constData());
                dev.reply(q, 200, QByteArray());
            } else if (q.cmd != 2) {
                dev.reply(q, 200, QByteArray()); // a page: empty, the search ends
            }
            cmds << q.cmd;
            if (q.cmd == 2)
                break;
        }
        QVERIFY(ready(f));
        QCOMPARE(cmds.count(closeCmd), 1);
        QVERIFY(!cmds.isEmpty());
        QCOMPARE(cmds.constLast(), 2u); // the logout, after the close
        QVERIFY(!dev.server.waitForNewConnection(300)); // no login for it
        QCOMPARE(s->loginCount(), 1);
    }
    // Audit harness h5 R / P / Q mode 0: a reply came back, but its caller is
    // slow to go on (after the open, or after a page naming handle 6), and
    // the stop comes first. The session armed the open's close as the open's
    // reply was read: the stop closes handle 5, once, and the caller's close
    // sends nothing. A page's handle is never used.
    void stopBeforeCallerArms_data()
    {
        QTest::addColumn<quint32>("slowCmd");
        QTest::newRow("open") << 14u;
        QTest::newRow("page names handle 6") << 15u;
    }
    void stopBeforeCallerArms()
    {
        QFETCH(quint32, slowCmd);
        struct SlowLease : BcLease {
            using BcLease::BcLease;
            quint32 slowCmd = 14;

        protected:
            QByteArray exchange(quint32 rq, quint32 rs, int ch, const QByteArray &b, const QByteArray &e,
                                quint16 *st) override
            {
                const QByteArray x = BcLease::exchange(rq, rs, ch, b, e, st);
                if (rq == slowCmd)
                    std::this_thread::sleep_for(std::chrono::milliseconds(150));
                return x;
            }
        };
        FakeDevice dev;
        auto s = quickSession(dev.server.serverPort(), slowCmd == 14 ? "slow-arm-open" : "slow-arm-page");
        auto f = std::async(std::launch::async, [s, slowCmd] {
            SlowLease lease(s);
            lease.slowCmd = slowCmd;
            if (!lease.open())
                return RecordSearchRun{};
            return runRecordSearch(lease, -1, 0, {}, "<x/>");
        });
        QVERIFY(dev.accept());
        FakeDevice::Req r;
        QVERIFY(dev.next(&r));
        dev.reply(r, 200, xml("<FileInfoList><FileInfo><handle>5</handle></FileInfo></FileInfoList>"));
        const QByteArray expect = "<handle>5</handle>";
        if (slowCmd == 15) {
            QVERIFY(dev.next(&r));
            QCOMPARE(r.cmd, 15u);
            // A full page (40 files) whose summary names handle 6 for the
            // next one.
            QByteArray files;
            for (int i = 0; i < 40; ++i)
                files += "<FileInfo><startTime>2026-08-28 10:00:00</startTime><endTime>2026-08-28 10:15:00</endTime>"
                         "<name>a.mp4</name></FileInfo>";
            dev.reply(r, 200, xml("<FileInfoList>" + files + "<FileInfo><handle>6</handle></FileInfo></FileInfoList>"));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10)); // read, and handed to the caller
        s->requestStop();
        QStringList closes;
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < 1500) {
            FakeDevice::Req q;
            if (!dev.next(&q, 50))
                continue;
            if (q.cmd == 16) {
                closes << QString::fromUtf8(q.body);
                dev.reply(q, 200, QByteArray());
            }
        }
        QVERIFY(ready(f));
        QCOMPARE(closes.size(), 1);
        QVERIFY2(closes.constFirst().contains(QString::fromLatin1(expect)), qPrintable(closes.constFirst()));
        QCOMPARE(f.get().closeStatus, quint16(0)); // the session's close: nothing more sent
        QCOMPARE(s->armedCloses(), 0);
    }
    // Audit harness h5 F: the device resets the connection (RST), and
    // invalidate(true) comes before the session reads it. The reconnect's
    // writes fail with nothing sent: both closes stay armed and go out on
    // the next login, each once, and neither is reported closed.
    void resetBeforeReconnectFlush()
    {
        FakeDevice dev;
        auto s = quickSession(dev.server.serverPort(), "rst-flush");
        std::promise<void> armedP;
        auto armed = armedP.get_future();
        std::promise<void> goP;
        auto go = goP.get_future().share();
        auto w = std::async(std::launch::async, [s, &armedP, go] {
            BcLease lease(s, -1, 3000);
            if (!lease.open()) {
                armedP.set_value();
                return QString();
            }
            BcSearchHandle c1(lease, 16, -1), c2(lease, 16, -1);
            c1.arm("<handle>1</handle>");
            c2.arm("<handle>2</handle>");
            armedP.set_value();
            go.wait();
            const quint16 a = c1.close();
            const quint16 b = c2.close();
            return QStringLiteral("%1/%2").arg(a).arg(b);
        });
        QVERIFY(dev.accept());
        QVERIFY(ready(armed));
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        const int client = clientSocket(dev.conn);
        QVERIFY(client >= 0);
        struct linger lg{1, 0};
        setsockopt(int(dev.conn->socketDescriptor()), SOL_SOCKET, SO_LINGER, &lg, sizeof lg);
        dev.conn->abort();
        // Not there yet when abort() returns, on macOS at least: the first
        // close would still go out and count as sent.
        QVERIFY(resetArrived(client));
        s->invalidate(true);
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        const int stillArmed = s->armedCloses();
        goP.set_value(); // before any check can return: `w` waits for it
        QCOMPARE(stillArmed, 2);
        dev.conn = nullptr;
        QStringList closes;
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < 2000) {
            FakeDevice::Req q;
            if (!dev.conn || !dev.next(&q, 30)) {
                dev.accept(30);
                continue;
            }
            if (q.cmd == 16) {
                closes << QString::fromUtf8(q.body);
                dev.reply(q, 200, QByteArray());
            }
        }
        QVERIFY(ready(w));
        QCOMPARE(w.get(), QStringLiteral("200/200"));
        QCOMPARE(closes, (QStringList{QStringLiteral("<handle>1</handle>"), QStringLiteral("<handle>2</handle>")}));
        QCOMPARE(s->loginCount(), 2);
        s->stop();
    }
    // Another page only after 40 <FileInfo> records with no <bFinished> (or
    // 0) in the list.
    void recordPageRule()
    {
        const auto page = [](int n, const QByteArray &tail) {
            QByteArray files;
            for (int i = 0; i < n; ++i)
                files += "<FileInfo><startTime>2026-08-28 10:00:00</startTime><endTime>2026-08-28 10:15:00</endTime>"
                         "<name>a.mp4</name></FileInfo>";
            return xml("<FileInfoList version=\"1.1\">" + files + tail + "</FileInfoList>");
        };
        QVERIFY(recordPageContinues(page(40, {})));
        QVERIFY(recordPageContinues(page(40, "<bFinished>0</bFinished>")));
        QVERIFY(!recordPageContinues(page(40, "<bFinished>1</bFinished>")));
        QVERIFY(!recordPageContinues(page(39, {})));
        QVERIFY(!recordPageContinues(page(39, "<FileInfo><handle>6</handle></FileInfo><FileInfo><handle>6</handle></FileInfo>")));
        QVERIFY(recordPageContinues(page(39, "<FileInfo><handle>6</handle></FileInfo>"))); // a record all the same
        QVERIFY(!recordPageContinues(page(0, {})));
        QVERIFY(!recordPageContinues(QByteArray()));

        // Stage-2 follow-ups.
        QCOMPARE(recordPage(200, page(40, "<bFinished>yes</bFinished>")), RecordPage::Failed);
        QCOMPARE(recordPage(200, page(40, "<bFinished></bFinished>")), RecordPage::Failed);
        QCOMPARE(recordPage(200, page(40, "<bFinished>1234567890123</bFinished>")), RecordPage::Failed);
        QCOMPARE(recordPage(200, page(40, "<bFinished>-</bFinished>")), RecordPage::More); // atoi("-") = 0
        QCOMPARE(recordPage(200, page(40, "<bFinished>1</bFinished><bFinished>0</bFinished>")), RecordPage::More);
        // 2: names match by prefix, case folded.
        QCOMPARE(recordPage(200, page(40, "<BFINISHEDx>1</BFINISHEDx>")), RecordPage::Last);
        QCOMPARE(recordPage(200, page(39, "<fileinfo/>")), RecordPage::More);
        QCOMPARE(recordPage(200, page(39, "<FileInfoX/>")), RecordPage::Failed); // the record parser refuses it
        QCOMPARE(recordPage(200, page(1, "<FileInfo><handle>x</handle></FileInfo>")), RecordPage::Failed);
        QCOMPARE(recordPage(200, page(1, "<FileInfo><channelId>64</channelId></FileInfo>")), RecordPage::Failed);
        // 3: anything but a 200, or no FileInfoList, fails; an empty list ends.
        QCOMPARE(recordPage(400, page(40, {})), RecordPage::Failed);
        QCOMPARE(recordPage(200, xml("<Other/>")), RecordPage::Failed);
        QCOMPARE(recordPage(200, "<root>" + page(40, {}) + "</root>"), RecordPage::Failed);
        QCOMPARE(recordPage(200, page(0, {})), RecordPage::Last);
        QCOMPARE(recordPage(200, page(0, "<bFinished>0</bFinished>")), RecordPage::Last); // one record of its own
        // Audit F1: replies TinyXml reads but QXmlStreamReader stops on still
        // decide the same way.
        QCOMPARE(recordPage(200, page(40, {}) + QByteArray(1, '\0')), RecordPage::More);
        QCOMPARE(recordPage(200, page(39, "<FileInfo><name>Cam\xE9</name></FileInfo>")), RecordPage::More);
        // A later list that doesn't decode drops the message.
        QCOMPARE(recordPage(200, page(40, {}).replace("</body>", "<FileInfoList><bFinished>z</bFinished></FileInfoList></body>")),
                 RecordPage::Failed);
    }

    // Follow-ups 4 and 5: the open reply must be a 200 with exactly one
    // record; its channelId and <handle> (an int; <fileHandle> isn't read)
    // build the pages. Settings reads on the shared session
    // (noteLeaseOutcome): a timed-out request offers Retry; a login the lease
    // sent and lost never does.
    void leaseReadOutcome()
    {
        using Kind = BaichuanControl::FailureKind;
        struct Fake {
            bool open = true, timed = false, login = false;
            Kind failure = Kind::None;
            bool isOpen() const { return open; }
            bool timedOut() const { return timed; }
            bool loginSent() const { return login; }
            Kind lastFailure() const { return failure; }
        };
        const auto outcome = [](const Fake &f) {
            ReadAttempt a;
            a.baichuanHost = true;
            a.opened = true;
            a.readSent = true;
            noteLeaseOutcome(a, f);
            return readUnreachable(a);
        };
        QVERIFY(!outcome(Fake{}));                          // answered
        QVERIFY(outcome(Fake{true, true}));                 // timed out, session alive
        QVERIFY(outcome(Fake{false}));                      // dropped, no new login
        QVERIFY(!outcome(Fake{false, false, true, Kind::Refused}));   // relogin refused
        QVERIFY(!outcome(Fake{false, false, true, Kind::Transport})); // relogin unanswered
    }

    void recordOpenRule()
    {
        const auto list = [](const QByteArray &inner) { return xml("<FileInfoList>" + inner + "</FileInfoList>"); };
        auto rec = recordOpenRecord(200, list("<FileInfo><channelId>3</channelId><handle>0012</handle></FileInfo>"));
        QVERIFY(rec);
        QCOMPARE(rec->channelId, 3);
        QCOMPARE(rec->handle, 12);
        const QByteArray body = recordCloseBody(*rec, "uid1");
        QVERIFY(body.contains("<channelId>3</channelId>"));
        QVERIFY(body.contains("<uid>uid1</uid>"));
        QVERIFY(body.contains("<handle>12</handle>"));
        rec = recordOpenRecord(200, list("<FileInfo><fileHandle>9</fileHandle></FileInfo>"));
        QVERIFY(rec);
        QCOMPARE(rec->handle, 0);
        QVERIFY(!rec->hasHandle);
        QCOMPARE(rec->channelId, 0);
        QVERIFY(!recordOpenRecord(400, list("<FileInfo><handle>1</handle></FileInfo>")));
        QVERIFY(!recordOpenRecord(200, list({})));
        QVERIFY(!recordOpenRecord(200, list("<FileInfo><handle>1</handle></FileInfo><FileInfo><handle>2</handle></FileInfo>")));
        QVERIFY(!recordOpenRecord(200, list("<FileInfo><handle>1x</handle></FileInfo>")));
    }
    // Audit harness h5 Q mode 1 (N2): a page naming handle 6 changes
    // nothing: the next page and the close carry the open's handle 5.
    void pagesUseOpenHandle()
    {
        FakeDevice dev;
        auto s = quickSession(dev.server.serverPort(), "pages-open-handle");
        auto f = std::async(std::launch::async, [s] {
            BcLease lease(s);
            if (!lease.open())
                return RecordSearchRun{};
            return runRecordSearch(lease, -1, 0, {}, "<x/>");
        });
        QVERIFY(dev.accept());
        FakeDevice::Req r;
        QVERIFY(dev.next(&r));
        dev.reply(r, 200, xml("<FileInfoList><FileInfo><handle>5</handle></FileInfo></FileInfoList>"));
        QByteArray files;
        for (int i = 0; i < 40; ++i)
            files += "<FileInfo><startTime>2026-08-28 10:00:00</startTime><endTime>2026-08-28 10:15:00</endTime>"
                     "<name>a.mp4</name></FileInfo>";
        QStringList frames;
        for (int i = 0; i < 3; ++i) {
            QVERIFY(dev.next(&r));
            frames << QString::number(r.cmd) + QString::fromUtf8(r.body.mid(r.body.indexOf("<handle>"), 18));
            if (r.cmd == 15 && i == 0) // a full page; a list-level handle 6
                dev.reply(r, 200, xml("<FileInfoList>" + files + "<handle>6</handle></FileInfoList>"));
            else
                dev.reply(r, 200, xml("<FileInfoList/>"));
        }
        QVERIFY(ready(f));
        QCOMPARE(frames, (QStringList{QStringLiteral("15<handle>5</handle>"), QStringLiteral("15<handle>5</handle>"),
                                      QStringLiteral("16<handle>5</handle>")}));
        QCOMPARE(f.get().parsed.segments.size(), 40);
        QCOMPARE(s->armedCloses(), 0);
    }
    // Audit harness h5 Q mode 2 (N3): a stop while a page is in flight, its
    // reply (naming handle 6) 0-30 ms later: one close, for handle 5.
    void stopWithPageInFlight_data()
    {
        QTest::addColumn<int>("delayMs");
        for (int d : {0, 5, 15, 30})
            QTest::addRow("%d ms", d) << d;
    }
    void stopWithPageInFlight()
    {
        QFETCH(int, delayMs);
        static int run = 0;
        const QByteArray user = "stop-page-" + QByteArray::number(++run);
        FakeDevice dev;
        auto s = quickSession(dev.server.serverPort(), user.constData());
        auto f = std::async(std::launch::async, [s] {
            BcLease lease(s);
            if (!lease.open())
                return RecordSearchRun{};
            return runRecordSearch(lease, -1, 0, {}, "<x/>");
        });
        QVERIFY(dev.accept());
        FakeDevice::Req r;
        QVERIFY(dev.next(&r));
        dev.reply(r, 200, xml("<FileInfoList><FileInfo><handle>5</handle></FileInfo></FileInfoList>"));
        QVERIFY(dev.next(&r));
        QCOMPARE(r.cmd, 15u);
        s->requestStop();
        if (delayMs)
            std::this_thread::sleep_for(std::chrono::milliseconds(delayMs));
        QByteArray files;
        for (int i = 0; i < 40; ++i)
            files += "<FileInfo><startTime>2026-08-28 10:00:00</startTime><endTime>2026-08-28 10:15:00</endTime>"
                     "<name>a.mp4</name></FileInfo>";
        dev.reply(r, 200, xml("<FileInfoList>" + files + "<FileInfo><handle>6</handle></FileInfo></FileInfoList>"));
        QStringList closes;
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < 1500) {
            FakeDevice::Req q;
            if (!dev.next(&q, 50))
                continue;
            if (q.cmd == 16) {
                closes << QString::fromUtf8(q.body.mid(q.body.indexOf("<handle>"), 18));
                dev.reply(q, 200, QByteArray());
            }
        }
        QVERIFY(ready(f));
        QCOMPARE(closes, QStringList{QStringLiteral("<handle>5</handle>")});
        QCOMPARE(s->armedCloses(), 0);
    }
    // Audit harness h5 Q mode 3 / I (N1): a page times out and its late
    // reply names handle 6; the search closes handle 5; the session idles
    // out. Nothing stays armed, and a new search on the next login (which
    // gets handle 6) closes it once.
    void latePageAddsNoClose()
    {
        FakeDevice dev;
        BcHostSession::Options o;
        o.idleCloseMs = 1200;
        o.logoutWaitMs = 300;
        auto s = std::make_shared<BcHostSession>(params(dev.server.serverPort(), "late-page"), o);
        auto f = std::async(std::launch::async, [s] {
            BcLease lease(s, -1, 300);
            if (!lease.open())
                return RecordSearchRun{};
            return runRecordSearch(lease, -1, 0, {}, "<x/>");
        });
        QVERIFY(dev.accept());
        FakeDevice::Req r;
        QVERIFY(dev.next(&r));
        dev.reply(r, 200, xml("<FileInfoList><FileInfo><handle>5</handle></FileInfo></FileInfoList>"));
        QVERIFY(dev.next(&r));
        QCOMPARE(r.cmd, 15u);
        std::this_thread::sleep_for(std::chrono::milliseconds(450));
        QByteArray files;
        for (int i = 0; i < 40; ++i)
            files += "<FileInfo><startTime>2026-08-28 10:00:00</startTime><endTime>2026-08-28 10:15:00</endTime>"
                     "<name>a.mp4</name></FileInfo>";
        dev.reply(r, 200, xml("<FileInfoList>" + files + "<FileInfo><handle>6</handle></FileInfo></FileInfoList>"));
        QStringList first;
        bool loggedOut = false;
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < 2500 && !loggedOut) {
            FakeDevice::Req q;
            if (!dev.next(&q, 50))
                continue;
            first << QString::number(q.cmd) + QString::fromUtf8(q.body.mid(q.body.indexOf("<handle>"), 18));
            if (q.cmd == 16)
                dev.reply(q, 200, QByteArray());
            loggedOut = q.cmd == 2;
        }
        QVERIFY(ready(f));
        QVERIFY(loggedOut); // the idle logout
        QCOMPARE(first.size(), 2);
        QCOMPARE(first.constFirst(), QStringLiteral("16<handle>5</handle>"));
        QCOMPARE(s->armedCloses(), 0);
        // Login 2: a new search gets handle 6; stop while its page is out.
        auto g = std::async(std::launch::async, [s] {
            BcLease lease(s, -1, 3000);
            if (!lease.open())
                return RecordSearchRun{};
            return runRecordSearch(lease, -1, 0, {}, "<x/>");
        });
        QVERIFY(dev.accept(3000));
        QVERIFY(dev.next(&r, 3000));
        QCOMPARE(r.cmd, 14u);
        dev.reply(r, 200, xml("<FileInfoList><FileInfo><handle>6</handle></FileInfo></FileInfoList>"));
        QVERIFY(dev.next(&r, 3000));
        QCOMPARE(r.cmd, 15u);
        s->requestStop();
        int closes6 = 0;
        t.restart();
        while (t.elapsed() < 1500) {
            FakeDevice::Req q;
            if (!dev.next(&q, 50))
                continue;
            if (q.cmd == 16) {
                QVERIFY(q.body.contains("<handle>6</handle>"));
                ++closes6;
                dev.reply(q, 200, QByteArray());
            }
        }
        QVERIFY(ready(g));
        QCOMPARE(closes6, 1);
        QCOMPARE(s->loginCount(), 2);
    }
    // Audit harness M (round 4): the reconnect's close of handle 1 is out,
    // and a page names handle 1 again before its answer: it is not closed a
    // second time, and close() answers closedBySession.
    void rearmSameHandleNotClosedTwice()
    {
        FakeDevice dev;
        auto s = quickSession(dev.server.serverPort(), "rearm-same");
        std::promise<void> armedP;
        auto armed = armedP.get_future();
        std::promise<void> goP;
        auto go = goP.get_future().share();
        auto w = std::async(std::launch::async, [s, &armedP, go] {
            BcLease lease(s, -1, 3000);
            if (!lease.open()) {
                armedP.set_value();
                return false;
            }
            BcSearchHandle c(lease, 16, -1);
            c.arm("<handle>1</handle>");
            armedP.set_value();
            go.wait();
            c.arm("<handle>1</handle>");
            c.close();
            return true;
        });
        QVERIFY(dev.accept());
        QVERIFY(ready(armed));
        s->invalidate(true);
        FakeDevice::Req q;
        QVERIFY(dev.next(&q));
        QCOMPARE(q.cmd, 16u);
        goP.set_value();
        QVERIFY(ready(w));
        QVERIFY(w.get());
        dev.reply(q, 200, QByteArray());
        int closes = 1;
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < 1500) {
            FakeDevice::Req r;
            if (!dev.next(&r, 50)) {
                dev.accept(0);
                continue;
            }
            if (r.cmd == 16) {
                ++closes;
                dev.reply(r, 200, QByteArray());
            }
        }
        QCOMPARE(closes, 1);
        QCOMPARE(s->armedCloses(), 0);
    }
    // Audit harness N (round 4): the reconnect's close is never answered;
    // on the new login a search's close goes out at once, not behind the
    // old login's unanswered 16 (its timeout).
    void reconnectLeavesNoStaleClose()
    {
        FakeDevice dev;
        auto s = quickSession(dev.server.serverPort(), "reconnect-stale");
        std::promise<void> armedP;
        auto armed = armedP.get_future();
        std::promise<void> doneP;
        auto done = doneP.get_future().share();
        auto w = std::async(std::launch::async, [s, &armedP, done] {
            BcLease lease(s, -1, 3000);
            if (!lease.open()) {
                armedP.set_value();
                return;
            }
            BcSearchHandle c(lease, 16, -1);
            c.arm("<handle>1</handle>");
            armedP.set_value();
            done.wait(); // never closes itself while the test runs
        });
        QVERIFY(dev.accept());
        QVERIFY(ready(armed));
        s->invalidate(true);
        FakeDevice::Req q;
        QVERIFY(dev.next(&q));
        QCOMPARE(q.cmd, 16u); // never answered
        QVERIFY(dev.next(&q, 2000));
        QCOMPARE(q.cmd, 2u); // the logout
        QElapsedTimer t;
        t.start();
        auto n = std::async(std::launch::async, [s] {
            BcLease lease(s, -1, 3000);
            if (!lease.open())
                return quint16(9999);
            BcSearchHandle c(lease, 16, -1);
            c.arm("<handle>2</handle>");
            return c.close();
        });
        QVERIFY(dev.accept(3000));
        while (n.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready && t.elapsed() < 5000) {
            FakeDevice::Req r;
            if (!dev.next(&r, 30))
                continue;
            if (r.cmd == 16) {
                QVERIFY(r.body.contains("<handle>2</handle>"));
                dev.reply(r, 200, QByteArray());
            }
        }
        QVERIFY(ready(n));
        QCOMPARE(n.get(), quint16(200));
        QVERIFY2(t.elapsed() < 2000, qPrintable(QString::number(t.elapsed())));
        doneP.set_value();
        QVERIFY(ready(w));
        s->requestStop(100);
    }
    // A connection that breaks before the reconnect's closes go out: none
    // is reported closed by the session; the search's close goes on the
    // next login, once.
    void brokenFlushKeepsCloseArmed()
    {
        FakeDevice dev;
        auto s = quickSession(dev.server.serverPort(), "broken-flush");
        std::promise<void> armedP;
        auto armed = armedP.get_future();
        std::promise<void> goP;
        auto go = goP.get_future().share();
        auto w = std::async(std::launch::async, [s, &armedP, go] {
            BcLease lease(s, -1, 3000);
            if (!lease.open()) {
                armedP.set_value();
                return quint16(9999);
            }
            BcSearchHandle c(lease, 16, -1);
            c.arm("<handle>1</handle>");
            armedP.set_value();
            go.wait();
            return c.close(); // 0 if the session claimed it sent it
        });
        QVERIFY(dev.accept());
        QVERIFY(ready(armed));
        dev.conn->abort();
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        s->invalidate(true);
        goP.set_value();
        int closes = 0;
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < 2500) {
            FakeDevice::Req r;
            if (!dev.next(&r, 50)) {
                dev.accept(0);
                continue;
            }
            if (r.cmd == 16) {
                ++closes;
                dev.reply(r, 200, QByteArray());
            }
        }
        QVERIFY(ready(w));
        QCOMPARE(w.get(), quint16(200));
        QCOMPARE(closes, 1);
        QCOMPARE(s->armedCloses(), 0);
    }
    // Audit harness I: a quit (stop capped at 200 ms) while a reconnect's
    // close waits on a silent device: stop() ends within about the cap, and
    // a request waiting for the next login doesn't log in again.
    void quitDuringReconnectFlush_data()
    {
        QTest::addColumn<bool>("waitingRequest");
        QTest::newRow("no request") << false;
        QTest::newRow("request waiting") << true;
    }
    void quitDuringReconnectFlush()
    {
        QFETCH(bool, waitingRequest);
        FakeDevice dev;
        BcHostSession::Options o;
        o.logoutWaitMs = 2000;
        auto s = std::make_shared<BcHostSession>(
            params(dev.server.serverPort(), waitingRequest ? "quit-reconnect-req" : "quit-reconnect"), o);
        std::promise<void> armedP;
        auto armed = armedP.get_future();
        auto w = std::async(std::launch::async, [s, &armedP] {
            BcLease lease(s, -1, 3000);
            if (!lease.open()) {
                armedP.set_value();
                return;
            }
            BcSearchHandle c(lease, 16, -1);
            c.arm("<handle>9</handle>");
            armedP.set_value();
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            c.close();
        });
        QVERIFY(dev.accept());
        QVERIFY(ready(armed));
        s->invalidate(true);
        std::future<BcHostSession::Reply> other;
        if (waitingRequest)
            other = std::async(std::launch::async, [s] { return s->request(99, 99, -1, {}, {}, 5000, true); });
        FakeDevice::Req q;
        QVERIFY(dev.next(&q, 2000));
        QCOMPARE(q.cmd, 16u); // never answered
        QElapsedTimer t;
        t.start();
        s->requestStop(200);
        auto st = std::async(std::launch::async, [s] { s->stop(); });
        while (st.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready && t.elapsed() < 10000) {
            FakeDevice::Req r;
            dev.next(&r, 30);
        }
        const qint64 took = t.elapsed();
        QVERIFY2(took < 800, qPrintable(QString::number(took)));
        QVERIFY(!dev.server.waitForNewConnection(200)); // no new login
        QCOMPARE(s->loginCount(), 1);
        QVERIFY(ready(w));
        if (waitingRequest) {
            QVERIFY(ready(other));
            QVERIFY(!other.get().sent);
        }
    }
};

QTEST_GUILESS_MAIN(TestBcSession)
#include "test_bc_session.moc"
