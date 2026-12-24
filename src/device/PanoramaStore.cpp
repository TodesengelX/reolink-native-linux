// PTZ panorama storage and view math.
#include "PanoramaStore.h"

#include "core/Log.h"
#include "protocol/BaichuanPtz.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTemporaryFile>

#include <cmath>

namespace rl {

QString PanoramaKey::toString() const
{
    return QStringLiteral("PanoramaSessionKey(deviceUUID=%1, channelId=%2, subChannelId=%3)")
        .arg(device)
        .arg(channel)
        .arg(subChannel);
}

QString panoramaDeviceName(qint64 hostId)
{
    return QStringLiteral("host%1").arg(hostId);
}

PanoramaStore::PanoramaStore(QString filesDir) : m_filesDir(std::move(filesDir)) {}

QString PanoramaStore::safeDeviceName(const QString &device)
{
    QString name = device.trimmed().isEmpty() ? QStringLiteral("unknown_device") : device;
    static const QRegularExpression unsafe(QStringLiteral("[^A-Za-z0-9._-]"));
    return name.replace(unsafe, QStringLiteral("_"));
}

namespace {
QString sessionRelativePath(const PanoramaKey &key)
{
    return PanoramaStore::safeDeviceName(key.device) + QLatin1Char('/') + QString::number(key.channel)
           + QLatin1Char('/') + QString::number(key.subChannel);
}

QString canonical(const QString &path)
{
    // Works on missing files too. QFileInfo's canonicalFilePath doesn't, so
    // resolve the deepest existing parent.
    QFileInfo fi(path);
    if (fi.exists())
        return fi.canonicalFilePath();
    const QString parent = fi.absolutePath();
    if (parent == path)
        return QDir::cleanPath(fi.absoluteFilePath());
    return canonical(parent) + QLatin1Char('/') + fi.fileName();
}

// Path.startsWith: whole components.
bool pathStartsWith(const QString &path, const QString &base)
{
    return path == base || path.startsWith(base.endsWith(QLatin1Char('/')) ? base : base + QLatin1Char('/'));
}

bool deleteDir(const QString &dir, const QString &reason)
{
    QDir d(dir);
    if (!d.exists())
        return true;
    const bool ok = d.removeRecursively();
    if (!ok)
        qCWarning(lcMedia) << "delete panorama cache failed," << reason << "path=" << dir;
    return ok;
}

std::optional<PanoramaResult> resultFromJson(const QByteArray &bytes)
{
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(bytes, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject())
        return std::nullopt;
    const QJsonObject o = doc.object();
    PanoramaResult r;
    r.imagePath = o.value(QStringLiteral("imagePath")).toString();
    if (r.imagePath.isEmpty())
        return std::nullopt;
    r.width = o.value(QStringLiteral("width")).toInt();
    r.height = o.value(QStringLiteral("height")).toInt();
    r.metadataPath = o.value(QStringLiteral("metadataPath")).toString();
    r.metadataFileSize = o.value(QStringLiteral("metadataFileSize")).toInt();
    r.roiWidth = o.value(QStringLiteral("roiWidth")).toInt();
    r.roiHeight = o.value(QStringLiteral("roiHeight")).toInt();
    return r;
}

QByteArray resultToJson(const PanoramaResult &r)
{
    // A missing metadataPath is left out. The file is ours only.
    QJsonObject o{
        { QStringLiteral("imagePath"), r.imagePath },
        { QStringLiteral("width"), r.width },
        { QStringLiteral("height"), r.height },
        { QStringLiteral("metadataFileSize"), r.metadataFileSize },
        { QStringLiteral("roiWidth"), r.roiWidth },
        { QStringLiteral("roiHeight"), r.roiHeight },
    };
    if (!r.metadataPath.isEmpty())
        o.insert(QStringLiteral("metadataPath"), r.metadataPath);
    return QJsonDocument(o).toJson(QJsonDocument::Indented);
}

QString copyToUniqueFile(const QString &source, const QString &dir, const QString &prefix,
                         const QString &suffix)
{
    QTemporaryFile tmp(dir + QLatin1Char('/') + prefix + QStringLiteral("XXXXXXXXXX") + suffix);
    tmp.setAutoRemove(false);
    if (!tmp.open())
        return {};
    const QString target = tmp.fileName();
    tmp.close();
    QFile::remove(target);
    if (!QFile::copy(source, target)) {
        QFile::remove(target);
        qCWarning(lcMedia) << "copy panorama result file failed, source=" << source << "target=" << target;
        return {};
    }
    return target;
}
} // namespace

QString PanoramaStore::resultRootDir() const { return m_filesDir + QStringLiteral("/panorama"); }
QString PanoramaStore::processRootDir() const { return m_filesDir + QStringLiteral("/panorama_process"); }

QString PanoramaStore::resultSessionDir(const PanoramaKey &key) const
{
    return resultRootDir() + QLatin1Char('/') + sessionRelativePath(key);
}

QString PanoramaStore::processSessionBaseDir(const PanoramaKey &key) const
{
    return processRootDir() + QLatin1Char('/') + sessionRelativePath(key);
}

QString PanoramaStore::resultDeviceDir(const QString &device) const
{
    return resultRootDir() + QLatin1Char('/') + safeDeviceName(device);
}

QString PanoramaStore::processDeviceDir(const QString &device) const
{
    return processRootDir() + QLatin1Char('/') + safeDeviceName(device);
}

QString PanoramaStore::resultChannelDir(const QString &device, int channel) const
{
    return resultDeviceDir(device) + QLatin1Char('/') + QString::number(channel);
}

QString PanoramaStore::processChannelDir(const QString &device, int channel) const
{
    return processDeviceDir(device) + QLatin1Char('/') + QString::number(channel);
}

QString PanoramaStore::prepareProcessSessionDir(const PanoramaKey &key, qint64 token) const
{
    const QString base = processSessionBaseDir(key);
    if (QDir(base).exists() && !QDir(base).removeRecursively()) {
        qCWarning(lcMedia) << "prepare panorama process directory failed, key=" << key.toString();
        return {};
    }
    const QString dir = base + QLatin1Char('/') + QString::number(token);
    if (!QDir().mkpath(dir))
        return {};
    return dir;
}

bool PanoramaStore::isProcessSessionDir(const PanoramaKey &key, const QString &processDir) const
{
    const QString base = canonical(processSessionBaseDir(key));
    const QString dir = canonical(processDir);
    return dir != base && pathStartsWith(dir, base);
}

bool PanoramaStore::isProcessFile(const PanoramaKey &key, const QString &processDir, const QString &file) const
{
    return isProcessSessionDir(key, processDir) && pathStartsWith(canonical(file), canonical(processDir));
}

bool PanoramaStore::deleteProcessSessionDir(const PanoramaKey &key, const QString &processDir) const
{
    if (!isProcessSessionDir(key, processDir)) {
        qCWarning(lcMedia) << "delete panorama process directory rejected, key=" << key.toString()
                         << "path=" << processDir;
        return false;
    }
    return deleteDir(processDir, QStringLiteral("process key=") + key.toString());
}

std::optional<PanoramaResult> PanoramaStore::read(const PanoramaKey &key) const
{
    QFile f(resultSessionDir(key) + QStringLiteral("/result.json"));
    if (!f.exists() || !f.open(QIODevice::ReadOnly))
        return std::nullopt;
    auto r = resultFromJson(f.readAll());
    if (!r) {
        qCWarning(lcMedia) << "read panorama result failed:" << f.fileName();
        return std::nullopt;
    }
    if (!QFileInfo::exists(r->imagePath)) {
        qCInfo(lcMedia) << "read panorama result ignored, image not exists:" << r->imagePath;
        return std::nullopt;
    }
    if (r->width <= 0 || r->height <= 0) {
        // The picture's bounds, at least 0.
        const QSize s = QImageReader(r->imagePath).size();
        r->width = qMax(0, s.width());
        r->height = qMax(0, s.height());
    }
    return r;
}

std::optional<PanoramaResult> PanoramaStore::commit(const PanoramaKey &key, const QString &processDir,
                                                    const PanoramaResult &staged, QString *error) const
{
    auto fail = [error](const QString &message) -> std::optional<PanoramaResult> {
        if (error)
            *error = message;
        qCWarning(lcMedia) << "commit generated panorama result failed:" << message;
        return std::nullopt;
    };
    QStringList files;
    if (!staged.imagePath.trimmed().isEmpty())
        files << staged.imagePath;
    if (!staged.metadataPath.trimmed().isEmpty())
        files << staged.metadataPath;
    if (files.isEmpty())
        return fail(QStringLiteral("generated panorama result is outside process directory"));
    for (const QString &f : std::as_const(files))
        if (!isProcessFile(key, processDir, f))
            return fail(QStringLiteral("generated panorama result is outside process directory"));

    if (!QFileInfo(staged.imagePath).isFile())
        return fail(QStringLiteral("staged panorama image is missing: ") + staged.imagePath);
    const bool hasMeta = !staged.metadataPath.trimmed().isEmpty();
    if (hasMeta && !QFileInfo(staged.metadataPath).isFile())
        return fail(QStringLiteral("staged panorama metadata is missing: ") + staged.metadataPath);
    const QString dir = resultSessionDir(key);
    if (!QDir().mkpath(dir))
        return fail(QStringLiteral("create panorama result directory failed: ") + dir);

    QStringList copied;
    auto rollback = [&copied] {
        for (const QString &c : std::as_const(copied))
            QFile::remove(c);
    };
    PanoramaResult out = staged;
    out.imagePath = copyToUniqueFile(staged.imagePath, dir, QStringLiteral("panorama_result_"),
                                     QStringLiteral(".jpg"));
    if (out.imagePath.isEmpty())
        return fail(QStringLiteral("copy panorama result file failed"));
    copied << out.imagePath;
    out.metadataPath.clear();
    out.metadataFileSize = 0;
    if (hasMeta) {
        out.metadataPath = copyToUniqueFile(staged.metadataPath, dir, QStringLiteral("panorama_metadata_"),
                                            QStringLiteral(".json"));
        if (out.metadataPath.isEmpty()) {
            rollback();
            return fail(QStringLiteral("copy panorama result file failed"));
        }
        copied << out.metadataPath;
        out.metadataFileSize = int(QFileInfo(out.metadataPath).size());
    }

    // write: result.json through a temp file, then the old result's files go.
    const QString recordPath = dir + QStringLiteral("/result.json");
    std::optional<PanoramaResult> previous;
    {
        QFile old(recordPath);
        if (old.open(QIODevice::ReadOnly))
            previous = resultFromJson(old.readAll());
    }
    QSaveFile record(recordPath);
    if (!record.open(QIODevice::WriteOnly) || record.write(resultToJson(out)) < 0 || !record.commit()) {
        rollback();
        return fail(QStringLiteral("write panorama result record failed: ") + recordPath);
    }
    if (previous) {
        const QStringList keep{ QFileInfo(out.imagePath).absoluteFilePath(),
                                hasMeta ? QFileInfo(out.metadataPath).absoluteFilePath() : QString() };
        for (const QString &p : { previous->imagePath, previous->metadataPath }) {
            if (p.trimmed().isEmpty())
                continue;
            const QFileInfo fi(p);
            if (fi.exists() && !keep.contains(fi.absoluteFilePath()) && fi.isFile())
                QFile::remove(p);
        }
    }
    return out;
}

bool PanoramaStore::deleteSession(const PanoramaKey &key) const
{
    return deleteDir(resultSessionDir(key), QStringLiteral("key=") + key.toString());
}

bool PanoramaStore::deleteDevice(const QString &device) const
{
    const bool results = deleteDir(resultDeviceDir(device), QStringLiteral("device=") + device);
    const bool process = deleteDir(processDeviceDir(device), QStringLiteral("process device=") + device);
    return results && process;
}

bool PanoramaStore::deleteChannel(const QString &device, int channel) const
{
    // Both the results and the work folders of every lens below
    // <device>/<channel>.
    const QString tag = QStringLiteral("device=%1 channel=%2").arg(device).arg(channel);
    const bool results = deleteDir(resultChannelDir(device, channel), tag);
    const bool process = deleteDir(processChannelDir(device, channel), QStringLiteral("process ") + tag);
    return results && process;
}

PanoramaDisplayLayout panoramaDisplayLayout(double viewW, double viewH, int sourceW, int sourceH)
{
    PanoramaDisplayLayout l;
    if (viewW <= 0 || viewH <= 0 || sourceW <= 0 || sourceH <= 0)
        return l;
    const double ratio = double(float(sourceW) / float(sourceH));
    const double atHeight = viewH * ratio;
    const double overflow = atHeight - viewW;
    if (overflow > 0 && overflow <= 150.0) {
        l.displayWidth = viewW;
        l.displayHeight = qMin(viewW / ratio, viewH);
        l.scrollable = false;
    } else {
        l.displayWidth = qMax(atHeight, 1.0);
        l.displayHeight = viewH;
        l.scrollable = overflow > 150.0;
    }
    l.maxScroll = l.scrollable ? qMax(l.displayWidth - viewW, 0.0) : 0.0;
    l.baseLeft = l.scrollable ? 0.0 : (viewW - l.displayWidth) / 2.0;
    l.baseTop = (viewH - l.displayHeight) / 2.0;
    l.valid = true;
    return l;
}

std::optional<PanoramaLocationPoint> panoramaLocationPoint(double x, double y, double displayW,
                                                           double displayH, QSize source, QSize roi)
{
    if (displayW <= 0 || displayH <= 0 || source.width() <= 0 || source.height() <= 0)
        return std::nullopt;
    // Worked out in floats
    const float fx = float(qBound(0.0, x, displayW));
    const float fy = float(qBound(0.0, y, displayH));
    const int px = qBound(0, int(std::floor(fx / float(displayW) * float(source.width()) + 0.5f)),
                          source.width() - 1);
    const int py = qBound(0, int(std::floor(fy / float(displayH) * float(source.height()) + 0.5f)),
                          source.height() - 1);
    const int w = roi.width() > 0 ? roi.width() : source.height();
    const int h = roi.height() > 0 ? roi.height() : source.height();
    return PanoramaLocationPoint{ px - w / 2, py - h / 2, w, h };
}

QString panoramaBusyState(int taskStatus, bool localSession)
{
    switch (taskStatus) {
    case bcptz::TaskSelfChecking:
        return {}; // The calibration busy state, not ours
    case bcptz::TaskPanoramaSelfChecking:
        return localSession ? QStringLiteral("selfChecking") : QStringLiteral("thirdParty");
    case bcptz::TaskPanoramaGenerating:
        return localSession ? QStringLiteral("generating") : QStringLiteral("thirdParty");
    default:
        return localSession ? QStringLiteral("generating") : QString();
    }
}

} // namespace rl
