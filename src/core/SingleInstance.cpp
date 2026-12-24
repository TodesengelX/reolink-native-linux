#include "SingleInstance.h"

#include "Log.h"

#include <QDir>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLockFile>
#include <QStandardPaths>

#include <cerrno>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace rl {
namespace {
// Long enough to cover a loaded machine, short enough that a stale socket
// doesn't visibly delay startup.
constexpr int kConnectTimeoutMs = 500;
// Longer than a quitting copy can take: its own watchdog ends it after 3 s.
constexpr int kAnswerTimeoutMs = 5000;

// True if the running copy went away without reading what was sent to it.
// One that is quitting still accepts connections (the kernel does that) but
// never reads them, and its exit resets this one. One that is alive reads the
// message and then closes its end normally.
bool closedUnread(int fd)
{
    if (fd < 0)
        return false;
    ::shutdown(fd, SHUT_WR);
    pollfd p{fd, POLLIN, 0};
    int n;
    do {
        n = ::poll(&p, 1, kAnswerTimeoutMs);
    } while (n < 0 && errno == EINTR);
    if (n <= 0)
        return false; // alive but busy; it gets the message later
    char c;
    return ::recv(fd, &c, 1, 0) < 0 && errno == ECONNRESET;
}
} // namespace

SingleInstance::SingleInstance(QObject *parent) : QObject(parent) {}

QString SingleInstance::socketPath() const
{
    // Per-user, and in the runtime dir so the kernel cleans it up at logout.
    QString dir = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (dir.isEmpty())
        dir = QDir::tempPath();
    return dir + QStringLiteral("/reolink-client-%1.sock").arg(::getuid());
}

bool SingleInstance::acquire(bool startHidden)
{
    const QString path = socketPath();

    // Serialise the connect-then-listen sequence: without this, a double-click
    // on the launcher can have both processes fail to connect and then both
    // claim the socket, which is the very pile-up we're preventing. The lock is
    // released when this function returns — by then the primary is listening,
    // so whoever was waiting finds a live socket and hands off.
    QLockFile lock(path + QStringLiteral(".lock"));
    lock.setStaleLockTime(0);
    lock.tryLock(3000); // on timeout, fall through and try the socket anyway

    QLocalSocket sock;
    sock.connectToServer(path);
    if (sock.waitForConnected(kConnectTimeoutMs)) {
        // An instance is already running. Autostart launches only want the
        // monitoring, which is already happening, so they ask for nothing.
        QByteArray msg("HIDDEN");
        if (!startHidden)
            msg = QByteArray("ACTIVATE ") + qgetenv("XDG_ACTIVATION_TOKEN");
        sock.write(msg + '\n');
        sock.waitForBytesWritten(kConnectTimeoutMs);
        lock.unlock(); // the wait below must not hold up other launches
        // An update starts the new version while the old one is still closing.
        // Handing over to that one would leave no app running at all.
        if (closedUnread(static_cast<int>(sock.socketDescriptor()))) {
            qCInfo(lcCore) << "the running copy was closing; starting instead";
            sock.abort();
            return acquire(startHidden);
        }
        sock.disconnectFromServer();
        return false;
    }

    // Nothing answered, so any socket file here is a leftover from a crashed
    // run — removeServer would be unsafe before this point, safe after it.
    QLocalServer::removeServer(path);
    m_server = new QLocalServer(this);
    if (!m_server->listen(path)) {
        // Better to run un-guarded than to refuse to start.
        qCWarning(lcCore) << "single-instance socket unavailable:" << m_server->errorString();
        return true;
    }

    connect(m_server, &QLocalServer::newConnection, this, [this] {
        while (QLocalSocket *client = m_server->nextPendingConnection()) {
            connect(client, &QLocalSocket::readyRead, this, [this, client] { readCommands(client); });
            connect(client, &QLocalSocket::disconnected, client, &QObject::deleteLater);
        }
    });
    return true;
}

void SingleInstance::readCommands(QLocalSocket *client)
{
    while (client->canReadLine()) {
        const QByteArray line = client->readLine().trimmed();
        if (!line.startsWith("ACTIVATE"))
            continue; // HIDDEN: monitoring is already up, nothing to do
        const QByteArray token = line.mid(qstrlen("ACTIVATE")).trimmed();
        if (!token.isEmpty())
            qputenv("XDG_ACTIVATION_TOKEN", token);
        // Worth logging: if a raise ever fails to happen, this distinguishes
        // "the handoff never arrived" from "the compositor refused the raise".
        qCInfo(lcCore) << "activation requested by a second launch; token"
                       << (token.isEmpty() ? "absent" : "present");
        emit activationRequested();
    }
}

} // namespace rl
