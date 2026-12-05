#pragma once

#include "Json.h"

#include <QDateTime>
#include <QString>
#include <QVariant>
#include <QVector>

namespace rl {

// Pure request-building and response-parsing for the Reolink HTTP-CGI JSON API.
// No I/O here — everything is unit-testable. Transport lives in ReolinkHttpClient.
//
// Wire shape (from the official API guide and reolink_aio):
//   POST http(s)://host:port/cgi-bin/api.cgi?cmd=<FirstCmd>&token=<token>
//   body: JSON array of {"cmd": ..., "action": 0|1, "param": {...}}
//   response: JSON array of {"cmd": ..., "code": 0, "value": {...}}
//        or   {"cmd": ..., "code": 1, "error": {"rspCode": <neg>, "detail": "..."}}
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

// rtsp://user:pass@host:554/<codec>Preview_<NN>_<main|sub>
// channel is 0-based (as the HTTP API uses); the RTSP path is 1-based zero-padded.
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
// (Its options go over Baichuan: BaichuanControl::ptzGuardOptionsXml.)
// SetAiCfg with only the given fields (e.g. bSmartTrack, trackType) plus channel.
Json setAiCfg(int channel, const Json &fields);

// GET URL that returns a JPEG snapshot of the channel (not JSON). rs is a
// cache-buster the device expects.
QString snapUrl(const QString &host, int port, bool https, int channel, const QString &token,
                const QString &rs = QStringLiteral("reolink"));

// ---- Capabilities (GetAbility) --------------------------------------------
// Per-channel capability flags parsed from Ability.abilityChn[i]. Field names
// follow reolink_aio. Physical visible-light support is tri-state because older
// firmware frequently exposes generic WhiteLed configuration even when no lamp
// exists. Unknown must never be promoted to Supported by such weak metadata.
//
// Reolink's own BCSDK models white illumination in two independent dimensions:
// whether a controllable light exists, and what product/UI type that light is.
// The transport still uses historical names such as WhiteLed/FloodlightManual for
// BOTH spotlights and floodlights, so never infer the semantic type from a command
// or support-flag name alone.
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

struct ChannelCaps {
    bool ptz = false;
    bool ptzPreset = false;
    bool zoom = false;
    bool focus = false;
    bool ptzSpeed = false;      // PtzCtrl honours `speed`
    bool ptzDiagonal = true;    // LeftUp etc.; off when native ptzControl says so
    bool ptz3D = false;         // 3D positioning (Set3DPos / Baichuan 445)
    bool autoFocus = false;     // auto focus can be switched (Baichuan 224/225)
    bool zoomFocusPos = false;  // absolute zoom/focus positions (sliders)
    bool ptzPatrol = false;
    bool aiTrack = false;       // AI auto-tracking (SetAiCfg bSmartTrack)
    bool ai = false;
    bool aiPeople = false;
    bool aiVehicle = false;
    bool aiDogCat = false;
    bool audio = false;
    bool talk = false; // two-way audio (verified per-channel on real firmware)
    bool siren = false;
    LightSupport lightSupport = LightSupport::Unknown; // physical visible illuminator support
    LightType lightType = LightType::Unknown;
    bool lightBrightness = false; // valid for UI only when lightSupport is Supported
    bool battery = false;
    bool doorbell = false;
    bool supportsBalanced = false; // exposes a third ("Balanced") stream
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

// HTTP-FLV playback stream for an NVR recording (verified on RLN8-410):
//   <scheme>://host/flv?port=1935&app=bcs&stream=playback.bcs&channel=N
//     &type=0|1&start=YYYYMMDDHHMMSS&seek=0&user=U&password=P
// `start` MUST be the PlaybackTime of a recording FILE BOUNDARY — the NVR rejects
// an arbitrary mid-file start (empty response). Use `seekSecs` to play from an
// offset into that file. `start` is the NVR's playback reference clock (leads
// wall-clock StartTime by the device's UTC offset); passing wall-clock StartTime
// also fails. PlaybackTime + `type` mapping confirmed against the NVR's own web
// client (PlayerPlayback.constructH5Url + EnumRTMPStreamType).
// mainStream picks type=0 (main) vs type=1 (sub). Credentials are embedded
// (openable directly by libavformat) — callers must redact them from logs.
// When token is non-empty it is used (reuses the app's session, avoiding a
// second login the NVR may reject); otherwise user/password are embedded.
QString playbackFlvUrl(const QString &host, int port, bool https, int channel,
                       bool mainStream, const QDateTime &start, const QString &username,
                       const QString &password, const QString &token = {}, int seekSecs = 0);

// ---- Full-resolution clip download (NvrDownload + Download) ----------------
// HTTP-FLV can't carry the HEVC main stream, so full-res playback goes through
// the clip-download path the official client uses: NvrDownload enumerates the
// clip(s) covering [start,end] (local time), then downloadUrl() fetches one.
// The endpoint does NOT support HTTP range, so the whole clip must be fetched to
// disk before a demuxer can open it (its moov box is at the end and unseekable).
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
