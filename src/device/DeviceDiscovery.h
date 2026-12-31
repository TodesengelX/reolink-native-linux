#pragma once

#include "DeviceDiscoveryDetail.h"

#include <QObject>
#include <QStringList>

#include <atomic>
#include <memory>

namespace rl {

// Finds Reolink cameras/NVRs on the local network. WiFi APs usually drop
// multicast, so the reliable path is a subnet scan: a quick check for the
// Baichuan port (9000), then an unauthenticated api.cgi probe, or a Baichuan
// handshake for cameras without HTTP. Container and VM networks are skipped.
// Cameras on another routed subnet (a separate camera network, say) are found
// by naming that subnet in extraSubnets.
// Alongside the /24s, every scan asks for devices by ONVIF multicast and reads
// the system's ARP cache. Those addresses are checked first, so devices show up
// early, and the ones outside the /24s are found too (on a /16, say).
// Results stream in via deviceFound as they're confirmed.
class DeviceDiscovery : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool scanning READ scanning NOTIFY scanningChanged)
    // Saved /24 subnets to scan besides the local ones, e.g. "192.168.20, 10.0.5".
    // Writing anything subnetsValid() rejects leaves the setting as it was.
    Q_PROPERTY(QString extraSubnets READ extraSubnets WRITE setExtraSubnets NOTIFY extraSubnetsChanged)

public:
    explicit DeviceDiscovery(QObject *parent = nullptr);
    ~DeviceDiscovery() override;

    bool scanning() const { return m_scanning; }

    QString extraSubnets() const;
    void setExtraSubnets(const QString &text);
    Q_INVOKABLE bool subnetsValid(const QString &text) const;

    // "a.b.c" prefixes from a list separated by commas or spaces; a.b.c.0 and
    // a.b.c.0/24 are accepted too. Private ranges only. Items that aren't a
    // subnet are left out and appended to `invalid`.
    static QStringList parseSubnets(const QString &text, QStringList *invalid = nullptr);

    // Scan every local IPv4 /24 the machine is on, the saved extra subnets and
    // `once` ("a.b.c" prefixes, for this scan only). Idempotent while running.
    // Returns how many subnets it scans.
    Q_INVOKABLE int scan(const QStringList &once = {});

signals:
    void scanningChanged();
    void extraSubnetsChanged();
    // A confirmed Reolink device at ip (info: a short hint, e.g. "https" / "onvif").
    void deviceFound(const QString &ip, const QString &info);
    void scanFinished();

private:
    void setScanning(bool s);
    void reportFound(const QString &ip, const QString &info);
    void probeNext();
    void probe(const QString &ip);

    bool m_scanning = false;
    int m_probing = 0;          // probes running (GUI thread only)
    bool m_asking = false;      // waiting for ONVIF answers
    detail::ProbeQueue m_queue; // addresses still to check
    QStringList m_found;        // dedupe
    // Set on destruction; the probes, which may outlive this object, stop on it.
    const std::shared_ptr<std::atomic_bool> m_stop = std::make_shared<std::atomic_bool>(false);
};

} // namespace rl
