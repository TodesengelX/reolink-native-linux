// Device Info's Diagnostics and UID QR code. Device Diagnostics reads the
// device's own log files over Baichuan: list (633) and export (634). Left
// out.
#include "DeviceManager.h"
#include "core/Log.h"
#include "protocol/BaichuanControl.h"
#include "protocol/BaichuanFeatures.h"

#include <QBuffer>
#include <QDate>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QPainter>
#include <QStandardPaths>
#include <QtConcurrent/QtConcurrent>

#ifdef RL_HAVE_QRENCODE
#include <qrencode.h>
#endif

namespace rl {

namespace {
// 's cache dir ("diagnosis/device"), one per device here.
QString diagnosisDir(qint64 hostId, int channel)
{
    return QStandardPaths::writableLocation(QStandardPaths::CacheLocation)
           + QStringLiteral("/diagnosis/%1_%2").arg(hostId).arg(channel < 0 ? QStringLiteral("host") : QString::number(channel));
}

// The file name is the device path after its last '/'.
QString baseName(const QString &devicePath)
{
    return devicePath.section(QLatin1Char('/'), -1);
}

QVariantList filesIn(const QString &dir, const QVariantList &deviceFiles)
{
    QVariantList out;
    for (const QVariant &v : deviceFiles) {
        const QString name = baseName(v.toMap().value(QStringLiteral("filePath")).toString());
        const QString path = dir + QLatin1Char('/') + name;
        if (QFileInfo::exists(path))
            out << QVariantMap{{QStringLiteral("filename"), name}, {QStringLiteral("path"), path}};
    }
    return out;
}

#ifdef RL_HAVE_QRENCODE
// A 300 px square.
QImage qrImage(const QString &text, int size)
{
    QRcode *code = QRcode_encodeString(text.toUtf8().constData(), 0, QR_ECLEVEL_M, QR_MODE_8, 1);
    if (!code)
        return {};
    const int w = code->width, quiet = 2, cells = w + 2 * quiet;
    QImage img(size, size, QImage::Format_RGB32);
    img.fill(Qt::white);
    QPainter p(&img);
    p.setPen(Qt::NoPen);
    p.setBrush(Qt::black);
    const double cell = double(size) / cells;
    for (int y = 0; y < w; ++y)
        for (int x = 0; x < w; ++x)
            if (code->data[y * w + x] & 1)
                p.drawRect(QRectF((x + quiet) * cell, (y + quiet) * cell, cell + 0.5, cell + 0.5));
    p.end();
    QRcode_free(code);
    return img;
}
#endif
} // namespace

void DeviceManager::deviceLogs(int row, const QString &action, const QVariantMap &args)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    auto done = [this, ref = rowRef(row), action](QVariantMap r) {
        postToRow(ref, [this, action, r](int row) { emit deviceLogsDone(row, action, r); });
    };
    const int ch = args.value(QStringLiteral("channel"), -1).toInt();

    if (action == QLatin1String("read")) {
        // The file as text, line by line.
        const QString path = args.value(QStringLiteral("path")).toString();
        m_pending.run(&m_featurePool, [path, done] {
            QFile f(path);
            QVariantMap r;
            if (f.open(QIODevice::ReadOnly))
                r.insert(QStringLiteral("text"), QString::fromUtf8(f.readAll()));
            else
                r.insert(QStringLiteral("error"), f.errorString());
            r.insert(QStringLiteral("path"), path);
            done(r);
        });
        return;
    }
    if (action == QLatin1String("networkDiagnosis")) {
        BaichuanControl::Params p;
        p.host = e.rec.addr;
        p.username = e.rec.username;
        p.password = e.password;
        const QString dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation)
                            + QStringLiteral("/diagnosisLog/%1").arg(e.rec.id);
        runRead(e.rec.id, [p, dir, done] {
            QVariantMap r;
            const QString path = dir + QStringLiteral("/diagnosis.txt");
            QFile::remove(path);
            QDir().mkpath(dir);
            QFile out(path);
            BaichuanControl bc(p);
            if (!out.open(QIODevice::WriteOnly)) {
                r.insert(QStringLiteral("error"), out.errorString());
            } else if (!bc.open()) {
                r.insert(QStringLiteral("error"), DeviceManager::tr("couldn't connect to the device"));
            } else {
                bool finished = false;
                qint64 size = -1;
                quint16 failed = 0;
                bc.transactStream(
                    357, -1, QByteArray(),
                    [&](const BaichuanControl::StreamReply &rep) {
                        if (rep.status == 201) {
                            finished = true;
                            return false;
                        }
                        if (rep.status != 200) {
                            failed = rep.status;
                            return false;
                        }
                        if (!rep.binary.isEmpty())
                            out.write(rep.binary);
                        else if (size < 0)
                            size = bcfeatures::diagnosisDataSize(rep.xml);
                        return true;
                    },
                    180000);
                bc.close();
                out.close();
                if (finished) {
                    QFile in(path);
                    if (in.open(QIODevice::ReadOnly))
                        r.insert(QStringLiteral("text"), QString::fromUtf8(in.readAll()));
                    r.insert(QStringLiteral("path"), path);
                    r.insert(QStringLiteral("size"), size);
                } else {
                    qCWarning(lcProto) << p.host << "network diagnosis failed, status" << failed << "size" << size;
                    r.insert(QStringLiteral("error"), DeviceManager::tr("Operation failed. Please try again."));
                }
            }
            done(r);
        });
        return;
    }
    if (action != QLatin1String("fetch"))
        return;

    BaichuanControl::Params p;
    p.host = e.rec.addr;
    p.username = e.rec.username;
    p.password = e.password;
    const QString dir = diagnosisDir(e.rec.id, ch);
    const QStringList typeRange = args.value(QStringLiteral("fileTypeRange")).toStringList();
    runRead(e.rec.id, [p, ch, dir, typeRange, done] {
        // The old files move aside; on a failure the ones from the last list
        // that are still there come back instead.
        const QString temp = dir + QStringLiteral("_temp");
        QDir(temp).removeRecursively();
        if (QFileInfo::exists(dir))
            QDir().rename(dir, temp);
        QDir().mkpath(dir);
        QVariantMap r;
        QVariantList found;
        QString error;
        BaichuanControl bc(p);
        if (!bc.open()) {
            error = DeviceManager::tr("couldn't connect to the device");
        } else {
            // Every type in fileTypeRange but the debug logs.
            QStringList types = typeRange;
            types.removeAll(QStringLiteral("dbg"));
            const int bits = bcfeatures::logFileTypeBits(types);
            if (bits != 0) {
                for (const QVariantMap &range : bcfeatures::logSearchRanges(QDate::currentDate())) {
                    quint16 status = 0;
                    const QByteArray xml = bc.transact(
                        633, ch,
                        bcfeatures::logFileListBody(range.value(QStringLiteral("year")).toInt(),
                                                    range.value(QStringLiteral("month")).toInt(),
                                                    range.value(QStringLiteral("startDay")).toInt(),
                                                    range.value(QStringLiteral("endDay")).toInt(), bits),
                        &status);
                    if (status != 200) {
                        error = DeviceManager::tr("the device didn't list its log files (%1)").arg(status);
                        break;
                    }
                    found += bcfeatures::parseLogFileList(xml);
                }
            }
            qCInfo(lcProto) << p.host << "diagnostics: found" << found.size() << "log files";
            for (const QVariant &v : std::as_const(found)) {
                if (!error.isEmpty())
                    break;
                const QString devicePath = v.toMap().value(QStringLiteral("filePath")).toString();
                QFile out(dir + QLatin1Char('/') + baseName(devicePath));
                if (!out.open(QIODevice::WriteOnly)) {
                    error = out.errorString();
                    break;
                }
                bool header = false, finished = false;
                quint16 failed = 0;
                bc.transactStream(634, ch, bcfeatures::logFileExportBody(devicePath),
                                  [&](const BaichuanControl::StreamReply &rep) {
                                      if (rep.status == 201) {
                                          finished = true;
                                          return false;
                                      }
                                      if (rep.status != 200) {
                                          failed = rep.status;
                                          return false;
                                      }
                                      if (!rep.binary.isEmpty())
                                          out.write(rep.binary);
                                      else
                                          header = true;
                                      return true;
                                  });
                out.close();
                if (!finished) {
                    qCWarning(lcProto) << p.host << "diagnostics: export of" << devicePath << "failed, status"
                                       << failed << "header" << header;
                    error = DeviceManager::tr("couldn't export the device's log files");
                }
            }
            bc.close();
        }
        if (error.isEmpty()) {
            QDir(temp).removeRecursively();
            r.insert(QStringLiteral("files"), filesIn(dir, found));
        } else {
            // The cached copies of the last list, when there are any.
            QDir(dir).removeRecursively();
            QVariantList cached;
            if (QFileInfo::exists(temp)) {
                QDir().rename(temp, dir);
                const auto names = QDir(dir).entryList(QDir::Files, QDir::Name);
                for (const QString &n : names)
                    cached << QVariantMap{{QStringLiteral("filename"), n},
                                          {QStringLiteral("path"), dir + QLatin1Char('/') + n}};
            }
            r.insert(QStringLiteral("files"), cached);
            r.insert(QStringLiteral("cached"), !cached.isEmpty());
            r.insert(QStringLiteral("error"), error);
        }
        r.insert(QStringLiteral("dir"), dir);
        done(r);
    });
}

bool DeviceManager::qrAvailable() const
{
#ifdef RL_HAVE_QRENCODE
    return true;
#else
    return false;
#endif
}

QString DeviceManager::uidQrDataUrl(const QString &uid) const
{
#ifdef RL_HAVE_QRENCODE
    const QImage img = qrImage(uid, 300);
    if (img.isNull())
        return {};
    QByteArray png;
    QBuffer buf(&png);
    buf.open(QIODevice::WriteOnly);
    img.save(&buf, "PNG");
    return QStringLiteral("data:image/png;base64,") + QString::fromLatin1(png.toBase64());
#else
    Q_UNUSED(uid);
    return {};
#endif
}

bool DeviceManager::saveUidQr(const QString &uid, const QString &deviceName, const QString &path) const
{
#ifdef RL_HAVE_QRENCODE
    const QImage code = qrImage(uid, 600);
    if (code.isNull())
        return false;
    QImage img(code.width(), code.height() + 120, QImage::Format_RGB32);
    img.fill(Qt::white);
    QPainter p(&img);
    p.drawImage(0, 0, code);
    QFont f = p.font();
    f.setPixelSize(36);
    p.setFont(f);
    p.setPen(Qt::black);
    p.drawText(QRect(0, code.height(), img.width(), 60), Qt::AlignCenter, deviceName);
    f.setPixelSize(28);
    p.setFont(f);
    p.drawText(QRect(0, code.height() + 55, img.width(), 50), Qt::AlignCenter, uid);
    p.end();
    QString file = path;
    if (file.startsWith(QLatin1String("file://")))
        file = QUrl(file).toLocalFile();
    return img.save(file, "PNG");
#else
    Q_UNUSED(uid);
    Q_UNUSED(deviceName);
    Q_UNUSED(path);
    return false;
#endif
}

} // namespace rl
