// DeviceManager: Alert Training's Sample Events (codecs and wire notes in
// protocol/BaichuanFeaturesAiSample.cpp).
// One query handle is kept per filter (856 start, 857 next until finished,
// 858 stop on leaving or on a filter change). When the connection changes it
// drops the handle and starts again with end = the last loaded sample's time,
// de-duplicating by id. A query handle lives in the session that opened it
// and every call here opens its own, so each page is that restart: one
// session doing start (reverse, end = the last time the caller has), one
// next, then stop.
// Ids de-duplicated, 100 per 859 request. A 404 reply that carries failedIds
// (even empty) fails those and passes the rest of the request; any other
// failure leaves the request's ids unresolved.
// Images: one at a time, 421 with storageType clipFp on channel 0, into a
// per-host cache (removed when the page closes: clearAiSampleImages).
#include "DeviceManager.h"
#include "device/BcJobSession.h"
#include "DeviceImage.h"
#include "core/Log.h"
#include "protocol/BaichuanControl.h"
#include "protocol/BaichuanFeatures.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QSet>
#include <QStandardPaths>
#include <QUrl>
#include <QtConcurrent/QtConcurrent>

namespace rl {

namespace {
QString sampleImageDir(qint64 hostId)
{
    return QStandardPaths::writableLocation(QStandardPaths::CacheLocation)
           + QStringLiteral("/ai-samples/%1").arg(hostId);
}

QString sampleImagePath(qint64 hostId, const QString &boardPath)
{
    const QByteArray h = QCryptographicHash::hash(boardPath.toUtf8(), QCryptographicHash::Sha1).toHex();
    return sampleImageDir(hostId) + QLatin1Char('/') + QString::fromLatin1(h) + QStringLiteral(".jpg");
}

template <class Entry>
BaichuanControl::Params sessionParams(const Entry &e)
{
    BaichuanControl::Params p;
    p.host = e.rec.addr;
    p.username = e.rec.username;
    p.password = e.password;
    return p;
}
} // namespace

void DeviceManager::fetchAiSamples(int row, const QVariantMap &filter)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    if (e.rec.kind == QLatin1String("stream") || !e.primed) {
        emit aiSamplesLoaded(row, {{QStringLiteral("ok"), false}});
        return;
    }
    const BaichuanControl::Params p = sessionParams(e);
    runRead(e.rec.id, [this, ref = rowRef(row), p, filter] {
        QVariantMap out{{QStringLiteral("ok"), false}};
        BaichuanControl bc(p);
        if (bc.open()) {
            QVariantMap q = filter;
            q.remove(QStringLiteral("handle"));
            q.insert(QStringLiteral("order"), QStringLiteral("reverse"));
            quint16 status = 0;
            const QVariantMap started = bcfeatures::parseAiSampleQueryReply(
                bc.transact(856, -1, bcfeatures::buildAiSampleQuery(q), &status));
            const qint64 handle = started.value(QStringLiteral("handle")).toLongLong();
            out[QStringLiteral("startStatus")] = status;
            if (status == 200 && handle >= 1) {
                if (started.contains(QStringLiteral("count")))
                    out[QStringLiteral("count")] = started.value(QStringLiteral("count"));
                const QVariantMap h{{QStringLiteral("handle"), handle}};
                status = 0;
                const QVariantMap page = bcfeatures::parseAiSampleQueryReply(
                    bc.transact(857, -1, bcfeatures::buildAiSampleQuery(h), &status));
                if (status == 200) {
                    out[QStringLiteral("ok")] = true;
                    out[QStringLiteral("samples")] = page.value(QStringLiteral("samples"));
                    out[QStringLiteral("finished")] = page.value(QStringLiteral("finished"), true);
                }
                quint16 stopStatus = 0;
                bc.transact(858, -1, bcfeatures::buildAiSampleQuery(h), &stopStatus);
                if (stopStatus != 200)
                    qCWarning(lcProto) << p.host << "ai sample query stop status" << stopStatus;
            }
            qCInfo(lcProto) << p.host << "ai sample page" << filter << "status" << status << "samples"
                            << out.value(QStringLiteral("samples")).toList().size() << "finished"
                            << out.value(QStringLiteral("finished"));
            bc.close();
        }
        postToRow(ref, [this, out](int row) { emit aiSamplesLoaded(row, out); });
    });
}

void DeviceManager::batchAiSamples(int row, const QStringList &ids, const QString &op)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    QStringList unique;
    QSet<QString> seen;
    for (const QString &id : ids)
        if (!id.isEmpty() && !seen.contains(id)) {
            seen.insert(id);
            unique << id;
        }
    if (e.rec.kind == QLatin1String("stream") || !e.primed || !e.isAdmin || unique.isEmpty()
        || (op != QLatin1String("falseAlarm") && op != QLatin1String("trueAlarm") && op != QLatin1String("delete"))) {
        emit aiSampleBatchDone(row, op, {{QStringLiteral("succeeded"), QStringList()},
                                         {QStringLiteral("failed"), QStringList()},
                                         {QStringLiteral("unresolved"), unique}});
        return;
    }
    const BaichuanControl::Params p = sessionParams(e);
    runHostJob(row, true, p, [this, ref = rowRef(row), p, unique, op](BcJobSession &bc) {
        QStringList succeeded, failed, unresolved;
        if (!bc.open()) {
            unresolved = unique;
        } else {
            for (int i = 0; i < unique.size(); i += 100) {
                const QStringList chunk = unique.mid(i, 100);
                quint16 status = 0;
                const QByteArray reply = bc.transact(859, -1, bcfeatures::buildAiSampleBatch(chunk, op), &status);
                if (status == 200) {
                    succeeded += chunk;
                    continue;
                }
                bool parsed = false;
                const QStringList bad = bcfeatures::parseAiSampleBatchFailed(reply, &parsed);
                qCWarning(lcProto) << p.host << "ai sample batch" << op << "status" << status << "failed ids" << bad;
                if (status == 404 && parsed) {
                    const QSet<QString> badSet(bad.cbegin(), bad.cend());
                    for (const QString &id : chunk)
                        (badSet.contains(id) ? failed : succeeded) << id;
                } else {
                    unresolved += chunk;
                }
            }
            bc.close();
        }
        const QVariantMap out{{QStringLiteral("succeeded"), succeeded},
                              {QStringLiteral("failed"), failed},
                              {QStringLiteral("unresolved"), unresolved}};
        postToRow(ref, [this, op, out](int row) { emit aiSampleBatchDone(row, op, out); });
    });
}

void DeviceManager::fetchAiSampleImages(int row, const QStringList &boardPaths)
{
    if (row < 0 || row >= m_entries.size() || boardPaths.isEmpty())
        return;
    const Entry &e = m_entries.at(row);
    const qint64 hostId = e.rec.id;
    QStringList todo;
    for (const QString &b : boardPaths) {
        if (b.isEmpty())
            continue;
        const QString path = sampleImagePath(hostId, b);
        if (QFile::exists(path) && QFileInfo(path).size() > 0)
            emit aiSampleImageLoaded(row, b, QUrl::fromLocalFile(path).toString());
        else
            todo << b;
    }
    if (todo.isEmpty())
        return;
    if (e.rec.kind == QLatin1String("stream") || !e.primed) {
        for (const QString &b : todo)
            emit aiSampleImageLoaded(row, b, QString());
        return;
    }
    const BaichuanControl::Params p = sessionParams(e);
    runHostJob(row, false, p, [this, ref = rowRef(row), p, hostId, todo](BcJobSession &bc) {
        QDir().mkpath(sampleImageDir(hostId));
        const bool open = bc.open();
        for (const QString &b : todo) {
            const QString path = sampleImagePath(hostId, b);
            QFile::remove(path);
            const bool ok = open && downloadDeviceImage(bc, 0, b, path, QStringLiteral("clipFp"));
            if (!ok)
                qCWarning(lcProto) << p.host << "ai sample image failed" << b;
            const QString url = ok ? QUrl::fromLocalFile(path).toString() : QString();
            postToRow(ref, [this, b, url](int row) { emit aiSampleImageLoaded(row, b, url); });
        }
        if (open)
            bc.close();
    });
}

void DeviceManager::clearAiSampleImages(int row)
{
    if (row < 0 || row >= m_entries.size())
        return;
    QDir(sampleImageDir(m_entries.at(row).rec.id)).removeRecursively();
}

} // namespace rl
