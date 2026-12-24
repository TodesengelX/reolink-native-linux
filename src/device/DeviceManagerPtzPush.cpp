// DeviceManager: pushes heard on the native PTZ session, split out of
// DeviceManager.cpp. So far the pinpoint marker of a dual-lens PTZ camera.
// - the device pushes cmd 723 with where its PTZ lens is aimed, as fractions
//   of the wide lens's frame; hands each point to the channel named in it,
//   which keeps it per subChannel
// Once on entering the mode, then again on every new report. An RLN8-410
// sends the X16's current point right after login (12-11). And the PTZ task
// status (cmd 810): Device. Shown as the live view's status bubble. And the
// privacy-mode report (cmd 623): DeviceManagerPrivacyState.cpp.
#include "DeviceManager.h"
#include "core/Log.h"
#include "device/NativePtzLink.h"
#include "protocol/BaichuanPtz.h"

namespace rl {

namespace {
int markerKey(int channel, int subChannel)
{
    return (channel << 8) | (subChannel & 0xff);
}
} // namespace

void DeviceManager::ptzWatchPinpoint(int row, bool on)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    const qint64 hostId = e.rec.id;
    QHash<int, int> &channels = m_pinWatchers[hostId];
    int &count = channels[e.channel];
    count = qMax(0, count + (on ? 1 : -1));
    if (count == 0)
        channels.remove(e.channel);
    if (channels.isEmpty())
        m_pinWatchers.remove(hostId);
    const auto link = on ? ptzLinkFor(row) : m_ptzLinks.value(hostId);
    if (!link)
        return;
    updatePinpointListening(hostId);
    if (on && count == 1 && !m_pinMarkers.value(hostId).contains(markerKey(e.channel, 0))
        && !m_pinMarkers.value(hostId).contains(markerKey(e.channel, 1)))
        link->reconnect();
}

void DeviceManager::updatePinpointListening(qint64 hostId)
{
    const auto link = m_ptzLinks.value(hostId);
    if (!link)
        return;
    // A running auto calibration reports its progress as cmd-843 pushes.
    bool calibrating = false;
    for (const PtzCalib &c : m_ptzCalib.value(hostId))
        calibrating = calibrating || c.autoRunning;
    link->setListening(m_pinWatchers.contains(hostId) || m_taskWatchers.contains(hostId)
                       || m_sportWatchers.contains(hostId) || m_privacyWatchers.contains(hostId)
                       || m_privacyBackground.contains(hostId) || m_alarmListen.contains(hostId)
                       || calibrating);
}

void DeviceManager::ptzWatchTaskStatus(int row, bool on)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    const qint64 hostId = e.rec.id;
    QHash<int, int> &channels = m_taskWatchers[hostId];
    int &count = channels[e.channel];
    count = qMax(0, count + (on ? 1 : -1));
    const bool first = on && count == 1;
    if (count == 0)
        channels.remove(e.channel);
    if (channels.isEmpty()) {
        m_taskWatchers.remove(hostId);
        // Nobody hears the pushes now, so what we know goes stale.
        clearPtzTasks(hostId);
    }
    const auto link = on ? ptzLinkFor(row) : m_ptzLinks.value(hostId);
    if (!link)
        return;
    updatePinpointListening(hostId);
    // A fresh login is when a device tells its current state.
    if (first && !m_ptzTasks.value(hostId).contains(e.channel))
        link->reconnect();
}

void DeviceManager::setPtzTask(qint64 hostId, int channel, int status)
{
    QHash<int, int> &tasks = m_ptzTasks[hostId];
    if (tasks.contains(channel) && tasks.value(channel) == status)
        return;
    tasks.insert(channel, status);
    for (int row = 0; row < m_entries.size(); ++row) {
        const Entry &e = m_entries.at(row);
        if (e.rec.id == hostId && e.channel == channel)
            emit ptzTaskStatusChanged(row);
    }
}

void DeviceManager::clearPtzTasks(qint64 hostId)
{
    const QHash<int, int> tasks = m_ptzTasks.take(hostId);
    for (int row = 0; row < m_entries.size(); ++row) {
        const Entry &e = m_entries.at(row);
        if (e.rec.id == hostId && tasks.contains(e.channel))
            emit ptzTaskStatusChanged(row);
    }
}

QString DeviceManager::ptzTaskStatusText(int row) const
{
    if (row < 0 || row >= m_entries.size())
        return {};
    const Entry &e = m_entries.at(row);
    switch (m_ptzTasks.value(e.rec.id).value(e.channel, bcptz::TaskUnknown)) {
    case bcptz::TaskSelfChecking:
    case bcptz::TaskPanoramaSelfChecking:
        return tr("Calibrating...");
    case bcptz::TaskPanoramaGenerating:
        return tr("Generating panorama...");
    case bcptz::TaskSmartTracking:
        return tr("Auto Tracking...");
    case bcptz::TaskAutoPatrol:
        return e.caps.ptzOneKeyCruise ? tr("Sweeping...") : tr("Continuous Sweeping....");
    case bcptz::TaskCruisePointPatrol:
        return tr("Patrol in Progress...");
    case bcptz::TaskGuarding:
        return tr("At Home Position");
    case bcptz::TaskAutoCalibration:
        return tr("Calibrating...");
    default:
        return {}; // unknown, none, manual PTZ, focusing, auto focusing, locked
    }
}

QVariantMap DeviceManager::pinpointMarker(int row, int lens) const
{
    if (row < 0 || row >= m_entries.size() || lens < 0)
        return {};
    const Entry &e = m_entries.at(row);
    const auto markers = m_pinMarkers.value(e.rec.id);
    const auto it = markers.constFind(markerKey(e.channel, lens));
    if (it == markers.constEnd())
        return {};
    return { { QStringLiteral("x"), it->x() }, { QStringLiteral("y"), it->y() } };
}

void DeviceManager::onPtzPush(qint64 hostId, quint32 cmdId, const QByteArray &xml)
{
    if (cmdId == bcptz::kCmdPtzTaskStatusReport) {
        onPtzTaskPush(hostId, xml);
        return;
    }
    if (cmdId == bcfeatures::kCmdSportRecordStatus) {
        onSportPush(hostId, xml); // DeviceManagerSport.cpp
        return;
    }
    if (cmdId == bcfeatures::kCmdSleepStatusReport) {
        onSleepStatusPush(hostId, xml); // DeviceManagerPrivacyState.cpp
        return;
    }
    if (cmdId == bcptz::kCmdPtAutoCalibProgress) {
        onAutoCalibPush(hostId, xml); // DeviceManagerPtzCalib.cpp
        return;
    }
    if (cmdId != bcptz::kCmdCoordinateReport)
        return;
    for (const auto &p : bcptz::parseCoordinatePoints(xml)) {
        qCDebug(lcCore) << "pinpoint marker: host" << hostId << "channel" << p.channel
                          << "lens" << p.subChannel << p.x << p.y << "type" << p.type;
        m_pinMarkers[hostId].insert(markerKey(p.channel, p.subChannel),
                                    QPointF(qBound(0.0, p.x, 1.0), qBound(0.0, p.y, 1.0)));
        for (int row = 0; row < m_entries.size(); ++row) {
            const Entry &e = m_entries.at(row);
            if (e.rec.id == hostId && e.channel == p.channel)
                emit pinpointMarkerChanged(row, p.subChannel);
        }
    }
}

// A standalone camera's report status goes to each of its channels; an NVR's
// per-channel items (subChannel -1, its deviceTaskStatus) to theirs. Per-lens
// items aren't used.
void DeviceManager::onPtzTaskPush(qint64 hostId, const QByteArray &xml)
{
    qCDebug(lcCore) << "PTZ task status push: host" << hostId << xml;
    const auto report = bcptz::parsePtzTaskReport(xml);
    bool ipc = false;
    QSet<int> channels;
    for (const Entry &e : std::as_const(m_entries)) {
        if (e.rec.id == hostId) {
            ipc = ipc || e.caps.hostIsIpc;
            channels.insert(e.channel);
        }
    }
    if (ipc) {
        for (int channel : std::as_const(channels))
            setPtzTask(hostId, channel, report.deviceStatus);
        return;
    }
    for (const auto &item : report.items) {
        if (item.subChannel == -1 && channels.contains(item.channel))
            setPtzTask(hostId, item.channel, item.deviceStatus);
    }
}

} // namespace rl
