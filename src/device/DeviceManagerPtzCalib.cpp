// DeviceManager: PTZ calibration.
// While it runs the console is busy.
// - "Pinpoint Calibration": cmd 842 action start / stop (31 s wait), cmd 844
//   for a calibration already running, cmd-843 progress pushes with the
//   percent and, at the end, the result: one this app started says "Pinpoint
//   Calibration completed" or "Pinpoint Calibration failed". Progress within
//   30 s of a stop is late and ignored. The 843 push body names no channel;
//   it goes to the host's camera that is calibrating (on a standalone camera,
//   its only one).
#include "DeviceManager.h"
#include "core/Log.h"
#include "device/NativePtzLink.h"
#include "protocol/BaichuanPtz.h"

#include <QDateTime>
#include <QTimer>

namespace rl {

namespace {
constexpr int kSelfTestWaitMs = 60000;
constexpr int kAutoCalibWaitMs = 31000;
constexpr int kSelfTestPollMs = 2000;
constexpr qint64 kLateProgressMs = 30000;

// The lens the self test addresses: the panel's lens of a dual-lens camera,
// else none.
int selfTestLens(const api::ChannelCaps &caps, int lens)
{
    return lens >= 0 && lens < caps.lensPtz.size() ? lens : -1;
}

bool selfTestSupported(const api::ChannelCaps &caps, int lens)
{
    const int l = selfTestLens(caps, lens);
    return l >= 0 ? caps.lensPtz.at(l).selfTest : caps.ptzSelfTest;
}
} // namespace

int DeviceManager::rowFor(qint64 hostId, int channel) const
{
    for (int row = 0; row < m_entries.size(); ++row) {
        const Entry &e = m_entries.at(row);
        if (e.rec.id == hostId && e.channel == channel)
            return row;
    }
    return -1;
}

void DeviceManager::setPtzCalib(qint64 hostId, int channel, const PtzCalib &c)
{
    const bool wasAuto = m_ptzCalib.value(hostId).value(channel).autoRunning;
    m_ptzCalib[hostId][channel] = c;
    // Auto calibration progress comes as pushes: keep the session listening.
    if (wasAuto != c.autoRunning)
        updatePinpointListening(hostId);
    for (int row = 0; row < m_entries.size(); ++row) {
        const Entry &e = m_entries.at(row);
        if (e.rec.id == hostId && e.channel == channel)
            emit ptzCalibChanged(row);
    }
}

void DeviceManager::emitPtzCalibMessage(qint64 hostId, int channel, const QString &text)
{
    const int row = rowFor(hostId, channel);
    if (row >= 0)
        emit ptzCalibMessage(row, text);
}

QVariantMap DeviceManager::ptzCalibState(int row) const
{
    if (row < 0 || row >= m_entries.size())
        return {};
    const Entry &e = m_entries.at(row);
    const PtzCalib c = m_ptzCalib.value(e.rec.id).value(e.channel);
    return { { QStringLiteral("selfTesting"), c.selfTesting },
             { QStringLiteral("autoRunning"), c.autoRunning },
             { QStringLiteral("autoLocal"), c.autoLocal },
             { QStringLiteral("percent"), c.percent } };
}

void DeviceManager::ptzCalibRefresh(int row, int lens)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    const bool selfTest = selfTestSupported(e.caps, lens);
    const bool autoCalib = e.caps.ptAutoCalibration;
    if ((!selfTest && !autoCalib) || !ptzLinkFor(row))
        return;
    const qint64 hostId = e.rec.id;
    const int ch = e.channel;
    const int testLens = selfTestLens(e.caps, lens);
    const int calibChannel = e.caps.hostIsIpc ? -1 : ch;
    runPtzJob(row, [this, hostId, ch, testLens, calibChannel, selfTest, autoCalib](NativePtzLink *link) {
        if (!link)
            return;
        int testStat = -1;
        if (selfTest) {
            const auto r = link->call(bcptz::kCmdPtSelfTestGet, ch, {}, testLens);
            if (r.ok())
                testStat = bcptz::parseSelfTestState(r.body);
        }
        std::optional<bool> processing;
        if (autoCalib) {
            const auto r = link->call(bcptz::kCmdPtAutoCalibStatus, calibChannel, {}, -1);
            if (r.ok())
                processing = bcptz::parseAutoCalibProcessing(r.body);
        }
        QMetaObject::invokeMethod(this, [this, hostId, ch, testLens, testStat, processing] {
            PtzCalib c = m_ptzCalib.value(hostId).value(ch);
            if (testStat == 1 && !c.selfTesting) {
                c.selfTesting = true;
                setPtzCalib(hostId, ch, c);
                pollSelfTest(hostId, ch, testLens);
            }
            if (processing.has_value()) {
                if (*processing && !c.autoRunning) {
                    // Someone else's unless we started it.
                    c.autoRunning = true;
                    setPtzCalib(hostId, ch, c);
                } else if (!*processing && c.autoRunning) {
                    c.autoRunning = false;
                    c.autoLocal = false;
                    c.percent = 0;
                    c.stoppedAtMs = QDateTime::currentMSecsSinceEpoch();
                    setPtzCalib(hostId, ch, c);
                }
            }
        }, Qt::QueuedConnection);
    });
}

// Cmd 340 every 2 s while testStat is 1.
void DeviceManager::pollSelfTest(qint64 hostId, int channel, int lens)
{
    PtzCalib c = m_ptzCalib.value(hostId).value(channel);
    if (c.selfTestPolling)
        return;
    c.selfTestPolling = true;
    m_ptzCalib[hostId][channel] = c;
    QTimer::singleShot(kSelfTestPollMs, this, [this, hostId, channel, lens] {
        const int row = rowFor(hostId, channel);
        if (row < 0 || !ptzLinkFor(row)) {
            m_ptzCalib[hostId][channel].selfTestPolling = false;
            return;
        }
        runPtzJob(row, [this, hostId, channel, lens](NativePtzLink *link) {
            int testStat = -1;
            if (link) {
                const auto r = link->call(bcptz::kCmdPtSelfTestGet, channel, {}, lens);
                if (r.ok())
                    testStat = bcptz::parseSelfTestState(r.body);
            }
            QMetaObject::invokeMethod(this, [this, hostId, channel, lens, testStat] {
                PtzCalib c = m_ptzCalib.value(hostId).value(channel);
                c.selfTestPolling = false;
                if (!c.selfTesting) {
                    m_ptzCalib[hostId][channel] = c;
                    return;
                }
                if (testStat == 1 || testStat < 0) {
                    // Still running, or no answer this time.
                    m_ptzCalib[hostId][channel] = c;
                    pollSelfTest(hostId, channel, lens);
                    return;
                }
                c.selfTesting = false;
                setPtzCalib(hostId, channel, c);
                emitPtzCalibMessage(hostId, channel, tr("Calibration complete"));
            }, Qt::QueuedConnection);
        });
    });
}

void DeviceManager::ptzSelfTestStart(int row, int lens)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    const qint64 hostId = e.rec.id;
    const int ch = e.channel;
    if (!ptzLinkFor(row)) {
        emit ptzCalibMessage(row, tr("Operation failed."));
        return;
    }
    const int testLens = selfTestLens(e.caps, lens);
    PtzCalib c = m_ptzCalib.value(hostId).value(ch);
    c.selfTesting = true;
    setPtzCalib(hostId, ch, c);
    runPtzJob(row, [this, hostId, ch, testLens](NativePtzLink *link) {
        bool ok = false;
        if (link) {
            const auto r = link->call(bcptz::kCmdPtSelfTestStart, ch, {}, testLens, kSelfTestWaitMs);
            ok = r.ok();
            if (!ok)
                qCWarning(lcProto) << "PTZ self test failed: sent" << r.sent << "status" << r.status;
        }
        QMetaObject::invokeMethod(this, [this, hostId, ch, ok] {
            PtzCalib c = m_ptzCalib.value(hostId).value(ch);
            c.selfTesting = false;
            setPtzCalib(hostId, ch, c);
            emitPtzCalibMessage(hostId, ch, ok ? tr("Calibration complete") : tr("Operation failed."));
        }, Qt::QueuedConnection);
    });
}

void DeviceManager::ptzAutoCalibStart(int row)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    if (!e.caps.ptAutoCalibration || !ptzLinkFor(row)) {
        emit ptzCalibMessage(row, tr("Operation failed. Please try again."));
        return;
    }
    const qint64 hostId = e.rec.id;
    const int ch = e.channel;
    const int calibChannel = e.caps.hostIsIpc ? -1 : ch;
    runPtzJob(row, [this, hostId, ch, calibChannel](NativePtzLink *link) {
        bool ok = false;
        if (link) {
            const auto r = link->call(bcptz::kCmdPtAutoCalibControl, calibChannel,
                                      bcptz::autoCalibControlXml(true), -1, kAutoCalibWaitMs);
            ok = r.ok();
            qCInfo(lcProto) << "PTZ auto calibration start: sent" << r.sent << "status" << r.status;
        }
        QMetaObject::invokeMethod(this, [this, hostId, ch, ok] {
            if (!ok) {
                emitPtzCalibMessage(hostId, ch, tr("Operation failed. Please try again."));
                return;
            }
            // Ours, processing, 0 %.
            PtzCalib c = m_ptzCalib.value(hostId).value(ch);
            c.autoRunning = true;
            c.autoLocal = true;
            c.percent = 0;
            c.stoppedAtMs = -1;
            setPtzCalib(hostId, ch, c);
        }, Qt::QueuedConnection);
    });
}

void DeviceManager::ptzAutoCalibStop(int row)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    if (!ptzLinkFor(row)) {
        emit ptzCalibMessage(row, tr("Operation failed. Please try again."));
        return;
    }
    const qint64 hostId = e.rec.id;
    const int ch = e.channel;
    const int calibChannel = e.caps.hostIsIpc ? -1 : ch;
    runPtzJob(row, [this, hostId, ch, calibChannel](NativePtzLink *link) {
        bool ok = false;
        if (link) {
            const auto r = link->call(bcptz::kCmdPtAutoCalibControl, calibChannel,
                                      bcptz::autoCalibControlXml(false), -1, kAutoCalibWaitMs);
            ok = r.ok();
            qCInfo(lcProto) << "PTZ auto calibration stop: sent" << r.sent << "status" << r.status;
        }
        QMetaObject::invokeMethod(this, [this, hostId, ch, ok] {
            if (!ok) {
                emitPtzCalibMessage(hostId, ch, tr("Operation failed. Please try again."));
                return;
            }
            PtzCalib c = m_ptzCalib.value(hostId).value(ch);
            c.autoRunning = false;
            c.autoLocal = false;
            c.percent = 0;
            c.stoppedAtMs = QDateTime::currentMSecsSinceEpoch();
            setPtzCalib(hostId, ch, c);
        }, Qt::QueuedConnection);
    });
}

void DeviceManager::onAutoCalibPush(qint64 hostId, const QByteArray &xml)
{
    const bcptz::AutoCalibProgress p = bcptz::parseAutoCalibProgress(xml);
    qCDebug(lcCore) << "PTZ auto calibration push: host" << hostId << xml;
    // Which camera: one the push names, else the host's camera that is
    // calibrating, else a standalone camera's only one.
    QList<int> channels;
    bool ipc = false;
    QSet<int> hostChannels;
    for (const Entry &e : std::as_const(m_entries)) {
        if (e.rec.id == hostId && e.caps.ptAutoCalibration) {
            hostChannels.insert(e.channel);
            ipc = ipc || e.caps.hostIsIpc;
        }
    }
    if (p.channel >= 0 && hostChannels.contains(p.channel)) {
        channels.append(p.channel);
    } else {
        const auto states = m_ptzCalib.value(hostId);
        for (auto it = states.cbegin(); it != states.cend(); ++it)
            if (it->autoRunning)
                channels.append(it.key());
        if (channels.isEmpty() && ipc)
            channels = hostChannels.values();
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (int ch : std::as_const(channels)) {
        PtzCalib c = m_ptzCalib.value(hostId).value(ch);
        if (!p.result.isEmpty()) {
            const bool local = c.autoLocal;
            c.autoRunning = false;
            c.autoLocal = false;
            c.percent = 0;
            c.stoppedAtMs = now;
            setPtzCalib(hostId, ch, c);
            // Local finish: success (the panel picks snackbar or toast),
            // failure.
            if (local && p.result == QLatin1String("success")) {
                const int r = rowFor(hostId, ch);
                if (r >= 0)
                    emit ptzAutoCalibSucceeded(r);
            } else if (local) {
                emitPtzCalibMessage(hostId, ch, tr("Pinpoint Calibration failed"));
            }
            continue;
        }
        if (c.stoppedAtMs >= 0 && now - c.stoppedAtMs <= kLateProgressMs)
            continue;
        c.autoRunning = true;
        if (p.percent() >= 0)
            c.percent = qMax(c.percent, p.percent());
        setPtzCalib(hostId, ch, c);
    }
}

void DeviceManager::ptzPosCalibrationCheck(int row)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    // The first lens with it, or the channel itself.
    int lens = -2;
    for (int i = 0; i < e.caps.lensPtz.size(); ++i) {
        if (e.caps.lensPtz.at(i).posCalibration) {
            lens = i;
            break;
        }
    }
    if (lens == -2 && e.caps.lensPtz.isEmpty() && e.caps.ptzPosCalibration)
        lens = -1;
    if (lens == -2 || !ptzLinkFor(row)) {
        emit ptzPosCalibrationChecked(row, lens != -2, -1, -1);
        return;
    }
    const qint64 hostId = e.rec.id;
    const int ch = e.channel;
    runPtzJob(row, [this, hostId, ch, lens](NativePtzLink *link) {
        bcptz::PosCalibration pc;
        if (link) {
            const auto r = link->call(bcptz::kCmdPtPosCalibrationGet, ch, {}, lens);
            if (r.ok())
                pc = bcptz::parsePosCalibration(r.body);
            qCInfo(lcProto) << "PTZ pinpoint calibration: status" << r.status << "calibrated"
                            << pc.calibrated << "needRecalib" << pc.needRecalib;
        }
        QMetaObject::invokeMethod(this, [this, hostId, ch, pc] {
            const int row = rowFor(hostId, ch);
            if (row >= 0)
                emit ptzPosCalibrationChecked(row, true, pc.calibrated, pc.needRecalib);
        }, Qt::QueuedConnection);
    });
}

} // namespace rl
