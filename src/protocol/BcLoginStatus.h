#pragma once

#include <QtGlobal>

namespace rl::bc {

// What a Baichuan login reply's status means.
//  401 "password wrong", 414 "token invalid", 419 "device occupied" put the
//  device: no further logins until the credentials change.
//  406 is a refusal that isn't retried.
enum class LoginRefusal { None, Password, Locked, Denied, Other };

// How many refused (Other) logins in a row end logins to a host, and how far
// apart they are (bc::LoginGuard).
constexpr int kRefusalAttempts = 3;
constexpr int kRefusalRetryMs = 3000;

inline LoginRefusal loginRefusal(quint16 status)
{
    switch (status) {
    case 200:
        return LoginRefusal::None;
    case 401:
    case 414:
    case 419:
        return LoginRefusal::Password;
    case 407:
        return LoginRefusal::Locked;
    case 406:
        return LoginRefusal::Denied;
    default:
        return LoginRefusal::Other;
    }
}

} // namespace rl::bc
