#pragma once

#include <QSize>
#include <QString>

namespace rl {

// Minimal synchronous Baichuan session helper for discovery and validation.
//
// Provenance: port/header/framing, nonce login, XOR, AES key derivation, and
// login XML shape are protocol facts implemented from the existing in-tree
// Baichuan code and MIT reolink_aio. Do not port this layer from AGPL neolink.
class BaichuanSession
{
public:
    // Denied: 406, final. Refused: the credentials were sent and another
    // status came back (bc::LoginRefusal::Other), retried a few times only.
    enum class FailKind { None, Transport, Auth, Locked, Protocol, Denied, Refused };

    struct DeviceInfo {
        QString name;
        QString model;
        int channelNum = 1;
        bool isNvr = false; // <type> nvr/wifi_nvr/homehub (or <typeInfo> NVR…)
        QString type;       // DeviceInfo <type>, lower case (ipc, wifi_ipc, nvr, …)
        QString mainCodec; // empty = let FFmpeg probe
        QSize mainSize;
        QSize subSize;
        bool isAdmin = false;
        int userVer = 0; // DeviceInfo <userVer>
        bool sdCard = false; // DeviceInfo <sdCard>
        int diskNum = 0;    // DeviceInfo <diskNum>
        int ioInputPorts = 0; // DeviceInfo <IOInputPortNum>
        int binoType = 0; // DeviceInfo <binoType>
        int os = 0; // DeviceInfo <operatingSystem> (3 = rtosIot)
        int rawChannelNum = 0; // DeviceInfo <channelNum> as sent
        int authType = 0; // DeviceInfo <AuthorizationType>
        // DeviceInfo <authMode>.
        int authMode = 0;
        int supportBatteryDevice = 0; // DeviceInfo <supportBatteryDevice>
        // DeviceInfo <sleep>: 1 = the device is in privacy mode.
        int sleep = 0;
        int rfNumber = 0;
        int ptzMode = -1;
    };

    struct LoginResult {
        bool ok = false;
        FailKind failKind = FailKind::None;
        QString error;
        DeviceInfo device;
    };

    // Unauthenticated protocol confirmation: stops after the nonce/hello reply,
    // so LAN discovery cannot burn firmware login-attempt counters.
    static bool probe(const QString &host, int port = 9000);

    // One credentialed login attempt. Callers must avoid retry loops on Auth or
    // Locked because Reolink firmware enforces a failed-login lockout.
    static LoginResult login(const QString &host, int port, const QString &username,
                             const QString &password);

    static DeviceInfo parseDeviceInfo(const QByteArray &xml);
};

} // namespace rl
