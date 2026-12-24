#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <QTimer>

#include <deque>
#include <vector>

namespace rl {

// The main window's toast, one message at a time (QML singleton "Toasts").
// Messages that arrive while one is showing wait their turn instead of
// replacing it, so none paints over another.
//  - At most `maxWaiting` wait; past that the oldest waiting non-error goes
//    (the oldest error only when every waiting message is one).
//  - A text already showing or waiting is not queued again: a repeat on
//    screen just stays up longer.
//  - showFallback() is for catch-all messages about a failed write
//    ("Operation failed."), keyed on the device row and command. It is held
//    for `fallbackDelay` ms and dropped when, within that time either side,
//    a message names the same row and command, any error message comes, or
//    a page claim()s the row and command because it shows the failure
//    itself (Device Settings shows it inline).
class ToastQueue : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString text READ text NOTIFY currentChanged)
    Q_PROPERTY(bool isError READ isError NOTIFY currentChanged)
    Q_PROPERTY(bool showing READ showing NOTIFY showingChanged)
    // How long a message stays up, and the pause between two messages (long
    // enough for the fade-out to be seen).
    Q_PROPERTY(int duration READ duration WRITE setDuration NOTIFY timingChanged)
    Q_PROPERTY(int gap READ gap WRITE setGap NOTIFY timingChanged)
    Q_PROPERTY(int fallbackDelay READ fallbackDelay WRITE setFallbackDelay NOTIFY timingChanged)
    Q_PROPERTY(int maxWaiting READ maxWaiting WRITE setMaxWaiting NOTIFY timingChanged)

public:
    explicit ToastQueue(QObject *parent = nullptr);

    QString text() const { return m_text; }
    bool isError() const { return m_isError; }
    bool showing() const { return m_showing; }
    int duration() const { return m_duration; }
    int gap() const { return m_gap; }
    int fallbackDelay() const { return m_fallbackDelay; }
    int maxWaiting() const { return m_maxWaiting; }
    void setDuration(int ms);
    void setGap(int ms);
    void setFallbackDelay(int ms);
    void setMaxWaiting(int n);

    int waiting() const { return int(m_waiting.size()); }
    QStringList waitingTexts() const;

    Q_INVOKABLE void show(const QString &text, bool isError = false, int row = -1,
                          const QString &command = QString());
    Q_INVOKABLE void showFallback(const QString &text, bool isError, int row, const QString &command);
    Q_INVOKABLE void claim(int row, const QString &command);

    // A short reason for a failed write's error text, for "Operation
    // failed: <reason>", or empty when the error isn't one users can act on
    // (raw protocol detail stays in the log).
    Q_INVOKABLE static QString reasonFor(const QString &error);

signals:
    void currentChanged();
    void showingChanged();
    void timingChanged();

private:
    struct Message {
        QString text;
        bool isError = false;
    };
    struct Pending { // a held fallback
        QString key;
        Message message;
        qint64 due = 0;
    };
    struct Recent { // a show() or claim() within the fallback window
        QString key;
        bool isError = false;
        qint64 at = 0;
    };
    static QString keyFor(int row, const QString &command);
    qint64 now() const { return m_clock.elapsed(); }
    void forgetOld();
    void armPending();
    void flushPending();
    void enqueue(const Message &m);
    void next();
    void hide();

    std::deque<Message> m_waiting;
    std::vector<Pending> m_pending;
    std::vector<Recent> m_recent;
    QString m_text;
    bool m_isError = false;
    bool m_showing = false;
    QElapsedTimer m_clock;
    QTimer m_shownTimer;   // the current message's time on screen
    QTimer m_gapTimer;     // the pause before the next one
    QTimer m_pendingTimer; // the next held fallback falling due
    int m_duration = 2600;
    int m_gap = 220;
    int m_fallbackDelay = 150;
    int m_maxWaiting = 3;
};

} // namespace rl
