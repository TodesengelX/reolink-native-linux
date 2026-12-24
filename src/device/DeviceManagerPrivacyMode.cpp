// DeviceManager: the Privacy Mode point, the device side of the point editor
// Any step failing stops the save ("Operation failed. Please try again.").
// - The point home shows that picture (cmd 421). Turning the point off (mode
//   false) and the state switch go through the privacyModePosition /
//   privacyMode features.
#include "DeviceManager.h"
#include "device/BcJobSession.h"
#include "core/Log.h"
#include "core/Paths.h"
#include "protocol/BaichuanControl.h"
#include "protocol/BaichuanFeatures.h"

#include <QDir>
#include <QFile>
#include <QtConcurrent>

namespace rl {

namespace {
constexpr quint32 kCmdSnap = 109;
constexpr quint32 kCmdPtzCurPos = 433;
constexpr quint32 kCmdImportImage = 420;
constexpr quint32 kCmdExportImage = 421;
constexpr quint32 kCmdSleepSet = 575;
const QString kImageName = QStringLiteral("privacyPositionImage");
} // namespace

QString DeviceManager::privacyPositionImagePath(int row) const
{
    if (row < 0 || row >= m_entries.size())
        return {};
    const QString dir = Paths::dataDir() + QStringLiteral("/privacy-mode");
    QDir().mkpath(dir);
    const Entry &e = m_entries.at(row);
    return dir + QStringLiteral("/%1_%2.jpg").arg(e.rec.id).arg(e.channel);
}

void DeviceManager::savePrivacyPosition(int row, bool subStream)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    BaichuanControl::Params p;
    p.host = e.rec.addr;
    p.username = e.rec.username;
    p.password = e.password;
    const int ch = e.channel;
    const QString path = privacyPositionImagePath(row);
    m_writes.enqueue(e.rec.id, [this, ref = rowRef(row), p, ch, subStream, path] {
        bool ok = false;
        BaichuanControl bc(p);
        if (bc.open()) {
            // 1. The picture (cmd 109): the first reply announces its size,
            // the bytes follow as binary.
            QByteArray jpeg;
            qint64 want = -1;
            bc.transactStream(kCmdSnap, ch, bcfeatures::snapBody(ch, subStream),
                              [&](const BaichuanControl::StreamReply &r) {
                                  if (r.status != 200)
                                      return false;
                                  if (want < 0 && !r.xml.isEmpty())
                                      want = bcfeatures::snapPictureSize(r.xml);
                                  jpeg += r.binary;
                                  return want < 0 || jpeg.size() < want;
                              },
                              10000);
            const bool snapped = !jpeg.isEmpty() && (want < 0 || jpeg.size() >= want);
            // 2. The position (cmd 433).
            QVariantMap pos;
            if (snapped) {
                quint16 st = 0;
                const QByteArray reply = bc.transact(kCmdPtzCurPos, ch, {}, &st);
                if (st == 200)
                    pos = bcfeatures::parsePtzPosition(reply);
            }
            // 3. Upload (cmd 420), 4. the point (cmd 575).
            bool sent = false;
            quint16 st = 0;
            if (pos.contains(QStringLiteral("pPos"))) {
                if (want > 0 && jpeg.size() > want)
                    jpeg.truncate(want);
                sent = bc.uploadBinary(kCmdImportImage, ch, bcfeatures::importImageBody(ch, jpeg.size(), kImageName),
                                       jpeg, {}, &st, [](int extLen) { return 0x2ec8 - extLen; });
            }
            if (sent && st == 200) {
                QVariantMap v = pos;
                v.insert(QStringLiteral("imageName"), kImageName);
                v.insert(QStringLiteral("mode"), true);
                bc.transact(kCmdSleepSet, ch, bcfeatures::buildSleepPosition(ch, v), &st);
                ok = st == 200;
            }
            if (ok) {
                QFile f(path);
                if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
                    f.write(jpeg);
            }
            qCInfo(lcProto) << p.host << "privacy point ch" << ch << "snap" << jpeg.size() << "of" << want
                            << "pos" << pos.value(QStringLiteral("pPos")) << pos.value(QStringLiteral("tPos"))
                            << "uploaded" << sent << "status" << st;
            bc.close();
        }
        postToRow(ref, [this, ok](int row) { emit privacyPositionSaved(row, ok); });
    });
}

void DeviceManager::fetchPrivacyPositionImage(int row, const QString &imageName)
{
    if (row < 0 || row >= m_entries.size() || imageName.isEmpty())
        return;
    const Entry &e = m_entries.at(row);
    BaichuanControl::Params p;
    p.host = e.rec.addr;
    p.username = e.rec.username;
    p.password = e.password;
    const int ch = e.channel;
    const QString path = privacyPositionImagePath(row);
    runHostJob(row, false, p, [this, ref = rowRef(row), p, ch, imageName, path](BcJobSession &bc) {
        QByteArray data;
        bool done = false;
        if (bc.open()) {
            bc.transactStream(kCmdExportImage, ch, bcfeatures::exportImageBody(ch, imageName),
                              [&](const BaichuanControl::StreamReply &r) {
                                  if (r.status == 201) {
                                      done = true;
                                      return false;
                                  }
                                  if (r.status != 200)
                                      return false;
                                  data += r.binary;
                                  return true;
                              },
                              10000);
            bc.close();
        }
        bool ok = false;
        if (done && !data.isEmpty()) {
            QFile f(path);
            ok = f.open(QIODevice::WriteOnly | QIODevice::Truncate) && f.write(data) == data.size();
        }
        qCInfo(lcProto) << p.host << "privacy point image ch" << ch << data.size() << "bytes" << ok;
        postToRow(ref, [this, ok, path](int row) {
            emit privacyPositionImageReady(row, ok ? path : QString());
        });
    });
}

} // namespace rl
