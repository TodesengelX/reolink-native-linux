#pragma once

#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QVideoSink>

namespace rl {

class StreamPlayer;

// Shows the picture of a camera that is already playing somewhere in the app
// (a StreamPlayer with this `previewKey`) in another video output, without a
// stream of its own. At most a few pictures a second: it is a small preview.
class LivePreview : public QObject
{
    Q_OBJECT
    // "hostId:channel"; empty = nothing.
    Q_PROPERTY(QString camera READ camera WRITE setCamera NOTIFY cameraChanged)
    Q_PROPERTY(QVideoSink *videoSink READ videoSink WRITE setVideoSink NOTIFY videoSinkChanged)
    // The camera is playing somewhere now.
    Q_PROPERTY(bool playing READ playing NOTIFY playingChanged)

public:
    explicit LivePreview(QObject *parent = nullptr);

    QString camera() const { return m_camera; }
    void setCamera(const QString &camera);
    QVideoSink *videoSink() const { return m_sink; }
    void setVideoSink(QVideoSink *sink);
    bool playing() const { return !m_source.isNull(); }

signals:
    void cameraChanged();
    void videoSinkChanged();
    void playingChanged();

private:
    void findSource();
    void show();

    QString m_camera;
    QPointer<QVideoSink> m_sink;
    QPointer<StreamPlayer> m_source;
    QPointer<QVideoSink> m_from; // where m_source draws
    QMetaObject::Connection m_frames;
    QTimer m_next; // running = a picture was just shown
    bool m_waiting = false;
};

} // namespace rl
