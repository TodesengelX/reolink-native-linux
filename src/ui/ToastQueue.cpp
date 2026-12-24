#include "ToastQueue.h"

#include <QCoreApplication>
#include <QRegularExpression>

#include <algorithm>

namespace rl {

ToastQueue::ToastQueue(QObject *parent) : QObject(parent)
{
    m_clock.start();
    m_shownTimer.setSingleShot(true);
    m_gapTimer.setSingleShot(true);
    m_pendingTimer.setSingleShot(true);
    connect(&m_shownTimer, &QTimer::timeout, this, &ToastQueue::hide);
    connect(&m_gapTimer, &QTimer::timeout, this, &ToastQueue::next);
    connect(&m_pendingTimer, &QTimer::timeout, this, &ToastQueue::flushPending);
}

void ToastQueue::setDuration(int ms)
{
    if (ms == m_duration)
        return;
    m_duration = ms;
    emit timingChanged();
}

void ToastQueue::setGap(int ms)
{
    if (ms == m_gap)
        return;
    m_gap = ms;
    emit timingChanged();
}

void ToastQueue::setFallbackDelay(int ms)
{
    if (ms == m_fallbackDelay)
        return;
    m_fallbackDelay = ms;
    emit timingChanged();
}

void ToastQueue::setMaxWaiting(int n)
{
    if (n == m_maxWaiting || n < 0)
        return;
    m_maxWaiting = n;
    emit timingChanged();
}

QStringList ToastQueue::waitingTexts() const
{
    QStringList out;
    for (const Message &m : m_waiting)
        out << m.text;
    return out;
}

QString ToastQueue::keyFor(int row, const QString &command)
{
    return row < 0 && command.isEmpty() ? QString() : QString::number(row) + u'/' + command;
}

void ToastQueue::forgetOld()
{
    const qint64 cutoff = now() - m_fallbackDelay;
    m_recent.erase(std::remove_if(m_recent.begin(), m_recent.end(),
                                  [cutoff](const Recent &r) { return r.at < cutoff; }),
                   m_recent.end());
}

void ToastQueue::show(const QString &text, bool isError, int row, const QString &command)
{
    if (text.isEmpty())
        return;
    const QString key = keyFor(row, command);
    // A message about the same write, or any error, says more than a held
    // catch-all.
    m_pending.erase(std::remove_if(m_pending.begin(), m_pending.end(),
                                   [&](const Pending &p) { return isError || (!key.isEmpty() && p.key == key); }),
                    m_pending.end());
    armPending();
    forgetOld();
    m_recent.push_back({key, isError, now()});
    enqueue({text, isError});
}

void ToastQueue::claim(int row, const QString &command)
{
    const QString key = keyFor(row, command);
    m_pending.erase(std::remove_if(m_pending.begin(), m_pending.end(),
                                   [&](const Pending &p) { return p.key == key; }),
                    m_pending.end());
    armPending();
    forgetOld();
    // Recorded as a keyed, non-error entry: it only stops this key.
    m_recent.push_back({key, false, now()});
}

void ToastQueue::showFallback(const QString &text, bool isError, int row, const QString &command)
{
    if (text.isEmpty())
        return;
    const QString key = keyFor(row, command);
    forgetOld();
    // The specific message (or claim) came first this time.
    for (const Recent &r : m_recent)
        if (r.isError || (!key.isEmpty() && r.key == key))
            return;
    for (const Pending &p : m_pending)
        if (p.key == key)
            return;
    m_pending.push_back({key, {text, isError}, now() + m_fallbackDelay});
    armPending();
}

void ToastQueue::armPending()
{
    if (m_pending.empty()) {
        m_pendingTimer.stop();
        return;
    }
    qint64 due = m_pending.front().due;
    for (const Pending &p : m_pending)
        due = std::min(due, p.due);
    m_pendingTimer.start(int(std::max<qint64>(0, due - now())));
}

void ToastQueue::flushPending()
{
    const qint64 t = now();
    std::vector<Pending> due;
    for (auto it = m_pending.begin(); it != m_pending.end();) {
        if (it->due <= t) {
            due.push_back(*it);
            it = m_pending.erase(it);
        } else {
            ++it;
        }
    }
    armPending();
    for (const Pending &p : due)
        enqueue(p.message);
}

void ToastQueue::enqueue(const Message &m)
{
    // A repeat of what is on screen: keep it up, don't show it twice.
    if (m_showing && m.text == m_text) {
        if (m.isError && !m_isError) {
            m_isError = true;
            emit currentChanged();
        }
        m_shownTimer.start(m_duration);
        return;
    }
    for (Message &w : m_waiting) {
        if (w.text == m.text) {
            w.isError = w.isError || m.isError;
            return;
        }
    }

    m_waiting.push_back(m);
    while (int(m_waiting.size()) > m_maxWaiting && !m_waiting.empty()) {
        // Errors matter more than confirmations: drop the oldest non-error.
        auto victim = std::find_if(m_waiting.begin(), m_waiting.end(),
                                   [](const Message &w) { return !w.isError; });
        m_waiting.erase(victim != m_waiting.end() ? victim : m_waiting.begin());
    }
    // Idle (nothing up, no pause running): show it now.
    if (!m_showing && !m_gapTimer.isActive())
        next();
}

void ToastQueue::next()
{
    if (m_waiting.empty())
        return;
    const Message m = m_waiting.front();
    m_waiting.pop_front();
    const bool changed = m.text != m_text || m.isError != m_isError;
    m_text = m.text;
    m_isError = m.isError;
    if (changed)
        emit currentChanged();
    if (!m_showing) {
        m_showing = true;
        emit showingChanged();
    }
    m_shownTimer.start(m_duration);
}

void ToastQueue::hide()
{
    if (m_showing) {
        m_showing = false;
        emit showingChanged();
    }
    // Leave the text in place so the fade-out still reads it.
    if (!m_waiting.empty())
        m_gapTimer.start(m_gap);
}

QString ToastQueue::reasonFor(const QString &error)
{
    const QString e = error.trimmed();
    if (e.isEmpty())
        return {};
    // DeviceManager's own short errors are written for users already: pass
    // them through (compared in the user's language, as they arrive).
    static const char *const plain[] = {
        "device not ready",
        "requires an administrator account",
        "couldn't connect to the device",
        "couldn't reach the device's native port",
        "no reply",
        "no answer over the native protocol",
        "light not supported",
        "visible light not supported",
    };
    // Some are raised with QObject::tr, hence both contexts.
    for (const char *s : plain)
        if (e == QCoreApplication::translate("rl::DeviceManager", s)
            || e == QCoreApplication::translate("QObject", s) || e == QLatin1String(s))
            return e;
    // "device refused (status 405)" and the like: the status is for the log.
    static const char *const refused[] = {
        "device refused (status %1)",
        "the device refused the change (%1)",
    };
    for (const char *s : refused) {
        for (const QString &tmpl : {QCoreApplication::translate("rl::DeviceManager", s), QString::fromLatin1(s)}) {
            QStringList parts = tmpl.split(QStringLiteral("%1"));
            for (QString &part : parts)
                part = QRegularExpression::escape(part);
            const QString pattern = parts.join(QStringLiteral(".*"));
            if (QRegularExpression(u'^' + pattern + u'$').match(e).hasMatch())
                return tr("the device refused the change");
        }
    }
    const QString lower = e.toLower();
    if (lower.contains(QLatin1String("busy")))
        return tr("device busy");
    if (lower.contains(QLatin1String("timed out")) || lower.contains(QLatin1String("timeout")))
        return tr("no answer from the device");
    if (lower.contains(QLatin1String("not support")))
        return tr("not supported by this device");
    return {};
}

} // namespace rl
