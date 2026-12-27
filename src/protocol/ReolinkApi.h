#pragma once

#include "Json.h"

#include <QDateTime>
#include <QString>
#include <QVariant>
#include <QVector>

namespace rl {

// Pure request-building and response-parsing for the Reolink HTTP-CGI JSON
// API. No I/O here — everything is unit-testable. Transport lives in
// ReolinkHttpClient.
// Wire shape.
//   POST http(s)://host:port/cgi-bin/api.cgi?cmd=<FirstCmd>&token=<token>
//   body: JSON array of {"cmd"..., "action": 0|1, "param": {...}} response:
//   JSON array of {"cmd"..., "code": 0, "value": {...}}
//        or {"cmd"..., "code": 1, "error": {"rspCode": <neg>, "detail":
//        "..."}}
namespace api {

// rspCode values observed across firmware (behaviors validated against reolink_aio/HA;
// treat as "observed, verify against target firmware" per DESIGN.md §4).
enum RspCode {
    RspLoginRequired = -6,   // "please login first" — token missing/expired
    RspLoginFailed = -7,     // generic login failure (older firmware)
    RspNotSupported = -9,    // command not supported by this device
    RspPasswordWrong = -502, // wrong password (verified on real firmware; carries
                             // error.auth_warning_info.remain_times before lockout)
};

struct CommandResult {
    QString cmd;
    bool ok = false;
    Json value;      // "value" object when ok
    Json range;      // optional device-reported ranges (e.g. WhiteLed.bright)
    int rspCode = 0; // negative device error when !ok
    QString detail;
};

struct BatchResult {
    bool transportOk = false; // false: malformed/unparseable body
    QString error;
    QVector<CommandResult> results;
    // True when any command failed because the token is missing/expired.
    bool needsRelogin() const;
};

Json command(const QString &cmd, Json param = Json::object(), int action = 0);
Json loginBody(const QString &username, const QString &password);

// JSON <-> QVariant bridge so QML settings panels can bind directly to device
// config without a typed parser per command.
QVariant toVariant(const Json &j);
Json toJson(const QVariant &v);

QString apiUrl(const QString &host, int port, bool https, const QString &firstCmd,
               const QString &token = {});

BatchResult parseBatch(const QByteArray &body);

struct LoginResult {
    bool ok = false;
    QString token;
    int leaseTimeSec = 0;
    QString error;
    bool wrongPassword = false; // rspCode -502
    int remainingAttempts = -1; // error.auth_warning_info.remain_times (-1 = unknown)
};
LoginResult parseLogin(const QByteArray &body);

// rtsp://user:pass@host:554/<codec>Preview_<NN>_<main|sub> channel is 0-based
// (as the HTTP API uses); the RTSP path is 1-based zero-padded.
QString rtspUrl(const QString &host, const QString &username, const QString &password,
                int channel = 0, bool mainStream = true, const QString &codec = QStringLiteral("h264"),
                int port = 554);

// ---- PTZ ------------------------------------------------------------------
// Operations accepted by PtzCtrl (Reolink HTTP API). Directional ops run until a
// matching Stop; ToPos/Auto/Patrol take an id.
namespace ptz {
inline constexpr auto Left = "Left";
inline constexpr auto Right = "Right";
inline constexpr auto Up = "Up";
inline constexpr auto Down = "Down";
inline constexpr auto LeftUp = "LeftUp";
inline constexpr auto RightUp = "RightUp";
inline constexpr auto LeftDown = "LeftDown";
inline constexpr auto RightDown = "RightDown";
inline constexpr auto ZoomInc = "ZoomInc";
inline constexpr auto ZoomDec = "ZoomDec";
inline constexpr auto FocusInc = "FocusInc";
inline constexpr auto FocusDec = "FocusDec";
inline constexpr auto Stop = "Stop";
inline constexpr auto ToPos = "ToPos"; // go to preset (needs presetId)
inline constexpr auto StartPatrol = "StartPatrol"; // needs the patrol's id
inline constexpr auto StopPatrol = "StopPatrol";
} // namespace ptz

// Build a PtzCtrl command. presetId >= 0 is included as `id`: the preset for
// ToPos, the patrol for Start/StopPatrol. Speed is clamped to 1..64.
Json ptzCtrl(int channel, const QString &op, int speed = 32, int presetId = -1);

// Absolute lens move: op "ZoomPos" or "FocusPos", pos within GetZoomFocus's range.
Json startZoomFocus(int channel, const QString &op, int pos);
// Save the camera's current position as preset `id` (enable) or delete it.
Json setPtzPreset(int channel, int id, bool enable, const QString &name = QString());
// Guard position: "toPos" goes there, "setPos" saves the current position.
Json ptzGuardCommand(int channel, const QString &cmdStr);
// (Its options go over Baichuan: bcptz::guardXml, cmd 331.)
// SetAiCfg with only the given fields (e.g. bSmartTrack, trackType) plus channel.
Json setAiCfg(int channel, const Json &fields);

// GET URL that returns a JPEG snapshot of the channel (not JSON). rs is a
// cache-buster the device expects.
QString snapUrl(const QString &host, int port, bool https, int channel, const QString &token,
                const QString &rs = QStringLiteral("reolink"));

// ---- Capabilities (GetAbility) --------------------------------------------
// Per-channel capability flags parsed from Ability.abilityChn[i]. Field names
// follow reolink_aio. Physical visible-light support is tri-state because
// older firmware frequently exposes generic WhiteLed configuration even when
// no lamp exists. Unknown must never be promoted to Supported by such weak
// metadata.
// Whether a controllable light exists, and what product/UI type that light
// is. The transport still uses historical names such as
// WhiteLed/FloodlightManual for BOTH spotlights and floodlights, so never
// infer the semantic type from a command or support-flag name alone.
enum class LightType : int {
    Unknown = -1,
    Spotlight = 0,
    Floodlight = 1,
};

enum class LightSupport : int {
    Unknown = -1,
    Unsupported = 0,
    Supported = 1,
};

LightType lightTypeFromInt(int value);
QString lightTypeKey(LightType type); // "spotlight" | "floodlight" | "unknown"
QString lightSupportKey(LightSupport support); // "supported" | "unsupported" | "unknown"
// Native cmd-199 `ledCtrl` is the strongest physical-hardware signal. When it is
// unavailable, fall back to explicit HTTP GetAbility switch support. Endpoint
// existence, brightness metadata and lightType are intentionally not inputs.
LightSupport resolvedLightSupport(LightSupport httpSupport, LightSupport nativeSupport);
LightType resolvedLightType(LightSupport support, LightType reportedType);
inline bool hasVisibleLight(LightSupport support) { return support == LightSupport::Supported; }

// One lens's PTZ abilities, from its cmd-199 <subItem> (see
// bcptz::ptzAbility for the rules).
struct LensPtz {
    bool pt = false;       // pans and/or tilts
    bool zoom = false;     // optical zoom and focus
    bool speed = false;    // moves take a speed
    bool preset = false;
    bool patrol = false;
    bool presetImage = false; // presets keep a picture on the device
    bool patrolSettings = false; // The patrol settings page
    bool pinpoint = false; // a click on its picture aims the other lens
    bool selfTest = false;       // PTZ self test, "Calibrate" (bcptz::calibrationAbilities)
    bool posCalibration = false; // pinpoint (position) calibration, cmd 834
    bool panoramaStitch = false; // PTZ panorama stitch, wire 811 (bcptz::calibrationAbilities)
    // Tap-to-focus on its picture and 3D location.
    bool manualFocus = false;
    bool location3D = false;
    // Per-preset / home focus area (lenses 0 and 1 only).
    bool roiConfig = false;
    // Zoom by multiples, "Quick Zoom" + scale ruler (cmds 812/813).
    bool zoomMultiple = false;
    int direction = 0;     // 255 eight-way, 201 four-way, 9 up/down, 192 left/right, 0 none
};

struct ChannelCaps {
    bool ptz = false;
    bool ptzPreset = false;
    bool zoom = false;
    bool focus = false;
    bool ptzSpeed = false;      // PtzCtrl honours `speed`
    bool ptzDiagonal = true;    // LeftUp etc.; off when native ptzControl says so
    // Directions the pad offers, as LensPtz::direction; -1 = not reported
    // (HTTP-only devices: eight-way unless ptzDiagonal is off).
    int ptzDirection = -1;
    bool ptz3D = false;         // 3D positioning (Set3DPos / Baichuan 445)
    bool autoFocus = false;     // auto focus can be switched (Baichuan 224/225)
    // Focus Settings rows (bcptz::focusAbilities): Default Focus Mode (cmds
    // 707/708) and Night Mode Focus enhancement (cmds 453/454).
    bool focusDefaultMode = false;
    bool focusAlgorithm = false;
    // Live tap-to-focus (cmd 709) on a single-lens channel: its own
    // <ptzControl> bit 14; lenses: LensPtz.
    bool ptzManualFocus = false;
    // Per-preset / home focus area on a single-lens channel: its own
    // <ptzControl> bit 13; lenses: LensPtz.
    bool ptzRoiConfig = false;
    // Zoom multiples on a single-lens channel: its own <ptzControl> bit 19;
    // lenses: LensPtz.
    bool ptzZoomMultiple = false;
    bool trackShelter = false;
    bool zoomFocusPos = false;  // absolute zoom/focus positions (sliders)
    bool ptzPatrol = false;
    bool ptzPresetImage = false; // see LensPtz::presetImage
    bool ptzPatrolSettings = false; // see LensPtz::patrolSettings
    bool ptzOneKeyCruise = false; // one-key sweep (<ptzPatrol> bit 4, channel or a lens)
    bool hostIsIpc = false;      // a standalone camera (bcptz::isIpcHost), from cmd 199
    // PTZ calibration (bcptz::calibrationAbilities): the self test
    // ("Calibrate"), pinpoint calibration data (cmd 834) and auto
    // calibration ("Pinpoint Calibration", cmds 842-844); per lens in lensPtz.
    bool ptzSelfTest = false;
    bool ptzPosCalibration = false;
    // PTZ panorama stitch, wire 811: the channel record's own <ptzControl>
    // bit 18; lenses: LensPtz.
    bool ptzPanoramaStitch = false;
    bool ptAutoCalibration = false;
    bool aiTrack = false;       // AI auto-tracking (SetAiCfg bSmartTrack)
    bool ai = false;
    bool aiPeople = false;
    bool aiVehicle = false;
    bool aiDogCat = false;
    bool audio = false;
    bool talk = false; // two-way audio (verified per-channel on real firmware)
    bool voiceChanger = false; // cmd-199 <ipcAudioTalk> bit 1
    bool siren = false;
    LightSupport lightSupport = LightSupport::Unknown; // physical visible illuminator support
    LightType lightType = LightType::Unknown;
    bool lightBrightness = false; // valid for UI only when lightSupport is Supported
    bool battery = false;
    // The host's cmd-199 <previewReplayLimit> bit 0, from login (the
    // online-time timeout picks what to close by it).
    bool previewReplayLimit = false;
    // Privacy Mode: the channel's cmd-199 <remoteAbility> bit 0: the live
    // view's privacy overlay and the device list's privacy button.
    bool sleepMode = false;
    // (bcfeatures::rfConfigAbility): the device's for a standalone camera's
    // row, the channel's behind an NVR / hub. The device list's PIR switch.
    bool rfConfig = false;
    bool doorbell = false;
    bool supportsBalanced = false; // exposes a third ("Balanced") stream
    // Lenses served on this one channel: 2 for a dual-lens camera behind an
    // NVR / Home Hub, else 1.
    int lensCount = 1;
    // A dual-lens camera on its own (TrackMix) serves its second lens as a
    // channel of its own: that channel, else -1. For live view, playback and
    // exports: PTZ and settings stay the camera's, and lensCount stays 1.
    int lens2Channel = -1;
    // The channel's cmd-199 <subItem> count. 0 = none / not read.
    int subItems = 0;
    // Per lens (index = sub-channel), when the device reports its subItems.
    QVector<LensPtz> lensPtz;
    // Each lens's type from cmd 738 (bcptz::effectiveLensType: "wide",
    // "telephoto" or "track").
    QStringList lensTypes;
    // The second lens plays back in clear (externStream), not just fluent
    // (mobileStream).
    bool replayExternStream = false;
    bool multiStreamReplay = false;
    bool deleteRecord = false;
    // The playback page's storage switch (NVR / Home Hub vs the camera's SD
    // card).
    bool replayIpc = false;
    // Lenses whose recordings play in the tracking (featureTrack) stream:
    // bcfeatures::replayFeatureTrackLenses (bit 0 lens 1, bit 1 an NVR
    // binocular channel's lens 2). The playback page's "Auto Framing".
    int replayFeatureTrack = 0;
    // With a fisheye picture type in the frames, the playback page's "Modes"
    // (fish mode) button and dewarped views.
    bool fishEye = false;
    // Playback covers (wire 298): bcfeatures::playbackCoverCaps, bit 0 the
    // device (or a Home Hub / base station), bit 1 the channel's SD-card
    // files.
    int playbackCover = 0;
    // The faster (zip) searches, wire 808/809: bcfeatures::evtFileFasterCaps,
    // bit 0 the host (hub disk), bit 1 the channel (its SD card).
    int evtFileFaster = 0;
    // Playback speed-up (2x..16x): bcfeatures::replaySpeedCaps, bit 0 the
    // host (its disk), bit 1 the channel (its SD card).
    int replaySpeed = 0;
    int replayV2 = 0;
    // The host is a Home Hub (device type 13): its cameras' requests carry
    // the camera's <uid>.
    bool homeHubHost = false;
    // A cover is fetched from the sub stream, else the main one.
    bool previewSubStream = true;
    // -1 when the device didn't report it. (The X16 on an NVR reports
    // 0x1DFB7: people, vehicle and dog/cat.)
    int aiTypes = -1;
    // Where the horizontal tracking range lives (bcptz::trackLimitLens): a
    // lens of this channel, -1 the channel itself, -2 not supported.
    int trackLimitLens = -2;
    // The cmd-199 half of Sports Mode support (bcfeatures::sportRecordAbilityBit):
    // the live view listens for its status pushes (cmd 860) only then.
    bool sportRecord = false;
    // A standalone device's login DeviceInfo <type> as
    // bcfeatures::deviceTypeCode (11 light, 14 repeater: no video). 0 =
    // unknown, or a channel behind an NVR / hub.
    int deviceType = 0;
};
struct Capabilities {
    bool valid = false;
    bool talk = false;    // any channel supports two-way audio
    bool p2p = false;
    bool isAdmin = false; // logged-in user may change settings / reboot / manage users
    QVector<ChannelCaps> channels;
};
Capabilities parseAbility(const Json &value);

// ---- Controllable white light (spotlight / floodlight) ---------------------
// HTTP firmware names the shared control surface "WhiteLed" regardless of the
// physical/UI type. Critically, successful GetWhiteLed is NOT physical capability
// evidence: RLC-510A firmware without any visible lamp still returns a complete
// WhiteLed object, brightness range, schedule and state. Use it only as metadata
// after visible-light support has been established independently.
struct WhiteLedInfo {
    bool supported = false; // a WhiteLed object was returned
    bool stateKnown = false;
    bool on = false;
    int channel = -1;
    LightType type = LightType::Unknown; // only when firmware explicitly reports it
    bool brightnessSupported = false;
    bool brightnessKnown = false;
    int brightness = 0;
    int brightnessMin = 0;
    int brightnessMax = 100;
};
Json getWhiteLed(int channel);
Json setWhiteLedState(int channel, bool on);
Json setWhiteLedBrightness(int channel, int brightness);
WhiteLedInfo parseWhiteLed(const Json &value, int fallbackChannel = -1);
WhiteLedInfo parseWhiteLed(const Json &value, const Json &range, int fallbackChannel);

// ---- Channels (GetChannelstatus, NVR fan-out) -----------------------------
// An NVR reports its bound cameras here; each online entry becomes a live pane.
struct ChannelInfo {
    int channel = 0;
    QString name;
    bool online = false;
    QString uid; // per-camera UID (for P2P), may be empty
    QString model; // "typeInfo": the camera's model, may be empty
};
QVector<ChannelInfo> parseChannelStatus(const Json &value);

// ---- OSD ------------------------------------------------------------------
Json getOsd(int channel);

// ---- Detection state (polled for the event inbox) -------------------------
// GetMdState -> plain motion; GetAiState -> per-object-type alarm flags.
struct DetectionState {
    bool motion = false;
    bool person = false;
    bool vehicle = false;
    bool pet = false;
    // Only the Baichuan alarm report (wire 33) has these; the HTTP poll
    // leaves them off.
    bool face = false;
    bool package = false;
    bool visitor = false;
};
bool parseMdState(const Json &value);              // GetMdState -> motion bool
DetectionState parseAiState(const Json &value);    // GetAiState -> per-type flags

// ---- Battery (GetBatteryInfo, battery/solar cameras) ----------------------
struct BatteryInfo {
    bool present = false;
    int percent = 0;
    bool charging = false; // adapter or solar input active
};
BatteryInfo parseBatteryInfo(const Json &value);

// ---- Playback search ------------------------------------------------------
// Search recorded files for a channel in [start,end]. streamType is "main"/"sub".
// onlyStatus asks for the per-month recording-day bitmap alone, no file list.
Json searchBody(int channel, const QDateTime &start, const QDateTime &end,
                const QString &streamType = QStringLiteral("sub"), bool onlyStatus = false);

struct RecordingFile {
    QString name;      // file handle (empty on NVR firmware — identify by start)
    QDateTime start;
    QDateTime end;
    // The NVR's playback reference time for this file. It differs from `start`
    // (wall-clock) by the device's UTC offset, and is the value the HTTP-FLV
    // playback endpoint expects as its `start=` — passing wall-clock `start`
    // makes the NVR silently drop the connection. See playbackFlvUrl.
    QDateTime playbackTime;
    QString streamType; // "main"/"sub" (NOT the trigger type on NVR firmware)
    qint64 size = 0;
};
struct SearchResult {
    bool ok = false;
    QVector<RecordingFile> files;
    QVector<int> recordingDays; // days-of-month (1..31) with recordings, from Status
    QString error;
};
SearchResult parseSearch(const Json &value);

// HTTP-FLV playback stream for an NVR recording (verified on RLN8-410).
//   <scheme>://host/flv?port=1935&app=bcs&stream=playback.bcs&channel=N
//     &type=0|1&start=YYYYMMDDHHMMSS&seek=0&user=U&password=P `start` MUST be
//     the PlaybackTime of a recording FILE BOUNDARY — the NVR rejects an
//     arbitrary mid-file start (empty response). Use `seekSecs` to play from
//     an offset into that file. `start` is the NVR's playback reference clock
//     (leads wall-clock StartTime by the device's UTC offset); passing
//     wall-clock StartTime also fails. PlaybackTime + `type` mapping
//     confirmed against the NVR's own web client. mainStream picks type=0
//     (main) vs type=1 (sub). Credentials are embedded (openable directly by
//     libavformat) — callers must redact them from logs. When token is
//     non-empty it is used (avoiding a second login the NVR may reject);
//     otherwise user/password are embedded.
QString playbackFlvUrl(const QString &host, int port, bool https, int channel,
                       bool mainStream, const QDateTime &start, const QString &username,
                       const QString &password, const QString &token = {}, int seekSecs = 0);

// ---- Full-resolution clip download (NvrDownload + Download) ---------------
// HTTP-FLV can't carry the HEVC main stream, so full-res playback goes
// through a clip download: NvrDownload enumerates the clip(s) covering
// [start,end] (local time), then downloadUrl() fetches one. The endpoint does
// NOT support HTTP range, so the whole clip must be fetched to disk before a
// demuxer can open it (its moov box is at the end and unseekable).
Json nvrDownloadBody(int channel, const QDateTime &start, const QDateTime &end,
                     const QString &streamType = QStringLiteral("main"));

struct DownloadFile {
    QString fileName; // opaque handle passed to Download as `source`
    qint64 size = 0;  // bytes (clipped to the requested range)
};
QVector<DownloadFile> parseNvrDownload(const Json &value);

QString downloadUrl(const QString &host, int port, bool https, const QString &fileName,
                    const QString &token, const QString &output = QStringLiteral("clip.mp4"));

} // namespace api
} // namespace rl
