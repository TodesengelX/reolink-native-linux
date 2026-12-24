// DeviceManager: AI auto tracking's horizontal tracking range, split out of
// DeviceManager.cpp.
// Read the range (cmd 434, on the lens that has it); with both ends set,
// fetch the two pictures named in it (cmd 421) and show them, with Clear.
// Clear writes both ends as -1 (cmd 435).
// The lens's live view with a PTZ pad. Step L: "Confirm. Next." saves the
// shown frame (150, 50): scaled to 150 px high, JPEG quality 50 and reads the
// pan (cmd 433). Step R: "Save" does the same, refuses the left end's pan
// again, uploads both pictures as left_picture / right_picture (cmd 420) and
// writes the range (cmd 435).
#include "DeviceManager.h"
#include "device/BcJobSession.h"
#include "DeviceImage.h"
#include "core/Log.h"
#include "protocol/BaichuanControl.h"
#include "protocol/BaichuanFeatures.h"

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QStandardPaths>
#include <QtConcurrent/QtConcurrent>

#include <optional>

namespace rl {

// cmd 421 into `path`: the first reply's XML carries the size, then binary
// messages with status 200 are appended, and one with status 201 ends it. Any
// other status fails.
bool downloadDeviceImage(BcRpc &bc, int channel, const QString &name, const QString &path,
                         const QString &storageType)
{
    QByteArray data;
    bool done = false, failed = false;
    bc.transactStream(421, channel, bcfeatures::exportImageBody(channel, name, storageType),
                      [&](const BaichuanControl::StreamReply &r) {
                          if (r.status == 201) {
                              done = true;
                              return false;
                          }
                          if (r.status != 200) {
                              failed = true;
                              return false;
                          }
                          data += r.binary;
                          return true;
                      },
                      10000);
    if (!done || failed || data.isEmpty())
        return false;
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    return f.write(data) == data.size();
}

namespace {
const QString kLeftName = QStringLiteral("left_picture");
const QString kRightName = QStringLiteral("right_picture");

// <snap cache>/<device>_<channel>_<name>.jpg.
QString snapPath(qint64 hostId, int channel, const QString &name)
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation)
                        + QStringLiteral("/track-limit");
    QDir().mkpath(dir);
    return dir + QStringLiteral("/%1_%2_%3.jpg").arg(hostId).arg(channel).arg(name);
}

// A DeviceManager entry's connection, on the lens that has the range, or none
// for a single-lens channel.
template <class Entry>
BaichuanControl::Params trackLimitParams(const Entry &e)
{
    BaichuanControl::Params p;
    p.host = e.rec.addr;
    p.username = e.rec.username;
    p.password = e.password;
    p.subChannel = e.caps.lensCount > 1 && e.caps.trackLimitLens >= 0 ? e.caps.trackLimitLens : -1;
    return p;
}
} // namespace

QString DeviceManager::trackLimitFramePath(int row, int step) const
{
    if (row < 0 || row >= m_entries.size())
        return {};
    const Entry &e = m_entries.at(row);
    return snapPath(e.rec.id, qMax(e.channel, 0),
                    step == 0 ? QStringLiteral("temp_track_left") : QStringLiteral("temp_track_right"));
}

void DeviceManager::loadTrackLimit(int row)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    if (e.rec.kind == QLatin1String("stream") || !e.primed || e.caps.trackLimitLens < -1) {
        emit trackLimitLoaded(row, {{QStringLiteral("ok"), false}});
        return;
    }
    const BaichuanControl::Params p = trackLimitParams(e);
    const int ch = qMax(e.channel, 0);
    const qint64 hostId = e.rec.id;
    runHostJob(row, false, p, [this, ref = rowRef(row), p, ch, hostId](BcJobSession &bc) {
        QVariantMap out{{QStringLiteral("ok"), false}};
        if (bc.open()) {
            quint16 status = 0;
            const auto t = bcfeatures::parseTrackLimit(bc.transact(434, ch, {}, &status));
            if (t.ok && status == 200) {
                out[QStringLiteral("ok")] = true;
                out[QStringLiteral("left")] = t.left;
                out[QStringLiteral("right")] = t.right;
                const bool set = t.left >= 0 && t.right >= 0;
                out[QStringLiteral("set")] = set;
                if (set) {
                    // Pictures are the channel's, not the lens's.
                    bc.setSubChannel(-1);
                    const QString lp = snapPath(hostId, ch, t.leftImage);
                    const QString rp = snapPath(hostId, ch, t.rightImage);
                    QFile::remove(lp);
                    QFile::remove(rp);
                    const bool imgOk = downloadDeviceImage(bc, ch, t.leftImage, lp)
                                       && downloadDeviceImage(bc, ch, t.rightImage, rp);
                    out[QStringLiteral("imagesOk")] = imgOk;
                    out[QStringLiteral("leftPath")] = imgOk ? lp : QString();
                    out[QStringLiteral("rightPath")] = imgOk ? rp : QString();
                }
            }
            qCInfo(lcProto) << p.host << "track limit ch" << ch << "lens" << p.subChannel << "status"
                            << status << "left" << t.left << "right" << t.right;
            bc.close();
        }
        postToRow(ref, [this, out](int row) { emit trackLimitLoaded(row, out); });
    });
}

void DeviceManager::markTrackLimit(int row, int step, const QString &framePath)
{
    const QString cmd = step == 0 ? QStringLiteral("left") : QStringLiteral("right");
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    if (!e.isAdmin) {
        emit trackLimitDone(row, cmd, false, tr("requires an administrator account"));
        return;
    }
    // 50 keeps it: no taller than 150 px, JPEG quality 50.
    QImage frame(framePath);
    QFile::remove(framePath);
    if (frame.isNull() || e.caps.trackLimitLens < -1) {
        emit trackLimitDone(row, cmd, false, tr("Operation failed."));
        return;
    }
    if (frame.height() > 150)
        frame = frame.scaledToHeight(150, Qt::SmoothTransformation);
    QByteArray jpeg;
    {
        QBuffer buf(&jpeg);
        buf.open(QIODevice::WriteOnly);
        frame.save(&buf, "JPG", 50);
    }
    const BaichuanControl::Params p = trackLimitParams(e);
    const int ch = qMax(e.channel, 0);
    const QPair<qint64, int> markKey{e.rec.id, e.channel};
    m_writes.enqueue(e.rec.id, [this, ref = rowRef(row), step, cmd, p, ch, jpeg, markKey] {
        bool ok = false;
        QString error = tr("Operation failed.");
        BaichuanControl bc(p);
        if (bc.open()) {
            quint16 status = 0;
            const auto pan = bcfeatures::parsePtzPan(bc.transact(433, ch, {}, &status));
            if (pan && status == 200) {
                // Writes of different hosts run at the same time: the marks
                // are shared, so every access holds their lock.
                std::optional<QPair<int, QByteArray>> marked;
                {
                    QMutexLocker lock(&m_trackMarksMutex);
                    if (step == 0)
                        m_trackMarks[markKey] = {*pan, jpeg};
                    else if (m_trackMarks.contains(markKey))
                        marked = m_trackMarks.value(markKey);
                }
                if (step == 0) {
                    ok = true;
                } else if (!marked) {
                    // no left end: start over
                } else if (marked->first == *pan) {
                    error = tr("Both ends are at the same spot. Move the camera before you set the second one.");
                } else {
                    const auto left = *marked;
                    // Pictures go to the channel, the range to the lens.
                    const int subChannel = p.subChannel;
                    bc.setSubChannel(-1);
                    auto upload = [&](const QString &name, const QByteArray &data) {
                        quint16 st = 0;
                        const bool sent = bc.uploadBinary(
                            420, ch, bcfeatures::importImageBody(ch, data.size(), name), data, {}, &st,
                            [](int extLen) { return 0x2ec8 - extLen; });
                        qCInfo(lcProto) << p.host << "track limit image" << name << data.size()
                                        << "bytes sent" << sent << "status" << st;
                        return sent;
                    };
                    if (upload(kLeftName, left.second) && upload(kRightName, jpeg)) {
                        bc.setSubChannel(subChannel);
                        bcfeatures::TrackLimit t;
                        t.left = left.first;
                        t.right = *pan;
                        t.leftImage = kLeftName;
                        t.rightImage = kRightName;
                        quint16 st = 0;
                        bc.transact(435, ch, bcfeatures::buildTrackLimit(ch, t), &st);
                        ok = st == 200;
                        qCInfo(lcProto) << p.host << "track limit set ch" << ch << "lens" << subChannel
                                        << t.left << t.right << "status" << st;
                    }
                    QMutexLocker lock(&m_trackMarksMutex);
                    m_trackMarks.remove(markKey);
                }
            }
            bc.close();
        }
        postToRow(ref, [this, cmd, ok, error](int row) {
            emit trackLimitDone(row, cmd, ok, ok ? QString() : error);
        });
    });
}

void DeviceManager::clearTrackLimit(int row)
{
    const QString cmd = QStringLiteral("clear");
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    if (!e.isAdmin) {
        emit trackLimitDone(row, cmd, false, tr("requires an administrator account"));
        return;
    }
    const BaichuanControl::Params p = trackLimitParams(e);
    const int ch = qMax(e.channel, 0);
    runHostJob(row, true, p, [this, ref = rowRef(row), cmd, p, ch](BcJobSession &bc) {
        bool ok = false;
        if (bc.open()) {
            // The read range with both ends -1.
            quint16 st = 0;
            auto t = bcfeatures::parseTrackLimit(bc.transact(434, ch, {}, &st));
            if (t.ok && st == 200) {
                t.left = -1;
                t.right = -1;
                bc.transact(435, ch, bcfeatures::buildTrackLimit(ch, t), &st);
                ok = st == 200;
            }
            qCInfo(lcProto) << p.host << "track limit clear ch" << ch << "status" << st;
            bc.close();
        }
        postToRow(ref, [this, cmd, ok](int row) {
            emit trackLimitDone(row, cmd, ok, ok ? QString() : tr("Operation failed."));
        });
    });
}

} // namespace rl
