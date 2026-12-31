#include "DeviceDiscovery.h"

#include "core/Log.h"
#include "protocol/ReolinkHttpClient.h"
#include "protocol/BaichuanSession.h"

#include <QDeadlineTimer>
#include <QFile>
#include <QNetworkDatagram>
#include <QNetworkInterface>
#include <QPromise>
#include <QRegularExpression>
#include <QSettings>
#include <QTcpSocket>
#include <QUdpSocket>
#include <QUuid>
#include <QtConcurrent/QtConcurrent>

#include <algorithm>

#include <curl/curl.h>

namespace rl {

namespace {

constexpr int kMaxProbes = 64;      // addresses checked at the same time
constexpr int kOnvifWaitMs = 2500;  // how long devices get to answer the multicast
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
        p->setMaxThreadCount(kMaxProbes + 1); // and the wait for ONVIF answers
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

// The interfaces a camera could be on: up, not loopback, not a container or
// VM bridge, with a private IPv4 address.
QList<QNetworkInterface> lanInterfaces()
{
    QList<QNetworkInterface> out;
    for (const QNetworkInterface &iface : QNetworkInterface::allInterfaces()) {
        if (!(iface.flags() & QNetworkInterface::IsUp) ||
            (iface.flags() & QNetworkInterface::IsLoopBack) || isVirtualInterface(iface.name()))
            continue;
        for (const QNetworkAddressEntry &entry : iface.addressEntries()) {
            const QHostAddress addr = entry.ip();
            if (addr.protocol() == QAbstractSocket::IPv4Protocol && !addr.isLoopback()
                && isPrivate(addr.toIPv4Address())) {
                out.append(iface);
                break;
            }
        }
    }
    return out;
}

// ONVIF WS-Discovery: a multicast Probe for network video transmitters on
// every LAN interface. Adds each address that answers within kOnvifWaitMs to
// `found` as it comes in. Reolink NVRs and cameras answer when ONVIF is on (the
// default on most firmware), wherever they sit in the subnet. Answers are only
// candidates: the caller confirms each one is a Reolink device. Ends early when
// `stop` is set: the app is quitting.
void askOnvif(QPromise<QString> &found, const std::atomic_bool &stop)
{
    QUdpSocket sock;
    if (!sock.bind(QHostAddress::AnyIPv4, 0))
        return;
    sock.setSocketOption(QAbstractSocket::MulticastTtlOption, 2);
    const QByteArray probe =
        QStringLiteral(
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
            "<e:Envelope xmlns:e=\"http://www.w3.org/2003/05/soap-envelope\""
            " xmlns:w=\"http://schemas.xmlsoap.org/ws/2004/08/addressing\""
            " xmlns:d=\"http://schemas.xmlsoap.org/ws/2005/04/discovery\""
            " xmlns:dn=\"http://www.onvif.org/ver10/network/wsdl\">"
            "<e:Header><w:MessageID>uuid:%1</w:MessageID>"
            "<w:To e:mustUnderstand=\"true\">urn:schemas-xmlsoap-org:ws:2005:04:discovery</w:To>"
            "<w:Action e:mustUnderstand=\"true\">"
            "http://schemas.xmlsoap.org/ws/2005/04/discovery/Probe</w:Action></e:Header>"
            "<e:Body><d:Probe><d:Types>dn:NetworkVideoTransmitter</d:Types></d:Probe></e:Body>"
            "</e:Envelope>")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces))
            .toUtf8();
    const QHostAddress group(QStringLiteral("239.255.255.250"));
    for (const QNetworkInterface &iface : lanInterfaces()) {
        sock.setMulticastInterface(iface);
        sock.writeDatagram(probe, group, 3702);
    }

    QStringList seen;
    const QDeadlineTimer deadline(kOnvifWaitMs);
    while (!stop && !deadline.hasExpired()) {
        if (!sock.hasPendingDatagrams()
            && !sock.waitForReadyRead(static_cast<int>(std::clamp<qint64>(deadline.remainingTime(), 1, 100))))
            continue;
        while (sock.hasPendingDatagrams()) {
            const QNetworkDatagram d = sock.receiveDatagram(16384);
            const QHostAddress from(d.senderAddress().toIPv4Address());
            const QString ip = from.toString();
            if (isPrivate(from.toIPv4Address()) && !seen.contains(ip)) {
                seen.append(ip);
                found.addResult(ip);
            }
        }
    }
}

// IPv4 neighbors the system has resolved lately (its ARP cache): devices
// this computer has exchanged traffic with, anywhere on the subnet.
QStringList arpNeighbors()
{
    QFile f(QStringLiteral("/proc/net/arp"));
    return f.open(QIODevice::ReadOnly | QIODevice::Text) ? detail::parseProcNetArp(f.readAll())
                                                         : QStringList();
}

} // namespace

QStringList detail::parseProcNetArp(const QByteArray &table)
{
    // IP address  HW type  Flags  HW address  Mask  Device
    QStringList out;
    const QList<QByteArray> lines = table.split('\n');
    for (qsizetype i = 1; i < lines.size(); ++i) { // [0] is the header
        const QStringList cols = QString::fromLatin1(lines[i]).simplified().split(u' ');
        if (cols.size() < 6 || cols[2] == QLatin1String("0x0") // 0x0: incomplete
            || isVirtualInterface(cols[5]))
            continue;
        const QHostAddress addr(cols[0]);
        if (addr.protocol() == QAbstractSocket::IPv4Protocol && isPrivate(addr.toIPv4Address()))
            out.append(addr.toString());
    }
    return out;
}

void detail::ProbeQueue::append(const QString &ip)
{
    if (m_known.contains(ip))
        return;
    m_known.insert(ip);
    m_rest.enqueue(ip);
}

bool detail::ProbeQueue::prioritize(const QString &ip)
{
    const bool isNew = !m_known.contains(ip);
    if (!m_taken.contains(ip) && !m_ahead.contains(ip)) {
        m_known.insert(ip);
        m_ahead.insert(ip);
        m_first.enqueue(ip);
    }
    return isNew;
}

QString detail::ProbeQueue::take()
{
    while (!m_first.isEmpty() || !m_rest.isEmpty()) {
        const QString ip = m_first.isEmpty() ? m_rest.dequeue() : m_first.dequeue();
        if (m_taken.contains(ip)) // went ahead earlier
            continue;
        m_taken.insert(ip);
        return ip;
    }
    return {};
}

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

    m_queue = {};
    const QStringList prefixes = subnetPrefixes(parseSubnets(extraSubnets()) + once);
    for (const QString &prefix : prefixes) {
        qCInfo(lcCore).noquote() << "discovery: scanning subnet" << prefix + QStringLiteral(".0/24");
        for (int host = 1; host <= 254; ++host)
            m_queue.append(prefix + u'.' + QString::number(host));
    }
    qCInfo(lcCore) << "discovery: scanning" << prefixes.size() * 254 << "hosts for Reolink devices";

    // Devices this machine talked to lately go first, then whoever answers the
    // multicast, as soon as it does; the rest of the /24s fills the time.
    const QStringList neighbors = arpNeighbors();
    int outside = 0;
    for (const QString &ip : neighbors)
        outside += m_queue.prioritize(ip);
    if (!neighbors.isEmpty())
        qCInfo(lcCore) << "discovery: checking" << neighbors.size() << "hosts from the ARP cache first,"
                       << outside << "of them outside these subnets";

    m_asking = true;
    auto *watcher = new QFutureWatcher<QString>(this);
    connect(watcher, &QFutureWatcher<QString>::resultReadyAt, this, [this, watcher](int i) {
        const QString ip = watcher->resultAt(i);
        qCInfo(lcCore).noquote() << "discovery:" << ip << "answered the ONVIF multicast";
        m_queue.prioritize(ip);
        probeNext();
    });
    connect(watcher, &QFutureWatcher<QString>::finished, this, [this, watcher] {
        watcher->deleteLater();
        m_asking = false;
        probeNext();
    });
    watcher->setFuture(QtConcurrent::run(
        probePool(), [stop = m_stop](QPromise<QString> &found) { askOnvif(found, *stop); }));

    probeNext();
    return int(prefixes.size());
}

// Keeps kMaxProbes probes running while addresses are left, and ends the scan
// after the last one.
void DeviceDiscovery::probeNext()
{
    while (m_probing < kMaxProbes) {
        const QString ip = m_queue.take();
        if (ip.isEmpty())
            break;
        probe(ip);
    }
    if (m_probing == 0 && !m_asking)
        setScanning(false);
}

void DeviceDiscovery::probe(const QString &ip)
{
    ++m_probing;
    auto *watcher = new QFutureWatcher<QString>(this);
    connect(watcher, &QFutureWatcher<QString>::finished, this, [this, watcher] {
        const QString ip = watcher->result();
        watcher->deleteLater();
        if (!ip.isEmpty()) {
            const QStringList result = ip.split(u'\n');
            reportFound(result.value(0), result.value(1));
        }
        --m_probing;
        probeNext();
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

} // namespace rl
