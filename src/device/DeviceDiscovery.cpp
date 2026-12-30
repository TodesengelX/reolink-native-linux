#include "DeviceDiscovery.h"

#include "core/Log.h"
#include "protocol/ReolinkHttpClient.h"
#include "protocol/BaichuanSession.h"

#include <QNetworkInterface>
#include <QRegularExpression>
#include <QSettings>
#include <QTcpSocket>
#include <QtConcurrent/QtConcurrent>

#include <curl/curl.h>

namespace rl {

namespace {

constexpr int kPortConnectMs = 500; // per-host TCP connect timeout to :9000
constexpr int kReolinkPort = 9000;  // Baichuan — a strong Reolink signature

const QString kExtraSubnetsKey = QStringLiteral("discovery/extraSubnets");

// Private ranges only (10/8, 172.16/12, 192.168/16).
bool isPrivate(quint32 v4)
{
    return (v4 >> 24) == 10 || (v4 >> 20) == 0xAC1 || (v4 >> 16) == 0xC0A8;
}

// Confirm the host really speaks the Reolink HTTP-CGI API: an unauthenticated
// GetAbility returns a JSON array with an rspCode error ("please login first").
size_t discardBody(char *ptr, size_t size, size_t nmemb, void *userdata)
{
    auto *out = static_cast<QByteArray *>(userdata);
    if (out->size() < 4096)
        out->append(ptr, static_cast<qsizetype>(size * nmemb));
    return size * nmemb;
}

// Non-zero aborts the transfer: the app is quitting.
int abortIfStopped(void *stop, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
{
    return *static_cast<const std::atomic_bool *>(stop) ? 1 : 0;
}

bool confirmReolink(const QString &ip, std::atomic_bool &stop)
{
    CURL *curl = curl_easy_init();
    if (!curl)
        return false;
    QByteArray body;
    const QByteArray url = QStringLiteral("https://%1/cgi-bin/api.cgi?cmd=GetAbility").arg(ip).toUtf8();
    const char *payload = R"([{"cmd":"GetAbility","action":0,"param":{"User":{"userName":"x"}}}])";
    curl_slist *headers = curl_slist_append(nullptr, "Content-Type: application/json");
    curl_easy_setopt(curl, CURLOPT_URL, url.constData());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, payload);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, discardBody);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 3L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 4L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, abortIfStopped);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &stop);
    configureDeviceTls(curl);
    const CURLcode rc = curl_easy_perform(curl);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    // The Reolink API answers with a JSON array carrying "rspCode".
    return rc == CURLE_OK && body.contains("rspCode") && body.contains("cmd");
}

// A dedicated pool so 254 network probes run wide (I/O-bound, not
// CPU-bound) without starving the app's other worker tasks.
QThreadPool *probePool()
{
    static QThreadPool *pool = [] {
        auto *p = new QThreadPool;
        p->setMaxThreadCount(64);
        return p;
    }();
    return pool;
}

bool portOpen(const QString &ip, int port)
{
    QTcpSocket sock;
    sock.connectToHost(ip, static_cast<quint16>(port));
    return sock.waitForConnected(kPortConnectMs);
}

// Bridges and host-only networks for containers and VMs (Docker, libvirt,
// VMware, Waydroid…). A camera is never on one, and scanning them doubled the
// time on a machine with Docker installed.
bool isVirtualInterface(const QString &name)
{
    static const char *const prefixes[] = {"docker", "br-", "virbr", "veth", "waydroid", "lxcbr",
                                           "lxdbr", "vboxnet", "vmnet", "podman", "cni", "flannel",
                                           "cali", "kube"};
    for (const char *p : prefixes)
        if (name.startsWith(QLatin1String(p)))
            return true;
    return false;
}

// The machine's IPv4 /24 subnets (private ranges only) and the extra ones, as
// "a.b.c" prefixes, each once.
QStringList subnetPrefixes(const QStringList &extraPrefixes)
{
    QSet<QString> prefixes(extraPrefixes.begin(), extraPrefixes.end());
    for (const QNetworkInterface &iface : QNetworkInterface::allInterfaces()) {
        if (!(iface.flags() & QNetworkInterface::IsUp) ||
            (iface.flags() & QNetworkInterface::IsLoopBack) || isVirtualInterface(iface.name()))
            continue;
        for (const QNetworkAddressEntry &entry : iface.addressEntries()) {
            const QHostAddress addr = entry.ip();
            if (addr.protocol() != QAbstractSocket::IPv4Protocol || addr.isLoopback())
                continue;
            if (!isPrivate(addr.toIPv4Address()))
                continue;
            const QString prefix = addr.toString().section(u'.', 0, 2); // a.b.c
            prefixes.insert(prefix);
        }
    }
    QStringList sorted(prefixes.begin(), prefixes.end());
    sorted.sort();
    return sorted;
}

} // namespace

DeviceDiscovery::DeviceDiscovery(QObject *parent) : QObject(parent)
{
    static std::once_flag flag;
    std::call_once(flag, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
}

DeviceDiscovery::~DeviceDiscovery()
{
    // Quitting in the middle of a scan: a probe that opened a socket while Qt
    // was being torn down crashed the exit. Bounded, to stay well inside the
    // quit watchdog.
    *m_stop = true;
    if (m_scanning) {
        probePool()->clear();
        probePool()->waitForDone(1000);
    }
}

QStringList DeviceDiscovery::parseSubnets(const QString &text, QStringList *invalid)
{
    static const QRegularExpression separators(QStringLiteral("[\\s,;]+"));
    static const QRegularExpression subnet(
        QStringLiteral("^([0-9]{1,3})\\.([0-9]{1,3})\\.([0-9]{1,3})(?:\\.0(?:/24)?)?$"));
    QStringList prefixes;
    for (const QString &item : text.split(separators, Qt::SkipEmptyParts)) {
        const QRegularExpressionMatch m = subnet.match(item);
        const uint a = m.captured(1).toUInt(), b = m.captured(2).toUInt(), c = m.captured(3).toUInt();
        if (!m.hasMatch() || a > 255 || b > 255 || c > 255
            || !isPrivate((a << 24) | (b << 16) | (c << 8))) {
            if (invalid)
                invalid->append(item);
            continue;
        }
        const QString prefix = QStringLiteral("%1.%2.%3").arg(a).arg(b).arg(c);
        if (!prefixes.contains(prefix))
            prefixes.append(prefix);
    }
    return prefixes;
}

bool DeviceDiscovery::subnetsValid(const QString &text) const
{
    QStringList invalid;
    parseSubnets(text, &invalid);
    return invalid.isEmpty();
}

QString DeviceDiscovery::extraSubnets() const
{
    return QSettings().value(kExtraSubnetsKey).toString();
}

void DeviceDiscovery::setExtraSubnets(const QString &text)
{
    if (!subnetsValid(text))
        return;
    const QString subnets = parseSubnets(text).join(QStringLiteral(", "));
    if (subnets == extraSubnets())
        return;
    QSettings().setValue(kExtraSubnetsKey, subnets);
    emit extraSubnetsChanged();
}

void DeviceDiscovery::setScanning(bool s)
{
    if (m_scanning == s)
        return;
    m_scanning = s;
    emit scanningChanged();
    if (!s)
        emit scanFinished();
}

void DeviceDiscovery::reportFound(const QString &ip, const QString &info)
{
    if (!m_found.contains(ip)) {
        m_found.append(ip);
        emit deviceFound(ip, info);
    }
}

int DeviceDiscovery::scan(const QStringList &once)
{
    if (m_scanning)
        return 0;
    m_found.clear();
    setScanning(true);

    QStringList hosts;
    const QStringList prefixes = subnetPrefixes(parseSubnets(extraSubnets()) + once);
    for (const QString &prefix : prefixes) {
        qCInfo(lcCore).noquote() << "discovery: scanning subnet" << prefix + QStringLiteral(".0/24");
        for (int host = 1; host <= 254; ++host)
            hosts.append(prefix + u'.' + QString::number(host));
    }
    m_pending = hosts.size();
    if (m_pending == 0) {
        setScanning(false);
        return 0;
    }
    qCInfo(lcCore) << "discovery: scanning" << m_pending << "hosts for Reolink devices";

    for (const QString &ip : hosts) {
        auto *watcher = new QFutureWatcher<QString>(this);
        connect(watcher, &QFutureWatcher<QString>::finished, this, [this, watcher] {
            const QString ip = watcher->result();
            watcher->deleteLater();
            if (!ip.isEmpty()) {
                const QStringList result = ip.split(u'\n');
                reportFound(result.value(0), result.value(1));
            }
            if (--m_pending <= 0)
                setScanning(false);
        });
        watcher->setFuture(QtConcurrent::run(probePool(), [ip, stop = m_stop]() -> QString {
            // Every Reolink device listens on 9000 (Baichuan), the HTTP ones
            // included. Checking it first (0.5 s) spares an address with
            // nothing on it the 3-4 s HTTPS timeout below; skipping this made
            // a /24 scan take ~40 s.
            if (*stop || !portOpen(ip, kReolinkPort) || *stop)
                return {};
            if (confirmReolink(ip, *stop))
                return ip + QStringLiteral("\nhttps");
            if (!*stop && BaichuanSession::probe(ip, kReolinkPort))
                return ip + QStringLiteral("\nbaichuan");
            return {};
        }));
    }
    return int(prefixes.size());
}

} // namespace rl
