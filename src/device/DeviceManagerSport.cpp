// DeviceManager: Sports Mode status. The device pushes cmd 860 when recording
// starts, counts down or stops; So the status here is per host, given to
// every camera row of it, and heard on the native PTZ session while a view
// watches a camera with the cmd-199 bit (ChannelCaps::sportRecord).
#include "DeviceManager.h"
#include "core/Log.h"
#include "device/NativePtzLink.h"

namespace rl {

void DeviceManager::sportWatchStatus(int row, bool on)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    const qint64 hostId = e.rec.id;
    QHash<int, int> &channels = m_sportWatchers[hostId];
    int &count = channels[e.channel];
    count = qMax(0, count + (on ? 1 : -1));
    const bool first = on && count == 1 && channels.size() == 1;
    if (count == 0)
        channels.remove(e.channel);
    if (channels.isEmpty()) {
        m_sportWatchers.remove(hostId);
        // Nobody hears the pushes now, so what we know goes stale.
        if (m_sportStatus.remove(hostId)) {
            for (int r = 0; r < m_entries.size(); ++r)
                if (m_entries.at(r).rec.id == hostId)
                    emit sportStatusChanged(r);
        }
    }
    const auto link = on ? ptzLinkFor(row) : m_ptzLinks.value(hostId);
    if (!link)
        return;
    updatePinpointListening(hostId);
    // A fresh login is when a device tells its current state.
    if (first && !m_sportStatus.contains(hostId))
        link->reconnect();
}

QVariantMap DeviceManager::sportStatus(int row) const
{
    if (row < 0 || row >= m_entries.size())
        return {};
    const auto it = m_sportStatus.constFind(m_entries.at(row).rec.id);
    if (it == m_sportStatus.constEnd())
        return {{QStringLiteral("valid"), false}};
    return {{QStringLiteral("valid"), it->valid},
            {QStringLiteral("status"), it->status},
            {QStringLiteral("remainTime"), it->remainTime},
            {QStringLiteral("startTime"), it->startTime}};
}

void DeviceManager::onSportPush(qint64 hostId, const QByteArray &xml)
{
    qCDebug(lcCore) << "sports mode status push: host" << hostId << xml;
    const bcfeatures::SportStatus s = bcfeatures::parseSportStatus(xml);
    if (!s.valid)
        return;
    m_sportStatus.insert(hostId, s);
    for (int r = 0; r < m_entries.size(); ++r)
        if (m_entries.at(r).rec.id == hostId)
            emit sportStatusChanged(r);
}

} // namespace rl
