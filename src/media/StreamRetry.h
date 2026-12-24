#pragma once

#include <QString>

extern "C" {
#include <libavutil/error.h>
}

namespace rl::streamretry {

// A native (Baichuan) login the device ended (bc::LoginRefusal): the packet
// source's reader returns one of these. A wrong password (401/414/419) comes
// back as AVERROR_HTTP_UNAUTHORIZED, like an RTSP 401.
constexpr int kLoginLocked = FFERRTAG('L', 'C', 'K', 'D');  // 407
constexpr int kLoginDenied = FFERRTAG('D', 'N', 'Y', 'D');  // 406
constexpr int kLoginRefused = FFERRTAG('R', 'F', 'S', 'D'); // other refusals, too many times

// How a login failure reads; the same numbers are StreamPlayer.authKind and
// DeviceManager.streamAuthState. 1-4 end the host's stream logins (the
// device refused the login itself); Forbidden (RTSP/HTTP 403) stops only
// the stream it came from.
enum AuthKind {
    AuthNone = 0,
    AuthPassword = 1,
    AuthLocked = 2,
    AuthDenied = 3,
    AuthRefused = 4,
    AuthForbidden = 5,
};

inline bool hostWideAuth(int kind)
{
    return kind >= AuthPassword && kind <= AuthRefused;
}

// A stream the device refused because of the login: RTSP/HTTP 401 or 403, or
// a native login refused for good. Retrying such a stream on its own only
// adds failed logins towards the device's lockout.
inline AuthKind authKind(int averror)
{
    switch (averror) {
    case kLoginLocked: return AuthLocked;
    case kLoginDenied: return AuthDenied;
    case kLoginRefused: return AuthRefused;
    case AVERROR_HTTP_UNAUTHORIZED: return AuthPassword;
    case AVERROR_HTTP_FORBIDDEN: return AuthForbidden;
    default: return AuthNone;
    }
}

inline bool isAuthFailure(int averror)
{
    return authKind(averror) != AuthNone;
}

// Whether a stream whose open failed with `averror` is tried again by the
// player itself. A refused login never is (a manual Retry, or the device's
// login being accepted again, starts it); other failures keep the usual
// rule: live sources reconnect, others only with retryOnError, and a packet
// source (native) is one-shot (its owner restarts it).
inline bool retryAfterOpenFailure(int averror, bool live, bool packetSource, bool retryOnError)
{
    if (isAuthFailure(averror))
        return false;
    return !packetSource && (live || retryOnError);
}

// The player's reason line for a native login failure.
inline QString nativeLoginFailureText(int averror)
{
    switch (averror) {
    case kLoginLocked: return QStringLiteral("native login refused: account locked (407)");
    case kLoginDenied: return QStringLiteral("native login denied by the device (406)");
    case kLoginRefused: return QStringLiteral("native login refused by the device again; not retrying");
    default: return QStringLiteral("native login rejected: wrong username or password");
    }
}

} // namespace rl::streamretry
