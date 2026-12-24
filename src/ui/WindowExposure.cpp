#include "WindowExposure.h"

#include <QEvent>

namespace rl {

namespace {
// How long a window has to stay unexposed before it counts as hidden. On
// Wayland, Qt also reports a window unexposed when the compositor is late
// with a frame callback, which happens on a visible window; a minimize lasts
// far longer than that.
constexpr int kHideDelayMs = 1500;
} // namespace

WindowExposure::WindowExposure(QObject *parent) : QObject(parent)
{
    m_hideDelay.setSingleShot(true);
    m_hideDelay.setInterval(kHideDelayMs);
    connect(&m_hideDelay, &QTimer::timeout, this, [this] {
        if (m_window && !m_window->isExposed())
            setExposed(false);
    });
}

void WindowExposure::setTarget(QWindow *window)
{
    if (m_window == window)
        return;
    if (m_window)
        m_window->removeEventFilter(this);
    m_window = window;
    // A window that hasn't been shown yet isn't "hidden": its streams start
    // before the first expose, and pausing them then would only delay the
    // first picture.
    m_seenExposed = m_window && m_window->isExposed();
    if (m_window)
        m_window->installEventFilter(this);
    emit targetChanged();
    refresh();
}

bool WindowExposure::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_window) {
        switch (event->type()) {
        case QEvent::Expose:
        case QEvent::Show:
        case QEvent::Hide:
            refresh();
            // Read it again once the event is through, in case the platform
            // updates its state after sending it.
            QTimer::singleShot(0, this, &WindowExposure::refresh);
            break;
        default:
            break;
        }
    }
    return QObject::eventFilter(watched, event);
}

void WindowExposure::refresh()
{
    const bool now = !m_window || m_window->isExposed();
    if (now) {
        // Coming back into view counts at once.
        m_seenExposed = true;
        m_hideDelay.stop();
        setExposed(true);
    } else if (m_seenExposed && m_exposed && !m_hideDelay.isActive()) {
        m_hideDelay.start(); // only a lasting loss of exposure counts
    }
}

void WindowExposure::setExposed(bool exposed)
{
    if (exposed == m_exposed)
        return;
    m_exposed = exposed;
    emit exposedChanged();
}

} // namespace rl
