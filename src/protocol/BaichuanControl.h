#pragma once

#include "protocol/BcCrypto.h"
#include "protocol/ReolinkApi.h"

#include <QByteArray>
#include <QHash>
#include <QString>
#include <QVariantMap>
#include <QVector>

#include "BaichuanSettings.h"

#include <cstdint>
#include <memory>

class QTcpSocket;

// Synchronous Baichuan (BC, TCP 9000) settings/config RPC client — the transport
// the official Reolink apps use for reading/writing device settings. The NVR's
// HTTP-CGI web server (api.cgi) is a fragile bolt-on that returns 502 under load;
// the native BC daemon on port 9000 does not, so settings that flake over HTTP
// (push/email/ftp enable, image/ISP, recording, AI) are reliable here.
//
// Blocking request/response: open() connects + logs in, then get()/setEnable()
// issue command RPCs multiplexed over the one connection (auto-incrementing
// mess_id). Designed to run on a worker thread (like the HTTP settings path).
//
// Clean-room: wire format (24-byte class 0x6414 header, ch_id=channel+1, two
// independently-AES-encrypted segments split at payload_offset, read-modify-write
// SET) from the documented protocol + MIT reolink_aio. No AGPL neolink code.
namespace rl {

class BaichuanControl
{
public:
    enum class FailureKind { None, Transport, Auth, Locked, Protocol };

    struct Params {
        QString host;
        int port = 9000;
        QString username;
        QString password;
        int connectTimeoutMs = 5000;
        int replyTimeoutMs = 12000;
    };

    explicit BaichuanControl(Params params);
    ~BaichuanControl();

    // Connect + modern-AES login. Returns false on failure (unreachable, session
    // limit, bad credentials). Blocking, ~sub-second on a LAN.
    bool open();
    void close();

    // GET a command's config XML for a channel (channel < 0 => host-level).
    // Returns the decrypted reply XML (may span the device's own root element),
    // or empty on failure. `statusOut` (optional) receives the BC status code.
    QByteArray get(quint32 cmdId, int channel, quint16 *statusOut = nullptr);

    // Read the recursive <enable> flag from a GET response (-1 if absent/failed).
    int readEnable(quint32 getCmdId, int channel);

    // Read-modify-write the <enable> flag: GET getCmdId, flip <enable>, SET setCmdId.
    // Returns true on a success status (200/201/300).
    bool writeEnable(quint32 getCmdId, quint32 setCmdId, int channel, bool enable);

    // 3D positioning request (cmd 445): pan, tilt and zoom so the box at
    // (left, top), w x h fills the view. All four are fractions of the frame
    // shown in streamType ("mainStream" | "subStream"); w = h = 0 centres the
    // camera on (left, top) without zooming. This is the form the official app
    // sends through an NVR (observed on the wire); reolink_aio's pixel form is
    // refused there (HTTP "param error", Baichuan accepted but ignored). The
    // channel travels in the message extension, not the body.
    static QByteArray ptz3DLocationXml(double left, double top, double w, double h, int speed,
                                       const QString &streamType);

    // Home ("guard") position options (cmd 331, read back with 332): whether
    // the camera returns there when idle, and after how many seconds. The
    // home point itself is kept (needSetPos 0). Through an RLN8-410 this is
    // the route that works: HTTP SetPtzGuard is accepted but ignored, and
    // its "setTime" form is refused.
    static QByteArray ptzGuardOptionsXml(int channel, bool enable, int timeoutSecs);

    // Switch a floodlight/spotlight on or off (cmd 288, FloodlightManual), the
    // native counterpart of HTTP SetWhiteLed state. reolink_aio sends this
    // shape, with its 180-second duration, for cameras that refuse the HTTP
    // form. A state-only write: mode, brightness and schedule are untouched.
    static QByteArray floodlightManualXml(int channel, bool on);

    struct LightAbility {
        api::LightSupport support = api::LightSupport::Unknown;
        api::LightType type = api::LightType::Unknown;
    };

    // Parse the native Baichuan cmd-199 capability document. Reolink's official
    // BCSDK exposes light support and BC_LIGHT_TYPE_* independently; cmd 199 is
    // the open wire-level capability source also used by reolink_aio. `ledCtrl`
    // bits 1+2 identify the controllable light subsystem. A present ledCtrl with
    // those bits clear is an explicit Unsupported result, not Unknown. `lightType`
    // is classification metadata only and does not imply that a lamp exists.
    static QHash<int, LightAbility> parseLightAbilities(const QByteArray &xml);
    QHash<int, LightAbility> lightAbilities();

    // One slot of an NVR's cmd-145 ChannelInfoList. The NVR pushes that list
    // right after login and refuses to send it on request (405), so it is
    // read with waitForPush(). connected = <state>connect</state>; empty
    // slots report <state>none</state>. Verified on an RLN8-410 (v3.6.5) with
    // HTTP disabled, the firmware's default.
    struct ChannelSlot {
        int channel = -1;
        bool connected = false;
        QString uid;
    };
    static QVector<ChannelSlot> parseChannelInfoList(const QByteArray &xml);

    // Wait up to timeoutMs for an unsolicited push with this cmd_id (buffered
    // pushes that arrived during open() count). Returns the decrypted body, or
    // empty on timeout. Call before other RPCs: those skip and drop pushes.
    QByteArray waitForPush(quint32 cmdId, int timeoutMs);

    // Parse a command's config XML into a flat { leafTag: value } map (first
    // occurrence of each tag wins — fine because a device config's scalar tags
    // are unique). reqBody is an optional request XML some GETs need (e.g. AI
    // detection selects an ai_type in an AiDetectCfg body).
    QVariantMap getConfigFlat(quint32 cmdId, int channel, const QByteArray &reqBody = {});

    // Typed settings read. Firmware-specific leaves remain in unknownFields.
    bcsettings::Result getConfig(const bcsettings::Schema &schema, int channel);

    // Read-modify-write several leaf tags in one config: GET, replace each
    // <tag>…</tag> (first occurrence) with its new value, SET. Returns true on a
    // success status. getBody is the optional GET request body (see above).
    // requireMatch prevents an unchanged config from being SET successfully when
    // none of the requested fields exist (useful for capability/fallback probes).
    bool writeFields(quint32 getCmdId, quint32 setCmdId, int channel,
                     const QVariantMap &changes, const QByteArray &getBody = {},
                     bool requireMatch = false);
    bcsettings::WriteResult writeConfig(const bcsettings::Schema &schema, int channel,
                                        const QVariantMap &changes,
                                        const QByteArray &getBody = {});

    // Low-level: send a raw (plaintext) XML body to cmdId and return the decrypted
    // reply. bodyXml empty => header-only GET. Used by the helpers above.
    QByteArray transact(quint32 cmdId, int channel, const QByteArray &bodyXml,
                        quint16 *statusOut = nullptr);
    // Send requestCmd and wait for the protocol's responseCmd. Recording search
    // uses request 14 followed by a file-list response 15 on some firmware.
    QByteArray transactReply(quint32 requestCmd, quint32 responseCmd, int channel,
                             const QByteArray &bodyXml, quint16 *statusOut = nullptr);
    QByteArray transactReplyAny(quint32 requestCmd, const QList<quint32> &responseCmds,
                                int channel, const QByteArray &bodyXml,
                                quint16 *statusOut = nullptr, quint32 *matchedCmd = nullptr);

    bool isOpen() const;
    FailureKind lastFailure() const { return m_lastFailure; }

private:
    Params m_p;
    std::unique_ptr<QTcpSocket> m_sock;
    QByteArray m_aesKey;
    bc::Cipher m_cipher = bc::Cipher::Aes; // what the device chose at login
    QByteArray m_netBuf;      // socket bytes buffered past the last parsed reply
    quint32 m_messId = 0;     // per-connection RPC counter
    FailureKind m_lastFailure = FailureKind::None;
};

} // namespace rl
