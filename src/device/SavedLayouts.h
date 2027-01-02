#pragma once

#include <QObject>
#include <QStringList>
#include <QVariantList>
#include <QVector>

#include "core/Database.h"

namespace rl {

// Saved layouts: named groups of cameras, shown full screen or in a window,
// on a display of the user's choosing or the one the app is on. This keeps the
// list, which of them are on, and where; Main.qml opens a SavedLayoutWindow for
// every entry of `windows`. Exposed to QML as "SavedLayouts".
class SavedLayouts : public QObject
{
    Q_OBJECT
    // { id, name, preset, cameras ("hostId:channel" or "" per pane), fullScreen,
    //   autostart, displayChosen (else the one the app is on), displayLabel,
    //   displayIndex (into `displays`, -1 = none chosen or not connected),
    //   showing, waiting (on, but its display isn't connected) }
    Q_PROPERTY(QVariantList layouts READ layouts NOTIFY changed)
    // Labels of the connected displays.
    Q_PROPERTY(QStringList displays READ displays NOTIFY changed)
    // Layouts to have on screen now: { layoutId, displayName, opening }. A new
    // `opening` number asks for a new window.
    Q_PROPERTY(QVariantList windows READ windows NOTIFY changed)
    // Camera key -> { ids, name, full }: the layouts playing it, the name of the
    // first of them, and whether that uses up streamLimit, so that Live View's
    // copy rests. When more layouts have the camera than may play it, those
    // opened last do, but a layout of just that camera comes first.
    Q_PROPERTY(QVariantMap shownCameras READ shownCameras NOTIFY changed)
    // How many times one camera may play at once, in open layouts and Live View
    // together (0 = no limit). One by default: an NVR serves only a few streams.
    Q_PROPERTY(int streamLimit READ streamLimit WRITE setStreamLimit NOTIFY changed)
    Q_PROPERTY(bool keepAwake READ keepAwake WRITE setKeepAwake NOTIFY changed)

public:
    explicit SavedLayouts(Database *database, QObject *parent = nullptr);
    ~SavedLayouts() override;

    QVariantList layouts() const;
    QStringList displays() const;
    QVariantList windows() const;
    QVariantMap shownCameras() const;
    int streamLimit() const { return m_streamLimit; }
    void setStreamLimit(int limit);
    bool keepAwake() const { return m_keepAwake; }
    void setKeepAwake(bool on);

    Q_INVOKABLE QVariantMap layout(qint64 id) const;
    // Adds (id missing or <= 0) or updates a layout; what the map doesn't say
    // stays. Returns its id, or -1 if it couldn't be saved.
    Q_INVOKABLE qint64 save(const QVariantMap &layout);
    Q_INVOKABLE void remove(qint64 id);
    // Copies a layout under the next free name ("Front" -> "Front 2"). The copy
    // doesn't open at app start. Returns its id, or -1.
    Q_INVOKABLE qint64 duplicate(qint64 id);

    // Shows a layout on its display, or on `appDisplay` (QScreen::name()) if it
    // has none; it waits for one that isn't connected. A full-screen one
    // replaces the full-screen one there, which it would cover; windows stay.
    Q_INVOKABLE void start(qint64 id, const QString &appDisplay);
    Q_INVOKABLE void stop(qint64 id);
    Q_INVOKABLE void stopAll();
    // The layout's window is on another display now, or went full screen or
    // back. A full-screen one that was pushed off a disconnected display
    // doesn't count as moved: it closes, and comes back with the display,
    // instead of covering another.
    Q_INVOKABLE void placed(qint64 id, const QString &display, bool fullScreen);

    // At app start: puts on those that ask for it. Called before the main
    // window exists, so that Live View never opens a stream for their cameras;
    // those without a display of their own follow with setAppDisplay().
    void startAutomatic();
    void setAppDisplay(const QString &display);

    // Replaces the connected displays (called on every display change; tests).
    void setDisplays(const QVector<LayoutDisplay> &displays);

    enum Match { NoMatch, SameModel, Exact };
    static Match matchDisplay(const LayoutDisplay &saved, const LayoutDisplay &connected);

signals:
    void changed();

private:
    struct Running {
        qint64 id;
        QString display; // "" = not known yet, or not connected
        bool fullScreen; // now, whatever the layout starts as
        int opening;
    };

    static QVector<LayoutDisplay> connectedDisplays();
    bool isConnected(const QString &name) const;
    void notify();
    void updateInhibit(bool showing);
    int indexOf(qint64 id) const;
    int displayFor(const LayoutDisplay &wanted) const; // -1 = not connected
    bool coversAnother(const Running &one) const;
    QVector<Running> showing() const; // running, and the display is connected

    Database *m_db;
    QVector<LayoutRecord> m_layouts;
    QVector<LayoutDisplay> m_displays;
    QVector<Running> m_running;
    int m_openings = 0;
    int m_streamLimit = 1;
    bool m_keepAwake = true;
    bool m_appDisplayReported = false;
    bool m_inhibitWanted = false;
    uint m_inhibitCookie = 0;
};

} // namespace rl
