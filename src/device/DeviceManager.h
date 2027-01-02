#pragma once

#include <QElapsedTimer>

#include "core/CredentialStore.h"
#include "core/Database.h"
#include "protocol/BaichuanAlarmReport.h"
#include "protocol/BaichuanFeatures.h"
#include "protocol/BaichuanReplayV2.h"
#include "protocol/ReolinkApi.h"
// Not forward-declared on purpose — see the note by the other forward
// declarations below.
#include "media/StreamPlayer.h"
#include "device/DetectionEdges.h"
#include "device/HostReadQueue.h"
#include "device/NativePtzLink.h"
#include "device/HostWriteQueue.h"
#include "device/PendingJobs.h"
#include "device/PlaybackSearchGate.h"

#include <QAbstractListModel>
#include <QDateTime>
#include <QPointer>

#include <atomic>
#include <QHash>
#include <QPointF>
#include <QSet>
#include <QSize>
#include <QThreadPool>
#include <QTimer>
#include <QMutex>

#include <functional>
#include <tuple>
#include <memory>

class QNetworkAccessManager;
class QNetworkReply;

namespace rl {
// These two are only ever held behind pointers in private members and never
// appear in a signal/slot/Q_INVOKABLE signature, so moc needs nothing from
// them and a forward declaration is right.
// StreamPlayer is different and is INCLUDED above: it appears as a pointer
// parameter of Q_INVOKABLE methods, so moc instantiates Qt's metatype traits
// for rl::StreamPlayer* in its own translation unit.
class BaichuanClient;
class BaichuanControl;
class BcHostSession;
class BcJobSession;
class NativePtzLink;
namespace bc {
class LoginGuard;
}
class PanoramaLink;
class PanoramaSessions;
struct PanoramaKey;
class TalkSession;
class ReolinkHttpClient;
}

namespace rl {

// The device tree behind the sidebar: hosts from the database, exposed to QML.
// Adding a camera/NVR validates it over the HTTP-CGI API on a worker thread
// (Login + GetDevInfo + GetEnc) and fills in name/model/codec. Credentials live
// in the keyring; the in-memory copy (loaded on a worker thread) lets liveUrl()
// build RTSP URLs without blocking the GUI thread on DBus.
class DeviceManager : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(int count READ rowCount NOTIFY countChanged)

public:
    enum Role {
        NameRole = Qt::UserRole + 1,
        AddrRole,
        KindRole,
        ModelRole,
        OnlineRole,
        StatusRole,
        HostIdRole,
        HasPtzRole,
        HasPtzPresetRole,
        HasZoomRole,
        HasAudioRole,
        HasSirenRole,
        HasLightRole,
        LightOnRole,
        LightTypeRole,
        HasLightBrightnessRole,
        HasBatteryRole,
        IsStandaloneRole,
        HasTalkRole,
        IsAdminRole,
        BatteryPercentRole,
        BatteryChargingRole,
        ChannelRole,
        ProblemRole,
        RotationRole,
        TransportRole,
        // A device without video (Wi-Fi repeater, IoT light): no live view.
        NoVideoRole,
        // Privacy Mode (DeviceManagerPrivacyState.cpp): the device list's
        // privacy button, "hide" (none), "on" or "off".
        PrivacyModeRole,
        // The camera is online and in privacy mode (privacyModeOn).
        PrivacyOnRole,
        // What that button does: "privacy", "pir" (the PIR alarm switch) or
        // "hide".
        PrivacyActionRole,
    };

    DeviceManager(Database *db, CredentialStore *credentials, QObject *parent = nullptr);
    // Keyring saves and removals asked for but not done yet: what a forced
    // exit would lose (main's quit watchdog logs it).
    static int pendingKeyringWrites();
    ~DeviceManager() override;

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    // Camera/NVR by IP or hostname. Validates asynchronously; the row appears
    // immediately with status "connecting…".
    // Probe a device WITHOUT persisting anything: the Add Device dialog calls
    // this first so a typo'd address or rejected password becomes an inline
    // error instead of a phantom "connecting…" row. Result via testDeviceResult.
    Q_INVOKABLE void testDevice(const QString &addr, const QString &username,
                                const QString &password, bool https, int port);
    // User-driven revalidation of a host (sidebar "Reconnect").
    Q_INVOKABLE void reconnect(int row);
    // Fix a host's credentials in place (sidebar "Update credentials…"): stores
    // the new username/password and revalidates. Empty password keeps the stored
    // one (username-only fix).
    Q_INVOKABLE void updateCredentials(int row, const QString &username,
                                       const QString &password);
    // Whether `password` is the one this client signs in to the row's host
    // with. The stored password itself never leaves C++.
    Q_INVOKABLE bool checkPassword(int row, const QString &password) const;
    // The account this client signs in to the row's host with.
    Q_INVOKABLE QString loginUserAt(int row) const;
    // Manual view-rotation correction for a camera (degrees, multiples of 90),
    // persisted per hostId:channel. For streams whose rotation our heuristics
    // can't know (hub-attached doorbells and the like) — issue #3.
    Q_INVOKABLE void setRotationOverride(int row, int degrees);

    Q_INVOKABLE void addDevice(const QString &addr, const QString &username,
                               const QString &password, bool https = true, int port = 0);
    // Direct stream URL (rtsp://…, file …) — testing and generic-RTSP escape hatch.
    // Any embedded credentials are stripped to the keyring, not persisted in the DB.
    Q_INVOKABLE void addStreamUrl(const QString &name, const QString &url);
    Q_INVOKABLE void removeDevice(int row);

    // Playable URL for a device row; empty when credentials aren't loaded yet,
    // or while the host's stream login is refused (streamAuthState).
    Q_INVOKABLE QString liveUrl(int row, bool mainStream = true);

    // A stream's login was refused by the device (DeviceManagerStreamAuth.cpp):
    // remembered per host, so no other pane, tab, pop-out, playback, cover,
    // settings read/write or detection poll logs in with the same
    // credentials again. `kind` is StreamPlayer.authKind; 5 (RTSP/HTTP 403)
    // is ignored, it stops only its own stream. Cleared only by a validated
    // login (Reconnect, Update credentials), which emits loginAccepted.
    Q_INVOKABLE void reportStreamAuthRejected(int row, int kind);
    // streamretry::AuthKind: 0 none, 1 password, 2 locked, 3 denied, 4 refused.
    Q_INVOKABLE int streamAuthState(int row) const;
    // Retry on a plain URL entry (no validation to go through): forget the
    // refusal its URL's login met (bc::LoginGuard), so it is tried once more.
    Q_INVOKABLE void resetStreamLogin(int row);

    // GetEnc-declared display size for a channel's main/sub stream (e.g. main
    // 7680x2160). Lets StreamPlayer detect a transmitted-rotated stream by
    // comparing this against the decoded frame size. Invalid if not yet primed.
    Q_INVOKABLE QSize declaredSize(int row, bool mainStream) const;
    Q_INVOKABLE QString nameAt(int row) const;
    Q_INVOKABLE QString transportAt(int row) const
    {
        return row >= 0 && row < m_entries.size() ? m_entries.at(row).rec.transport : QString();
    }
    // Whether startBaichuanLive would open a stream now: the host's password is
    // loaded (a moment after start-up). Before that it does nothing.
    Q_INVOKABLE bool nativeReady(int row) const
    {
        return row >= 0 && row < m_entries.size() && m_entries.at(row).primed
            && m_entries.at(row).rec.kind != QLatin1String("stream");
    }
    Q_INVOKABLE int rowOfHost(qint64 hostId) const { return rowForHostId(hostId); }
    // The exact camera row for a host+channel (an NVR shares a host across cameras).
    Q_INVOKABLE int rowOfHostChannel(qint64 hostId, int channel) const
    {
        for (int i = 0; i < m_entries.size(); ++i)
            if (m_entries.at(i).rec.id == hostId && m_entries.at(i).channel == channel)
                return i;
        return rowForHostId(hostId);
    }
    // Every camera row on a host, in channel order (an NVR's channels).
    Q_INVOKABLE QVariantList rowsOfHost(qint64 hostId) const
    {
        QList<QPair<int, int>> found;
        for (int i = 0; i < m_entries.size(); ++i)
            if (m_entries.at(i).rec.id == hostId)
                found.append({m_entries.at(i).channel, i});
        std::sort(found.begin(), found.end());
        QVariantList rows;
        for (const auto &f : found)
            rows << f.second;
        return rows;
    }
    // The detection types the alarm schedule editor offers for a task's
    // timeTable, in order. Smart AI rule types need their rules read first,
    // which this client doesn't do yet, so they are left out.
    Q_INVOKABLE QStringList scheduleEditorTypes(const QStringList &types,
                                            const QStringList &smartAiValid = {}) const;
    // { ok, name, value (the bytes in base64), error }. Files over maxBytes
    // are refused.
    Q_INVOKABLE QVariantMap readFileBase64(const QUrl &file, int maxBytes) const;
    // This computer's clock, time zone and locale as the device wants them:
    // {time, dst, supported} (see bcfeatures::localTimeSync). deviceDst: the
    // device's Dst reply.
    Q_INVOKABLE QVariantMap computerTimeSync(const QVariantMap &deviceDst) const;
    Q_INVOKABLE bool isAdminAt(int row) const
    {
        return row >= 0 && row < m_entries.size() && m_entries.at(row).isAdmin;
    }
    // This camera's channel index on its host (0 for a standalone camera; the NVR
    // channel for a fanned-out one). Lets QML target a live action (siren, etc.) at
    // the correct camera instead of a hardcoded channel 0.
    Q_INVOKABLE int channelOf(int row) const
    {
        return (row >= 0 && row < m_entries.size()) ? m_entries.at(row).channel : 0;
    }

    // Host-level summary (an NVR or a standalone camera), keyed by hostId — feeds
    // the sidebar's NVR header and the NVR properties dialog. Keys: name, kind,
    // model, addr, port, https, username, online, channelCount, onlineCount,
    // isAdmin, firstRow, transport.
    Q_INVOKABLE QVariantMap hostInfo(qint64 hostId) const;
    // Per-camera summary for the camera properties dialog. Keys: name, hostName,
    // hostId, channel, kind, model, codec, mainSize, subSize, uid, online, isAdmin,
    // and cap* booleans (ptz/zoom/audio/siren/light/lightBrightness/battery/talk),
    // plus lightOn, effective lightType, and raw reportedLightType. capLight is
    // true only for positively established physical visible illumination.
    Q_INVOKABLE QVariantMap cameraInfo(int row) const;
    // Wide-Angle / Telephoto / Tracking Image from the lens type (cmd 738),
    // else Camera 1 / Camera 2.
    Q_INVOKABLE QString lensName(int row, int lens) const;
    // Distinct host ids in list order (NVRs and standalone cameras), for grouping.
    Q_INVOKABLE QVariantList hostIds() const;

    // Live controls (channel 0). Fire-and-forget on the worker pool.
    Q_INVOKABLE void ptzMove(int row, const QString &op, int speed = 32);
    Q_INVOKABLE void ptzStop(int row);
    // Dual-lens camera: which lens (sub-channel) PTZ commands for `row` go
    // to, i.e. the lens whose view the pane shows big.
    Q_INVOKABLE void setPtzLens(int row, int lens);
    Q_INVOKABLE void ptzPreset(int row, int presetId);
    // Everything the PTZ panel shows, read in one pass: GetZoomFocus (positions and
    // ranges), GetPtzPreset, GetPtzPatrol and GetPtzGuard (AI tracking is the
    // Baichuan features aiTrack / aiTrackSchedule).
    // Emits ptzStateLoaded(row, { cmd: value }); commands the device refuses are
    // left out. fetchZoomFocus re-reads just the lens positions after a move.
    Q_INVOKABLE void fetchPtzState(int row);
    Q_INVOKABLE void fetchZoomFocus(int row);
    // what: "zoom" | "focus"; pos within GetZoomFocus's range.
    Q_INVOKABLE void ptzZoomFocusTo(int row, const QString &what, int pos);
    // One-shot auto focus: zoom one step and back, which makes the camera run its
    // own autofocus. Reports ptzCommandDone("AutoFocus").
    Q_INVOKABLE void ptzAutoFocus(int row);
    // 3D positioning: pan, tilt and zoom so the box at (left, top), w x h, fills
    // the view; all fractions (0..1) of the frame of the stream being shown
    // (mainStream = HD). w = h = 0 centres the camera on (left, top).
    Q_INVOKABLE void ptz3D(int row, double left, double top, double w, double h, int speed,
                           bool mainStream);
    // Pinpoint on a dual-lens PTZ camera: a click at (x, y), fractions of the
    // shown frame of `lens`. On the wide lens (0) the PTZ lens turns to that
    // spot (cmd 724); on the PTZ lens (1) it centres there (cmd 445, w = h =
    // 0). Reports ptzCommandDone("Pinpoint").
    Q_INVOKABLE void ptzPinpoint(int row, int lens, double x, double y, int speed, bool mainStream);
    // The "PTZ lens is aimed here" marker of pinpoint mode: the device's
    // cmd-723 pushes, kept per camera and lens. While a camera watches, its
    // native session stays open to hear them; the first watcher with no
    // marker yet logs in afresh, as the device sends the current one right
    // after login.
    Q_INVOKABLE void ptzWatchPinpoint(int row, bool on);
    // { x, y } (fractions of `lens`'s frame), or empty when none was pushed.
    Q_INVOKABLE QVariantMap pinpointMarker(int row, int lens) const;
    // "Auto Tracking...", "Patrol in Progress..." etc., or "" for nothing to
    // show. A pane showing the bubble watches (keeps the push session open).
    Q_INVOKABLE void ptzWatchTaskStatus(int row, bool on);
    Q_INVOKABLE QString ptzTaskStatusText(int row) const;
    // Sports Mode status (cmd-860 pushes, DeviceManagerSport.cpp): watch while
    // a view shows it; sportStatus = {valid, status 0 stopped / 1 recording /
    // 2 countdown, remainTime, startTime (epoch s)}.
    Q_INVOKABLE void sportWatchStatus(int row, bool on);
    Q_INVOKABLE QVariantMap sportStatus(int row) const;
    // PTZ calibration (see DeviceManagerPtzCalib.cpp). State: { selfTesting,
    // autoRunning, autoLocal (started here), percent }; ptzCalibChanged when
    // it moves, ptzCalibMessage for the toasts.
    Q_INVOKABLE QVariantMap ptzCalibState(int row) const;
    // On opening the panel: is a self test (cmd 340) or an auto calibration
    // (cmd 844) already running? `lens` = the panel's lens, -1 for none.
    Q_INVOKABLE void ptzCalibRefresh(int row, int lens);
    // "Calibrate": the self test (cmd 341, answered when it's done).
    Q_INVOKABLE void ptzSelfTestStart(int row, int lens);
    // "Pinpoint Calibration": auto calibration start / stop (cmd 842);
    // progress comes as cmd-843 pushes.
    Q_INVOKABLE void ptzAutoCalibStart(int row);
    Q_INVOKABLE void ptzAutoCalibStop(int row);
    // Before Auto Tracking is switched on: reads the pinpoint calibration
    // (cmd 834) of the first lens that has one and reports
    // ptzPosCalibrationChecked(row, supported, calibrated, needRecalib);
    // calibrated -1 = no usable answer.
    Q_INVOKABLE void ptzPosCalibrationCheck(int row);
    // The PTZ settings' Focus Settings group (DeviceManagerPtzFocus.cpp):
    // loadPtzFocus emits ptzFocusLoaded(row, {ok, mode?, autoFocus?,
    // algorithm?}) with each row whose read worked; setPtzFocus(row, key,
    // value) writes "mode" (0 global, 1 center), "autoFocus" (0/1) or
    // "algorithm" (1 standard, 0 quick) and emits ptzFocusDone(row, key, ok).
    Q_INVOKABLE void loadPtzFocus(int row);
    Q_INVOKABLE void setPtzFocus(int row, const QString &key, int value);
    // Live tap-to-focus (cmd 709): x / y are the tap as a fraction of the
    // lens's picture (0..1). lens -1 on a single-lens channel, else the lens
    // tapped. Reports ptzCommandDone("ManualFocus").
    Q_INVOKABLE void ptzManualFocus(int row, int lens, double x, double y);
    // Zoom multiples (cmds 812/813, on the PTZ lens of a dual-lens channel).
    // Load emits ptzZoomMultipleLoaded(row, {ok, current, max, values:
    // [{value, label, showLabel}], quick: [{value, label}]}); set emits
    // ptzZoomMultipleDone(row, ok, value).
    Q_INVOKABLE void ptzZoomMultipleLoad(int row, int lens);
    Q_INVOKABLE void ptzZoomMultipleSet(int row, int lens, double value);
    // PTZ panorama stitch (wire 811; lens -1 on a single-lens channel, else
    // the lens (sent as the Extension's <inputId>). Supported: <ptzControl>
    // bit 18 of the lens's record, else the channel's).
    Q_INVOKABLE bool panoramaStitchSupported(int row, int lens) const;
    // start: the camera sweeps and streams its pictures and stitch
    // parameters, written under the lens's panorama work folder; each
    // finished file comes as panoramaStitchFileReport(row, lens, {seqNo,
    // fileType image | stitchParam, fileSize, savedFilePath, status
    // "success", finished false}), the end as panoramaStitchFinished(row,
    // lens, status "success" | "failed" | "unknown"). Every request reports
    // panoramaStitchControlDone(row, lens, action, ok, status, error). start
    // also opens our panorama session (PanoramaSession.h): the pictures are
    // stitched as they arrive and the result stored; its course comes as
    // panoramaSessionEvent. previewReady: the live view plays.
    Q_INVOKABLE void panoramaStitchStart(int row, int lens, bool previewReady = true);
    // Once the device report completed only our session stops; else the
    // device's stop, and our session ends when it succeeds.
    Q_INVOKABLE void panoramaStitchStop(int row, int lens);
    // The lens's stored panorama: {imagePath, width, height, metadataPath,
    // metadataFileSize, roiWidth, roiHeight}, or empty.
    Q_INVOKABLE QVariantMap panoramaResult(int row, int lens) const;
    // The PT console's panorama busy state ("" | "selfChecking" |
    // "generating" | "thirdParty") from the cmd-810 task status and our
    // session, and our session's progress ({submitted, expected, percent},
    // empty without a session).
    Q_INVOKABLE QString panoramaBusyState(int row, int lens) const;
    Q_INVOKABLE QVariantMap panoramaProgress(int row, int lens) const;
    // {valid, displayWidth, displayHeight, scrollable, maxScroll, baseLeft,
    // baseTop}.
    Q_INVOKABLE QVariantMap panoramaDisplayLayout(double viewW, double viewH, int sourceW,
                                                  int sourceH) const;
    // A tap at (x, y) on the shown panorama (displayW x displayH): the stored
    // result's location box sent with setLocation. Returns the box {x, y,
    // width, height}, empty when nothing was sent.
    Q_INVOKABLE QVariantMap panoramaTapLocation(int row, int lens, double x, double y, double displayW,
                                                double displayH);
    // A tap on our panorama: x / y the tap, width / height the panorama's
    // size, metadataPath our stitcher's metadata JSON (uploaded with the
    // request); metadataFileSize <= 0 = the file's size.
    Q_INVOKABLE void panoramaStitchSetLocation(int row, int lens, int x, int y, int width, int height,
                                               const QString &metadataPath, int metadataFileSize = 0);
    // PTZ track privacy masks (capTrackMask; DeviceManagerTrackMask.cpp):
    // trackMaskPosition reads the current pan/tilt/zoom (cmd 433) ->
    // trackMaskPositionLoaded(row, {pPos, tPos, zPos}, empty on failure);
    // trackMaskMoveTo turns the camera to one of privacyMask's trackMasks
    // (cmd 545) -> trackMaskMoved(row, ok).
    Q_INVOKABLE void trackMaskPosition(int row);
    // Privacy Mode point (DeviceManagerPrivacyMode.cpp): savePrivacyPosition
    // snaps the channel, reads the current pan/tilt, uploads the picture and
    // sets the point (mode on) -> privacyPositionSaved(row, ok);
    // fetchPrivacyPositionImage downloads the point's picture by name ->
    // privacyPositionImageReady(row, path; empty on failure).
    Q_INVOKABLE void savePrivacyPosition(int row, bool subStream);
    Q_INVOKABLE void fetchPrivacyPositionImage(int row, const QString &imageName);
    Q_INVOKABLE QString privacyPositionImagePath(int row) const;
    // From each native login's DeviceInfo <sleep>, privacyMode reads (574)
    // and writes (575), and cmd-623 pushes. privacyModeOn: the camera is
    // online and in privacy mode (the live view shows the privacy overlay
    // instead of video). watchPrivacyMode: a view showing the camera keeps
    // the device's native session listening for 623 pushes ->
    // privacyModeChanged(row).
    Q_INVOKABLE bool privacyModeOn(int row) const;
    Q_INVOKABLE void watchPrivacyMode(int row, bool on);
    // The device list's privacy button: writes the sleep state (575) ->
    // privacyModeSwitched (row, on, ok); on failure the old state stays.
    Q_INVOKABLE void switchPrivacyMode(int row, bool on);
    // The same button on a camera without privacy mode but with a PIR sensor
    // (no confirm): the RF alarm's enable (213) -> pirSwitched(row, on, ok).
    Q_INVOKABLE void switchPir(int row, bool on);
    Q_INVOKABLE void trackMaskMoveTo(int row, const QVariantMap &mask);
    // Per-preset / home focus area (DeviceManagerPtzPresets.cpp). kind
    // "preset" (presetId) or "guard". Load emits ptzFocusAreaLoaded(row,
    // kind, presetId, {ok, mode (0 global, 1 center, 2 area), x, y, width,
    // height, min, max, image (local picture path, "" when the device has
    // none)}); save writes mode + rect (picture fractions) and reports
    // ptzCommandDone("SetPtzFocusArea").
    Q_INVOKABLE void ptzFocusAreaLoad(int row, const QString &kind, int presetId);
    Q_INVOKABLE void ptzFocusAreaSave(int row, const QString &kind, int presetId, int mode, double x,
                                      double y, double width, double height);
    // Start or stop a patrol (native cmd 18, else HTTP). Reports
    // ptzCommandDone("StartPatrol" / "StopPatrol").
    Q_INVOKABLE void ptzPatrol(int row, int patrolId, bool start);
    // Write patrol route `patrolId`: [{ id (preset), dwellTime (s), speed }]
    // in order (native cmd 64 + 20). Reports ptzCommandDone("SetPtzCruise").
    Q_INVOKABLE void ptzPatrolSave(int row, int patrolId, const QVariantList &stops);
    // Patrol settings: { intervalTime (s) } for every route, or {
    // mainTrackEnable } / { valueTable } (168 hourly '0'/'1') for route
    // `patrolId`. Reports ptzCommandDone("SetPtzCruise").
    Q_INVOKABLE void ptzPatrolSettings(int row, int patrolId, const QVariantMap &change);
    // Remove patrol route `patrolId` (written with no stop, disabled).
    Q_INVOKABLE void ptzPatrolDelete(int row, int patrolId);
    // Save the current view as preset presetId (native cmd 19 setPos, with
    // the card's picture uploaded when the lens keeps one, and the preset
    // put into or kept out of the patrol), rename it (cmd 19, name only),
    // or delete it (cmd 19 delPos, and from the patrol) with its thumbnail.
    // HTTP SetPtzPreset when there's no native session. Each reports
    // ptzCommandDone("SetPtzPreset"). Save reads the picture the pane saved
    // at ptzPresetImagePath(row, presetId) just before.
    Q_INVOKABLE void ptzPresetSave(int row, int presetId, const QString &name, bool addToPatrol = false);
    Q_INVOKABLE void ptzPresetRename(int row, int presetId, const QString &name,
                                     const QString &imageName = QString());
    Q_INVOKABLE void ptzPresetDelete(int row, int presetId);
    // Where this app keeps a preset's thumbnail (the device's own picture,
    // fetched once, or the frame saved with it).
    Q_INVOKABLE QString ptzPresetImagePath(int row, int presetId) const;
    // cmdStr "toPos" goes to the guard point, "setPos" saves the current position.
    Q_INVOKABLE void ptzGuard(int row, const QString &cmdStr);
    Q_INVOKABLE void ptzGuardOptions(int row, bool enable, int timeoutSecs);
    // Capture a JPEG snapshot; emits snapshotSaved/snapshotFailed.
    Q_INVOKABLE void snapshot(int row);
    // Quiet snapshot for an event thumbnail: fetches a Snap JPEG, downscales it,
    // writes it under Paths::thumbnailsDir(), and emits eventThumbnailReady with
    // the caller's cookie (no snapshotSaved toast). Silent no-op on failure.
    void captureEventThumbnail(qint64 hostId, int channel, qint64 eventId);

    // Playback: search a day's recordings (emits recordingsFound with a list
    // of {start,end,type,name} where start/end are seconds into the day), and
    // build a playable URL for a recording file handle. Reported by
    // lensRecordingsFound/lensRecordingsFailed; lens 1's state is untouched.
    // grid: a 4-pane grid's search; it goes over Baichuan like the single
    // view's (the web interface's search only when Baichuan can't connect).
    // One search per camera lens is in flight (PlaybackSearchGate): a request
    // made while one runs waits and replaces any older waiting one, and only
    // the newest search reports. background (a timeline neighbour day) is
    // outside that.
    Q_INVOKABLE void searchRecordings(int row, int year, int month, int day,
                                      int lens = 0, bool hd = false, bool grid = false,
                                      bool background = false);
    // Multi-day playback: every day search is kept per (day, lens, stream,
    // storage). searchRecordingDay searches a timeline neighbour day without
    // touching the shown day's playback state
    // (recordingDayFound/recordingDayFailed); activateRecordingDay makes a
    // cached day the playing one and returns {ok, segments};
    // clearRecordingDayCache drops them all.
    Q_INVOKABLE void searchRecordingDay(int row, int year, int month, int day,
                                        int lens = 0, bool hd = false);
    Q_INVOKABLE QVariantMap activateRecordingDay(int row, int year, int month, int day,
                                                 int lens = 0, bool hd = false);
    Q_INVOKABLE void clearRecordingDayCache(int row);
    // Just the days of a month that have recordings (recordingDaysFound), for
    // the calendar: wire 142 over Baichuan; the web interface's month search
    // when Baichuan can't be reached.
    Q_INVOKABLE void searchRecordingDays(int row, int year, int month);
    // Whether the single-pane playback streams over Baichuan: a Baichuan
    // host, or a web-interface host whose last day search went over Baichuan.
    // Otherwise FLV over HTTP(S).
    Q_INVOKABLE bool playbackOverBaichuan(int row) const;
    // The day's detections from the device's own index (Baichuan alarm
    // search): reports alarmEventsFound with [{ start, end, kinds }], seconds
    // into the day. `lens` 1 searches a dual-lens channel's second lens on
    // its own stream and reports lensAlarmEventsFound / lensAlarmEventsFailed
    // instead.
    Q_INVOKABLE void searchAlarmEvents(int row, int year, int month, int day, int lens = 0,
                                       bool hd = false);
    // The playback storage: false = the host's own disk, true = the camera's
    // SD card, only where caps.replayIpc allows. Searches and playback of the
    // row follow it; SD playback can't be downloaded.
    Q_INVOKABLE void setPlaybackSdCard(int row, bool sdCard);
    Q_INVOKABLE bool playbackSdCard(int row) const;
    // Playback "Auto Framing": when on, each lens whose
    // caps.replayFeatureTrack bit is set searches, plays and exports its
    // tracking stream (featureTrack, 6) over Baichuan, whatever the clarity.
    // Saved per channel.
    Q_INVOKABLE void setPlaybackFeatureTrack(int row, bool on);
    // The fish mode picker's install type (0 ceiling, 1 wall, 2 desktop) and
    // expand type (0 fisheye, 1 dual 180, 2 quad, 3 cylinder, 4 defished
    // 360, 5 hemispheric), saved per channel: {install, expand}.
    Q_INVOKABLE void setFishEyeLocalTypes(int row, int installType, int expandType);
    Q_INVOKABLE QVariantMap fishEyeLocalTypes(int row) const;
    // Playback covers (wire 298; seg = a search segment ({fileStart, fileEnd,
    // name, streamType, encrypted}). State: {} none yet, {frames: [urls]} or
    // {locked: true} (encrypted, 431). requestPlaybackCover promotes the
    // file; preloadPlaybackCovers queues the day's first 40.
    // playbackCoverDone(key, ok, locked) after each request).
    Q_INVOKABLE bool playbackCoverSupported(int row, const QVariantMap &seg) const;
    Q_INVOKABLE QString playbackCoverKey(int row, const QVariantMap &seg) const;
    Q_INVOKABLE QVariantMap playbackCoverState(const QString &key) const;
    Q_INVOKABLE void requestPlaybackCover(int row, const QVariantMap &seg);
    // Queue in start order, behind the promoted ones (the list-mode grid's
    // attach + preload of the next 6).
    Q_INVOKABLE void enqueuePlaybackCover(int row, const QVariantMap &seg);
    Q_INVOKABLE void preloadPlaybackCovers(int row, const QVariantList &segs);
    Q_INVOKABLE void clearPlaybackCovers();
    Q_INVOKABLE bool playbackFeatureTrack(int row) const;
    // Whether `lens` of the row plays its tracking stream now.
    Q_INVOKABLE bool playbackTrackStream(int row, int lens = 0) const;
    // Playable HTTP-FLV URL for a recording starting at startEpoch (Unix seconds).
    Q_INVOKABLE QString playbackUrl(int row, qint64 startEpoch, bool mainStream = false);
    // An FLV playback refused (401) with the session token in its URL: the
    // token went stale, not the password. Log in once for a new token, then
    // playbackTokenRefreshed(row, ok); the page opens the URL again.
    Q_INVOKABLE void refreshPlaybackToken(int row);
    // Full-resolution (main-stream) playback: download the clip covering
    // [startEpoch, startEpoch+durationSecs] to a local file, then emit hdClipReady
    // with its path (the file is playable/seekable locally, unlike the FLV path).
    Q_INVOKABLE void requestHdClip(int row, qint64 startEpoch, int durationSecs = 15);
    // Save a main-stream clip covering [startEpoch, +durationSecs] into
    // ~/Videos/Reolink with a friendly name. Emits clipExported/clipExportFailed.
    Q_INVOKABLE void exportClip(int row, qint64 startEpoch, int durationSecs);
    // Save [startEpoch, endEpoch) (up to a day) as one MP4 in ~/Videos/Reolink,
    // pulled over Baichuan playback and stream-copied (no re-encode), across
    // recording files. mainStream picks HD or SD. `folder` overrides the save
    // location (empty = ~/Videos/Reolink). One export at a time; emits
    // clipExportProgress while running, then clipExported or clipExportFailed.
    // Returns false, emitting nothing, when an export is already running.
    // recordedSecs: seconds recorded inside the range, from the recording
    // list (0 = unknown); startEpoch should be the first recorded moment.
    Q_INVOKABLE bool exportRange(int row, qint64 startEpoch, qint64 endEpoch, bool mainStream,
                                 const QString &folder = QString(), int recordedSecs = 0);
    // Where exports go when no folder is chosen.
    Q_INVOKABLE QString defaultExportFolder() const;
    // Stop the running export; what was saved so far is kept.
    Q_INVOKABLE void cancelExport();
    // Motion track picture: whether the playback toolbar offers it for this
    // camera, and generating it from one AI alarm recording [startEpoch,
    // endEpoch on the main stream. One at a time; emits motionTrackProgress,
    // then motionTrackDone or motionTrackFailed(row, error, noTrack). Returns
    // false when one runs.
    Q_INVOKABLE bool motionTrackSupported(int row) const;
    Q_INVOKABLE bool generateMotionTrack(int row, qint64 startEpoch, qint64 endEpoch, bool timestamps);
    Q_INVOKABLE void cancelMotionTrack();

    // Native (Baichuan/TCP 9000) recorded playback: stream the recording from
    // startEpoch straight into `player` — realtime, frame-accurate, full HEVC main.
    // `lens` 1 plays a dual-lens camera's second lens.
    Q_INVOKABLE void startBaichuanPlayback(int row, qint64 startEpoch, rl::StreamPlayer *player,
                                           bool mainStream = true, int lens = 0);
    // Binocular playback: both lenses of a dual-lens channel in one V2
    // session, the first lens into `player`, the second into `second`. Seek,
    // speed and stop go through the first, as for one lens. Needs
    // setPlaybackFiles for the first lens and setSecondPlaybackFiles for the
    // second.
    Q_INVOKABLE void startBaichuanPlaybackDual(int row, qint64 startEpoch, rl::StreamPlayer *player,
                                               rl::StreamPlayer *second, bool mainStream = false);
    // The Event History player: the next V2 playback of `row` plays just this
    // event, [startEpoch, endEpoch], with <logicChnBitmap> 1 << logicChn
    // (none on a dual-lens channel), instead of the page's files.
    // clearEventClip goes back to the files.
    Q_INVOKABLE void setEventClip(int row, qint64 startEpoch, qint64 endEpoch, int logicChn);
    Q_INVOKABLE void clearEventClip(int row);
    // The second lens's playing files, like setPlaybackFiles.
    Q_INVOKABLE void setSecondPlaybackFiles(int row, const QVariantList &files);
    // An encrypted recording's code (type RECORD): 508 RecDecKey for
    // `fileName`, the file a player's encryptInfo names. Answers
    // recordingDecryptDone: mismatch = the device said 431 (wrong code). An
    // accepted code is kept for the host and sent ahead of every later
    // playback and export.
    Q_INVOKABLE void decryptRecording(int row, const QString &code, const QString &fileName);
    // Native LIVE view over Baichuan (cmd 3 Preview), for the maximized
    // pane's HD stream. The NVR's RTSP output for 8K duo main streams is
    // itself corrupt (verified: raw ffmpeg -c copy captures carry invalid
    // NALUs), so HD live must go over Baichuan. The NVR only allows ~1
    // concurrent Baichuan session; callers fall back to RTSP on error. `lens`
    // 1 is a dual-lens camera's second lens (cameraInfo viewLensCount 2).
    Q_INVOKABLE void startBaichuanLive(int row, rl::StreamPlayer *player,
                                       bool mainStream = true, int lens = 0);
    // Seek the active Baichuan playback (same row) to a new instant in place — no
    // reconnect. Returns false if there's no live session for `row` (caller should
    // then startBaichuanPlayback instead).
    Q_INVOKABLE bool seekBaichuanPlayback(int row, qint64 startEpoch, int lens = 0);
    // The playback page's playable files ([startEpoch, endEpoch] pairs), for
    // playback by time V2, which tells the device the spans to play.
    Q_INVOKABLE void setPlaybackFiles(int row, const QVariantList &files);
    // True while that seek is still waiting for its first frame (the picture
    // still shows the old position).
    Q_INVOKABLE bool baichuanPlaybackSeeking(int row) const;
    // The playing recording's time (local POSIX seconds, as epochAt gives),
    // from its latest I-frame; 0 when unknown.
    Q_INVOKABLE qint64 baichuanPlaybackTime(int row, int lens = 0) const;

    // Settings: fetch a batch of Get* commands (emits settingsLoaded with a map
    // of cmd -> value) and apply one Set* command (emits settingApplied).
    Q_INVOKABLE void fetchSettings(int row, const QStringList &getCommands);
    Q_INVOKABLE void applySetting(int row, const QString &setCommand, const QVariantMap &param);
    // Toggle a positively-capable camera's controllable visible light on<->off.
    // Reads GetWhiteLed first, then writes ONLY {channel,state}, leaving
    // brightness/mode/schedule/AI behavior untouched. Generic GetWhiteLed support
    // alone never authorizes this write.
    Q_INVOKABLE void toggleLight(int row);
    // Change illumination intensity without rewriting on/off state, mode,
    // schedules, or AI-trigger configuration. Native Baichuan task RMW first,
    // HTTP WhiteLed partial write as compatibility fallback.
    Q_INVOKABLE void setLightBrightness(int row, int brightness);
    // an HTTP host without a Baichuan session falls back to the HTTP Reboot
    // command. Emits settingApplied(row, "action:reboot", ok, error).
    Q_INVOKABLE void reboot(int row, int channel = -1);
    // A doorbell's Sounds page auditions over Baichuan: kind "button" plays
    // the button tone once (cmd 263), "file" plays audio file `id` (cmd 349,
    // timeout 10). Kind "siren" is the live view's siren (cmd 263, times 1),
    // emitting settingApplied(row, "AudioAlarmPlay"...); the others emit
    // settingApplied(row, "action:playAudio", ok, error).
    Q_INVOKABLE void playDeviceAudio(int row, const QString &kind, int id = -1);
    Q_INVOKABLE void fetchWifiTestResult(int row);
    // Smart Linking: bind = 391 IOTBind on the camera with the IoT device's
    // name / uid / login / type; unbind = 392 on the camera with the IoT
    // device's details, then 392 on the IoT device with the camera's (the
    // second only logged). Emits settingApplied(cameraRow, "action:iotBind" /
    // "action:iotUnbind", ok, error).
    Q_INVOKABLE void iotLinkBind(int cameraRow, int iotRow, bool bind);
    // Two-way talk with a channel: one at a time; starting another stops the
    // current one. Progress arrives as talkStateChanged (0 idle, 1 opening, 2
    // talking; error when it ended badly).
    Q_INVOKABLE void setTalk(int row, bool on);
    // The live-view online-time tip ran out on this row's device.
    Q_INVOKABLE void onlineTimeout(int row, bool closeAll);
    // One tip per device (not each view): a pane that starts (showing) or
    // ends it (Continue) tells the others.
    Q_INVOKABLE void onlineTip(int row, bool showing);
    // The device's online time (one per device): a pane reports each stream
    // status change of a timed battery camera (`key` names the pane); the 20
    // min run while any of the device's streams is open and end in
    // onlineTimingDue for one pane. onlineTimingRestart = "Continue viewing";
    // onlineTimingDisarm = no tip needed (isLimit false): untimed until the
    // next status change.
    Q_INVOKABLE void onlineStream(int row, const QString &key, bool streaming);
    Q_INVOKABLE void onlineTimingRestart(int row);
    Q_INVOKABLE void onlineTimingDisarm(int row);
    Q_INVOKABLE int talkState(int row) const;
    // While talking: keep talk open but send no microphone audio.
    Q_INVOKABLE void setTalkMuted(int row, bool muted);
    // While talking on a mixAudioStream device: the camera's sound comes back
    // over talk; true means the pane should silence its live audio and let
    // setTalkListening(row, sound on) play it instead.
    Q_INVOKABLE bool talkMixAudio(int row) const;
    Q_INVOKABLE void setTalkListening(int row, bool on);
    // The talk voice changer (doorbells, and cameras that report it with
    // ipcAudioTalk bit 1). Voices are VoiceChanger::Voice.
    Q_INVOKABLE bool talkVoiceChanger(int row) const;
    Q_INVOKABLE int talkVoice(int row) const;
    Q_INVOKABLE void setTalkVoice(int row, int voice);
    // The auto reply's "My Audio" (DeviceManagerAudio.cpp). prepareReplyAudio
    // decodes a picked file to 16 kHz mono PCM and refuses one over 10 s;
    // emits settingApplied(row, "action:prepareAudio", ok, error).
    // uploadReplyAudio then sends it as AAC or ADPCM over cmd 261 and saves
    // it as a reply file named `name` (cmd 262); emits "action:uploadAudio"
    // and uploadProgress(row, percent) while sending. deleteAudioFile removes
    // file `id` (cmd 348); emits "action:deleteAudio".
    Q_INVOKABLE void prepareReplyAudio(int row, const QUrl &file);
    // hostLevel: a Home Hub's own sound library on channel -1.
    Q_INVOKABLE void uploadReplyAudio(int row, const QString &name, bool aac, bool hostLevel = false);
    Q_INVOKABLE void deleteAudioFile(int row, int id, bool hostLevel = false);
    // AI auto tracking's horizontal tracking range (DeviceManagerTrack.cpp),
    // on the lens cameraInfo's trackLimitLens names. loadTrackLimit emits
    // trackLimitLoaded(row, {ok, set, left, right, imagesOk, leftPath,
    // rightPath}). markTrackLimit takes the pane's current frame (an image
    // file, removed after reading) and the pan: step 0 keeps the left end,
    // step 1 the right one and saves both. clearTrackLimit unsets it. Both
    // emit trackLimitDone(row, "left"|"right"|"clear", ok, error).
    Q_INVOKABLE void loadTrackLimit(int row);
    // Alert Training's Sample Events (DeviceManagerAiSample.cpp).
    // fetchAiSamples reads one page for filter {chnbit [channels], statuses
    // [..], types [..], end "YYYY-MM-DD hh:mm:ss"} and emits
    // aiSamplesLoaded(row, {ok, samples [{id, status, type, time, chn, path,
    // x, y, w, h}], finished, count, startStatus}). batchAiSamples(ids,
    // "falseAlarm"|"trueAlarm"|"delete") emits aiSampleBatchDone(row, op,
    // {succeeded, failed, unresolved}). fetchAiSampleImages emits
    // aiSampleImageLoaded(row, boardPath, url) per image (url empty on
    // failure); clearAiSampleImages drops the cache.
    Q_INVOKABLE void fetchAiSamples(int row, const QVariantMap &filter);
    Q_INVOKABLE void batchAiSamples(int row, const QStringList &ids, const QString &op);
    Q_INVOKABLE void fetchAiSampleImages(int row, const QStringList &boardPaths);
    Q_INVOKABLE void clearAiSampleImages(int row);
    // Event History (DeviceManagerEventLog.cpp): one search per host
    // (filter as buildEventLogOpen takes it). fetchEventLogs opens it and
    // sends the first page, moreEventLogs asks for the next one (false: no
    // open search, reopen instead). Pages arrive as eventLogsLoaded(row,
    // {ok, hostId, events [{channel, alarmType, start, end, hasRecFile,
    // encrypted, ...}], finished, openStatus, filter}). filter.scope
    // {kind ipc|nvr|hub, channels, multiChannel, known} has the worker build
    // the <devices> list from the device (DeviceManagerEventLog.cpp). A new
    // fetch for the host or cancelEventLogs (row -1 = all) stops the
    // running one (its handle is closed first).
    Q_INVOKABLE void fetchEventLogs(int row, const QVariantMap &filter);
    Q_INVOKABLE bool moreEventLogs(int row);
    Q_INVOKABLE void cancelEventLogs(int row = -1);
    // The device's event type list (wire 745): eventTypesLoaded(row, ok).
    Q_INVOKABLE void fetchEventTypes(int row);
    // Cross-camera clusters (DeviceManagerEventLog.cpp):
    // followEventLogCluster makes the host's running search page on until the
    // cluster of trackId is finished or spans more than the open reply's
    // maxClusterSpan; the pages arrive as usual, then one page with
    // "clusterDone" = trackId. False: no running search.
    Q_INVOKABLE bool followEventLogCluster(int row, const QString &trackId);
    // The user name the device was logged in with (for the access-user
    // lookup).
    QString loginUserName(int row) const;
    // A cluster row's target: wire 759 for detailId, the structInfo of
    // targetId (else the first), its image over 421 into dir.
    // eventLogDetailLoaded(hostId, detailId, targetId, {ok, imagePath,
    // featureTags}).
    void fetchEventLogDetail(int row, const QString &detailId, const QString &targetId, const QString &dir,
                             bool summary = false);
    // Smart Security Summary (DeviceManagerAiSummary.cpp). req: {seq, known:
    // [{channel, uid, lensCount}], nvr}, plus
    // - fetchAiSummaryReport: period "week" | "day", start ("yyyy-MM-dd
    //   00:00:00", the period's first day), ability (757 range.ability): the
    //   previous and the current period over wire 758 ->
    //   aiSummaryReportLoaded(hostId, {ok, seq, period, start, current,
    //   previous}) with [{type, dayStatistics [{day, count, clipInfo}]}].
    // - fetchAiSummaryPeople: day ("yyyy-MM-dd"): the people clusters of the
    //   day (516 mode 4, needReCluster, onlySearchCluster, until finished) ->
    //   aiSummaryPeopleLoaded(hostId, {ok, seq, day, summary [{clusterId,
    //   detailId, eventLogGroup}]}).
    // - fetchAiSummaryDetail: a cluster's target picture (fetchEventLogDetail
    //   into aiSummaryCacheDir) -> aiSummaryDetailLoaded (same payload).
    Q_INVOKABLE void fetchAiSummaryReport(int row, const QVariantMap &req);
    Q_INVOKABLE void fetchAiSummaryPeople(int row, const QVariantMap &req);
    Q_INVOKABLE void fetchAiSummaryDetail(int row, const QString &detailId, const QString &targetId);
    Q_INVOKABLE QString aiSummaryCacheDir(qint64 hostId) const;
    // unmount: the details cache directory goes.
    Q_INVOKABLE void clearAiSummaryCache(qint64 hostId);
    // whether an authCode login's channelAbility leaves the channel
    // (slotCount = the device's channel slots, cmd 145).
    Q_INVOKABLE bool channelAbilityAllows(const QString &channelAbility, int slotCount, int channel) const;
    Q_INVOKABLE QVariantList summaryClipLabels(const QString &clipInfo) const;
    // Forget that an event's cover failed, so it can be asked for again.
    void forgetEventCoverFailure(const QString &key);
    // Event log covers (DeviceManagerCovers.cpp): queues the wire-298 cover
    // of one event and returns its key; playbackCoverState(key) /
    // playbackCoverDone report it.
    Q_INVOKABLE QString requestEventCover(int row, const QVariantMap &event);
    Q_INVOKABLE void markTrackLimit(int row, int step, const QString &framePath);
    Q_INVOKABLE void clearTrackLimit(int row);
    // Where the pane saves the frame for markTrackLimit step 0/1.
    Q_INVOKABLE QString trackLimitFramePath(int row, int step) const;
    // Factory reset (system/restore): wire 99 with every restore flag. A
    // dropped link or no reply counts as taken effect. Without keepPassword
    // the device comes back uninitialised, so the host is set to the default
    // login (admin) and left waiting for new credentials. Emits
    // settingApplied(row, "action:restore", ok, error).
    Q_INVOKABLE void restoreDevice(int row, bool keepPassword);

    // Alert-action config (email / ftp enable) over the native Baichuan
    // protocol (TCP 9000). The NVR's HTTP-CGI 502s on these commands under
    // load, but the native BC transport is reliable. fetchAlerts reads the
    // current enables (emits alertsLoaded with keys ok/email/ftp, each 0/1 or
    // -1); setAlertEnable toggles one over BC and emits
    // settingApplied(kind...). kind = "email" | "ftp". Phone push settings
    // belong to the phone app and are never read or written here.
    Q_INVOKABLE void fetchAlerts(int row);
    Q_INVOKABLE void setAlertEnable(int row, const QString &kind, bool enable);

    // Motion-detection zone (grid mask) helpers. One bit per cell (1 =
    // detect), row-major over columns x rows. mdZoneBits decodes it to a
    // '0'/'1' string of `cells` chars for the editor; mdZoneTable re-encodes
    // a bit string to the base64 the device expects (write it back via
    // writeBcConfig(row, 46, 47...)).
    Q_INVOKABLE QString mdZoneBits(const QString &valueTable, int cells) const;
    Q_INVOKABLE QString mdZoneTable(const QString &bits) const;

    // Generic settings over Baichuan: read a command's config into a flat {
    // tag: value } map (emits bcConfigLoaded), and read-modify-write leaf
    // tags (emits settingApplied("Set<setCmd>"...)). reqBody is the optional
    // GET request XML some commands need. These bypass the 502-prone
    // HTTP-CGI. `lens` >= 0: one lens of a dual-lens channel (<subChannel>),
    // for the settings kept per lens.
    Q_INVOKABLE void fetchBcConfig(int row, int cmdId, const QString &reqBody = QString(),
                                   int lens = -1);
    // The host's network services (HTTP, HTTPS, RTSP, RTMP, ONVIF) over
    // Baichuan cmd 37, which every device answers, HTTP turned off or not.
    // Emits portsLoaded(row, { http: {enable, port}, https: …, … }).
    Q_INVOKABLE void fetchPorts(int row);
    // Switch one service on or off (cmd 36, host-level). service is http,
    // https, rtsp, rtmp or onvif. Emits settingApplied(row, "SetNetPort", …)
    // and then portsLoaded with the device's new state.
    Q_INVOKABLE void setPortEnabled(int row, const QString &service, bool enable);
    Q_INVOKABLE void writeBcConfig(int row, int getCmd, int setCmd, const QVariantMap &changes,
                                   const QString &reqBody = QString(), int lens = -1);
    // Copy one detection area to several detection types (cmd 345, see
    // bcsettings::alarmAreasXml): detectTypes 1 motion, 2 person, 4 vehicle,
    // 8 face, 16 dog/cat, 32 other, 64 package. `bits` is the width x height
    // grid as '0'/'1' chars; lens picks a dual-lens camera's lens
    // (<subChannel>). Emits settingApplied(row, "Set345", …).
    Q_INVOKABLE void writeAlarmAreas(int row, int detectTypes, int width, int height,
                                     const QString &bits, int lens = -1);
    // Structured Baichuan features (bcfeatures registry: dayNightThreshold,
    // privacyMask, …). fetchFeature emits featureLoaded(row, name, value,
    // supported); supported is false when the device refuses or ignores the
    // read; the setting is then hidden. writeFeature sends the change, reads
    // the feature back, emits featureLoaded with what the device now holds
    // and settingApplied(row, "feature:<name>", ok, error) — ok only when the
    // read-back matches what was asked for. `args` feeds features whose read
    // names what to read (nightVisionScene takes { mode }).
    Q_INVOKABLE void fetchFeature(int row, const QString &name, const QVariantMap &args = {});
    // A settings page's read: fetchFeature / fetchBcConfig / fetchAlerts /
    // fetchPorts as `read` says ({kind: "feature", name, args},
    // {kind: "bc", cmdId, reqBody, lens}, {kind: "alerts"}, {kind: "ports"}),
    // queued under `scope` (the page's camera and section). Reads of an older
    // scope still waiting for a session are dropped. Each read also reports
    // pageReadDone. Same request bytes as the plain fetch.
    Q_INVOKABLE void pageRead(const QString &scope, int row, const QVariantMap &read);
    Q_INVOKABLE void writeFeature(int row, const QString &name, const QVariantMap &value);
    // The Test button of the email or FTP page ("email" / "ftp"): sends the
    // given settings over the saved ones; emits featureTested with {ok, code,
    // smtpRsp | detail, status}.
    Q_INVOKABLE void testFeature(int row, const QString &name, const QVariantMap &value);
    // Emits settingApplied(row, "action:shutdown", ok, error).
    Q_INVOKABLE void shutdownDevice(int row);
    // Video Export: one call per storage/* step, on the host. action:
    // "usbInfo", "devices", "state", "search", "start", "cancel", "resume",
    // "format"; Emits videoExportDone(row, action, result) with result.ok and
    // the parsed reply.
    Q_INVOKABLE void videoExport(int row, const QString &action, const QVariantMap &args = {});
    // Every second on one session until the export stops (or watch is turned
    // off); each read is emitted as videoExportDone(row, "state"...).
    Q_INVOKABLE void videoExportWatch(int row, bool on);
    // The Time Lapse calls on the camera's channel (the cfg itself is the
    // "timeLapse" feature): "tasks" (321, with the camera's uid). Emits
    // timeLapseDone(row, action, result) with result.ok (status 200) and
    // result.status. The gallery (one session each).
    //   "dates" {taskId}: 322 -> dates ["yyyy-MM-dd"] "videoFiles" {taskId}:
    //   323 mp4 open, then 324 until finished -> files "photos" {taskId,
    //   date, from, count}: 323 open (that day), 324 from
    //       `from` until `count` files, 325 close -> totalNum, files
    //   "photoCount" {taskId, start, end} (yyyy-MM-dd, the cfg window).
    //       Open + close per day of the date table -> totalNum
    //   "fetch" {files:[{id, size, mp4, needMux, frameRate, dst}], decrypt.
    //       {password, fileName, type}?}: 327 per file into dst (resumed from
    //       dst.part), progress as timeLapseProgress; a 431 ends it with
    //       encrypted, prompt and fileName
    //   "cover" {fileId, dst}: 326, the first key frame saved as a JPEG
    //   "deleteTask" {taskId}: 329; "deleteFiles" {mp4, ids}: 330 "usbInfo":
    //   500 (the USB partitions); "exportUsb" {partId, tasks: [{taskId,
    //   type}]}: 540, the tasks copied to that partition "decrypt" {password,
    //   fileName, type}: 508 args.tag, when given, comes back as result.tag.
    Q_INVOKABLE void timeLapse(int row, const QString &action, const QVariantMap &args = {});
    // Stop a running "fetch".
    Q_INVOKABLE void timeLapseCancel();
    // <cache>/
    // timelapse/<host>-<channel>/<video|picture|video_cover>/<taskId>/<file>.
    // An empty file gives the task's folder.
    Q_INVOKABLE QString timeLapseCachePath(int row, const QString &kind, const QString &taskId,
                                           const QString &file = {}) const;
    // Size of a local file, 0 if missing.
    Q_INVOKABLE qint64 localFileSize(const QString &path) const;
    // Remove a cached task folder.
    Q_INVOKABLE void removeLocalPath(const QString &path);
    // Copy a cached photo, or the task's MP4s merged into one, to `dst`.
    // Emits timeLapseDone(row, "save", {ok, path, error}).
    Q_INVOKABLE void timeLapseSave(int row, const QStringList &sources, const QString &dst);

    // Firmware upgrade (DeviceManagerFirmware.cpp). action "info" {channel}:
    // version (80, or 318 on a channel) + uid; "check" {uid, build, scene}:
    // Reolink's latest-firmware lookup; "download" {url, name, size};
    // "upload" {path, channel, speedControl, removeAfter}; "waitVersion"
    // {channel, old, checkType}. channel -1 = the host, >= 0 = a camera
    // behind the NVR. Emits firmwareProgress(row, "download"|"upload", 0..1)
    // and firmwareDone(row, action, result).
    Q_INVOKABLE void firmware(int row, const QString &action, const QVariantMap &args = {});
    Q_INVOKABLE void firmwareCancel();
    // Hub device migration (DeviceManagerDataMigrate.cpp). row = the hub
    // whose page opened it; args.type "export" (it is the source) or "import"
    // (it is the target). "candidates": the other hubs it can pair with.
    // "check" {otherHostId}: Start Migration's checks. "migrate"
    // {otherHostId, from "export"|"import"}: the migration. "complete"
    // {otherHostId, success}: wire 784 on the source hub. "canImport": the
    // add-hub entry's gate. Emits dataMigrateProgress(row, stage, 0..1) and
    // dataMigrateDone.
    Q_INVOKABLE void dataMigrate(int row, const QString &action, const QVariantMap &args = {});
    // Expansion devices (DeviceManagerExpansion.cpp): a lone camera's DK1
    // dongle kit and its battery packs. "load": {support, dongleKitInfo,
    // dongleSensorInfo, peripheralList, batteryPacks [{dongle, info?,
    // status?}], pairedDongleList, upgradeStateList?, supportUpgradeStat,
    // supportPairBatteryPack}. "info" {deviceId, deviceType}, "rename"
    // {deviceId, deviceType, name}, "bpLight" {deviceId, on}, "unpair"
    // {deviceId}, "reset", "upgradeState". Emits expansionDeviceDone.
    Q_INVOKABLE void expansionDevice(int row, const QString &action, const QVariantMap &args = {});
    // The pairing scan: enters pairing mode and emits
    // expansionScanUpdate(row, {dongleList, timeout} | {error}) per scan
    // report until stopped; expansionPair pairs one found device on that
    // session (expansionDeviceDone(row, "pair", {ok, id})).
    Q_INVOKABLE void expansionScan(int row, bool on);
    Q_INVOKABLE void expansionPair(qint64 id);
    // The doorbell's Chime page (DeviceManagerChime.cpp). Actions: "load",
    // "option" {id}, "setOption" {id, volume|ledState|name, ringAfter},
    // "ring" {id, musicId, checkSilent}, "unpair" {id}, "setCfg" {paired},
    // "silent" {id}, "setSilent" {id, enable, duration}, "ctrl" {ctrl, type,
    // open, time}, "upgradeState". Emits chimeDone.
    Q_INVOKABLE void chime(int row, const QString &action, const QVariantMap &args = {});
    // The two-way chime scan: chimeScanUpdate(row, {scanned} | {error}) per
    // report until stopped; chimePair pairs one on that session
    // (chimeDone(row, "pair", {ok, id})).
    Q_INVOKABLE void chimeScan(int row, bool on);
    // The cameras on an NVR / hub (DeviceManagerChannels.cpp). Actions:
    // "list" -> {slots: [{channel, uid, name, state, loginState, downlink,
    // wan}], others: a hub's repeaters and IoT devices, same shape},
    // "scan" -> {devices: [{uid, ip, port, name, netType}]}, "add" {uid |
    // ip + port, proto (the netType), password, hub}, "remove" {channel,
    // chnType (1 = one of the others), password (a hub camera's, for
    // standalone use)}. Each answers channelManageDone with {ok, error};
    // after a change the host's cameras are read again. By host, not row: a
    // change moves the rows.
    Q_INVOKABLE void channelManage(qint64 hostId, const QString &action, const QVariantMap &args = {});
    // The battery doorbell's power switch (DeviceManagerBattery.cpp). args
    // {supportDoorLock} from batteryInfo's range (for prepareWired).
    // "prepareWired": the electric strike link off; "toWired": check power,
    // dry run, switch; "toBattery": switch. Emits batteryPowerDone(row,
    // action, {state: notPowered | insufficient | typeChoose | noBattery |
    // switched, batteryInfo?} | {error}). "toWired" reads the ability (cmd
    // 199) again for its gates.
    Q_INVOKABLE void batteryPower(int row, const QString &action, const QVariantMap &args = {});
    Q_INVOKABLE void chimePair(qint64 id);
    // Device Info's Diagnostics (DeviceManagerDiagnostics.cpp). "fetch"
    // {channel, fileTypeRange}: the device's log files of the last 8 days
    // (633), exported to a cache folder (634): result {files: [{filename,
    // path}], dir, error?, cached?}. "read" {path}: {text}.
    // "networkDiagnosis": the NVR / Home Hub Wi-Fi diagnosis file (wire 357):
    // {text, path} or {error}. Emits deviceLogsDone(row, action, result).
    Q_INVOKABLE void deviceLogs(int row, const QString &action, const QVariantMap &args = {});
    // The UID page's QR code: a PNG data URL, empty without libqrencode;
    // saveUidQr writes the UID's QR picture.
    Q_INVOKABLE bool qrAvailable() const;
    Q_INVOKABLE QString uidQrDataUrl(const QString &uid) const;
    Q_INVOKABLE bool saveUidQr(const QString &uid, const QString &deviceName, const QString &path) const;

signals:
    // The host's login was just validated (start-up, Reconnect, Update
    // credentials, the retry of an unreachable host): streams stopped by a
    // refused login may try once more.
    void loginAccepted(qint64 hostId);
    void playbackTokenRefreshed(int row, bool ok);
    void countChanged();
    void deviceError(const QString &addr, const QString &message);
    // Outcome of testDevice. problem is "", "transport", "auth", "locked" or
    // "protocol" so the dialog can phrase the failure usefully.
    // Before a good testDeviceResult: the device was asked over plain HTTP,
    // sent the app to HTTPS and accepted the login there, on this port.
    void testDeviceUsesHttps(int port);
    void testDeviceResult(bool ok, const QString &message, const QString &name,
                          const QString &model, const QString &problem);
    void snapshotSaved(int row, const QString &path);
    void snapshotFailed(int row, const QString &error);
    // A day search's result, with the day it is for (year, month, day at the
    // end so older handlers keep working). Only the newest search per camera
    // lens reports (PlaybackSearchGate); a superseded one says nothing.
    void recordingsFound(int row, const QVariantList &segments, int year, int month, int day);
    void recordingDaysFound(int row, int year, int month, const QVariantList &days);
    void recordingsFailed(int row, const QString &error, int year, int month, int day);
    void lensRecordingsFound(int row, int lens, const QVariantList &segments, int year, int month, int day);
    void lensRecordingsFailed(int row, int lens, const QString &error, int year, int month, int day);
    void recordingDayFound(int row, int lens, int year, int month, int day,
                           const QVariantList &segments);
    void recordingDayFailed(int row, int lens, int year, int month, int day,
                            const QString &error);
    void alarmEventsFound(int row, int year, int month, int day, const QVariantList &events);
    void alarmEventsFailed(int row, int year, int month, int day, const QString &error);
    void lensAlarmEventsFound(int row, int lens, int year, int month, int day, const QVariantList &events);
    void lensAlarmEventsFailed(int row, int lens, int year, int month, int day, const QString &error);
    void hdClipReady(int row, const QString &localPath, qint64 startEpoch);
    void hdClipFailed(int row, const QString &error);
    // `morePaths`: a dual-lens camera's second lens file (Camera 2).
    void clipExported(int row, const QString &path, const QStringList &morePaths = {});
    void clipExportFailed(int row, const QString &error);
    // A standalone battery camera's online time ran out (onlineTimeout):
    // every live view of the host stops; closeAll also stops playback,
    // downloads and talk.
    void onlineTimedOut(qint64 hostId, bool closeAll);
    void onlineTipChanged(qint64 hostId, int row, bool showing);
    void onlineTimingDue(qint64 hostId, const QString &key);
    void recordingDecryptDone(int row, bool ok, bool mismatch);
    void clipExportProgress(int row, double fraction);
    void motionTrackProgress(int row, double fraction);
    void motionTrackDone(int row, const QString &path);
    void motionTrackFailed(int row, const QString &error, bool noTrack);
    void settingsLoaded(int row, const QVariantMap &values);
    void ptzStateLoaded(int row, const QVariantMap &values);
    // Outcome of a PTZ write (preset save/delete, guard, patrol, tracking, 3D...).
    void ptzCommandDone(int row, const QString &command, bool ok, const QString &error);
    // A new cmd-723 marker for this camera's lens (read it with pinpointMarker).
    void pinpointMarkerChanged(int row, int lens);
    // This camera's cmd-810 task status changed (read ptzTaskStatusText).
    void ptzTaskStatusChanged(int row);
    // This camera's Sports Mode status changed (read sportStatus).
    void sportStatusChanged(int row);
    void ptzCalibChanged(int row);
    void ptzCalibMessage(int row, const QString &text);
    // A locally started auto calibration (cmd 842) finished with success.
    void ptzAutoCalibSucceeded(int row);
    void ptzPosCalibrationChecked(int row, bool supported, int calibrated, int needRecalib);
    void ptzFocusLoaded(int row, const QVariantMap &state);
    void ptzFocusDone(int row, const QString &key, bool ok);
    void ptzFocusAreaLoaded(int row, const QString &kind, int presetId, const QVariantMap &state);
    void ptzZoomMultipleLoaded(int row, const QVariantMap &state);
    void ptzZoomMultipleDone(int row, bool ok, double value);
    void panoramaStitchControlDone(int row, int lens, const QString &action, bool ok, int status,
                                   const QString &error);
    void panoramaStitchFileReport(int row, int lens, const QVariantMap &report);
    void panoramaStitchFinished(int row, int lens, const QString &status);
    // Our panorama session: type "started" | "progress" ({submitted,
    // expected, percent}) | "completed" (the stored result, as
    // panoramaResult) | "failed" ({message}) | "stopped" ({cleared: true}
    // when the device went away). lens = the sub-channel (0 on a single-lens
    // camera).
    void panoramaSessionEvent(int row, int lens, const QString &type, const QVariantMap &data);
    void trackMaskPositionLoaded(int row, const QVariantMap &pos);
    void privacyPositionSaved(int row, bool ok);
    void privacyPositionImageReady(int row, const QString &path);
    void privacyModeChanged(int row);
    void privacyModeSwitched(int row, bool on, bool ok);
    void pirSwitched(int row, bool on, bool ok);
    void trackMaskMoved(int row, bool ok);
    void settingsFailed(int row, const QString &error);
    void settingStarted(int row, const QString &command);
    void uploadProgress(int row, int percent);
    void firmwareProgress(int row, const QString &stage, double fraction);
    void firmwareDone(int row, const QString &action, const QVariantMap &result);
    // A host added in this session signed in for the first time.
    void hostAdded(int row);
    void dataMigrateProgress(int row, const QString &stage, double fraction);
    void dataMigrateDone(int row, const QString &action, const QVariantMap &result);
    void expansionDeviceDone(int row, const QString &action, const QVariantMap &result);
    void expansionScanUpdate(int row, const QVariantMap &state);
    void chimeDone(int row, const QString &action, const QVariantMap &result);
    void channelManageDone(qint64 hostId, const QString &action, const QVariantMap &result);
    void batteryPowerDone(int row, const QString &action, const QVariantMap &result);
    void chimeScanUpdate(int row, const QVariantMap &state);
    void deviceLogsDone(int row, const QString &action, const QVariantMap &result);
    void trackLimitLoaded(int row, const QVariantMap &state);
    void aiSamplesLoaded(int row, const QVariantMap &page);
    void aiSampleBatchDone(int row, const QString &op, const QVariantMap &result);
    void aiSampleImageLoaded(int row, const QString &boardPath, const QString &url);
    void eventLogsLoaded(int row, const QVariantMap &page);
    void eventTypesLoaded(int row, bool ok, const QStringList &types);
    void aiSummaryReportLoaded(qint64 hostId, const QVariantMap &result);
    void aiSummaryPeopleLoaded(qint64 hostId, const QVariantMap &result);
    void aiSummaryDetailLoaded(qint64 hostId, const QString &detailId, const QString &targetId,
                               const QVariantMap &detail);
    void eventLogDetailLoaded(qint64 hostId, const QString &detailId, const QString &targetId,
                              const QVariantMap &detail);
    void trackLimitDone(int row, const QString &action, bool ok, const QString &error);
    void playbackCoverDone(const QString &key, bool ok, bool locked);
    void settingApplied(int row, const QString &command, bool ok, const QString &error);
    void talkStateChanged(int row, int state, const QString &error);
    void alertsLoaded(int row, const QVariantMap &values);
    // `lens` is the fetch's lens (-1 = the channel as a whole).
    void bcConfigLoaded(int row, int cmdId, const QVariantMap &values, int lens = -1);
    void featureLoaded(int row, const QString &name, const QVariantMap &value, bool supported);
    // `unreachable`: the read failed because the device couldn't be reached
    // (see readUnreachable), so the page can offer a Retry that repeats it
    // exactly. A refused or unanswered login never counts.
    // Sent for each read asked for through pageRead, after its own signal
    // (featureLoaded, bcConfigLoaded, alertsLoaded, portsLoaded). `read` is
    // what pageRead was given plus "scope", "hostId" and "channel".
    void pageReadDone(int row, const QVariantMap &read, bool unreachable);
    void featureTested(int row, const QString &name, const QVariantMap &result);
    void videoExportDone(int row, const QString &action, const QVariantMap &result);
    void timeLapseDone(int row, const QString &action, const QVariantMap &result);
    // A "fetch" file's bytes so far.
    void timeLapseProgress(int row, const QString &fileId, qint64 bytes, qint64 total);
    void bcSettingsLoaded(int row, int cmdId, bool ok, bool transport, bool protocol,
                          int status, const QVariantMap &fields,
                          const QVariantMap &unknownFields);
    // Emitted on each detection 0->1 transition (feeds the event inbox).
    void detectionEvent(qint64 hostId, int channel, const QString &type, const QString &camera);
    // A quiet event-thumbnail capture finished (path is a local JPEG).
    void eventThumbnailReady(qint64 eventId, const QString &path);
    // A camera (channel >= 0) or a whole host (channel == -1) changed
    // connectivity. name is the camera/host display name.
    void connectivityChanged(qint64 hostId, int channel, const QString &name, bool online);
    // Once per host, ever: an NVR was reached with HTTP/RTSP turned off.
    void limitedNvrNotice(const QString &nvrName);
    void portsLoaded(int row, const QVariantMap &ports);
    // Once per run: a password couldn't be saved to, or read from, the system
    // keyring (issue #49). reason is the keyring's own message.
    void keyringProblem(const QString &reason);

private slots:
    void pollDetections();
    // One poll round for every host, or only `onlyHost`.
    void pollHosts(qint64 onlyHost);

private:
    // The day search itself, once PlaybackSearchGate lets it run. token 0 =
    // a background (neighbour day) search, which the gate doesn't hold;
    // otherwise the gate's token for `slot`, kept through retries and the
    // fallback to the web interface's search.
    void startRecordingSearch(int row, int year, int month, int day, int lens, bool hd,
                              bool background, const QString &slot, quint64 token);
    void searchRecordingsHttp(int row, const QDate &date, bool background = false,
                              const QString &slot = QString(), quint64 token = 0);
    // A foreground day search ended: whether to report it (the newest for
    // its camera lens). Starts the waiting search when it was superseded.
    bool finishDaySearch(const QString &slot, quint64 token);
    PlaybackSearchGate m_searchGate;
    // The cache key of a day search: date, lens, stream, storage.
    QString recordingDayKey(int row, const QDate &date, int lens, bool hd) const;
    void searchRecordingDaysHttp(int row, int year, int month);
    // One model row = one camera. A standalone camera is a host with a single
    // channel (0); an NVR fans out into one Entry per online channel, all sharing
    // the same host connection (hostId, addr, credentials, client).
    // Why a host isn't online. Drives both the sidebar visuals and the retry
    // policy: Unreachable is auto-retried with backoff (device off, wrong IP,
    // network down — retrying is free), and so is Protocol (it answered
    // nothing usable, before any login); Auth/Locked are NEVER auto-retried,
    // because each rejected login burns the firmware's lockout counter.
    // Denied: the device answered the login 406 (final, like Auth).
    enum class Problem { None, Connecting, Unreachable, Auth, Locked, Protocol, Denied };

    // Logging (Settings → This PC → General → Log): device state changes and
    // every failure the UI is told about, from this model's own signals, so
    // no call site has to remember to log.
    void installLogHooks();
    void logStateChanges(int first, int last);
    QString logLabel(int row) const;
    QHash<QString, QString> m_loggedState; // "host/channel" -> last logged state

    struct Entry {
        HostRecord rec;    // host connection (shared across an NVR's channels)
        int channel = 0;   // channel index on the host
        QString chanName;  // camera name for this channel
        QString chanModel; // The camera's model behind an NVR
        bool online = false;
        QString status;
        Problem problem = Problem::Connecting; // until first validation lands
        int rotationOverride = 0;              // user view-rotation fix (degrees CW)
        int ptzLens = -1;                      // dual-lens: the lens PTZ is steering
        QString mainCodec = QStringLiteral("h264"); // sub stream is always h264
        QSize mainSize;                             // GetEnc-declared main resolution
        QSize subSize;                              // GetEnc-declared sub resolution
        QString uid;                                // per-camera UID (Baichuan playback)
        QString password;                           // in-memory only (keyring at rest)
        bool primed = false;                        // password loaded?
        bool baichuanPlayback = false;              // last day search went over Baichuan
        api::ChannelCaps caps;                      // this channel's capabilities
        int lightState = -1;                        // -1 unknown, 0 off, 1 on
        bool talk = false;                          // channel supports two-way audio
        bool isAdmin = false;                       // logged-in user may edit settings
        api::BatteryInfo battery;                   // battery/solar state (if any)
        // Seconds to add to a wall-clock epoch to get the NVR's playback reference
        // clock (PlaybackTime − StartTime), learned from the last recording search.
        // The HTTP-FLV playback endpoint seeks by this reference, not wall-clock.
        qint64 playbackOffsetSecs = 0;
        // Recording file boundaries (wall-clock start,end epochs) from the last
        // search. FLV playback must start on a boundary and use `seek` for the
        // offset into the file, so a scrub is snapped to the containing file.
        QVector<std::pair<qint64, qint64>> recordingFiles;
        // setPlaybackSdCard, and the SD search's files (name, start, end
        // epochs) that SD playback opens by name (BaichuanClient::SdFile).
        bool playSdRecord = false;
        QList<std::tuple<QString, qint64, qint64>> sdFiles;
        // dayCacheGen drops searches that finish after
        // clearRecordingDayCache.
        struct DaySnapshot {
            QVariantList segments;
            QVector<std::pair<qint64, qint64>> files;
            QList<std::tuple<QString, qint64, qint64>> sdFiles;
            qint64 playbackOffsetSecs = 0;
            bool haveOffset = false;
            bool baichuan = false;
        };
        QHash<QString, DaySnapshot> dayCache;
        quint64 dayCacheGen = 0;
        // Persistent authenticated client for the host, shared by its channels.
        std::shared_ptr<ReolinkHttpClient> client;
    };
    static bool sirenAllowed(const Entry &e);
    // setPlaybackFeatureTrack is on and `lens` supports the tracking stream.
    static bool trackStreamActive(const Entry &e, int lens);
    // Smart Security Summary: req plus "known" [{channel, uid, lensCount}]
    // of the host behind row when the caller left it out.
    QVariantMap withSummaryChannels(int row, QVariantMap req) const;

    // One camera's validated state (channel within a host).
    struct ChannelResult {
        int channel = 0;
        QString name;
        QString model; // the camera's own model (NVR: cmd 318 <type> / typeInfo)
        bool online = false;
        QString codec; // empty = unknown; the stream is probed instead of assumed
        QSize mainSize; // GetEnc-declared main/sub resolution (for rotation detection)
        QSize subSize;
        QString uid;
        api::ChannelCaps caps;
        int lightState = -1; // -1 unknown, 0 off, 1 on
    };

    // Outcome of a worker-thread validation, applied back on the GUI thread.
    struct Validation {
        bool online = false;
        QString status;
        Problem problem = Problem::Unreachable;
        QString hostName; // device/NVR name from GetDevInfo
        QString model;
        int channelNum = 0;
        // Baichuan-only NVR whose HTTP (80/443) or RTSP (554) port is closed:
        // no HTTP abilities, so PTZ and two-way audio controls are missing.
        bool portsLimited = false;
        bool isAdmin = false;
        bool talk = false;
        QString password;
        api::BatteryInfo battery;
        std::shared_ptr<ReolinkHttpClient> client;
        QVector<ChannelResult> channels; // one per camera to show
        // The keyring answered but had no password yet (still starting at
        // login): re-check it soon instead of logging in with none.
        bool keyringWait = false;
        // The keyring itself couldn't be read (locked, prompt dismissed, no
        // Secret Service), as opposed to answering without an entry.
        bool keyringDown = false;
        // The credentials were sent and refused with a status that is
        // retried a few times only (BaichuanSession::FailKind::Refused).
        bool loginRefused = false;
        // ... and that refusal left the account blocked (kRefusalAttempts).
        bool refusalsEnded = false;
        // The login DeviceInfo <sleep> == 1 (privacy mode), -1 = no native
        // login read it.
        int sleepMode = -1;
        int sdkChannelNum = -1;
        int sdkDeviceType = 0;
    };

    // Runs on a worker: loads the password from the keyring (or stores newPassword
    // first), logs in, fetches device info + encoding + abilities, updates the row
    // on the GUI thread. storeNew persists newPassword to the keyring first.
    // fromKeyringRetry: the automatic retry of a host parked for the keyring
    // (keyringAnswered); with no saved password it stays parked rather than
    // log in with an empty one.
    // userAsked: Add, Reconnect or Update credentials. Only then is an empty
    // password tried for a host without a saved one, unless it worked before.
    void validateAsync(qint64 hostId, const QString &newPassword = QString(),
                       bool storeNew = false, bool fromKeyringRetry = false, bool userAsked = false);
    int rowForHostId(qint64 hostId) const;
    void applyConnectivity(qint64 hostId, bool transportOk, const QHash<int, bool> &chanOnline);
    // Its channel-level part: cameras that dropped or returned.
    void applyChannelOnline(qint64 hostId, const QHash<int, bool> &chanOnline);
    // A camera's detection reading from the HTTP poll or the Baichuan alarm
    // report: raises detectionEvent for each type that just started. `gen`:
    // the table generation the reading was taken at (-1 = now).
    enum class DetectionSource { Poll, Push };
    void applyDetectionState(qint64 hostId, int channel, const api::DetectionState &state,
                             const QString &camera, DetectionSource source, qint64 gen = -1);
    // Shared body of startBaichuanPlayback/startBaichuanLive (startEpoch<=0 = live).
    void startBaichuan(int row, qint64 startEpoch, rl::StreamPlayer *player, bool mainStream,
                       int lens = 0, rl::StreamPlayer *second = nullptr);
    // A wall-clock epoch as Baichuan by-time playback (cmd 143) wants it for this row.
    qint64 baichuanPlaybackEpoch(int row, qint64 epoch) const;
    // setPlaybackFiles' list for `row`, in the device's playback epochs.
    QList<bcreplay::Span> replaySpans(int row) const;
    struct EventClip {
        qint64 start = 0;
        qint64 end = 0;
        int logicChn = 0;
    };
    QHash<int, EventClip> m_eventClips; // row -> setEventClip
    QList<bcreplay::Span> spansOf(int row, const QList<QPair<qint64, qint64>> &files) const;
    static QList<QPair<qint64, qint64>> filePairs(const QVariantList &files);
    std::shared_ptr<std::atomic<bool>> m_exportCancel; // set while an export runs
    qint64 m_exportHostId = -1;                         // the host it reads from
    std::shared_ptr<std::atomic<bool>> m_motionTrackCancel; // set while a motion track runs
    struct EventLogSession;                              // DeviceManagerEventLog.cpp
    QHash<qint64, std::shared_ptr<EventLogSession>> m_eventLogSessions; // host id -> running search
    QThreadPool m_eventLogPool;                          // searches wait here between pages
    qint64 m_motionTrackHostId = -1;
    struct OnlineTiming {
        QSet<QString> streams;   // panes streaming this device
        QTimer *timer = nullptr;
        bool armed = true;
    };
    QHash<qint64, OnlineTiming> m_onlineTiming; // per host id
    std::shared_ptr<std::atomic<bool>> m_backupWatchStop; // set to stop the backup state poll
    QVariantMap timeLapseRun(BcRpc &bc, BaichuanControl *own, const QString &action, const QVariantMap &args,
                             int ch, const QString &uid, const std::atomic<bool> *stop,
                             const std::function<void(const QString &, qint64, qint64)> &progress);
    struct ExpansionScan;
    std::shared_ptr<ExpansionScan> m_expScan; // the pairing scan session
    struct ChimeScan;
    std::shared_ptr<ChimeScan> m_chimeScan; // the chime pairing scan session
    std::shared_ptr<std::atomic<bool>> m_tlFetchStop;     // set to stop a time lapse fetch
    qint64 m_tlFetchHostId = -1;
    void applyValidation(qint64 hostId, const Validation &v);
    void postValidation(qint64 hostId, const Validation &v); // marshals to GUI thread
    void postKeyringProblem(const QString &reason);           // marshals to GUI thread
    bool m_keyringProblemShown = false;
    // A keyring read's answer (validateAsync, on m_keyringPool).
    struct KeyringRead {
        QString password;
        bool have = false; // a password: the saved one or the new one
        bool down = false; // the keyring couldn't be read
        bool open = false; // it was unlocked: a missing entry really is missing
        QString error;
    };
    // Hosts parked as "keyring unavailable"; revalidated by keyringAnswered.
    QSet<qint64> m_keyringParked;
    void keyringAnswered(qint64 hostId);
    std::shared_ptr<ReolinkHttpClient> clientFor(int row);
    // PTZ goes over the native protocol first (TCP 9000, one session kept
    // open per device) and falls back to HTTP for devices that have it
    // (issue #65: an E1 has only the native protocol).
    // The device's native PTZ session; null for a stream or before login.
    std::shared_ptr<NativePtzLink> ptzLinkFor(int row);
    // The HTTP client to fall back on; null when the device is native-only.
    std::shared_ptr<ReolinkHttpClient> ptzHttpFor(int row);
    // Run job off the GUI thread: on the native session's thread, in order
    // with the device's other PTZ jobs (link null when there's no session).
    void runPtzJob(int row, std::function<void(NativePtzLink *link)> job);
    // Fetch the device's pictures of presets with no local thumbnail yet;
    // then ptzStateLoaded(row, { PresetImages: true }).
    void syncPresetImages(int row, const QVariantList &presets);
    // An HTTP-only PTZ Set*/PtzCtrl command (patrol, preset save/delete, AI
    // tracking: no known native form); reports ptzCommandDone.
    void runPtzCommand(int row, const QString &label, const Json &command);
    // A native-only PTZ command (3D positioning, home options); reports ptzCommandDone.
    void runBaichuanPtzCommand(int row, const QString &label, quint32 cmdId,
                               const QByteArray &body, int lens = -2 /* NativePtzLink::kSelectedLens */);
    QHash<qint64, std::shared_ptr<NativePtzLink>> m_ptzLinks; // by host id
    // The host's shared Baichuan control session (BcHostSession): the
    // feature reads and writes of every settings page go over it, one login
    // per visit instead of one per read. Made on the GUI thread, used from
    // workers through a BcLease. Null for a stream or before login.
    std::shared_ptr<BcHostSession> controlSessionFor(int row);
    // What the session remembers of the device (abilities) may be stale
    // after this change; `reconnect` also logs in afresh (new DeviceInfo
    // and channel list).
    void invalidateControlSession(qint64 hostId, bool reconnect = false);
    void addChannelDevice(qint64 hostId, const BaichuanControl::Params &params, const QVariantMap &args);
    void finishChannelManage(qint64 hostId, const QString &action, const QVariantMap &result, bool changed);
    QHash<qint64, std::shared_ptr<BcHostSession>> m_controlSessions; // by host id
    // Panorama stitch sessions, one per host (DeviceManagerPanorama.cpp);
    // our panorama sessions (made on first use) and each start's token.
    PanoramaSessions *panoramaSessions();
    PanoramaSessions *m_panoramaSessions = nullptr;
    QHash<QString, QList<qint64>> m_panoramaStartTokens; // "hostId:channel:lens" -> starts in flight, oldest first
    void panoramaControl(qint64 hostId, int channel, int lens, const QString &action, bool ok,
                         int status, const QString &error);
    void onPanoramaSessionEvent(const QString &device, int channel, int subChannel, const QString &type,
                                const QVariantMap &data);
    // An offline channel's sessions end; a changed camera also drops its
    // stored panoramas.
    void panoramaChannelOffline(qint64 hostId, int channel);
    void panoramaChannelsUpdated(qint64 hostId, const QVector<ChannelResult> &channels);
    QHash<qint64, std::shared_ptr<PanoramaLink>> m_panoramaLinks;
    PanoramaLink *panoramaLinkFor(int row);
    void panoramaReport(qint64 hostId, int channel, int lens, const QVariantMap &report);
    QString panoramaPrecheck(int row, int lens) const;
    // Native sessions keep the login they were made with: drop the host's
    // when its login or address changes or it is removed.
    void dropNativeSessions(qint64 hostId);
    void onPtzPush(qint64 hostId, quint32 cmdId, const QByteArray &xml); // GUI thread
    void onPtzTaskPush(qint64 hostId, const QByteArray &xml);
    void updatePinpointListening(qint64 hostId);
    // cmd-723 markers: host id -> (channel << 8 | subChannel) -> point.
    QHash<qint64, QHash<int, QPointF>> m_pinMarkers;
    QHash<qint64, QHash<int, int>> m_pinWatchers; // host id -> channel -> watching panes
    QHash<qint64, QHash<int, int>> m_taskWatchers; // host id -> channel -> panes showing the bubble
    QHash<qint64, QHash<int, int>> m_ptzTasks;     // host id -> channel -> bcptz::PtzTask
    QHash<qint64, QHash<int, int>> m_sportWatchers; // host id -> channel -> views showing it
    // Privacy Mode (DeviceManagerPrivacyState.cpp): host id -> channel ->
    // on, and the views listening for cmd-623 pushes.
    QHash<qint64, QHash<int, bool>> m_privacyOn;
    QHash<qint64, QHash<int, int>> m_privacyWatchers;
    // Hosts whose session listens for 623 pushes with no view watching (a
    // privacy-capable camera that is online).
    QSet<qint64> m_privacyBackground;
    // Baichuan alarm reports (DeviceManagerAlarmPush.cpp). The host's
    // native session (m_ptzLinks) also listens for wire 33 / 145 pushes
    // while the host is online, mains powered and signed in.
    void updateAlarmListening(qint64 hostId);
    bool hostIsBatteryDevice(qint64 hostId) const;
    void onAlarmSessionPush(qint64 hostId, quint64 gen, quint32 cmdId, const QByteArray &xml);
    void onAlarmSessionEvent(qint64 hostId, quint64 gen, NativePtzLink::SessionEvent ev, int subscribe);
    void onAlarmReport(qint64 hostId, const QByteArray &xml);
    void onCameraStateReport(qint64 hostId, const QByteArray &xml);
    // Forget what the host's session reported (it dropped, or went away):
    // its cameras' alarm state reads off again.
    void clearAlarmPush(qint64 hostId);
    // The session is logged in, its start-alarm-report got 200 and a wire-33
    // report has been read on it (pushSessionHealthy).
    bool alarmPushHealthy(qint64 hostId) const;
    // After a change to the host's push state: if it went healthy or stopped
    // being so, the detection table starts over for the host.
    void alarmHealthMaybeChanged(qint64 hostId, bool wasHealthy);
    struct AlarmPushHost {
        quint64 gen = 0;          // the link these belong to (m_ptzLinkGen)
        bool open = false;        // its session is logged in
        int subscribe = 0;        // that session's wire-192 status (0 no answer yet, -1 not sent)
        bool cameraState = false; // a wire-145 report came on it
        bool reportSeen = false;  // a wire-33 report was read on it
        bcalarm::AlarmStore alarms;
    };
    QHash<qint64, AlarmPushHost> m_alarmPush;
    QSet<qint64> m_alarmListen; // hosts kept listening for alarm reports
    QSet<qint64> m_pollAgain; // hosts to poll again once their poll in flight ends
    quint64 m_ptzLinkGen = 0;
    // The login's <channelNum> / device type per host (Validation).
    struct PrivacyHost {
        int channelCount = -1;
        int deviceType = 0;
    };
    QHash<qint64, PrivacyHost> m_privacyHosts;
    struct PirState {
        bool known = false;
        bool on = false;
        int rfId = 0;
        bool wired = false;
    };
    QHash<qint64, QHash<int, PirState>> m_pir;
    QSet<qint64> m_pirProbing;
    // (host, channel) -> the switch's target and when it expires (ms since
    // epoch).
    struct PrivacyPending {
        bool target = false;
        qint64 expireAt = 0;
    };
    QHash<QPair<qint64, int>, PrivacyPending> m_privacyListPending;
    bool privacyListState(const Entry &e, int channel) const;
    QString privacyButtonState(const Entry &e) const;
    QString privacyAction(const Entry &e) const;
    bool privacyDeviceItem(const Entry &e) const;
    int privacyChannelCount(qint64 hostId) const;
    bool privacyBinocular(qint64 hostId) const;
    void updatePrivacyBackground(qint64 hostId);
    void probePirHost(qint64 hostId);
    void emitPrivacyRows(qint64 hostId);
    // One channel, and on a binocular device its other channel too; login =
    // every channel of the host.
    void setPrivacyMode(qint64 hostId, int channel, bool on, bool syncBinocular);
    void setHostPrivacyMode(qint64 hostId, bool on);
    void onSleepStatusPush(qint64 hostId, const QByteArray &xml);
    void installPrivacyHooks();
    QHash<qint64, bcfeatures::SportStatus> m_sportStatus; // host id -> last cmd-860 push
    void onSportPush(qint64 hostId, const QByteArray &xml);
    struct PtzCalib {
        bool selfTesting = false;
        bool selfTestPolling = false;
        bool autoRunning = false;
        bool autoLocal = false;
        int percent = 0;
        qint64 stoppedAtMs = -1; // QDateTime ms when it last ended (late pushes ignored for 30 s)
    };
    QHash<qint64, QHash<int, PtzCalib>> m_ptzCalib; // host id -> channel
    void setPtzCalib(qint64 hostId, int channel, const PtzCalib &c);
    void emitPtzCalibMessage(qint64 hostId, int channel, const QString &text);
    void pollSelfTest(qint64 hostId, int channel, int lens);
    void onAutoCalibPush(qint64 hostId, const QByteArray &xml);
    int rowFor(qint64 hostId, int channel) const;
    void renameBaichuanHost(qint64 hostId, const QString &name);
    // Whether rows first..first+count-1 hold the channels of `fresh`, in order.
    bool sameChannels(int first, int count, const QVector<Entry> &fresh) const;
    // A camera by host and channel. Worker results carry one instead of a
    // row number: rows move when a host is removed or a reconnect rebuilds
    // an NVR's channels while a job runs.
    struct RowRef {
        qint64 hostId = -1;
        int channel = -1;
    };
    RowRef rowRef(int row) const
    {
        if (row < 0 || row >= m_entries.size())
            return {};
        return {m_entries.at(row).rec.id, m_entries.at(row).channel};
    }
    // The camera's row now, or -1 when it is gone.
    int rowOfExact(const RowRef &ref) const { return ref.hostId < 0 ? -1 : rowFor(ref.hostId, ref.channel); }
    // Runs fn(row) on the GUI thread with the camera's row at that time; a
    // result for a camera that is gone is dropped. Callable from any thread.
    template <typename Fn>
    void postToRow(const RowRef &ref, Fn &&fn)
    {
        QMetaObject::invokeMethod(
            this,
            [this, ref, fn = std::forward<Fn>(fn)]() mutable {
                const int row = rowOfExact(ref);
                if (row >= 0)
                    fn(row);
            },
            Qt::QueuedConnection);
    }
    // postToRow for results that also clear state: fn(-1) when it is gone.
    template <typename Fn>
    void postToRowAlways(const RowRef &ref, Fn &&fn)
    {
        QMetaObject::invokeMethod(
            this, [this, ref, fn = std::forward<Fn>(fn)]() mutable { fn(rowOfExact(ref)); },
            Qt::QueuedConnection);
    }
    void setPtzTask(qint64 hostId, int channel, int status);
    void clearPtzTasks(qint64 hostId);
    TalkSession *m_talk = nullptr; // the running two-way talk, if any
    // The camera of the running talk, by host and channel; talkRow() is its
    // row now (-1 with no talk or once the camera is gone).
    RowRef m_talkRef;
    int talkRow() const { return m_talk ? rowOfExact(m_talkRef) : -1; }
    int m_talkState = 0;

    Database *m_db;
    CredentialStore *m_credentials;
    QVector<Entry> m_entries;
    // Baichuan feature reads. A settings page can ask for a dozen features on
    // every camera of an NVR at once, and the NVR refuses the hello past a
    // few sessions, so each host's reads wait their turn in HostReadQueue
    // (m_reads) and run here, at most 3 per host. Writes have their own
    // (m_writePool). Declared before m_pending so it outlives the futures
    // m_pending drains.
    QThreadPool m_featurePool;
    struct CoverState;
    mutable std::shared_ptr<CoverState> m_covers; // DeviceManagerCovers.cpp
    std::shared_ptr<CoverState> covers() const;
    void queuePlaybackCover(int row, const QVariantMap &seg, bool promote);
    void runCoverQueue(std::shared_ptr<CoverState> c);
    // Forget the covers queued for a host whose login was refused.
    void dropHostCovers(qint64 hostId);
    // Device writes run here, one queue per host (HostWriteQueue), apart from
    // the reads so a waiting write never takes a read's thread.
    QThreadPool m_writePool;
    // Keyring calls, one at a time and in the order they were asked for, off
    // the GUI thread (a locked keyring can block on its unlock prompt).
    QThreadPool m_keyringPool;
    // Device sessions per host from feature reads and writes together: no
    // more than when both shared m_featurePool's 4 threads.
    // fetchFeature, fetchBcConfig, fetchAlerts and fetchPorts (the settings
    // page's reads) all run on the host's shared control session
    // (runSharedRead), so a page that asks for many at once logs in once.
    HostSessionLimit m_sessions{4};
    // Every worker job, so the destructor can wait for the running ones.
    PendingJobs m_pending;
    HostWriteQueue m_writes{&m_pending, &m_writePool, &m_sessions};
    // Device reads wait here, per host, and go to the feature pool only
    // with one of the host's read slots in hand.
    HostReadQueue m_reads{&m_pending, &m_featurePool, &m_sessions};
    // A device read on the feature pool, holding one of the host's session
    // slots while it runs. `scope`: the settings page's (see pageRead); its
    // reads not started yet are dropped when the page asks with a new one.
    template <typename Fn>
    void runRead(qint64 hostId, Fn &&fn, const QString &scope = QString())
    {
        m_reads.enqueue(hostId, std::function<void()>(std::forward<Fn>(fn)), scope);
    }
    // A read over the host's shared control session: queued in the same
    // line, but without a read slot. It starts once the session holds its
    // own slot (reserved without waiting, and kept for the job until it
    // ends), so its pool thread never waits for one.
    template <typename Fn>
    void runSharedRead(qint64 hostId, const std::shared_ptr<BcHostSession> &session, Fn &&fn,
                       const QString &scope = QString())
    {
        m_reads.enqueue(hostId, std::function<void()>(std::forward<Fn>(fn)), scope, sessionGate(session),
                        sessionUngate(session));
    }
    // BcHostSession::reserveSlot / releaseReservation as a HostReadQueue
    // gate: the reservation lasts from the job's start to its end.
    static std::function<bool()> sessionGate(const std::shared_ptr<BcHostSession> &session);
    static std::function<void()> sessionUngate(const std::shared_ptr<BcHostSession> &session);
    // While pageRead runs: the scope its fetch call queues the read with.
    // GUI thread only.
    QString m_readScope;
    // The description pageReadDone reports for the read being asked for now
    // (empty outside pageRead).
    QVariantMap m_readDesc;
    // A job of requests and replies on the row's host: `job` gets the
    // session to talk on (BcJobSession: the shared control session where it
    // can be used) and calls its open(). A write goes in the host's write
    // queue, a read in its read queue. Transfers, push listeners and
    // searches that hold a device handle keep a session of their own.
    void runHostJob(int row, bool write, const BaichuanControl::Params &params,
                    std::function<void(BcJobSession &)> job);
    // The same from another thread, with the session taken beforehand on
    // the GUI thread (controlSessionFor).
    void runHostJob(qint64 hostId, const std::shared_ptr<BcHostSession> &session, bool write,
                    const BaichuanControl::Params &params, std::function<void(BcJobSession &)> job);
    // PtzCtrl moves and stops for one camera go out one at a time and only the
    // newest unsent one is kept. A joystick sends many updates; with a task per
    // command a stop could overtake an older move and leave the camera running.
    // Keyed by (host id, channel); one worker at a time drains `pending`.
    struct PtzMotion {
        QMutex mutex;
        QString op;              // next move ("Stop" included) to send
        int speed = 0;
        bool hasPending = false;
        bool sending = false;    // a worker is draining this camera's queue
    };
    QHash<QPair<qint64, int>, std::shared_ptr<PtzMotion>> m_ptzMotion;
    void sendPtzMotion(int row, const QString &op, int speed);

    QTimer m_pollTimer;
    // Keyed by "hostId:channel" so each NVR camera is tracked independently.
    DetectionTable m_detections; // each camera's last reading, for off -> on edges
    DetectionTable m_detectionsBySource[2]; // the same per source (poll, push), for the edge log
    QHash<QString, bool> m_pollInFlight;                 // avoid overlapping polls
    QHash<qint64, int> m_hostFails; // consecutive poll transport failures per host
    // Firmware upgrade (DeviceManagerFirmware.cpp).
    QString firmwareCacheDir() const;
    // A host the device itself factory reset (Restore without keeping the
    // password, a finished hub migration): "admin" with an empty password is
    // stored; we mark the host as needing credentials.
    void markHostFactoryReset(qint64 hostId);
    QNetworkAccessManager *m_fwNam = nullptr;
    QPointer<QNetworkReply> m_fwReply;
    std::atomic<bool> m_fwCancel{false};
    QSet<qint64> m_justAdded; // added this session, not signed in yet
    // prepareReplyAudio's PCM per camera (host id, channel).
    QHash<QPair<qint64, int>, QByteArray> m_replyPcm;
    QPair<qint64, int> pcmKey(int row) const
    {
        const RowRef r = rowRef(row);
        return {r.hostId, r.channel};
    }
    // markTrackLimit's left end per (host id, channel): pan and picture.
    // Written by write jobs, which run for several hosts at once.
    QMutex m_trackMarksMutex;
    QHash<QPair<qint64, int>, QPair<int, QByteArray>> m_trackMarks;

    // Auto-retry of Unreachable hosts, driven by the poll tick. Backoff doubles
    // 15s -> 300s cap; cleared on success or when the failure is Auth/Locked
    // (those wait for the user — see Problem).
    QHash<qint64, QDateTime> m_nextRetryAt;
    // Hosts whose stream login was refused (see reportStreamAuthRejected).
    QHash<qint64, int> m_streamAuthRejected; // host id -> streamretry::AuthKind (1-4)
    void clearStreamAuthRejected(qint64 hostId);
    int streamAuthStateOfHost(qint64 hostId) const;
    void setHostStreamAuth(qint64 hostId, int kind); // never replaces Locked
    void markLoginRejected(qint64 hostId, Problem problem, const QString &status);
    static QString streamAuthStatus(int kind);
    static QString streamAuthProblem(int kind);
    // The host's account as bc::LoginGuard knows it (address, username):
    // one for every port (native, HTTP API, RTSP).
    static QList<std::shared_ptr<bc::LoginGuard>> loginGuards(const HostRecord &rec);
    // A login's answer blocked an account (bc::LoginGuard's hook, any thread).
    void onLoginBlocked(const QString &host, const QString &username, const QString &password,
                        int refusal);
    QHash<qint64, int> m_retryDelaySecs;
    QSet<qint64> m_validating;      // hosts with a validation in flight
    // Since this model was made: how long a missing keyring entry is taken
    // as "the keyring isn't ready yet" (see validateAsync).
    QElapsedTimer m_sinceStart;

    // The in-flight Baichuan playback session, so a scrub can seek it in place.
    // Weak: the StreamPlayer owns the client's lifetime.
    std::weak_ptr<BaichuanClient> m_playbackClient;
    // Each lens's latest playback session, for in-place seek: a binocular
    // view without V2 plays the two lenses in two sessions (one V1 stream per
    // group).
    std::weak_ptr<BaichuanClient> m_lensClient[2];
    int m_lensRow[2] = {-1, -1};
    int m_playbackRow = -1;
    QHash<int, QList<QPair<qint64, qint64>>> m_playbackFiles; // setPlaybackFiles, per row
    QHash<int, QList<QPair<qint64, qint64>>> m_secondPlaybackFiles; // setSecondPlaybackFiles
    int m_playbackLens = 0; // which lens m_playbackClient plays
    QHash<QString, int> m_searchRetries; // day searches retried after a busy NVR refused a session
    // Accepted recording encryption codes by host address: {code, fileName}.
    // Memory only.
    QHash<QString, QPair<QString, QString>> m_recordKeys;
};

} // namespace rl
