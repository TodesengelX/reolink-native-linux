#pragma once

#include <QHash>
#include <QString>

#include <functional>

// One playback day search in flight per camera lens, newest request wins.
// The Playback page asks for a day's recordings whenever the day or the
// camera changes. Clicking through days quickly used to start one search per
// click, and whichever finished last overwrote the shown day's files and seek
// offset, even when it was for a day no longer shown. One search runs at a
// time; the newest date is sent when it finishes. This gate does the same.
//  - request() starts the search at once when the slot is idle. While one
//    runs, the newest request waits, replacing any older waiting one, even
//    one for the same day as the running search.
//  - finish() reports a search's end. It returns true only when the result is
//    for the newest request (nothing waits behind it); then the caller
//    publishes it. Otherwise the result is stale: the caller drops it and the
//    waiting search starts.
// A slot is one camera lens (host id, channel, lens); an ident names a search
// (day, lens, stream, storage). A search keeps its token through a retry or a
// fallback to another transport, so a retry never overtakes a newer click.
// GUI thread only.
class PlaybackSearchGate
{
public:
    using Token = quint64;
    using Start = std::function<void(Token)>;

    // Starts `start(token)` now (returns the token) or keeps it waiting
    // (returns 0).
    Token request(const QString &slot, const QString &ident, Start start);
    // The search `token` on `slot` ended. True: its result is the newest
    // and should be shown. False: drop it (stale, or an unknown token); a
    // waiting search, if any, starts before this returns.
    bool finish(const QString &slot, Token token);
    // Whether `token` is still the slot's running search.
    bool isRunning(const QString &slot, Token token) const;
    // Whether a newer request waits behind the running search.
    bool hasWaiting(const QString &slot) const;

private:
    struct Slot {
        Token running = 0;
        QString runningIdent;
        bool waiting = false;
        QString waitingIdent;
        Start waitingStart;
    };
    QHash<QString, Slot> m_slots;
    Token m_next = 0;
};
