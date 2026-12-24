#pragma once

#include "protocol/BaichuanControl.h"

namespace rl {

// Whether a Baichuan settings read failed because the device couldn't be
// reached, rather than because it answered "not supported" or "no", or
// ignored the command.
//
// The settings page offers a Retry for these. Never for a login that got as
// far as sending the credentials (refused, locked, or unanswered): each try
// may count towards the device's lockout.
struct ReadAttempt {
    // The host's own transport is Baichuan. An HTTP host may have TCP 9000
    // closed for good; its failed Baichuan session says nothing about the
    // device being reachable.
    bool baichuanHost = false;
    bool opened = false;                    // the session logged in
    BaichuanControl::FailureKind openFailure = BaichuanControl::FailureKind::None;
    bool loginSent = false;                 // open() sent the credentials
    bool abilityAsked = false;              // cmd 199 was sent
    quint16 abilityStatus = 0;              // its reply status (0: no reply)
    bool readSent = false;                  // the feature's own GET was sent
    // The session was gone after the GET, or (on the shared session) a
    // request timed out: it fails alone there, perhaps never sent from
    // behind another of its command, so it offers Retry rather than reading
    // as "unsupported".
    bool sessionLost = false;
};

inline bool readUnreachable(const ReadAttempt &a)
{
    using Kind = BaichuanControl::FailureKind;
    if (!a.opened) {
        if (!a.baichuanHost || a.loginSent)
            return false;
        // No connection, or a hello that never got a usable reply (an NVR
        // past its session limit leaves the hello unanswered).
        return a.openFailure == Kind::Transport || a.openFailure == Kind::Protocol;
    }
    if (a.abilityAsked && a.abilityStatus == 0)
        return true;
    return a.readSent && a.sessionLost;
}

// After a shared-session read (BcLease): a timed-out request counts as the
// session lost, and a login the lease sent during its requests (the
// connection dropped after open() and the session logged in again) counts
// as the open: one that got as far as the credentials and failed never
// offers Retry.
template <typename Lease>
void noteLeaseOutcome(ReadAttempt &a, const Lease &bc)
{
    a.sessionLost = !bc.isOpen() || bc.timedOut();
    if (!bc.isOpen() && bc.loginSent()) {
        a.opened = false;
        a.loginSent = true;
        a.openFailure = bc.lastFailure();
    }
}

} // namespace rl
