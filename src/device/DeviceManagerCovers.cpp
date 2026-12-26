// DeviceManager: playback covers (wire 298), split out of DeviceManager.cpp.
// One cover request at a time, the queue ordered by file start.
// Gated on the device and, for an SD-card file, the channel's own bit; the
// stream per coverStreamType; the uid only for a Home Hub; the channel for an
// SD-card file, else -1.
// 64 dp high, 1000 ms a frame, looping; kept on disk only when the file isn't
// encrypted. Here each frame is a JPEG; the page cycles them at the GIF's
// rate.
// The first 40 playable files (by start, distinct, not locked, cover
// supported) are queued.
#include "DeviceManager.h"
#include "device/BcJobSession.h"
#include "media/StreamRetry.h"
#include "core/Log.h"
#include "media/BcMediaParser.h"
#include "media/TimelapseMedia.h"
#include "protocol/BaichuanControl.h"
#include "protocol/BaichuanFeatures.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QMutex>
#include <QScreen>
#include <QSet>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUrl>
#include <QtConcurrent/QtConcurrent>
#include <algorithm>

namespace rl {

namespace {
constexpr int kPreloadMax = 40;
constexpr int kCoverHeightDp = 64;
constexpr int kEventBacklog = 24;

struct CoverJob {
    QString key;
    BaichuanControl::Params params;
    // The host's shared control session. Weak: jobs are dropped on the GUI
    // thread, where the last reference would wait out the session's logout.
    std::weak_ptr<BcHostSession> session;
    qint64 hostId = -1; // for the host's session slot
    int channel = 0;
    int destination = -1;
    QString uid;
    int streamType = 1;
    QDateTime start;
    QDateTime end;
    bool encrypted = false;
    bool desc = false;
    QList<int> frames;     // empty = coverFrameNumbers
};
} // namespace

struct DeviceManager::CoverState {
    QMutex mutex;
    QList<CoverJob> queue;   // waiting, by file start; the one in flight is not here
    QString inFlight;
    bool running = false;
    QStringList preloaded;   // keys the last preload queued
    QHash<QString, QStringList> frames; // key -> frame file URLs
    QSet<QString> locked;    // 431: encrypted, no key
    QSet<QString> failed; // Event covers that failed
    QTemporaryDir memDir;    // covers of encrypted files: this run only
};

namespace {
QString diskDir()
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation)
                        + QStringLiteral("/playback-covers");
    QDir().mkpath(dir);
    return dir;
}

// A file name for a cache key (the key holds the device's file name).
QString keyFileBase(const QString &key)
{
    return QString::fromLatin1(
        QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha1).toHex());
}

QStringList diskFrames(const QString &dir, const QString &key)
{
    QStringList out;
    const QString base = dir + QLatin1Char('/') + keyFileBase(key);
    for (int i = 0;; ++i) {
        const QString p = base + QStringLiteral("_%1.jpg").arg(i);
        if (!QFileInfo::exists(p))
            break;
        out << QUrl::fromLocalFile(p).toString();
    }
    return out;
}
} // namespace

std::shared_ptr<DeviceManager::CoverState> DeviceManager::covers() const
{
    if (!m_covers)
        m_covers = std::make_shared<CoverState>();
    return m_covers;
}

bool DeviceManager::playbackCoverSupported(int row, const QVariantMap &seg) const
{
    Q_UNUSED(seg);
    if (row < 0 || row >= m_entries.size())
        return false;
    const Entry &e = m_entries.at(row);
    if (!(e.caps.playbackCover & 1))
        return false;
    const bool sd = e.caps.replayIpc && e.playSdRecord;
    return !sd || (e.caps.playbackCover & 2);
}

QString DeviceManager::playbackCoverKey(int row, const QVariantMap &seg) const
{
    // Device, channel, stream type, file name, start ms, end ms.
    if (row < 0 || row >= m_entries.size())
        return {};
    const Entry &e = m_entries.at(row);
    const auto start = QDateTime::fromString(seg.value(QStringLiteral("fileStart")).toString(), Qt::ISODate);
    const auto end = QDateTime::fromString(seg.value(QStringLiteral("fileEnd")).toString(), Qt::ISODate);
    if (!start.isValid() || !end.isValid())
        return {};
    const bool sd = e.caps.replayIpc && e.playSdRecord;
    return QStringLiteral("%1%2%3%4%5%6%7")
        .arg(e.rec.id)
        .arg(qMax(e.channel, 0))
        .arg(seg.value(QStringLiteral("streamType")).toInt())
        .arg(seg.value(QStringLiteral("name")).toString())
        .arg(sd ? 1 : 0)
        .arg(start.toMSecsSinceEpoch())
        .arg(end.toMSecsSinceEpoch());
}

QVariantMap DeviceManager::playbackCoverState(const QString &key) const
{
    auto c = covers();
    QMutexLocker lock(&c->mutex);
    if (c->locked.contains(key))
        return {{QStringLiteral("locked"), true}};
    auto it = c->frames.constFind(key);
    if (it == c->frames.constEnd()) {
        const QStringList disk = diskFrames(diskDir(), key);
        if (disk.isEmpty())
            return {};
        it = c->frames.insert(key, disk);
    }
    return {{QStringLiteral("frames"), *it}};
}

void DeviceManager::requestPlaybackCover(int row, const QVariantMap &seg)
{
    queuePlaybackCover(row, seg, true);
}

void DeviceManager::enqueuePlaybackCover(int row, const QVariantMap &seg)
{
    const QString key = playbackCoverKey(row, seg);
    if (!key.isEmpty() && playbackCoverState(key).isEmpty())
        queuePlaybackCover(row, seg, false);
}

void DeviceManager::preloadPlaybackCovers(int row, const QVariantList &segs)
{
    auto c = covers();
    {
        QMutexLocker lock(&c->mutex);
        for (const QString &k : std::as_const(c->preloaded))
            c->queue.erase(std::remove_if(c->queue.begin(), c->queue.end(),
                                          [&](const CoverJob &j) { return j.key == k; }),
                           c->queue.end());
        c->preloaded.clear();
    }
    QList<QVariantMap> files;
    for (const QVariant &v : segs)
        files << v.toMap();
    std::stable_sort(files.begin(), files.end(), [](const QVariantMap &a, const QVariantMap &b) {
        return a.value(QStringLiteral("fileStart")).toString() < b.value(QStringLiteral("fileStart")).toString();
    });
    QSet<QString> seen;
    int n = 0;
    for (const QVariantMap &f : std::as_const(files)) {
        if (n >= kPreloadMax)
            break;
        const QString key = playbackCoverKey(row, f);
        if (key.isEmpty() || seen.contains(key))
            continue;
        seen.insert(key);
        {
            QMutexLocker lock(&c->mutex);
            if (c->locked.contains(key))
                continue;
        }
        if (!playbackCoverSupported(row, f))
            continue;
        ++n;
        {
            QMutexLocker lock(&c->mutex);
            c->preloaded << key;
        }
        // Only when nothing is cached yet.
        if (playbackCoverState(key).isEmpty())
            queuePlaybackCover(row, f, false);
    }
}

void DeviceManager::dropHostCovers(qint64 hostId)
{
    auto c = covers();
    QMutexLocker lock(&c->mutex);
    c->queue.erase(std::remove_if(c->queue.begin(), c->queue.end(),
                                  [hostId](const CoverJob &j) { return j.hostId == hostId; }),
                   c->queue.end());
}

void DeviceManager::clearPlaybackCovers()
{
    auto c = covers();
    QMutexLocker lock(&c->mutex);
    c->queue.clear();
    c->preloaded.clear();
}

void DeviceManager::queuePlaybackCover(int row, const QVariantMap &seg, bool promote)
{
    if (row < 0 || row >= m_entries.size() || !playbackCoverSupported(row, seg))
        return;
    const Entry &e = m_entries.at(row);
    if (!e.primed || streamAuthStateOfHost(e.rec.id))
        return;
    CoverJob job;
    job.key = playbackCoverKey(row, seg);
    if (job.key.isEmpty())
        return;
    job.params = BaichuanControl::Params{e.rec.addr, 9000, e.rec.username, e.password};
    job.session = controlSessionFor(row);
    job.hostId = e.rec.id;
    job.channel = qMax(e.channel, 0);
    const bool sd = e.caps.replayIpc && e.playSdRecord;
    job.destination = sd ? job.channel : -1;
    job.uid = (e.caps.playbackCover & 4) ? e.uid : QString();
    job.streamType = bcfeatures::coverStreamType(seg.value(QStringLiteral("streamType")).toInt(),
                                                 e.caps.lensCount > 1, e.caps.previewSubStream);
    job.start = QDateTime::fromString(seg.value(QStringLiteral("fileStart")).toString(), Qt::ISODate);
    job.end = QDateTime::fromString(seg.value(QStringLiteral("fileEnd")).toString(), Qt::ISODate);
    job.encrypted = seg.value(QStringLiteral("encrypted")).toBool();

    auto c = covers();
    QMutexLocker lock(&c->mutex);
    if (job.key == c->inFlight || c->locked.contains(job.key))
        return;
    const auto idx = std::find_if(c->queue.begin(), c->queue.end(),
                                  [&](const CoverJob &j) { return j.key == job.key; });
    if (promote) {
        if (idx != c->queue.end())
            c->queue.erase(idx);
        c->queue.prepend(job);
    } else {
        if (idx != c->queue.end())
            return;
        auto at = std::find_if(c->queue.begin(), c->queue.end(),
                               [&](const CoverJob &j) { return job.start < j.start; });
        c->queue.insert(at, job);
    }
    if (c->running)
        return;
    c->running = true;
    lock.unlock();
    m_pending.run(&m_featurePool, [this, c] { runCoverQueue(c); });
}

void DeviceManager::forgetEventCoverFailure(const QString &key)
{
    auto c = covers();
    QMutexLocker lock(&c->mutex);
    c->failed.remove(key);
}

QString DeviceManager::requestEventCover(int row, const QVariantMap &ev)
{
    if (row < 0 || row >= m_entries.size())
        return {};
    if (ev.value(QStringLiteral("deleted")).toBool() || !ev.value(QStringLiteral("hasRecFile")).toBool())
        return {};
    const Entry &e = m_entries.at(row);
    if (!e.primed || streamAuthStateOfHost(e.rec.id))
        return {};
    const QString fmt = QStringLiteral("yyyy-MM-dd HH:mm:ss");
    CoverJob job;
    job.start = QDateTime::fromString(ev.value(QStringLiteral("start")).toString(), fmt);
    job.end = QDateTime::fromString(ev.value(QStringLiteral("end")).toString(), fmt);
    if (!job.start.isValid() || !job.end.isValid())
        return {};
    const QString uid = ev.value(QStringLiteral("uid")).toString();
    job.channel = ev.value(QStringLiteral("channel")).toInt();
    job.key = QStringLiteral("evt-%1-%2-%3_%4-%5-%6-%7")
                  .arg(e.rec.id)
                  .arg(uid.isEmpty() ? QStringLiteral("uid") : uid)
                  .arg(ev.contains(QStringLiteral("logicChn")) ? ev.value(QStringLiteral("logicChn")).toString()
                                                               : QStringLiteral("logicChn"))
                  .arg(job.channel)
                  .arg(ev.value(QStringLiteral("alarmType")).toString())
                  .arg(job.start.toString(QStringLiteral("yyyyMMddHHmmss")))
                  .arg(job.end.toString(QStringLiteral("yyyyMMddHHmmss")));
    job.params = BaichuanControl::Params{e.rec.addr, 9000, e.rec.username, e.password};
    job.session = controlSessionFor(row);
    job.hostId = e.rec.id;
    job.destination = -1;
    job.uid = uid;
    // The first connected channel whose uid equals the event's (an NVR's
    // empty uids match its first channel); none -> sub.
    bool sub = true;
    for (const Entry &c : std::as_const(m_entries))
        if (c.rec.id == e.rec.id && c.online && c.uid == uid) {
            sub = c.caps.previewSubStream;
            break;
        }
    job.streamType = sub ? 1 : 0;
    job.encrypted = ev.value(QStringLiteral("encrypted")).toBool();
    job.desc = true;
    job.frames = {1, 2, 3};
    if (!playbackCoverState(job.key).isEmpty())
        return job.key;

    auto c = covers();
    QMutexLocker lock(&c->mutex);
    if (job.key == c->inFlight || c->locked.contains(job.key))
        return job.key;
    // An errored task is fetched again only for an encrypted event (its key
    // may have been entered since).
    if (c->failed.contains(job.key) && !job.encrypted)
        return job.key;
    // The rows on screen first: the newest request goes to the front, and
    // event covers past kEventBacklog are dropped (a row asks again when it
    // is shown again). The queue is cleared for each new set of rows in view.
    c->queue.erase(std::remove_if(c->queue.begin(), c->queue.end(),
                                  [&](const CoverJob &j) { return j.key == job.key; }),
                   c->queue.end());
    c->queue.prepend(job);
    int events = 0;
    c->queue.erase(std::remove_if(c->queue.begin(), c->queue.end(),
                                  [&](const CoverJob &j) {
                                      return j.key.startsWith(QLatin1String("evt-")) && ++events > kEventBacklog;
                                  }),
                   c->queue.end());
    if (!c->running) {
        c->running = true;
        lock.unlock();
        m_pending.run(&m_featurePool, [this, c] { runCoverQueue(c); });
    }
    return job.key;
}

void DeviceManager::runCoverQueue(std::shared_ptr<CoverState> c)
{
    const QString disk = diskDir();
    const qreal dpr = qApp && QGuiApplication::primaryScreen()
                          ? QGuiApplication::primaryScreen()->devicePixelRatio()
                          : 1.0;
    const int height = qRound(kCoverHeightDp * dpr);
    // The host's shared control session, reserved while its covers last.
    // When its slot can't be had now (or the host has none), a session of
    // the queue's own, holding a read slot of the host (HostSessionLimit) as
    // long as it is open; declared first so the session closes before the
    // slot goes.
    std::unique_ptr<HostSessionLimit::Slot> slot;
    std::unique_ptr<BcJobSession> bc;
    std::shared_ptr<BcHostSession> openSession;
    for (;;) {
        CoverJob job;
        {
            QMutexLocker lock(&c->mutex);
            if (c->queue.isEmpty()) {
                c->inFlight.clear();
                c->running = false;
                break;
            }
            job = c->queue.takeFirst();
            c->inFlight = job.key;
        }
        // One device session is kept; reuse ours while the host stays. A job
        // whose session is gone (host removed, login changed) fails.
        const std::shared_ptr<BcHostSession> session = job.session.lock();
        if (!bc || !bc->isOpen() || openSession != session) {
            bc.reset();
            slot.reset();
            openSession = session;
            if (session) {
                bc = std::make_unique<BcJobSession>(session, job.params, BcJobSession::Kind::Read);
                if (!bc->reserve()) {
                    slot = std::make_unique<HostSessionLimit::Slot>(&m_sessions, job.hostId);
                    bc = std::make_unique<BcJobSession>(nullptr, job.params, BcJobSession::Kind::Read);
                }
                // (A final refusal has blocked the account already and told
                // DeviceManager: bc::LoginGuard's hook.)
                if (!bc->open()) {
                    bc.reset();
                    slot.reset();
                }
            }
        }
        quint16 status = 0;
        QList<QImage> images;
        if (bc) {
            BcMediaParser parser;
            parser.onVideo = [&](const BcMediaParser::VideoFrame &v) {
                if (!v.keyFrame)
                    return;
                QImage img = timelapse::decodeKeyFrame(v);
                if (!img.isNull())
                    images << (img.height() != height ? img.scaledToHeight(height, Qt::SmoothTransformation) : img);
            };
            // The last hour's sub recording can be held back by the recorder while
            // the main one is there: no sub picture, ask for a main one.
            for (;;) {
                bc->transactStream(298, job.destination,
                                   bcfeatures::buildCoverPreview(job.channel, job.destination, job.uid,
                                                                 job.streamType, job.start, job.end,
                                                                 job.desc, job.frames),
                                   [&](const BaichuanControl::StreamReply &r) {
                                       status = r.status;
                                       if (r.status != 200)
                                           return false; // 300 ends the stream; 431 encrypted
                                       if (!r.binary.isEmpty())
                                           parser.append(r.binary);
                                       return true;
                                   },
                                   15000);
                if (!images.isEmpty() || status == 431 || job.streamType != 1 || !bc->isOpen())
                    break;
                job.streamType = 0;
            }
        }
        const bool locked = status == 431;
        // The device couldn't be reached, refused the login or dropped the
        // connection: nothing is known about this cover, and the host's other
        // waiting ones would only fail the same way. They end here, not
        // remembered as failed, and are asked for again when shown again.
        const bool unreachable = !bc || !bc->isOpen();
        QStringList dropped;
        QStringList urls;
        if (!images.isEmpty()) {
            const QString dir = job.encrypted && c->memDir.isValid() ? c->memDir.path() : disk;
            const QString base = dir + QLatin1Char('/') + keyFileBase(job.key);
            for (int i = 0; i < images.size(); ++i) {
                const QString p = base + QStringLiteral("_%1.jpg").arg(i);
                if (images.at(i).save(p, "JPG", 85))
                    urls << QUrl::fromLocalFile(p).toString();
            }
        }
        qCInfo(lcProto) << job.params.host << "playback cover ch" << job.channel << "stream"
                        << job.streamType << "status" << status << "frames" << urls.size();
        if (urls.isEmpty() && !locked)
            qCInfo(lcProto).noquote() << job.params.host << "  cover asked for"
                                      << job.start.toString(Qt::ISODate) << "-" << job.end.toString(Qt::ISODate)
                                      << "uid" << (job.uid.isEmpty() ? QStringLiteral("(none)") : job.uid);
        {
            QMutexLocker lock(&c->mutex);
            if (locked)
                c->locked.insert(job.key);
            else if (!urls.isEmpty())
                c->frames.insert(job.key, urls);
            else if (!unreachable && job.key.startsWith(QLatin1String("evt-")))
                c->failed.insert(job.key);
            if (unreachable) {
                for (const CoverJob &j : std::as_const(c->queue))
                    if (j.hostId == job.hostId)
                        dropped << j.key;
                c->queue.erase(std::remove_if(c->queue.begin(), c->queue.end(),
                                              [&](const CoverJob &j) { return j.hostId == job.hostId; }),
                               c->queue.end());
            }
            c->inFlight.clear();
        }
        const QString key = job.key;
        const bool ok = !urls.isEmpty();
        QMetaObject::invokeMethod(
            this,
            [this, key, ok, locked, dropped] {
                emit playbackCoverDone(key, ok, locked);
                for (const QString &k : dropped)
                    emit playbackCoverDone(k, false, false);
            },
            Qt::QueuedConnection);
    }
    if (bc)
        bc->close();
}

} // namespace rl
