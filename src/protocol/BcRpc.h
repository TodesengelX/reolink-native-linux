#pragma once

#include "BaichuanSettings.h"

#include <QByteArray>
#include <QVariantMap>

#include <atomic>
#include <functional>

namespace rl {

namespace bc {
QByteArray channelExtension(int channel, int subChannel = -1);
} // namespace bc

// The Baichuan request/reply helpers, whatever carries the messages: a
// session of its own (BaichuanControl) or the device's shared control
// session (BcLease). Each helper builds the same request bytes either way;
// only exchange() differs.
class BcRpc
{
public:
    // Auth: wrong password (401/414/419); Locked: 407; Denied: 406, final;
    // Refused: the credentials were sent and any other status came back
    // (bc::LoginRefusal::Other), retried a few times only.
    enum class FailureKind { None, Transport, Auth, Locked, Protocol, Denied, Refused };

    virtual ~BcRpc() = default;

    virtual bool isOpen() const = 0;
    virtual FailureKind lastFailure() const = 0;
    // The lens channel requests name in their Extension; -1 = none.
    virtual int subChannel() const = 0;

    // GET a command's config XML for a channel (channel < 0 => host-level).
    // Returns the decrypted reply XML (may span the device's own root element),
    // or empty on failure. `statusOut` (optional) receives the BC status code.
    QByteArray get(quint32 cmdId, int channel, quint16 *statusOut = nullptr);

    // Read the recursive <enable> flag from a GET response (-1 if absent/failed).
    int readEnable(quint32 getCmdId, int channel);

    // Read-modify-write the <enable> flag: GET getCmdId, flip <enable>, SET setCmdId.
    // Returns true on a success status (200/201/300).
    bool writeEnable(quint32 getCmdId, quint32 setCmdId, int channel, bool enable);

    // Value } map (first occurrence of each tag wins — fine because a device
    // config's scalar tags are unique). reqBody is an optional request XML
    // some GETs need.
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

    // transact() with a caller-built <Extension> document in place of the
    // usual <channelId> one (empty: none).
    QByteArray transactExt(quint32 cmdId, int channel, const QByteArray &bodyXml,
                           const QByteArray &extXml, quint16 *statusOut = nullptr);

    // Each reply is handed to onReply with its status and either its
    // decrypted XML or its binary payload (as for media). onReply returns
    // false to stop. Returns false when the connection drops or no reply
    // arrives for idleTimeoutMs; `cancel`, when set, is polled.
    struct StreamReply {
        quint16 status = 0;
        QByteArray xml;
        QByteArray binary;
        QByteArray ext;   // the decrypted Extension of a binary reply
    };
    virtual bool transactStream(quint32 cmdId, int channel, const QByteArray &bodyXml,
                        const std::function<bool(const StreamReply &)> &onReply,
                        int idleTimeoutMs = 15000, const std::atomic<bool> *cancel = nullptr) = 0;

protected:
    // Send requestCmd with this Extension (empty: none) and body (empty:
    // header only) on `channel` (< 0: host), wait for its responseCmd
    // reply, and return the decrypted reply (empty on none). `statusOut`
    // receives the reply's status, untouched when none came.
    virtual QByteArray exchange(quint32 requestCmd, quint32 responseCmd, int channel,
                                const QByteArray &bodyXml, const QByteArray &ext,
                                quint16 *statusOut) = 0;
};

} // namespace rl
