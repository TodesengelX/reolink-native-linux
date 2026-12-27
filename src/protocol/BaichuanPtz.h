#pragma once

#include "protocol/ReolinkApi.h"

#include <QByteArray>
#include <QHash>
#include <QString>
#include <QVariantMap>
#include <QVector>

#include <functional>
#include <optional>

// PTZ over the native Baichuan protocol (TCP 9000): the request bodies and
// the replies turned into the HTTP API's JSON shapes, so the PTZ panel reads
// one format whichever way the device answered. Many cameras without an HTTP
// API (the E1, issue #65) can only be steered this way.
// Cmd 18 PtzControl (move/stop), 19 PtzPreset (go to), 190 preset list,
// 294/295 zoom and focus, 331/332 home ("guard") position, 199 abilities. No
// AGPL neolink code.
namespace rl::bcptz {

constexpr quint32 kCmdControl = 18;
constexpr quint32 kCmdPresetGo = 19;
constexpr quint32 kCmdPresetList = 190;
constexpr quint32 kCmdCruiseSet = 20;
constexpr quint32 kCmdCruiseRead = 64;
constexpr quint32 kCmdZoomFocusRead = 294;
constexpr quint32 kCmdZoomFocusSet = 295;
constexpr quint32 kCmdGuardSet = 331;
constexpr quint32 kCmdGuardRead = 332;
constexpr quint32 kCmdAbilities = 199;
constexpr quint32 kCmdLensTypeInfo = 738;
constexpr quint32 kCmdCoordinateReport = 723;
constexpr quint32 kCmdPtzTaskStatusReport = 810;
// PTZ calibration.
constexpr quint32 kCmdPtSelfTestGet = 340;
constexpr quint32 kCmdPtSelfTestStart = 341;
constexpr quint32 kCmdPtPosCalibrationGet = 834;
constexpr quint32 kCmdPtAutoCalibControl = 842;
constexpr quint32 kCmdPtAutoCalibProgress = 843;
constexpr quint32 kCmdPtAutoCalibStatus = 844;

// Move or stop. `op` is the HTTP API's word (Left, RightUp, ZoomInc, Stop…),
// which the native command takes as is. speed <= 0 leaves it out, for
// cameras that don't take one.
QByteArray controlXml(int channel, const QString &op, int speed);
// Go to a saved preset.
QByteArray presetGoXml(int channel, int presetId);
// Save the current view as preset `presetId` (command setPos), or with
// onlyEditName just rename it (no command); imageName is the preset's picture
// name when the lens keeps one.
QByteArray presetMarkXml(int channel, int presetId, const QString &name, const QString &imageName,
                         bool onlyEditName);
// Delete a preset (command delPos).
QByteArray presetDeleteXml(int channel, int presetId);

// A preset's or the home position's focus area (xPos, yPos, height, width):
// mode 0 global, 1 center, 2 area, on the wire
// <mode>global|center|area</mode>; the rect in picture fractions, used by
// area focus. The writers end every record with
// <xpos/><ypos/><height/><width/> ("%e") and <mode>; the readers map an
// unknown or missing mode to 0.
struct FocusArea {
    int mode = 0;
    double x = 0;
    double y = 0;
    double width = 0;
    double height = 0;
};
// "global" / "center" / "area" -> 0 / 1 / 2, else 0.
int focusModeFromText(const QString &text);
// A preset's or home record's focus area from its state map (presetsState /
// guardState keys focusMode, focusX, focusY, focusWidth, focusHeight).
FocusArea focusAreaFrom(const QVariantMap &m);
// No command, the preset's name and image name as read, and the focus area.
QByteArray presetFocusXml(int channel, int presetId, const QString &name, const QString &imageName,
                          const FocusArea &area);
// Start or stop a patrol (cmd 18 startPatrol / stopPatrol).
QByteArray patrolControlXml(int channel, bool start, int patrolId);

// A patrol ("cruise") as cmd 64 reports it and cmd 20 takes it: 32 key
// position slots, a preset id or -1 each.
struct Cruise {
    static constexpr int kSlots = 32;
    struct Stop {
        int presetId = -1;
        int speed = 32;
        int dwellTime = 10;
        int trackTime = 0;
    };
    bool ok = false;      // a <PtzCruise> reply
    bool present = false; // it lists a cruise
    int intervalTime = 0;
    int maxKeyPosCount = 0;
    int patrolId = 0;
    bool enable = false;
    bool cruising = false;
    int trackEnable = 0;
    QString name;
    QString valueTable;
    QString defSchedule; // the device's default <valueTable>
    QVector<int> intervals; // <timeList><time/>…: patrol interval choices (s)
    Stop stops[kSlots];
};
// Every route the reply lists (patrol 0).
QVector<Cruise> parseCruises(const QByteArray &xml);
// The first route, or one with ok only (or nothing) when none is listed.
Cruise parseCruise(const QByteArray &xml);
QByteArray buildCruise(int channel, const Cruise &c);
// Add a preset at the first free slot (false when full or already in it).
bool cruiseAddPreset(Cruise &c, int presetId);
// Keep the presets `keep` accepts, closing the gaps (true when one went).
bool cruiseKeepPresets(Cruise &c, const std::function<bool(int)> &keep);
// The cruise turns valid. A route that had no stop gets the main track flag
// and, with no schedule of its own, the device's default.
void cruiseSetStops(Cruise &c, const QVector<Cruise::Stop> &stops);
// { PtzPatrol: [{ id, enable, name, running, preset: [{ id, speed,
// dwellTime }] }], native: true }, as the HTTP API's GetPtzPatrol.
QVariantMap cruiseState(const Cruise &c);
// All routes, with the reply's header (parseCruise of the same reply):
// adds mainTrackEnable, intervalTime, intervals [s] and per route
// valueTable / hasSchedule.
QVariantMap cruiseState(const QVector<Cruise> &list, const Cruise &header);

// Absolute zoom or focus position.
QByteArray zoomFocusXml(int channel, bool focus, int pos);
// Home position: command "toGrd" goes there, "setGrd" saves options, and with
// setPos the current view becomes home. enable/timeout are sent back as read,
// since the device takes the whole record. Options (whether the camera
// returns home when idle, after how many seconds) keep the point (needSetPos
// 0); through an RLN8-410 this is the route that works: HTTP SetPtzGuard is
// accepted but ignored, and its "setTime" form is refused. imageName and area
// are the record's own, as read (guardState): the device takes the whole
// record, focus area included.
QByteArray guardXml(int channel, const QString &command, bool enable, int timeoutSecs,
                    bool setPos, const QString &imageName = {}, const FocusArea &area = {});

// cmd 199: each channel's <item> as { leaf tag: integer value }. A sub-item
// (one lens of a dual-lens camera) is counted in "@subItems" and its leaves
// are kept as "@sub<chnID>.<tag>".
QHash<int, QHash<QString, int>> parseAbilityItems(const QByteArray &xml);
// The cmd-199 Support reply's host-level leaves (those directly under
// <Support>, outside every <item>): emailVersion, ftp, battery, …
QHash<QString, int> parseAbilityHost(const QByteArray &xml);

// Lens names of a dual-lens channel. A lens record starts as a copy of its
// channel's item, so a lens without its own <newIspCfg> takes the channel's.
// `lens` -1 = the channel itself.
bool lensTypeInfoSupported(const QHash<QString, int> &item, int lens);
// Reads bit 13 of (a lens record for lens 0/1, the channel's for -1), the
// <aitype> leaf. Returns the lens, -1 for the channel, or -2 when none
// supports it. A standalone binocular device (each lens its own channel)
// isn't handled.
int trackLimitLens(const QHash<QString, int> &item);
// cmd 738 reply <lensTypeInfo><lensType>wide|telephoto|track</lensType>, or
// empty.
QString parseLensType(const QByteArray &xml);
// "telephoto" reads as "track" when the channel supports AI tracking.
QString effectiveLensType(const QString &type, int aiTypes);
// The PTZ abilities of one cmd-199 record (a channel's item, or with prefix
// "@sub<N>." its lens N), from the record's ptzType, ptzControl, ptzPreset
// and ptzPatrol
//             bit 1 -> 201 four-way, bit 16 -> 9 up/down, else 255
//   ptzControl bit 15 The host's part (from the login DeviceInfo): with
//   <ptzType> reported, a standalone camera whose ptzMode is below 2 has no
//   pan/tilt or speed, and with ptzMode 0 no zoom; without <ptzType> the
//   abilities come from ptzMode alone (pan/tilt and speed for ptz/pt, zoom
//   for af/ptz, presets and patrol for ptz/pt unless reported). Nullopt when
//   the record has no <ptzType> and ptzMode is unknown.
struct HostPtz {
    int ptzMode = -1;   // BaichuanSession::DeviceInfo::ptzMode
    bool isIpc = false; // a standalone camera (see isIpcHost)
};
// Dvr, nvr, wifi_nvr and base are not; any other type counts as one when it
// has a single channel.
bool isIpcHost(const QString &type, int channelNum);
// The channel a camera on its own (not an NVR / hub) serves its second lens
// on: 1 when its login lists two channels and cmd 199 describes both, each a
// single lens (TrackMix P760). Else -1.
int secondLensChannel(const QString &type, int channelNum, const QHash<int, QHash<QString, int>> &items);
std::optional<api::LensPtz> ptzAbility(const QHash<QString, int> &record,
                                       const QString &prefix = {}, const HostPtz &host = {});
// A channel's item into caps (ptz, zoom, presets, speed, directions, and
// supportPtz3DLocation with zoom = 3D positioning), plus each lens of a
// dual-lens channel into caps.lensPtz.
void applyPtzAbilities(const QHash<QString, int> &ability, api::ChannelCaps &caps,
                       const HostPtz &host = {});
// Each lens of a channel's item ("@sub<N>." keys), or empty.
QVector<api::LensPtz> lensPtzAbilities(const QHash<QString, int> &ability, const HostPtz &host = {});

// Replies as the HTTP API's Get* values (empty map when the reply has none):
// 190 → { PtzPreset: [{ id, name, imageName, enable: 1 }] }
QVariantMap presetsState(const QByteArray &xml);
// 294 → { ZoomFocus: { zoom: { pos }, focus: { pos } },
//         _range: { ZoomFocus: { zoom: { pos: { min, max } }, focus: … } } }
QVariantMap zoomFocusState(const QByteArray &xml);
// 332 → { PtzGuard: { benable, timeout, bexistPos } }
QVariantMap guardState(const QByteArray &xml);

// One point of a cmd-723 push: where a dual-lens camera's PTZ lens is aimed,
// as fractions of its wide lens's frame. channelId, subChannel, xpos, ypos
// and type ("normal" 0, "pinpoint" 1) are read, comparing as many characters
// as the device's tag has, so the <channel> an RLN8-410 sends (seen 12-11)
// counts as channelId. Keys each point by its channel and subChannel,
// whatever its type.
struct CoordinatePoint {
    int channel = -1;
    int subChannel = 0;
    double x = 0;
    double y = 0;
    int type = 0; // 0 normal, 1 pinpoint
};
QVector<CoordinatePoint> parseCoordinatePoints(const QByteArray &xml);

// What a PTZ camera is busy with, from a cmd-810 push. Tags are compared over
// as many characters as the device's tag has
//   <deviceTaskStatus> or <taskStatus> at the top: the report's own status
//     (a standalone camera's).
//   <statusList><status> items with <channelId>, <deviceTaskStatus> and
//     <taskStatus>, kept with subChannel -1 when either status is set; their
//     <subStatusList><status> items carry a <subChannel> (per lens). Words:
//     none 1, selfChecking 2, panoramaSelfChecking 3, panoramaGenerating 4,
//     manualPtz 5, smartTracking 6, autoPatrol 7, cruisePointPatrol 8,
//     guarding 9, focusing 10, autoFocusing 11, autoCalibration 12, locked
//     13; 0 = not reported.
enum PtzTask {
    TaskUnknown = 0, TaskNone, TaskSelfChecking, TaskPanoramaSelfChecking,
    TaskPanoramaGenerating, TaskManualPtz, TaskSmartTracking, TaskAutoPatrol,
    TaskCruisePointPatrol, TaskGuarding, TaskFocusing, TaskAutoFocusing,
    TaskAutoCalibration, TaskLocked
};
int ptzTaskFromWord(const QString &word); // -1 for an unknown word
struct PtzTaskItem {
    int channel = -1;
    int subChannel = -1;
    int deviceStatus = 0;
    int taskStatus = 0;
};
struct PtzTaskReport {
    int deviceStatus = 0;
    QVector<PtzTaskItem> items;
};
PtzTaskReport parsePtzTaskReport(const QByteArray &xml);

// ---- PTZ calibration ------------------------------------------------------
// Gates, all from cmd-199 records.
// Asks the host record (channel -1) on a standalone camera, the channel's on
// an NVR. A lens record starts as a copy of its item's, so a tag the
// <subItem> leaves out is the item's.
struct CalibrationAbilities {
    bool selfTest = false;     // the channel's own record
    bool posCalibration = false;
    bool autoCalibration = false;
    bool panoramaStitch = false;
    QVector<bool> lensSelfTest;      // per lens, when the item has subItems
    QVector<bool> lensPosCalibration;
    QVector<bool> lensPanoramaStitch;
};
CalibrationAbilities calibrationAbilities(const QHash<QString, int> &item,
                                          const QHash<QString, int> &host, bool hostIsIpc);
// The same into caps (and caps.lensPtz, when it lists the item's lenses).
void applyCalibrationAbilities(const QHash<QString, int> &item, const QHash<QString, int> &host,
                               bool hostIsIpc, api::ChannelCaps &caps);

// ---- Focus settings (BaichuanPtzFocus.cpp) --------------------------------
// The PTZ settings page's "Focus Settings" group.
constexpr quint32 kCmdAutoFocusGet = 224;
constexpr quint32 kCmdAutoFocusSet = 225;
constexpr quint32 kCmdAfAlgorithmGet = 453;
constexpr quint32 kCmdAfAlgorithmSet = 454;
constexpr quint32 kCmdAfModeGet = 707;
constexpr quint32 kCmdAfModeSet = 708;
constexpr quint32 kCmdManualFocus = 709;
// Gates, from the cmd-199 records.
struct FocusAbilities {
    bool autoFocus = false;
    bool defaultMode = false;
    bool algorithm = false;
};
FocusAbilities focusAbilities(const QHash<QString, int> &item);
void applyFocusAbilities(const QHash<QString, int> &item, api::ChannelCaps &caps);

// cmd 707 reply: <mode> "global" (0) or "center" (1), <centerRatio/>,
// <manualHightRatio/>, <manualWidthRatio/> (floats) and
// <range><min/><max/></range>.
struct AfMode {
    bool ok = false;
    int mode = 0; // 0 global focus, 1 center focus
    double centerRatio = 0;
    double manualHeightRatio = 0;
    double manualWidthRatio = 0;
    double rangeMin = 0;
    double rangeMax = 0;
};
AfMode parseAfMode(const QByteArray &xml);
// cmd 708 body: <afMode version="1.1">
// <mode>global|center</mode><centerRatio/><manualHightRatio/>
// <manualWidthRatio/> ("%e"); no <channelId>, the channel rides in the
// extension. The read values go back with only mode changed.
QByteArray afModeXml(const AfMode &m);
// cmd 224 reply: <AutoFocus><channelId/><disable/>; the switch is on when
// disable is 0.
std::optional<bool> parseAutoFocusEnabled(const QByteArray &xml);
// cmd 225 body: <AutoFocus version="1.1"> <channelId/><disable/>.
QByteArray autoFocusXml(int channel, bool enable);
// cmd 453 reply: <algorithm> int; 1 = "standard" (switch on), 0 = "quick".
std::optional<int> parseAfAlgorithm(const QByteArray &xml);
// cmd 454 body: <afAlgorithm version="1.1"> <channelId/><algorithm/>.
QByteArray afAlgorithmXml(int channel, int algorithm);
// cmd 709 body: <manualFocus version="1.1"><xpos/><ypos/><height/><width/>
// ("%e"); x / y are the tap as a fraction of the picture, height / width 0.
// No <channelId>: channel and lens ride in the extension.
QByteArray manualFocusXml(double x, double y);

// cmd 842 body: <PtAutoCalibCtrl version="1.1"><action>start|stop</action>;
// action 0 = start, 1 = stop. Sent with channel -1 (no <channelId>) to a
// standalone camera, else to the channel; no lens (subChannel -1).
QByteArray autoCalibControlXml(bool start);
// cmd 844 reply: <status> idle (1) or processing (2); Nullopt when the reply
// has no <status>.
std::optional<bool> parseAutoCalibProcessing(const QByteArray &xml);
// cmd 843 push: totalPointNum, calibratedPointNum, result "success" (1) /
// "fail" (2), failReason (sceneBad, unknown). -1 = not reported. Calibrated
// (clamped to 0..total) * 100 / total, or -1 without a positive total.
struct AutoCalibProgress {
    int total = -1;
    int calibrated = -1;
    QString result;     // "success", "fail" or empty while running
    QString failReason;
    int channel = -1;   // a <channelId> in the push, if the device sends one
    int percent() const;
};
AutoCalibProgress parseAutoCalibProgress(const QByteArray &xml);
// cmd 340 reply: <testStat>; 1 = the self test is running. -1 when absent.
int parseSelfTestState(const QByteArray &xml);
// -1 when absent.
struct PosCalibration {
    int calibrated = -1;
    int needRecalib = -1;
};
PosCalibration parsePosCalibration(const QByteArray &xml);

// ---- Zoom multiples (BaichuanPtzZoom.cpp) ---------------------------------
// PTZ console "Zoom": (<ptzControl> bit 19, per lens) "Quick Zoom" buttons
// and a scale ruler of zoom multiples instead of the zoom slider or buttons.
constexpr quint32 kCmdZoomMultipleGet = 812;
constexpr quint32 kCmdZoomMultipleSet = 813;
// cmd 812 reply: leaves <currentZoomMultiple>, <maxZoomMultiple> and
// <zoomMultiples> holding up to 128 <multiple> floats, any root. ok = the
// reply parsed.
struct ZoomMultipleInfo {
    bool ok = false;
    double current = 0;
    double max = 0;
    QVector<double> multiples; // as sent
};
ZoomMultipleInfo parseZoomMultipleInfo(const QByteArray &xml);
// Finite and > 0; up to 4 only 1, 1.2, 1.4, 1.6, 1.8, 2, 2.3, 2.6, 3, 3.5, 4,
// above 4 only whole numbers (1e-4 tolerance); distinct, sorted.
QVector<double> availableZoomMultiples(const QVector<double> &multiples);
// First, the value nearest the midpoint of first and last (ties -> the
// smaller), last; empty for none.
QVector<double> quickZoomValues(const QVector<double> &values);
// The value if finite and > 0, else the first of `values`, else 1.
double validZoomMultiple(double value, const QVector<double> &values);
QString formatZoomMultiple(double value);
// The largest value, whole numbers 1..4, and multiples of 5 from 10.
bool zoomRulerShowsLabel(double value, double maxValue);
// cmd 813 body: <zoomInfo version="1.1"> <zoomMultiple> ("%e"); channel and
// lens ride in the extension.
QByteArray zoomMultipleXml(double value);

} // namespace rl::bcptz
