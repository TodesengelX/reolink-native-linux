// DeviceManager: the motion track picture. The picture itself is built by
// MotionTrack from the recording's frames and the AI boxes they carry.
#include "DeviceManager.h"
#include "core/Log.h"
#include "core/Paths.h"
#include "media/MotionTrack.h"

#include <QDateTime>
#include <QFile>
#include <QRegularExpression>
#include <QtConcurrent>

namespace rl {

namespace {

// The array as served on 2026-12-19; the client does not fetch it at run
// time.
const char *const kMotionTrajectoryDevices[] = {
    "Argus 4",
    "Argus 4 Pro",
    "Reolink Duo 2",
    "Reolink Duo 2 WiFi",
    "Reolink Duo 2 LTE",
    "Reolink Duo 2 PoE",
    "Reolink Duo 2V PoE",
    "Reolink Duo 3 PoE",
    "Reolink Duo 3V PoE",
    "Reolink Duo 3 WiFi",
    "Elite Floodlight WiFi",
    "Reolink Elite WiFi",
    "Reolink Elite XPro PoE",
    "Elite Pro Floodlight PoE",
};

} // namespace

bool DeviceManager::motionTrackSupported(int row) const
{
    if (row < 0 || row >= m_entries.size())
        return false;
    const Entry &e = m_entries.at(row);
    // An NVR's or Home Hub's camera answers with its own model only ("" when
    // unknown); a standalone camera with the device's.
    const bool standalone = e.caps.hostIsIpc || e.rec.kind == QLatin1String("camera");
    const QString model = standalone ? e.rec.model : e.chanModel;
    if (model.isEmpty())
        return false;
    for (const char *m : kMotionTrajectoryDevices) {
        if (model.compare(QLatin1String(m), Qt::CaseInsensitive) == 0)
            return true;
    }
    return false;
}

bool DeviceManager::generateMotionTrack(int row, qint64 startEpoch, qint64 endEpoch, bool timestamps)
{
    if (row < 0 || row >= m_entries.size() || startEpoch <= 0 || endEpoch <= startEpoch) {
        emit motionTrackFailed(row, tr("No file selected."), false);
        return true;
    }
    // A new request replaces a running one.
    if (m_motionTrackCancel)
        m_motionTrackCancel->store(true);
    const Entry &e = m_entries.at(row);
    if (e.rec.kind == QLatin1String("stream") || !e.primed) {
        emit motionTrackFailed(row, tr("device not ready"), false);
        return true;
    }

    // Downloads the file on its stream type (the toolbar only offers it on
    // the Clear stream) on the first stream group.
    MotionTrack::Request req;
    req.params.host = e.rec.addr;
    req.params.port = 9000;
    req.params.username = e.rec.username;
    req.params.password = e.password;
    req.params.channel = e.channel;
    req.params.uid = e.uid;
    req.params.mainStream = true;
    req.params.startEpoch = baichuanPlaybackEpoch(row, startEpoch);
    if (m_recordKeys.contains(e.rec.addr)) {
        req.params.decryptCode = m_recordKeys.value(e.rec.addr).first;
        req.params.decryptFileName = m_recordKeys.value(e.rec.addr).second;
    }
    req.startEpoch = startEpoch;
    req.endEpoch = endEpoch;
    req.timestamps = timestamps;

    // <capture folder>/<device name>_<HHmmss>.jpg.
    const QString safe = QString(e.chanName.isEmpty() ? e.rec.name : e.chanName)
                             .replace(QRegularExpression(QStringLiteral("[^\\w-]")),
                                      QStringLiteral("_"));
    const QString base = Paths::recordingsDir() + u'/' + safe + u'_'
                         + QDateTime::currentDateTime().toString(QStringLiteral("HHmmss"));
    req.path = base + QStringLiteral(".jpg");
    for (int i = 2; QFile::exists(req.path); ++i)
        req.path = base + QStringLiteral("_%1.jpg").arg(i);

    auto cancel = std::make_shared<std::atomic<bool>>(false);
    m_motionTrackCancel = cancel;
    m_motionTrackHostId = m_entries.at(row).rec.id;
    m_pending.run([this, ref = rowRef(row), req, cancel] {
        const MotionTrack::Result r = MotionTrack::run(req, *cancel, [this, ref](double f) {
            postToRow(ref, [this, f](int row) { emit motionTrackProgress(row, f); });
        });
        postToRowAlways(ref, [this, r, cancel, path = req.path](int row) {
            if (m_motionTrackCancel == cancel)
                m_motionTrackCancel.reset();
            if (r.ok)
                emit motionTrackDone(row, path);
            else if (!r.cancelled)
                emit motionTrackFailed(row, r.error, r.noTrack);
        });
    });
    return true;
}

void DeviceManager::cancelMotionTrack()
{
    if (m_motionTrackCancel)
        m_motionTrackCancel->store(true);
}

} // namespace rl
