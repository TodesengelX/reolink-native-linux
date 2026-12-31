#pragma once

// Parts of DeviceDiscovery without sockets, so the tests can reach them. Only
// DeviceDiscovery and tests include this.

#include <QByteArray>
#include <QQueue>
#include <QSet>
#include <QString>
#include <QStringList>

namespace rl::detail {

// The resolved private IPv4 neighbors in a Linux /proc/net/arp table (header
// line first). Incomplete entries (flags 0x0) and container and VM networks
// are skipped.
QStringList parseProcNetArp(const QByteArray &table);

// The addresses a scan still has to check, each handed out once. Likely ones
// go ahead of the rest, also when they were already waiting.
class ProbeQueue
{
public:
    void append(const QString &ip);
    // Returns whether the address is new to this scan.
    bool prioritize(const QString &ip);
    // The next address to check, or an empty string when none is left.
    QString take();

private:
    QQueue<QString> m_first, m_rest;
    QSet<QString> m_known; // everything added
    QSet<QString> m_ahead; // ever put in m_first
    QSet<QString> m_taken;
};

} // namespace rl::detail
