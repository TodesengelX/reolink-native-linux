#pragma once

#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QWindow>

namespace rl {

// Whether a window can actually be seen, for QML (which only has `visible`).
// A minimized window stays `visible`, and on Wayland the app is never told it
// was minimized at all; what it is told is that the window is suspended (KWin
// 6 sends the xdg-shell "suspended" state on minimize, on another virtual
// desktop and behind the lock screen), which Qt reports as the window no
// longer being exposed. On X11, minimizing unmaps the window, which also ends
// exposure. Compositors that never suspend keep `exposed` true. Losing
// exposure only counts after it has lasted a moment (see the .cpp), and a
// window counts as exposed until it has been shown once.
//   WindowExposure { id: exposure; exposure.exposed
class WindowExposure : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QWindow *target READ target WRITE setTarget NOTIFY targetChanged)
    Q_PROPERTY(bool exposed READ exposed NOTIFY exposedChanged)

public:
    explicit WindowExposure(QObject *parent = nullptr);

    QWindow *target() const { return m_window; }
    void setTarget(QWindow *window);
    bool exposed() const { return m_exposed; }

signals:
    void targetChanged();
    void exposedChanged();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void refresh();
    void setExposed(bool exposed);

    QPointer<QWindow> m_window;
    QTimer m_hideDelay;
    bool m_seenExposed = false; // the window has been on screen at least once
    bool m_exposed = true; // no window yet: assume seen, so nothing pauses by mistake
};

} // namespace rl
