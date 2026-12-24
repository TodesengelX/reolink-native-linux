// Firmware upgrade and auto update.
// The latest-firmware lookup is Reolink's server (apis.reolink.com, no
// account); a local .pak takes the same upload path.
#include "DeviceManager.h"
#include "device/BcJobSession.h"
#include "core/Log.h"
#include "protocol/BaichuanControl.h"
#include "protocol/BaichuanFeatures.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QElapsedTimer>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QStandardPaths>
#include <QThread>
#include <QtConcurrent/QtConcurrent>

namespace rl {

namespace {
QString romLanguage()
{
    const QLocale l = QLocale::system();
    if (l.language() == QLocale::Chinese)
        return l.script() == QLocale::TraditionalChineseScript ? QStringLiteral("zhHant") : QStringLiteral("zhHans");
    return l.name().section(QLatin1Char('_'), 0, 0);
}
} // namespace

QString DeviceManager::firmwareCacheDir() const
{
    return QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/firmware");
}

void DeviceManager::firmwareCancel()
{
    m_fwCancel = true;
    if (m_fwReply)
        m_fwReply->abort();
}

void DeviceManager::firmware(int row, const QString &action, const QVariantMap &args)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    // "tag" comes back in every result so each caller knows its own.
    const QVariant tag = args.value(QStringLiteral("tag"));
    auto done = [this, ref = rowRef(row), action, tag](QVariantMap r) {
        r.insert(QStringLiteral("tag"), tag);
        postToRow(ref, [this, action, r](int row) {
            // New firmware, new abilities: the shared control session logs
            // in afresh before its next read.
            if ((action == QLatin1String("upload") || action == QLatin1String("waitVersion"))
                && r.value(QStringLiteral("ok")).toBool())
                invalidateControlSession(m_entries.at(row).rec.id, true);
            emit firmwareDone(row, action, r);
        });
    };
    auto progress = [this, ref = rowRef(row)](const QString &stage, double f) {
        postToRow(ref, [this, stage, f](int row) { emit firmwareProgress(row, stage, f); });
    };
    BaichuanControl::Params p;
    p.host = e.rec.addr;
    p.username = e.rec.username;
    p.password = e.password;
    // 1: the host itself (an NVR's page, or a standalone camera); >= 0: a
    // camera behind the NVR / hub, upgraded through the host.
    const int ch = args.value(QStringLiteral("channel"), -1).toInt();
    m_fwCancel = false;

    if (action == QLatin1String("info")) {
        const QString knownUid = e.uid.section(QLatin1Char('_'), 0, 0);
        runHostJob(row, false, p, [ch, knownUid, done](BcJobSession &bc) {
            QVariantMap r;
            if (!bc.open()) {
                r.insert(QStringLiteral("error"), DeviceManager::tr("couldn't connect to the device"));
            } else {
                // Channel >= 0 reads 318 on it, else 80.
                quint16 status = 0;
                r = bcfeatures::parseFirmwareInfo(ch >= 0 ? bc.transact(318, ch, QByteArray(), &status)
                                                          : bc.transact(80, -1, QByteArray(), &status));
                // The camera's own on a channel, else the host's (cmd 114).
                QString uid = ch >= 0 ? knownUid : QString();
                if (uid.isEmpty() && ch < 0) {
                    const QByteArray x = bc.get(114, -1);
                    const int s = x.indexOf("<uid>"), t = x.indexOf("</uid>", s);
                    if (s >= 0 && t > s)
                        uid = QString::fromUtf8(x.mid(s + 5, t - s - 5).trimmed());
                }
                r.insert(QStringLiteral("uid"), uid);
                if (r.value(QStringLiteral("firmwareVer")).toString().isEmpty())
                    r.insert(QStringLiteral("error"), DeviceManager::tr("the device didn't report its firmware version"));
                bc.close();
            }
            done(r);
        });
        return;
    }

    if (action == QLatin1String("check")) {
        // With an empty build answers nothing.
        const QString uid = args.value(QStringLiteral("uid")).toString();
        const QString build = args.value(QStringLiteral("build")).toString().trimmed();
        if (uid.isEmpty() || build.isEmpty()) {
            done({{QStringLiteral("found"), false}});
            return;
        }
        if (!m_fwNam)
            m_fwNam = new QNetworkAccessManager(this);
        const QString scene = args.value(QStringLiteral("scene"), QStringLiteral("passive_upgrade")).toString();
        QNetworkRequest req(bcfeatures::latestRomUrl(uid, build, scene, romLanguage()));
        req.setTransferTimeout(20000);
        QNetworkReply *reply = m_fwNam->get(req);
        connect(reply, &QNetworkReply::finished, this, [reply, done] {
            reply->deleteLater();
            QVariantMap r;
            if (reply->error() != QNetworkReply::NoError) {
                qCWarning(lcProto) << "firmware lookup failed" << reply->errorString();
                r.insert(QStringLiteral("error"), reply->errorString());
            } else {
                const QVariantMap fw = bcfeatures::parseLatestRom(reply->readAll());
                r.insert(QStringLiteral("found"), !fw.isEmpty());
                if (!fw.isEmpty())
                    r.insert(QStringLiteral("newFirmware"), fw);
            }
            done(r);
        });
        return;
    }

    if (action == QLatin1String("download")) {
        const QUrl url(args.value(QStringLiteral("url")).toString());
        QString name = QFileInfo(args.value(QStringLiteral("name")).toString()).fileName();
        if (name.isEmpty())
            name = QFileInfo(url.path()).fileName();
        if (!url.isValid() || url.scheme() != QLatin1String("https") || name.isEmpty()) {
            done({{QStringLiteral("error"), tr("Download failed.")}});
            return;
        }
        QDir().mkpath(firmwareCacheDir());
        const QString path = firmwareCacheDir() + QLatin1Char('/') + name;
        auto *file = new QFile(path + QStringLiteral(".part"), this);
        if (!file->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            delete file;
            done({{QStringLiteral("error"), tr("Download failed.")}});
            return;
        }
        if (!m_fwNam)
            m_fwNam = new QNetworkAccessManager(this);
        QNetworkRequest req(url);
        req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
        req.setTransferTimeout(60000);
        QNetworkReply *reply = m_fwNam->get(req);
        m_fwReply = reply;
        connect(reply, &QNetworkReply::readyRead, this, [reply, file] { file->write(reply->readAll()); });
        connect(reply, &QNetworkReply::downloadProgress, this, [progress](qint64 got, qint64 total) {
            if (total > 0)
                progress(QStringLiteral("download"), double(got) / double(total));
        });
        const qint64 expect = args.value(QStringLiteral("size")).toLongLong();
        connect(reply, &QNetworkReply::finished, this, [reply, file, path, expect, done] {
            reply->deleteLater();
            file->write(reply->readAll());
            file->close();
            const bool ok = reply->error() == QNetworkReply::NoError && file->size() > 0
                            && (expect <= 0 || file->size() == expect);
            if (!ok) {
                qCWarning(lcProto) << "firmware download failed" << reply->errorString() << file->size()
                                   << "expected" << expect;
                file->remove();
            } else {
                QFile::remove(path);
                file->rename(path);
            }
            file->deleteLater();
            done(ok ? QVariantMap{{QStringLiteral("path"), path}}
                    : QVariantMap{{QStringLiteral("error"), DeviceManager::tr("Download failed.")}});
        });
        return;
    }

    if (action == QLatin1String("upload")) {
        // upgradeFirmware({fileName, reset:false, fileSize, strategy}), 2/3.
        if (!e.isAdmin) {
            done({{QStringLiteral("error"), tr("requires an administrator account")}});
            return;
        }
        const QString path = args.value(QStringLiteral("path")).toString();
        const bool speedControl = args.value(QStringLiteral("speedControl")).toBool();
        const bool removeAfter = args.value(QStringLiteral("removeAfter")).toBool();
        const quint64 bits = ch >= 0 ? (quint64(1) << ch) : 0;
        m_writes.enqueue(e.rec.id, [this, p, path, speedControl, removeAfter, bits,
                                    done, progress] {
            QVariantMap r;
            // The queue runs writes during teardown; a firmware transfer
            // isn't started then.
            if (m_pending.quitting()) {
                r.insert(QStringLiteral("error"), DeviceManager::tr("Operation failed."));
                done(r);
                return;
            }
            QFile f(path);
            QByteArray data;
            if (f.open(QIODevice::ReadOnly))
                data = f.readAll();
            if (data.isEmpty()) {
                r.insert(QStringLiteral("error"), DeviceManager::tr("couldn't read the firmware file"));
                done(r);
                return;
            }
            BaichuanControl bc(p);
            if (!bc.open()) {
                r.insert(QStringLiteral("error"), DeviceManager::tr("couldn't connect to the device"));
            } else {
                quint16 status = 0;
                int last = -1;
                const bool ok = bc.upgradeFirmware(
                    bcfeatures::upgradeFileInfoBody(path, data.size(), false, bits), data, speedControl, bits != 0,
                    [&](qint64 acked, qint64 total) {
                        const int pct = int(acked * 100 / qMax<qint64>(total, 1));
                        if (pct != last) {
                            last = pct;
                            progress(QStringLiteral("upload"), double(acked) / double(qMax<qint64>(total, 1)));
                        }
                    },
                    &status);
                qCInfo(lcProto) << p.host << "firmware upload" << QFileInfo(path).fileName() << data.size()
                                << "bytes, channelBits" << bits << "speedControl" << speedControl << "ok" << ok
                                << "status" << status;
                r.insert(QStringLiteral("ok"), ok);
                r.insert(QStringLiteral("status"), int(status));
                if (!ok)
                    r.insert(QStringLiteral("code"), bcfeatures::upgradeErrorCode(status));
                bc.close();
                if (ok && removeAfter)
                    QFile::remove(path);
            }
            done(r);
        });
        return;
    }

    if (action == QLatin1String("waitVersion")) {
        // every 5 s reopen the device and read the version until it differs
        // from the old one.
        const QString key = args.value(QStringLiteral("checkType")) == QLatin1String("ai")
                                ? QStringLiteral("aiVersion")
                                : QStringLiteral("firmwareVer");
        const QString old = args.value(QStringLiteral("old")).toString();
        // A sleeping poll, not a write: the global pool, off the feature
        // pool and outside the host write queue.
        m_pending.run([this, p, ch, key, old, done, hostId = e.rec.id] {
            QElapsedTimer t;
            t.start();
            while (t.elapsed() < 300000 && !m_fwCancel) {
                for (int i = 0; i < 50 && !m_fwCancel; ++i)
                    QThread::msleep(100);
                if (m_fwCancel)
                    break;
                BaichuanControl::Params q = p;
                q.connectTimeoutMs = 3000;
                // A session slot of the host while the check is connected.
                HostSessionLimit::Slot slot(&m_sessions, hostId);
                BaichuanControl bc(q);
                if (!bc.open())
                    continue;
                quint16 status = 0;
                const QVariantMap v = bcfeatures::parseFirmwareInfo(
                    ch >= 0 ? bc.transact(318, ch, QByteArray(), &status) : bc.transact(80, -1, QByteArray(), &status));
                bc.close();
                const QString now = v.value(key).toString();
                if (!now.isEmpty() && now != old) {
                    done({{QStringLiteral("ok"), true}, {QStringLiteral("newVersion"), now}});
                    return;
                }
            }
            done({{QStringLiteral("ok"), false}, {QStringLiteral("cancelled"), bool(m_fwCancel)}});
        });
        return;
    }
}

} // namespace rl
