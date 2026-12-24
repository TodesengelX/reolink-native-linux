// DeviceManager: the PTZ panorama stitch, the device side (stop, setLocation
// {location{xpos, ypos, width, height}, stitchParam{filePath, fileSize}},
// fileType, fileSize, savedFilePath, status, finished}). The wire side is
// bcpano (BaichuanPanorama.h) and PanoramaLink; the other side is
// PanoramaSessions (stitching, result store) and the PT page's panorama
// (PtzPanorama*.qml).
#include "DeviceManager.h"
#include "core/Log.h"
#include "core/Paths.h"
#include "device/PanoramaLink.h"
#include "device/PanoramaSession.h"

#include <QSet>
#include <QSettings>

namespace rl {

namespace {
QString panoramaKey(qint64 hostId, int channel, int lens)
{
    return QStringLiteral("%1:%2:%3").arg(hostId).arg(channel).arg(lens);
}

// Device, channel, sub-channel (our lens; -1 on a single-lens camera =
// sub-channel 0).
PanoramaKey sessionKey(qint64 hostId, int channel, int lens)
{
    return { panoramaDeviceName(hostId), channel, qMax(lens, 0) };
}
} // namespace

PanoramaSessions *DeviceManager::panoramaSessions()
{
    if (!m_panoramaSessions) {
        // Our app data dir.
        m_panoramaSessions = new PanoramaSessions(PanoramaStore(Paths::dataDir()), this);
        connect(m_panoramaSessions, &PanoramaSessions::sessionEvent, this,
                &DeviceManager::onPanoramaSessionEvent);
    }
    return m_panoramaSessions;
}

void DeviceManager::onPanoramaSessionEvent(const QString &device, int channel, int subChannel,
                                           const QString &type, const QVariantMap &data)
{
    for (int row = 0; row < m_entries.size(); ++row) {
        const Entry &e = m_entries.at(row);
        if (e.channel == channel && panoramaDeviceName(e.rec.id) == device) {
            emit panoramaSessionEvent(row, subChannel, type, data);
            return;
        }
    }
}

bool DeviceManager::panoramaStitchSupported(int row, int lens) const
{
    if (row < 0 || row >= m_entries.size())
        return false;
    return bcpano::stitchSupported(m_entries.at(row).caps, lens);
}

PanoramaLink *DeviceManager::panoramaLinkFor(int row)
{
    if (row < 0 || row >= m_entries.size())
        return nullptr;
    const Entry &e = m_entries.at(row);
    // No session from credentials that are bad or in flux (the same rule as
    // ptzLinkFor): it would spend an attempt off the device's lockout counter.
    if (e.rec.kind == QLatin1String("stream") || !e.primed)
        return nullptr;
    const qint64 hostId = e.rec.id;
    BaichuanControl::Params p;
    p.host = e.rec.addr;
    p.username = e.rec.username;
    p.password = e.password;
    if (auto link = m_panoramaLinks.value(hostId)) {
        const BaichuanControl::Params &old = link->params();
        if (old.host == p.host && old.username == p.username && old.password == p.password)
            return link.get();
        // New address or login: the old session must not reconnect with the
        // old one. dropNativeSessions also ends the PTZ link, which
        // ptzLinkFor would recreate for the same reason.
        dropNativeSessions(hostId);
    }
    PanoramaLink::Callbacks cb;
    // Reports of a session that was since dropped are not this session's.
    auto token = std::make_shared<int>(0);
    std::weak_ptr<int> alive = token;
    cb.controlDone = [this, hostId, alive](int ch, int lens, const QString &action, bool ok, int status,
                                           const QString &error) {
        qCInfo(lcProto) << "panorama stitch" << action << "ch" << ch << "lens" << lens << "ok" << ok
                        << "status" << status << error;
        QMetaObject::invokeMethod(this, [this, hostId, alive, ch, lens, action, ok, status, error] {
            if (!alive.expired())
                panoramaControl(hostId, ch, lens, action, ok, status, error);
        }, Qt::QueuedConnection);
    };
    cb.report = [this, hostId, alive](int ch, int lens, const QVariantMap &report) {
        qCInfo(lcProto) << "panorama stitch report ch" << ch << "lens" << lens << report;
        QMetaObject::invokeMethod(this, [this, hostId, alive, ch, lens, report] {
            if (!alive.expired())
                panoramaReport(hostId, ch, lens, report);
        }, Qt::QueuedConnection);
    };
    auto link = std::make_shared<PanoramaLink>(p, std::move(cb));
    link->setToken(std::move(token));
    m_panoramaLinks.insert(hostId, link);
    return link.get();
}

void DeviceManager::panoramaControl(qint64 hostId, int channel, int lens, const QString &action, bool ok,
                                    int status, const QString &error)
{
    const QString key = panoramaKey(hostId, channel, lens);
    const PanoramaKey skey = sessionKey(hostId, channel, lens);
    if (action == QLatin1String("start")) {
        // The link answers its start commands in order, so this answer is the
        // oldest start still waiting.
        QList<qint64> &tokens = m_panoramaStartTokens[key];
        const qint64 token = tokens.isEmpty() ? 0 : tokens.takeFirst();
        if (tokens.isEmpty())
            m_panoramaStartTokens.remove(key);
        if (token != 0)
            ok = panoramaSessions()->startAnswered(skey, token, ok, error);
    } else if (action == QLatin1String("stop") && ok) {
        // The device stopped, so does our session (a failed stop keeps it).
        panoramaSessions()->stopLocal(skey);
    }
    const int row = rowFor(hostId, channel);
    if (row >= 0)
        emit panoramaStitchControlDone(row, lens, action, ok, status, ok ? QString() : error);
}

void DeviceManager::panoramaChannelOffline(qint64 hostId, int channel)
{
    // A channel that is not connected clears its sessions ("channel state
    // exception.").
    if (m_panoramaSessions)
        m_panoramaSessions->clearChannel(panoramaDeviceName(hostId), channel);
}

void DeviceManager::panoramaChannelsUpdated(qint64 hostId, const QVector<ChannelResult> &channels)
{
    const QString device = panoramaDeviceName(hostId);
    // Channels that were up and are no longer in the login's list.
    QSet<int> fresh;
    for (const ChannelResult &ch : channels)
        if (ch.online)
            fresh.insert(ch.channel);
    for (const Entry &e : std::as_const(m_entries))
        if (e.rec.id == hostId && e.online && !fresh.contains(e.channel))
            panoramaChannelOffline(hostId, e.channel);
    // A generated panorama is dropped when the channel's camera changed (its
    // uid; the uid seen last is kept across runs in the settings).
    QSettings settings;
    for (const ChannelResult &ch : channels) {
        if (ch.uid.isEmpty())
            continue; // no uid from this device: nothing to compare
        const QString key = QStringLiteral("panorama/channelUid/%1/%2").arg(hostId).arg(ch.channel);
        const QString seen = settings.value(key).toString();
        if (!seen.isEmpty() && seen != ch.uid) {
            qCInfo(lcMedia) << "clearGeneratedPanoramaCacheIfChannelChanged start, device:" << device
                            << ", channelId:" << ch.channel << ", cameraChanged: true";
            if (m_panoramaSessions)
                m_panoramaSessions->clearChannel(device, ch.channel);
            if (!panoramaSessions()->store().deleteChannel(device, ch.channel))
                qCWarning(lcMedia) << "clearGeneratedPanoramaCacheIfChannelChanged failed, device:" << device
                                   << ", channelId:" << ch.channel;
        }
        if (seen != ch.uid)
            settings.setValue(key, ch.uid);
    }
}

void DeviceManager::panoramaReport(qint64 hostId, int channel, int lens, const QVariantMap &report)
{
    // Collects every file report.
    panoramaSessions()->consumeReport(sessionKey(hostId, channel, lens), report);
    const int row = rowFor(hostId, channel);
    if (row < 0)
        return;
    if (report.value(QStringLiteral("finished")).toBool())
        emit panoramaStitchFinished(row, lens, report.value(QStringLiteral("status")).toString());
    else
        emit panoramaStitchFileReport(row, lens, report);
}

QString DeviceManager::panoramaPrecheck(int row, int lens) const
{
    // Not supported first, then the PT permission.
    if (!panoramaStitchSupported(row, lens))
        return QStringLiteral("panorama stitch is not supported");
    if (!m_entries.at(row).isAdmin)
        return QStringLiteral("no permission");
    return {};
}

void DeviceManager::panoramaStitchStart(int row, int lens, bool previewReady)
{
    if (row < 0 || row >= m_entries.size())
        return;
    // Not supported, no permission, then the preview, in this order.
    QString error = panoramaPrecheck(row, lens);
    if (error.isEmpty() && !previewReady)
        error = QStringLiteral("preview is not ready");
    PanoramaLink *link = error.isEmpty() ? panoramaLinkFor(row) : nullptr;
    if (!link) {
        emit panoramaStitchControlDone(row, lens, QStringLiteral("start"), false, 0,
                                       error.isEmpty() ? QStringLiteral("device is not connected") : error);
        return;
    }
    const Entry &e = m_entries.at(row);
    // first (its work folder is the start's saveDir).
    const PanoramaSessions::Token token = panoramaSessions()->startLocal(sessionKey(e.rec.id, e.channel, lens));
    if (token.value == 0) {
        emit panoramaStitchControlDone(row, lens, QStringLiteral("start"), false, 0,
                                       QStringLiteral("prepare panorama process directory failed"));
        return;
    }
    m_panoramaStartTokens[panoramaKey(e.rec.id, e.channel, lens)].append(token.value);
    link->start(e.channel, lens, token.processDir);
}

void DeviceManager::panoramaStitchStop(int row, int lens)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    // Once the device report completed only the local session stops ("skip
    // device command because device report completed") and the stop succeeds.
    const PanoramaKey key = sessionKey(e.rec.id, e.channel, lens);
    if (panoramaSessions()->hasCompletedDeviceReport(key)) {
        panoramaSessions()->stopLocal(key);
        qCInfo(lcProto) << "panorama stitch stop ch" << e.channel << "lens" << lens
                        << ": skip device command because device report completed";
        emit panoramaStitchControlDone(row, lens, QStringLiteral("stop"), true, 0, {});
        return;
    }
    if (PanoramaLink *link = panoramaLinkFor(row))
        link->stop(e.channel, lens);
    else
        emit panoramaStitchControlDone(row, lens, QStringLiteral("stop"), false, 0,
                                       QStringLiteral("device is not connected"));
}

QVariantMap DeviceManager::panoramaResult(int row, int lens) const
{
    if (row < 0 || row >= m_entries.size())
        return {};
    const Entry &e = m_entries.at(row);
    auto *self = const_cast<DeviceManager *>(this);
    const auto r = self->panoramaSessions()->store().read(sessionKey(e.rec.id, e.channel, lens));
    if (!r)
        return {};
    return { { QStringLiteral("imagePath"), r->imagePath },
             { QStringLiteral("width"), r->width },
             { QStringLiteral("height"), r->height },
             { QStringLiteral("metadataPath"), r->metadataPath },
             { QStringLiteral("metadataFileSize"), r->metadataFileSize },
             { QStringLiteral("roiWidth"), r->roiWidth },
             { QStringLiteral("roiHeight"), r->roiHeight } };
}

QString DeviceManager::panoramaBusyState(int row, int lens) const
{
    if (row < 0 || row >= m_entries.size())
        return {};
    const Entry &e = m_entries.at(row);
    auto *self = const_cast<DeviceManager *>(this);
    const bool local = self->panoramaSessions()->isLocalSession(sessionKey(e.rec.id, e.channel, lens));
    return rl::panoramaBusyState(m_ptzTasks.value(e.rec.id).value(e.channel, 0), local);
}

QVariantMap DeviceManager::panoramaProgress(int row, int lens) const
{
    if (row < 0 || row >= m_entries.size())
        return {};
    const Entry &e = m_entries.at(row);
    auto *self = const_cast<DeviceManager *>(this);
    const auto p = self->panoramaSessions()->progress(sessionKey(e.rec.id, e.channel, lens));
    if (!p)
        return {};
    return { { QStringLiteral("submitted"), p->submitted },
             { QStringLiteral("expected"), p->expected },
             { QStringLiteral("percent"), p->percent() } };
}

QVariantMap DeviceManager::panoramaDisplayLayout(double viewW, double viewH, int sourceW, int sourceH) const
{
    const PanoramaDisplayLayout l = rl::panoramaDisplayLayout(viewW, viewH, sourceW, sourceH);
    return { { QStringLiteral("valid"), l.valid },
             { QStringLiteral("displayWidth"), l.displayWidth },
             { QStringLiteral("displayHeight"), l.displayHeight },
             { QStringLiteral("scrollable"), l.scrollable },
             { QStringLiteral("maxScroll"), l.maxScroll },
             { QStringLiteral("baseLeft"), l.baseLeft },
             { QStringLiteral("baseTop"), l.baseTop } };
}

QVariantMap DeviceManager::panoramaTapLocation(int row, int lens, double x, double y, double displayW,
                                               double displayH)
{
    const QVariantMap r = panoramaResult(row, lens);
    if (r.isEmpty())
        return {};
    const auto point = rl::panoramaLocationPoint(
        x, y, displayW, displayH, QSize(r.value(QStringLiteral("width")).toInt(), r.value(QStringLiteral("height")).toInt()),
        QSize(r.value(QStringLiteral("roiWidth")).toInt(), r.value(QStringLiteral("roiHeight")).toInt()));
    if (!point || point->width <= 0 || point->height <= 0)
        return {};
    panoramaStitchSetLocation(row, lens, point->x, point->y, point->width, point->height,
                              r.value(QStringLiteral("metadataPath")).toString(),
                              r.value(QStringLiteral("metadataFileSize")).toInt());
    return { { QStringLiteral("x"), point->x },
             { QStringLiteral("y"), point->y },
             { QStringLiteral("width"), point->width },
             { QStringLiteral("height"), point->height } };
}

void DeviceManager::panoramaStitchSetLocation(int row, int lens, int x, int y, int width, int height,
                                              const QString &metadataPath, int metadataFileSize)
{
    if (row < 0 || row >= m_entries.size())
        return;
    // These fail before anything is sent, in this order.
    QString error = panoramaPrecheck(row, lens);
    if (!error.isEmpty())
        ;
    else if (width <= 0 || height <= 0)
        error = QStringLiteral("panorama size is invalid");
    else if (bcpano::kotlinIsBlank(metadataPath))
        error = QStringLiteral("metadata path is empty");
    PanoramaLink *link = error.isEmpty() ? panoramaLinkFor(row) : nullptr;
    if (!link) {
        emit panoramaStitchControlDone(row, lens, QStringLiteral("setLocation"), false, 0,
                                       error.isEmpty() ? QStringLiteral("device is not connected") : error);
        return;
    }
    link->setLocation(m_entries.at(row).channel, lens, { x, y, width, height }, metadataPath,
                      metadataFileSize);
}

} // namespace rl
