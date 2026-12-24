#include "device/PlaybackSearchGate.h"

PlaybackSearchGate::Token PlaybackSearchGate::request(const QString &slot, const QString &ident, Start start)
{
    Slot &s = m_slots[slot];
    if (s.running == 0) {
        s.running = ++m_next;
        s.runningIdent = ident;
        const Token token = s.running;
        start(token);
        return token;
    }
    s.waiting = true;
    s.waitingIdent = ident;
    s.waitingStart = std::move(start);
    return 0;
}

bool PlaybackSearchGate::finish(const QString &slot, Token token)
{
    auto it = m_slots.find(slot);
    if (token == 0 || it == m_slots.end() || it->running != token)
        return false;
    if (!it->waiting) {
        m_slots.erase(it);
        return true;
    }
    // A newer request waited: it runs now and this result is stale.
    Start next = std::move(it->waitingStart);
    it->running = ++m_next;
    it->runningIdent = it->waitingIdent;
    it->waiting = false;
    it->waitingIdent.clear();
    it->waitingStart = nullptr;
    const Token nextToken = it->running;
    // `it` may be invalid once next() runs (it can call back in).
    next(nextToken);
    return false;
}

bool PlaybackSearchGate::isRunning(const QString &slot, Token token) const
{
    const auto it = m_slots.constFind(slot);
    return token != 0 && it != m_slots.constEnd() && it->running == token;
}

bool PlaybackSearchGate::hasWaiting(const QString &slot) const
{
    const auto it = m_slots.constFind(slot);
    return it != m_slots.constEnd() && it->waiting;
}
