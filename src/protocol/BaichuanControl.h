#pragma once

#include "protocol/BcCrypto.h"
#include "protocol/BcRpc.h"
#include "protocol/ReolinkApi.h"

#include <QByteArray>
#include <QHash>
#include <QString>
#include <QVariantMap>
#include <QVector>

#include "BaichuanSettings.h"

#include <atomic>
#include <functional>
#include <cstdint>
#include <functional>
#include <memory>

class QTcpSocket;

// Synchronous Baichuan (BC, TCP 9000) settings/config RPC client. The NVR's
// HTTP-CGI web server (api.cgi) is a fragile bolt-on that returns 502 under
// load; the native BC daemon on port 9000 does not, so settings that flake
// over HTTP (push/email/ftp enable, image/ISP, recording, AI) are reliable
// here.
// Blocking request/response: open() connects + logs in, then
// get()/setEnable() issue command RPCs multiplexed over the one connection.
// Designed to run on a worker thread (like the HTTP settings path).
// Wire format (24-byte class 0x6414 header, read-modify-write
// SET) from the documented protocol + MIT reolink_aio. No AGPL neolink code.
namespace rl {

class BaichuanControl : public BcRpc
{
public:

    struct Params {
        QString host;
        int port = 9000;
        QString username;
        QString password;
        int connectTimeoutMs = 5000;
        int replyTimeoutMs = 12000;
        // One lens of a dual-lens channel: every channel request on this
        // session carries <subChannel> in its extension. -1 = none.
        int subChannel = -1;
        // TCP keepalive on the socket (idle 20 s, then a probe every 5 s, 3
        // probes): a long-held session notices a peer that vanished (power
        // cut, cable pulled) in about 35 s without sending any Baichuan
        // message. For the persistent listening session only.
        bool tcpKeepAlive = false;
    };

    explicit BaichuanControl(Params params);
    ~BaichuanControl();

    // Connect + modern-AES login. Returns false on failure (unreachable, session
    // limit, bad credentials). Blocking, ~sub-second on a LAN.
    bool open();
    // open() failed without sending anything: the account's logins are
    // blocked (bc::LoginGuard), or this refusal is the one that blocked them.
    bool openBlocked() const { return m_openBlocked; }
    void close();
    // Log out, then wait up to waitMs for the device's answer; the caller
    // closes afterwards. Seals the body as any other once the login chose
    // encryption. Returns whether the device answered.
    bool logout(int waitMs = 1000);

    // Which lens later requests name (Params::subChannel); -1 = none.
    void setSubChannel(int subChannel) { m_p.subChannel = subChannel; }
    // The wait for each later reply (Params::replyTimeoutMs).
    void setReplyTimeout(int ms) { m_p.replyTimeoutMs = ms; }
    int replyTimeout() const { return m_p.replyTimeoutMs; }



    // 3D positioning request (cmd 445): pan, tilt and zoom so the box at
    // (left, top), w x h fills the view. All four are fractions of the frame
    // shown in streamType ("mainStream" | "subStream"); w = h = 0 centres the
    // camera on (left, top) without zooming. This is the form an NVR takes
    // (observed on the wire); reolink_aio's pixel form is refused there (HTTP
    // "param error", Baichuan accepted but ignored). The channel travels in
    // the message extension, not the body.
    static QByteArray ptz3DLocationXml(double left, double top, double w, double h, int speed,
                                       const QString &streamType);

    // Pinpoint (cmd 724): aim a dual-lens camera's PTZ lens at (x, y),
    // fractions of its wide lens's frame. Sent with the wide lens's
    // subChannel in the extension; the camera turns the PTZ lens there
    // itself. Only xpos, ypos (%e floats) and speed are written.
    static QByteArray coordinatePointXml(double x, double y, int speed);

    // Switch a floodlight/spotlight on or off (cmd 288, FloodlightManual), the
    // native counterpart of HTTP SetWhiteLed state. reolink_aio sends this
    // shape, with its 180-second duration, for cameras that refuse the HTTP
    // form. A state-only write: mode, brightness and schedule are untouched.
    static QByteArray floodlightManualXml(int channel, bool on);

    struct LightAbility {
        api::LightSupport support = api::LightSupport::Unknown;
        api::LightType type = api::LightType::Unknown;
    };

    // Support = <ledCtrl> bit 1 (a present ledCtrl without it is an explicit
    // Unsupported), type from <lightType> (2 floodlight, other non-zero
    // spotlight, 0 -> <ledCtrl> bit 4 when the login <binoType> is 2). Type
    // alone implies no lamp.
    static QHash<int, LightAbility> parseLightAbilities(const QByteArray &xml, int binoType = -1);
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
        // <streamSupport>, e.g. "mainStream,subStream,externStream".
        QString streamSupport;
        // Raw <state>: connect | disconnect | none.
        QString state;
        // Raw <loginState> ("pwdError", "connectFailed", ...), <devName> and
        // <deviceLinkType> ("downlink": on the recorder's own PoE port).
        // <networkSegment> ("wan": reachable without the recorder).
        QString loginState, name, linkType, networkSegment;
    };
    // Cmd 145 rows: <ChannelInfo> = cameras (chnType 0), <IOTInfo> = a hub's
    // IoT devices (chnType 1).
    static QVector<ChannelSlot> parseChannelInfoList(const QByteArray &xml,
                                                     QLatin1String element = QLatin1String("ChannelInfo"));

    // Returns the decrypted body, or empty on timeout. Call before other
    // RPCs: those skip and drop pushes.
    QByteArray waitForPush(quint32 cmdId, int timeoutMs);

    // Unsolicited messages (pushes: 723 pinpoint marker, 822 PT position, ...)
    // that arrive while an RPC waits for its reply go to this handler,
    // decrypted, instead of being dropped; so do those pollPushes() reads.
    // Called on the session's thread. Empty: pushes are dropped (the default).
    using PushHandler = std::function<void(quint32 cmdId, quint16 status, const QByteArray &xml)>;
    void setPushHandler(PushHandler handler);
    // Wait up to waitMs for data and hand every whole message to the push
    // handler. False when the connection has dropped.
    bool pollPushes(int waitMs);





    bool transactStream(quint32 cmdId, int channel, const QByteArray &bodyXml,
                        const std::function<bool(const StreamReply &)> &onReply,
                        int idleTimeoutMs = 15000, const std::atomic<bool> *cancel = nullptr) override;
    // Sessions the caller drives itself, several on one connection at once
    // (the panorama stitch stream of wire 811 keeps its message number open
    // while a stop or a setLocation upload goes out under another one).
    // newMessageId() hands out a message number; sendMessage() sends one
    // message under it: extXml sealed (empty: none), the body sealed or raw
    // (a binaryData piece). readReplies() waits up to waitMs for data and
    // hands each whole cmdId message to onReply with its message number,
    // decoded as for transactStream; other messages go to the push handler.
    // Both return false once the connection has dropped.
    quint32 newMessageId();
    bool sendMessage(quint32 cmdId, int channel, quint32 messId, const QByteArray &extXml,
                     const QByteArray &body, bool sealBody = true);
    bool readReplies(quint32 cmdId, int waitMs,
                     const std::function<void(quint32 messId, const StreamReply &)> &onReply);
    // Every message that has come in, waiting up to waitMs for data: each
    // whole message goes to onMessage with its header fields and its raw
    // body; replyXml() / pushXml() decrypt it as transact() and the push
    // handler would. For a caller that routes replies itself by message
    // number (BcHostSession). False once the connection has dropped.
    struct Incoming {
        quint32 cmdId = 0;
        quint8 chId = 0;
        quint32 messId = 0;
        quint16 status = 0;
        quint32 payloadOffset = 0;
        QByteArray body;
    };
    bool readMessages(int waitMs, const std::function<void(const Incoming &)> &onMessage);
    QByteArray replyXml(const Incoming &m) const;
    StreamReply streamReply(const Incoming &m) const; // decoded as for transactStream
    QByteArray pushXml(const Incoming &m) const;
    // bodyXml first, then `data` in 2048-byte pieces, all with the same
    // message number, each piece with an
    // <Extension><binaryData>1</binaryData><channelId/></Extension> and sent
    // unencrypted. Every message waits for a 200 before the next.
    // progress(sent, total) after each piece; false on the first failure.
    // pieceBytes 0 = the ringtone's 2048; otherwise a function of the
    // Extension's length, as the image import sends 11976 - its length
    // (0x2ec8 - extLen).
    bool uploadBinary(quint32 cmdId, int channel, const QByteArray &bodyXml, const QByteArray &data,
                      const std::function<void(qint64, qint64)> &progress = {},
                      quint16 *statusOut = nullptr,
                      const std::function<int(int extLen)> &pieceBytes = {},
                      bool stepZeroExtension = true);
    // Firmware upgrade. Step 0: bodyXml (upgradeFileInfoBody) with no
    // Extension. Then the file in pieces, each with
    // <Extension><binaryData>1</binaryData></Extension> (no channelId) and
    // sent raw: 38000 bytes (31744 with speed control and channel bits) less
    // the printed Extension and the 24-byte header. The header's channel byte
    // and message number carry the (handle << 16) | seq word. speedControl
    // false (strategy ack): each piece waits for its 200. true: up to 11
    // pieces in flight, each 200 acking one piece. Any other status stops it
    // (statusOut holds it). progress(acked, total). replyTimeoutMs bounds
    // each wait.
    bool upgradeFirmware(const QByteArray &bodyXml, const QByteArray &data, bool speedControl,
                         bool channelBits, const std::function<void(qint64, qint64)> &progress = {},
                         quint16 *statusOut = nullptr, int replyTimeoutMs = 120000);
    // Send a request and don't wait for its reply (e.g. time lapse download
    // stop 328).
    void sendOnly(quint32 cmdId, int channel, const QByteArray &bodyXml = {});
    // A bare 24-byte header (class 0x6414, channel byte 0, message number 0,
    // no body), the answer to the device's wire-234 heartbeat.
    bool sendBare(quint32 cmdId);
    // No reply is awaited.
    bool sendRaw(quint32 cmdId, const QByteArray &extXml, const QByteArray &binary);
    // Read what the device has sent (non-blocking). Each whole message goes
    // to onMsg as its command and the media after the Extension, deciphered
    // as far as the Extension's <encryptLen> says, as the live stream does.
    // Returns how many messages there were.
    int readIncoming(const std::function<void(quint32 cmdId, const QByteArray &media)> &onMsg = {});

    bool isOpen() const override;
    FailureKind lastFailure() const override { return m_lastFailure; }
    int subChannel() const override { return m_p.subChannel; }
    // Whether the last open() got as far as sending the credentials (a login
    // that then failed may count towards the device's lockout).
    bool loginSent() const { return m_loginSent; }
    // The login reply's DeviceInfo <type> (ipc, wifi_ipc, nvr, …), lower case;
    // empty before open() or when the reply has none.
    QString deviceType() const { return m_deviceType; }
    // The login DeviceInfo <userVer> (0 when absent).
    int userVer() const { return m_userVer; }
    // The login DeviceInfo <sdCard> and <diskNum> (false / 0 when absent).
    bool sdCard() const { return m_sdCard; }
    int diskNum() const { return m_diskNum; }
    // The login DeviceInfo <IOInputPortNum>.
    int ioInputPorts() const { return m_ioInputPorts; }
    int binoType() const { return m_binoType; }
    int rfNumber() const { return m_rfNumber; }
    // The login DeviceInfo <operatingSystem> (0 linux, 2 rtos, 3 rtosIot).
    int operatingSystem() const { return m_os; }
    // The login DeviceInfo <AuthorizationType>.
    int authType() const { return m_authType; }
    // The login DeviceInfo <authMode>.
    int authMode() const { return m_authMode; }
    // The login DeviceInfo <supportBatteryDevice>.
    int supportBatteryDevice() const { return m_supportBatteryDevice; }
    // The login DeviceInfo <sleep> (1 = privacy mode).
    int sleepMode() const { return m_sleepMode; }
    int channelNum() const { return m_channelNum; }

protected:
    QByteArray exchange(quint32 requestCmd, quint32 responseCmd, int channel, const QByteArray &bodyXml,
                        const QByteArray &ext, quint16 *statusOut) override;

private:
    friend class BcJobSession; // passes its exchange() on

    PushHandler m_pushHandler;
    Params m_p;
    std::unique_ptr<QTcpSocket> m_sock;
    QByteArray m_aesKey;
    bc::Cipher m_cipher = bc::Cipher::Aes; // what the device chose at login
    QByteArray m_netBuf;      // socket bytes buffered past the last parsed reply
    quint32 m_messId = 0;     // per-connection RPC counter
    FailureKind m_lastFailure = FailureKind::None;
    bool m_loginSent = false;
    bool m_openBlocked = false;
    QString m_deviceType;
    int m_userVer = 0;
    bool m_sdCard = false;
    int m_diskNum = 0;
    int m_ioInputPorts = 0;
    int m_binoType = 0;
    int m_os = 0;
    int m_authType = 0;
    int m_authMode = 0;
    int m_supportBatteryDevice = 0;
    int m_sleepMode = 0;
    int m_channelNum = 0;
    int m_rfNumber = 0;
};

} // namespace rl
