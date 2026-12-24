// DeviceManager: PTZ preset editing and patrol over Baichuan, split out of
// DeviceManager.cpp.
// When the lens keeps preset pictures, upload the shown frame as
// "preset_<id>" (JPEG quality 50, cmd 420 on the channel); then, when the
// lens patrols, put the preset into the patrol or take it out (edit, cmd 20).
// - Rename: cmd 19 with no command, the name, and the preset's own image name
//   (or "preset_<id>").
// - Patrol start / stop: cmd 18 startPatrol / stopPatrol, patrol 0.
// - Focus area of a preset / the home position: load = cmd 707 (its <range>
//   bounds the area's size), the preset (cmd 190) or home record (cmd 332),
//   and the picture by name (cmd 421: the preset's image name or
//   "preset_<id>", the home's "guard"); save = cmd 19 with no command and the
//   preset's name and image name as read, or cmd 331 with the home record as
//   read; both with the new mode and rect.
#include "DeviceManager.h"
#include "device/BcJobSession.h"
#include "DeviceImage.h"
#include "NativePtzLink.h"
#include "core/Log.h"
#include "core/Paths.h"
#include "protocol/BaichuanControl.h"
#include "protocol/BaichuanFeatures.h"
#include "protocol/BaichuanPtz.h"
#include "protocol/ReolinkApi.h"
#include "protocol/ReolinkHttpClient.h"

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QSet>
#include <QtConcurrent/QtConcurrent>

namespace rl {

namespace {
// The lens presets and patrol live on: on a dual-lens channel the steered
// lens when it has presets, else the first that does (the X16's PTZ lens);
// -1 = the channel itself.
template <class Entry>
int presetLens(const Entry &e)
{
    const auto &lenses = e.caps.lensPtz;
    if (lenses.size() < 2)
        return -1;
    if (e.ptzLens >= 0 && e.ptzLens < lenses.size() && lenses.at(e.ptzLens).preset)
        return e.ptzLens;
    for (int i = 0; i < lenses.size(); ++i)
        if (lenses.at(i).preset)
            return i;
    return -1;
}

template <class Entry>
bool presetImages(const Entry &e)
{
    const int lens = presetLens(e);
    return lens >= 0 ? e.caps.lensPtz.at(lens).presetImage : e.caps.ptzPresetImage;
}

template <class Entry>
bool presetPatrol(const Entry &e)
{
    const int lens = presetLens(e);
    return lens >= 0 ? e.caps.lensPtz.at(lens).patrol : e.caps.ptzPatrol;
}

template <class Entry>
BaichuanControl::Params presetParams(const Entry &e)
{
    BaichuanControl::Params p;
    p.host = e.rec.addr;
    p.username = e.rec.username;
    p.password = e.password;
    p.subChannel = presetLens(e);
    return p;
}

QString imageNameFor(int presetId)
{
    return QStringLiteral("preset_%1").arg(presetId);
}

// Patrol routes after `edit`, each written back when it changed (cmd 64, then
// 20 per route). `patrolId` -1 = every route the device lists, else that one
// (but the X16 took a route 1 the same way and lists it, and drops it again
// once written with no stop and enable 0, checked 12-11). True when nothing
// needed writing or every write took.
bool editCruise(BcRpc &bc, int channel, int patrolId,
                const std::function<bool(bcptz::Cruise &)> &edit)
{
    quint16 st = 0;
    const QByteArray reply = bc.transact(bcptz::kCmdCruiseRead, channel, {}, &st);
    if (st != 200 || !reply.contains("<PtzCruise"))
        return false;
    QVector<bcptz::Cruise> routes = bcptz::parseCruises(reply);
    if (patrolId >= 0) {
        QVector<bcptz::Cruise> one;
        for (const auto &c : routes)
            if (c.patrolId == patrolId)
                one.append(c);
        if (one.isEmpty()) {
            // A new route: the reply's header fields, every slot -1.
            bcptz::Cruise fresh;
            const bcptz::Cruise first = bcptz::parseCruise(reply);
            fresh.ok = true;
            fresh.intervalTime = first.intervalTime;
            fresh.maxKeyPosCount = first.maxKeyPosCount;
            fresh.defSchedule = first.defSchedule;
            fresh.patrolId = patrolId;
            fresh.name = QString::number(patrolId + 1);
            one.append(fresh);
        }
        routes = one;
    }
    bool ok = !routes.isEmpty() || patrolId < 0;
    for (bcptz::Cruise &c : routes) {
        if (!edit(c))
            continue;
        bc.transact(bcptz::kCmdCruiseSet, channel, bcptz::buildCruise(channel, c), &st);
        qCInfo(lcProto) << "PTZ patrol" << c.patrolId << "write ch" << channel << "status" << st;
        ok = ok && st == 200;
    }
    return ok;
}

QString refused(quint16 status)
{
    return status ? QObject::tr("device refused (status %1)").arg(status)
                  : QObject::tr("couldn't reach the device's native port");
}
} // namespace

void DeviceManager::ptzPresetSave(int row, int presetId, const QString &name, bool addToPatrol)
{
    const QString label = QStringLiteral("SetPtzPreset");
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    const int ch = e.channel;
    if (!ptzLinkFor(row)) {
        // HTTP-only: SetPtzPreset saves the view (no picture, no patrol).
        runPtzCommand(row, label, api::setPtzPreset(ch, presetId, true, name));
        return;
    }
    if (presetId < 0 || presetId > 63) {
        emit ptzCommandDone(row, label, false, tr("Operation failed."));
        return;
    }
    // The card's picture, saved by the pane just before; the device gets it
    // no taller than 150 px at JPEG quality 50.
    QByteArray jpeg;
    if (presetImages(e)) {
        QImage frame(ptzPresetImagePath(row, presetId));
        if (!frame.isNull()) {
            if (frame.height() > 150)
                frame = frame.scaledToHeight(150, Qt::SmoothTransformation);
            QBuffer buf(&jpeg);
            buf.open(QIODevice::WriteOnly);
            frame.save(&buf, "JPG", 50);
        }
    }
    const bool patrol = presetPatrol(e);
    const BaichuanControl::Params p = presetParams(e);
    m_writes.enqueue(e.rec.id, [this, ref = rowRef(row), label, p, ch, presetId, name, jpeg, patrol, addToPatrol] {
        bool ok = false;
        QString error = tr("couldn't reach the device's native port");
        BaichuanControl bc(p);
        if (bc.open()) {
            const QString image = imageNameFor(presetId);
            if (!jpeg.isEmpty()) {
                // The picture is the channel's.
                bc.setSubChannel(-1);
                quint16 st = 0;
                const bool sent = bc.uploadBinary(
                    420, ch, bcfeatures::importImageBody(ch, jpeg.size(), image), jpeg, {}, &st,
                    [](int extLen) { return 0x2ec8 - extLen; });
                qCInfo(lcProto) << p.host << "preset image" << image << jpeg.size() << "bytes sent"
                                << sent << "status" << st;
                bc.setSubChannel(p.subChannel);
                // Follows even when the picture didn't go.
            }
            quint16 st = 0;
            // Sends it only when the lens keeps pictures.
            bc.transact(bcptz::kCmdPresetGo, ch,
                        bcptz::presetMarkXml(ch, presetId, name, jpeg.isEmpty() ? QString() : image, false),
                        &st);
            ok = st == 200;
            error = refused(st);
            qCInfo(lcProto) << p.host << "preset save ch" << ch << "lens" << p.subChannel << "id"
                            << presetId << "status" << st;
            if (ok && patrol) {
                const bool cruiseOk = editCruise(bc, ch, 0, [&](bcptz::Cruise &c) {
                    return addToPatrol ? bcptz::cruiseAddPreset(c, presetId)
                                       : bcptz::cruiseKeepPresets(c, [presetId](int id) { return id != presetId; });
                });
                if (!cruiseOk) {
                    ok = false;
                    error = tr("saved, but the patrol couldn't be updated");
                }
            }
            bc.close();
        }
        postToRow(ref, [this, label, ok, error](int row) {
            emit ptzCommandDone(row, label, ok, ok ? QString() : error);
        });
    });
}

void DeviceManager::ptzPresetRename(int row, int presetId, const QString &name, const QString &imageName)
{
    const QString label = QStringLiteral("SetPtzPreset");
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    if (!ptzLinkFor(row)) {
        runPtzCommand(row, label, api::setPtzPreset(e.channel, presetId, true, name));
        return;
    }
    const int ch = e.channel;
    // The preset's image name, sent when the lens keeps pictures.
    const QString image = presetImages(e) ? (imageName.isEmpty() ? imageNameFor(presetId) : imageName)
                                          : QString();
    const BaichuanControl::Params p = presetParams(e);
    runHostJob(row, true, p, [this, ref = rowRef(row), label, p, ch, presetId, name, image](BcJobSession &bc) {
        quint16 st = 0;
        if (bc.open()) {
            bc.transact(bcptz::kCmdPresetGo, ch, bcptz::presetMarkXml(ch, presetId, name, image, true), &st);
            qCInfo(lcProto) << p.host << "preset rename ch" << ch << "id" << presetId << "status" << st;
            bc.close();
        }
        const bool ok = st == 200;
        const QString error = refused(st);
        postToRow(ref, [this, label, ok, error](int row) {
            emit ptzCommandDone(row, label, ok, ok ? QString() : error);
        });
    });
}

void DeviceManager::ptzPresetDelete(int row, int presetId)
{
    const QString label = QStringLiteral("SetPtzPreset");
    if (row < 0 || row >= m_entries.size())
        return;
    QFile::remove(ptzPresetImagePath(row, presetId));
    const Entry &e = m_entries.at(row);
    if (!ptzLinkFor(row)) {
        runPtzCommand(row, label, api::setPtzPreset(e.channel, presetId, false));
        return;
    }
    const int ch = e.channel;
    const bool patrol = presetPatrol(e);
    const BaichuanControl::Params p = presetParams(e);
    runHostJob(row, true, p, [this, ref = rowRef(row), label, p, ch, presetId, patrol](BcJobSession &bc) {
        bool ok = false;
        QString error = tr("couldn't reach the device's native port");
        if (bc.open()) {
            quint16 st = 0;
            bc.transact(bcptz::kCmdPresetGo, ch, bcptz::presetDeleteXml(ch, presetId), &st);
            ok = st == 200;
            error = refused(st);
            qCInfo(lcProto) << p.host << "preset delete ch" << ch << "id" << presetId << "status" << st;
            if (ok && patrol) {
                // Keep only presets that still exist (the fresh list, cmd
                // 190).
                const QVariantList left = bcptz::presetsState(bc.transact(bcptz::kCmdPresetList, ch, {}, &st))
                                              .value(QStringLiteral("PtzPreset"))
                                              .toList();
                QSet<int> valid;
                for (const QVariant &v : left)
                    valid.insert(v.toMap().value(QStringLiteral("id")).toInt());
                valid.remove(presetId);
                if (!editCruise(bc, ch, -1, [&](bcptz::Cruise &c) {
                        return bcptz::cruiseKeepPresets(c, [&valid](int id) { return valid.contains(id); });
                    })) {
                    ok = false;
                    error = tr("deleted, but the patrol couldn't be updated");
                }
            }
            bc.close();
        }
        postToRow(ref, [this, label, ok, error](int row) {
            emit ptzCommandDone(row, label, ok, ok ? QString() : error);
        });
    });
}

void DeviceManager::ptzPatrol(int row, int patrolId, bool start)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    const QString op = start ? QStringLiteral("StartPatrol") : QStringLiteral("StopPatrol");
    const int ch = e.channel;
    const auto http = ptzHttpFor(row);
    if (!ptzLinkFor(row)) {
        runPtzCommand(row, op, api::ptzCtrl(ch, op, 32, patrolId));
        return;
    }
    const int lens = presetLens(e);
    runPtzJob(row, [this, ref = rowRef(row), op, ch, lens, start, patrolId, http](NativePtzLink *link) {
        QString error;
        bool ok = false;
        if (link) {
            const NativePtzLink::Reply r =
                link->call(bcptz::kCmdControl, ch, bcptz::patrolControlXml(ch, start, patrolId), lens);
            ok = r.ok();
            if (!ok)
                error = r.sent ? tr("device refused (status %1)").arg(r.status)
                               : tr("no answer over the native protocol");
        }
        if (!ok && http) {
            const auto res = http->call(Json::array({api::ptzCtrl(ch, op, 32, patrolId)}));
            ok = res.transportOk && !res.results.isEmpty() && res.results.first().ok;
        }
        if (!ok)
            qCWarning(lcProto) << "PTZ" << op << "failed:" << error;
        postToRow(ref, [this, op, ok, error](int row) { emit ptzCommandDone(row, op, ok, error); });
    });
}

void DeviceManager::ptzPatrolSave(int row, int patrolId, const QVariantList &stops)
{
    const QString label = QStringLiteral("SetPtzCruise");
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    if (!ptzLinkFor(row) || !presetPatrol(e)) {
        emit ptzCommandDone(row, label, false, tr("Operation failed."));
        return;
    }
    // Dwell 1..300 s, speed one of four steps.
    QVector<bcptz::Cruise::Stop> route;
    for (const QVariant &v : stops) {
        const QVariantMap m = v.toMap();
        bcptz::Cruise::Stop s;
        s.presetId = m.value(QStringLiteral("id")).toInt();
        s.dwellTime = qBound(1, m.value(QStringLiteral("dwellTime"), 10).toInt(), 300);
        const int speed = m.value(QStringLiteral("speed"), 32).toInt();
        s.speed = speed <= 24 ? 16 : speed <= 40 ? 32 : speed <= 56 ? 48 : 64;
        if (s.presetId >= 0 && s.presetId <= 63)
            route.append(s);
    }
    const int ch = e.channel;
    const BaichuanControl::Params p = presetParams(e);
    runHostJob(row, true, p, [this, ref = rowRef(row), label, p, ch, patrolId, route](BcJobSession &bc) {
        bool ok = false;
        QString error = tr("couldn't reach the device's native port");
        if (bc.open()) {
            ok = editCruise(bc, ch, qMax(0, patrolId), [&](bcptz::Cruise &c) {
                const int room = qMin(c.maxKeyPosCount > 0 ? c.maxKeyPosCount : 16, int(bcptz::Cruise::kSlots));
                bcptz::cruiseSetStops(c, route.mid(0, room));
                return true;
            });
            if (!ok)
                error = tr("Operation failed.");
            bc.close();
        }
        postToRow(ref, [this, label, ok, error](int row) {
            emit ptzCommandDone(row, label, ok, ok ? QString() : error);
        });
    });
}

void DeviceManager::ptzPatrolSettings(int row, int patrolId, const QVariantMap &change)
{
    const QString label = QStringLiteral("SetPtzCruise");
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    if (!ptzLinkFor(row) || !presetPatrol(e)) {
        emit ptzCommandDone(row, label, false, tr("Operation failed."));
        return;
    }
    // Sends the read config with the change merged. The interval is the whole
    // record's, so every route carries it; the track flag and the schedule
    // are the route's own (the X16 keeps <trackEnable> per route).
    const bool hasTrack = change.contains(QStringLiteral("mainTrackEnable"));
    const int track = change.value(QStringLiteral("mainTrackEnable")).toBool() ? 1 : 0;
    const bool hasInterval = change.contains(QStringLiteral("intervalTime"));
    const int interval = change.value(QStringLiteral("intervalTime")).toInt();
    const QString table = change.value(QStringLiteral("valueTable")).toString();
    if (!table.isEmpty() && table.size() != 168) {
        emit ptzCommandDone(row, label, false, tr("Operation failed."));
        return;
    }
    const int target = table.isEmpty() && !hasTrack ? -1 : patrolId;
    const int ch = e.channel;
    const BaichuanControl::Params p = presetParams(e);
    const RowRef ref = rowRef(row);
    runHostJob(row, true, p, [=, this](BcJobSession &bc) {
        bool ok = false;
        if (bc.open()) {
            ok = editCruise(bc, ch, target, [&](bcptz::Cruise &c) {
                bool any = false;
                for (const auto &s : c.stops)
                    any = any || s.presetId >= 0;
                if (!any)
                    return false; // the device drops an empty route
                if (hasTrack)
                    c.trackEnable = track;
                if (hasInterval)
                    c.intervalTime = interval;
                if (!table.isEmpty())
                    c.valueTable = table;
                return true;
            });
            bc.close();
        }
        postToRow(ref, [this, label, ok](int row) {
            emit ptzCommandDone(row, label, ok, ok ? QString() : tr("Operation failed."));
        });
    });
}

void DeviceManager::ptzPatrolDelete(int row, int patrolId)
{
    const QString label = QStringLiteral("SetPtzCruise");
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    if (!ptzLinkFor(row) || !presetPatrol(e) || patrolId < 0) {
        emit ptzCommandDone(row, label, false, tr("Operation failed."));
        return;
    }
    const int ch = e.channel;
    const BaichuanControl::Params p = presetParams(e);
    runHostJob(row, true, p, [this, ref = rowRef(row), label, p, ch, patrolId](BcJobSession &bc) {
        bool ok = false;
        if (bc.open()) {
            // No stop left: the device stops listing the route. Enable
            // stays as read: with no stops AND enable 0 the X16 answers 200
            // but keeps the route as it was (probed on route 1, 12-11).
            ok = editCruise(bc, ch, patrolId, [](bcptz::Cruise &c) {
                bcptz::cruiseSetStops(c, {});
                return true;
            });
            bc.close();
        }
        postToRow(ref, [this, label, ok](int row) {
            emit ptzCommandDone(row, label, ok, ok ? QString() : tr("Operation failed."));
        });
    });
}

namespace {
constexpr int kNoLens = -1;

// The record of `presetId` in a cmd-190 reply's state, or empty.
QVariantMap presetRecord(const QByteArray &reply, int presetId)
{
    const QVariantList list = bcptz::presetsState(reply).value(QStringLiteral("PtzPreset")).toList();
    for (const QVariant &v : list)
        if (v.toMap().value(QStringLiteral("id")).toInt() == presetId)
            return v.toMap();
    return {};
}
} // namespace

void DeviceManager::ptzFocusAreaLoad(int row, const QString &kind, int presetId)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const bool guard = kind == QLatin1String("guard");
    if (!ptzLinkFor(row)) {
        emit ptzFocusAreaLoaded(row, kind, presetId, {{QStringLiteral("ok"), false}});
        return;
    }
    const Entry &e = m_entries.at(row);
    const int ch = e.channel;
    const int lens = presetLens(e);
    QString picture;
    if (guard) {
        const QString dir = Paths::dataDir() + QStringLiteral("/ptz-presets");
        QDir().mkpath(dir);
        picture = dir + QStringLiteral("/%1_%2_guard.jpg").arg(e.rec.id).arg(ch);
    } else {
        picture = ptzPresetImagePath(row, presetId);
    }
    BaichuanControl::Params p = presetParams(e);
    p.subChannel = -1; // pictures are the channel's
    runPtzJob(row, [this, ref = rowRef(row), kind, presetId, guard, ch, lens, picture, p,
                    session = controlSessionFor(row)](NativePtzLink *link) {
        QVariantMap out{{QStringLiteral("ok"), false}};
        QString imageName;
        if (link) {
            // The channel, no lens.
            const auto rr = link->call(bcptz::kCmdAfModeGet, ch, {}, kNoLens);
            const bcptz::AfMode range = rr.ok() ? bcptz::parseAfMode(rr.body) : bcptz::AfMode{};
            QVariantMap rec;
            if (guard) {
                const auto r = link->call(bcptz::kCmdGuardRead, ch);
                rec = r.ok() ? bcptz::guardState(r.body).value(QStringLiteral("PtzGuard")).toMap()
                             : QVariantMap();
                imageName = QStringLiteral("guard");
            } else {
                const auto r = link->call(bcptz::kCmdPresetList, ch, {}, lens);
                rec = r.ok() ? presetRecord(r.body, presetId) : QVariantMap();
                imageName = rec.value(QStringLiteral("imageName")).toString();
                if (imageName.isEmpty())
                    imageName = QStringLiteral("preset_%1").arg(presetId);
            }
            qCInfo(lcProto) << "focus area" << kind << presetId << "ch" << ch << "range status"
                            << rr.status << "record" << !rec.isEmpty();
            if (range.ok && !rec.isEmpty()) {
                const bcptz::FocusArea a = bcptz::focusAreaFrom(rec);
                // Mode 0 -> 0, 1 -> 1, else 2; a rect with no size starts at
                // (0.4, 0.4, 0.2, 0.2).
                const bool sized = a.width > 0 && a.height > 0;
                out = {{QStringLiteral("ok"), true},
                       {QStringLiteral("mode"), a.mode == 0 ? 0 : a.mode == 1 ? 1 : 2},
                       {QStringLiteral("x"), sized ? a.x : 0.4},
                       {QStringLiteral("y"), sized ? a.y : 0.4},
                       {QStringLiteral("width"), sized ? a.width : 0.2},
                       {QStringLiteral("height"), sized ? a.height : 0.2},
                       {QStringLiteral("min"), range.rangeMin},
                       {QStringLiteral("max"), range.rangeMax},
                       {QStringLiteral("image"), QString()}};
            }
        }
        const bool fetch = out.value(QStringLiteral("ok")).toBool() && (guard || !QFile::exists(picture));
        if (!fetch) {
            if (out.value(QStringLiteral("ok")).toBool() && QFile::exists(picture))
                out[QStringLiteral("image")] = picture;
            postToRow(ref, [this, kind, presetId, out](int row) {
                emit ptzFocusAreaLoaded(row, kind, presetId, out);
            });
            return;
        }
        // The picture by name.
        runHostJob(ref.hostId, session, false, p,
                   [this, ref, kind, presetId, out, p, ch, imageName, picture](BcJobSession &bc) mutable {
            bool got = false;
            if (bc.open()) {
                got = downloadDeviceImage(bc, ch, imageName, picture);
                bc.close();
            }
            qCInfo(lcProto) << p.host << "focus area picture" << imageName << "ch" << ch << got;
            if (got)
                out[QStringLiteral("image")] = picture;
            postToRow(ref, [this, kind, presetId, out](int row) {
                emit ptzFocusAreaLoaded(row, kind, presetId, out);
            });
        });
    });
}

void DeviceManager::ptzFocusAreaSave(int row, const QString &kind, int presetId, int mode, double x,
                                     double y, double width, double height)
{
    const QString label = QStringLiteral("SetPtzFocusArea");
    if (row < 0 || row >= m_entries.size())
        return;
    if (!ptzLinkFor(row)) {
        emit ptzCommandDone(row, label, false, tr("device not ready"));
        return;
    }
    const Entry &e = m_entries.at(row);
    const int ch = e.channel;
    const int lens = presetLens(e);
    const bool guard = kind == QLatin1String("guard");
    bcptz::FocusArea area;
    area.mode = qBound(0, mode, 2);
    area.x = qBound(0.0, x, 1.0);
    area.y = qBound(0.0, y, 1.0);
    area.width = qBound(0.0, width, 1.0);
    area.height = qBound(0.0, height, 1.0);
    runPtzJob(row, [this, ref = rowRef(row), label, ch, lens, guard, presetId, area](NativePtzLink *link) {
        NativePtzLink::Reply w;
        if (link && guard) {
            // With the cached home record, rect and mode changed. The current
            // view becomes home too.
            const auto r = link->call(bcptz::kCmdGuardRead, ch);
            const QVariantMap g = r.ok() ? bcptz::guardState(r.body).value(QStringLiteral("PtzGuard")).toMap()
                                         : QVariantMap();
            if (!g.isEmpty())
                w = link->call(bcptz::kCmdGuardSet, ch,
                               bcptz::guardXml(ch, QStringLiteral("setGrd"),
                                               g.value(QStringLiteral("benable")).toInt() != 0,
                                               g.value(QStringLiteral("timeout")).toInt(), true,
                                               g.value(QStringLiteral("imageName")).toString(), area));
            else
                w = r;
        } else if (link) {
            const auto r = link->call(bcptz::kCmdPresetList, ch, {}, lens);
            const QVariantMap rec = r.ok() ? presetRecord(r.body, presetId) : QVariantMap();
            if (!rec.isEmpty())
                w = link->call(bcptz::kCmdPresetGo, ch,
                               bcptz::presetFocusXml(ch, presetId, rec.value(QStringLiteral("name")).toString(),
                                                     rec.value(QStringLiteral("imageName")).toString(), area),
                               lens);
            else
                w = r;
        }
        const bool ok = w.ok();
        const QString error = !link       ? tr("device not ready")
                              : ok        ? QString()
                              : w.sent    ? tr("device refused (status %1)").arg(w.status)
                                          : tr("couldn't reach the device's native port");
        qCInfo(lcProto) << "focus area save" << (guard ? "guard" : "preset") << presetId << "ch" << ch
                        << "mode" << area.mode << "status" << w.status;
        postToRow(ref, [this, label, ok, error](int row) { emit ptzCommandDone(row, label, ok, error); });
    });
}

// Cards show the device's own preset pictures (cmd 421 by image name),
// fetched once into the local thumbnail file.
void DeviceManager::syncPresetImages(int row, const QVariantList &presets)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    if (!presetImages(e))
        return;
    QList<QPair<QString, QString>> wanted; // image name, local path
    for (const QVariant &v : presets) {
        const QVariantMap m = v.toMap();
        const QString image = m.value(QStringLiteral("imageName")).toString();
        const QString path = ptzPresetImagePath(row, m.value(QStringLiteral("id")).toInt());
        if (!image.isEmpty() && !QFile::exists(path))
            wanted.append({image, path});
    }
    if (wanted.isEmpty())
        return;
    BaichuanControl::Params p = presetParams(e);
    p.subChannel = -1; // pictures are the channel's
    const int ch = e.channel;
    runHostJob(row, false, p, [this, ref = rowRef(row), p, ch, wanted](BcJobSession &bc) {
        int got = 0;
        if (bc.open()) {
            for (const auto &w : wanted) {
                QByteArray data;
                bool done = false;
                bc.transactStream(421, ch, bcfeatures::exportImageBody(ch, w.first),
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
                QFile f(w.second);
                if (done && !data.isEmpty() && f.open(QIODevice::WriteOnly | QIODevice::Truncate)
                    && f.write(data) == data.size())
                    ++got;
            }
            bc.close();
        }
        qCInfo(lcProto) << p.host << "preset images ch" << ch << got << "of" << wanted.size();
        if (got > 0)
            postToRow(ref, [this](int row) {
                emit ptzStateLoaded(row, {{QStringLiteral("PresetImages"), true}});
            });
    });
}

} // namespace rl
