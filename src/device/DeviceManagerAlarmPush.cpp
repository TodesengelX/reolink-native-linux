// DeviceManager: the device's own alarm and camera-state reports over
// Baichuan (TCP 9000), heard on the host's native session (NativePtzLink).
// Every login of that session asks for alarm reports (wire 192,
// BaichuanAlarmReport.h).
// - Wire 33 rows set each camera's motion / AI state; they go through the
//   same table as the HTTP poll (applyDetectionState), so a detection seen by
//   both raises one event, notification and Events row.
// - Wire 145 rows say which NVR cameras are connected.
// A dropped session or a failed connect counts as a failed poll would (three
// in a row = unreachable), and the host comes back through the usual
// revalidation. The session listens while the host is online, signed in and
// not itself a battery device: a held session keeps a battery camera awake
// (DeviceManagerPrivacyState.cpp, updatePrivacyBackground).
#include "DeviceManager.h"
#include "core/Log.h"
#include "device/NativePtzLink.h"

namespace rl {

bool DeviceManager::hostIsBatteryDevice(qint64 hostId) const
{
    // The host's own login type (DeviceInfo <type>): a DVR, an NVR, a base
    // station, a smart plug or a Home Hub is mains powered whatever its
    // cameras are.
    const int type = m_privacyHosts.value(hostId).deviceType;
    if (type == 1 || type == 3 || type == 5 || type == 8 || type == 9 || type == 13)
        return false;
    bool battery = false;
    for (const Entry &e : m_entries)
        if (e.rec.id == hostId) {
            if (e.rec.kind == QLatin1String("nvr"))
                return false;
            // A standalone camera: its rows carry the device's <battery>.
            battery = battery || e.caps.battery;
        }
    return battery;
}

void DeviceManager::updateAlarmListening(qint64 hostId)
{
    bool want = false;
    for (const Entry &e : std::as_const(m_entries))
        if (e.rec.id == hostId && e.online && e.primed && e.rec.kind != QLatin1String("stream"))
            want = true;
    // A refused login isn't tried again here.
    want = want && !hostIsBatteryDevice(hostId) && !streamAuthStateOfHost(hostId);
    if (want) {
        m_alarmListen.insert(hostId);
        ptzLinkFor(rowForHostId(hostId)); // the existing session if there is one
    } else {
        m_alarmListen.remove(hostId);
    }
    updatePinpointListening(hostId);
}

void DeviceManager::onAlarmSessionPush(qint64 hostId, quint64 gen, quint32 cmdId, const QByteArray &xml)
{
    const auto it = m_alarmPush.constFind(hostId);
    if (it == m_alarmPush.cend() || it->gen != gen)
        return; // from a session that has since been replaced
    if (cmdId == bcalarm::kCmdAlarmReport)
        onAlarmReport(hostId, xml);
    else if (cmdId == bcalarm::kCmdCameraState)
        onCameraStateReport(hostId, xml);
}

void DeviceManager::onAlarmReport(qint64 hostId, const QByteArray &xml)
{
    bool ok = false;
    const bcalarm::AlarmReport report = bcalarm::parseAlarmReport(xml, &ok);
    if (!ok) {
        qCDebug(lcCore) << "alarm report: host" << hostId << "not a valid alarm report, ignored";
        return;
    }
    // A report read on this session: the reports really come (with the
    // start-alarm-report's 200, the session is healthy from now).
    AlarmPushHost &host = m_alarmPush[hostId];
    const bool wasHealthy = alarmPushHealthy(hostId);
    host.reportSeen = true;
    alarmHealthMaybeChanged(hostId, wasHealthy);
    const QVector<bcalarm::ChannelAlarm> rows = bcalarm::rowsToApply(report, privacyChannelCount(hostId));
    if (rows.size() < report.rows.size())
        qCDebug(lcCore) << "alarm report: host" << hostId << "applied" << rows.size() << "of"
                        << report.rows.size() << "rows";
    const QList<int> listed = host.alarms.apply(rows);
    for (const bcalarm::ChannelAlarm &r : rows)
        qCDebug(lcCore).noquote() << QStringLiteral("alarm report: host %1 ch %2 lens %3 bits 0x%4")
                                         .arg(hostId).arg(r.channel).arg(r.subChannel)
                                         .arg(r.bits, 0, 16);
    for (const int channel : listed)
        for (const Entry &e : std::as_const(m_entries))
            if (e.rec.id == hostId && e.channel == channel) {
                // Over the channel's <subItem> lenses, else the entry without
                // a lens.
                applyDetectionState(hostId, channel,
                                    bcalarm::detectionFromBits(host.alarms.channelBits(channel, e.caps.subItems)),
                                    e.chanName, DetectionSource::Push);
                break;
            }
}

void DeviceManager::onCameraStateReport(qint64 hostId, const QByteArray &xml)
{
    // Not from a camera, and only a camera list (chnType 0). A report it
    // drops (a row field it can't read) changes nothing, and only channels 0,
    // 1... Rows count up to the first missing one (bcalarm::sdkChannelRows).
    const int type = m_privacyHosts.value(hostId).deviceType;
    if (bcalarm::sdkIsIpc(type, privacyChannelCount(hostId)))
        return;
    const QHash<int, bool> chanOnline = bcalarm::cameraStateOnline(xml);
    if (chanOnline.isEmpty())
        return;
    m_alarmPush[hostId].cameraState = true;
    // The list carries the cameras' UIDs too, which the login may not have had.
    for (const auto &slot : BaichuanControl::parseChannelInfoList(xml)) {
        if (slot.uid.isEmpty())
            continue;
        for (Entry &e : m_entries)
            if (e.rec.id == hostId && e.channel == slot.channel)
                e.uid = slot.uid;
    }
    // An unreachable host comes back through revalidation, not a report.
    if (m_hostFails.value(hostId) >= 3)
        return;
    applyChannelOnline(hostId, chanOnline);
}

void DeviceManager::clearAlarmPush(qint64 hostId)
{
    const auto it = m_alarmPush.find(hostId);
    if (it == m_alarmPush.end())
        return;
    const bool wasHealthy = alarmPushHealthy(hostId);
    const QList<int> active = it->alarms.activeChannels();
    it->alarms.clear();
    it->open = false;
    it->subscribe = 0;
    it->cameraState = false;
    it->reportSeen = false;
    for (const int channel : active)
        for (const Entry &e : std::as_const(m_entries))
            if (e.rec.id == hostId && e.channel == channel) {
                applyDetectionState(hostId, channel, {}, e.chanName, DetectionSource::Push);
                break;
            }
    alarmHealthMaybeChanged(hostId, wasHealthy);
}

bool DeviceManager::alarmPushHealthy(qint64 hostId) const
{
    const auto it = m_alarmPush.constFind(hostId);
    return it != m_alarmPush.cend() && pushSessionHealthy(it->open, it->subscribe, it->reportSeen);
}

void DeviceManager::alarmHealthMaybeChanged(qint64 hostId, bool wasHealthy)
{
    if (wasHealthy == alarmPushHealthy(hostId))
        return;
    // The other source takes over: what the old one last read is no guide
    // to what the new one reports (a new person after a poll's person), and
    // a poll still in flight must not write its reading back.
    m_detections.resetHost(hostId);
    for (DetectionTable &t : m_detectionsBySource)
        t.resetHost(hostId);
    // The HTTP poll stands in for the reports while they are off: when the
    // session ends or the device refuses them, poll this host at once.
    if (wasHealthy)
        pollHosts(hostId);
}

void DeviceManager::onAlarmSessionEvent(qint64 hostId, quint64 gen, NativePtzLink::SessionEvent ev,
                                        int subscribe)
{
    const auto it = m_alarmPush.find(hostId);
    if (it == m_alarmPush.end() || it->gen != gen)
        return;
    const int row = rowForHostId(hostId);
    if (row < 0)
        return;
    const bool baichuanOnly = m_entries.at(row).rec.transport == QLatin1String("baichuan");
    bool failed = false;
    using Ev = NativePtzLink::SessionEvent;
    switch (ev) {
    case Ev::Opened:
        clearAlarmPush(hostId);
        it->open = true;
        it->subscribe = subscribe;
        // A Baichuan-only host answered: its failure count starts over
        // (an unreachable one waits for its revalidation).
        if (baichuanOnly && m_hostFails.value(hostId) < 3)
            m_hostFails.remove(hostId);
        break;
    case Ev::Subscribed:
        if (it->open) {
            const bool wasHealthy = alarmPushHealthy(hostId);
            it->subscribe = subscribe;
            alarmHealthMaybeChanged(hostId, wasHealthy);
        }
        break;
    case Ev::Closed:
        clearAlarmPush(hostId);
        break;
    case Ev::Lost:
    case Ev::Unreachable:
        clearAlarmPush(hostId);
        failed = true;
        break;
    }
    if (!failed || !baichuanOnly)
        return; // the HTTP poll tells whether an HTTP host is there
    const bool wasOnline = m_hostFails.value(hostId) < 3;
    applyConnectivity(hostId, false, {});
    if (wasOnline && m_hostFails.value(hostId) >= 3) {
        // Unreachable now: stop listening and revalidate later, as after a
        // failed validation.
        qCInfo(lcCore) << "host" << hostId << "native session lost; revalidating later";
        const int delay = m_retryDelaySecs.value(hostId, 15);
        m_nextRetryAt[hostId] = QDateTime::currentDateTimeUtc().addSecs(delay);
        m_retryDelaySecs[hostId] = qMin(delay * 2, 300);
        updateAlarmListening(hostId);
    }
}

} // namespace rl
