#include "LivePreview.h"

#include "StreamPlayer.h"

#include <QVideoFrame>

namespace rl {

LivePreview::LivePreview(QObject *parent) : QObject(parent)
{
    m_next.setSingleShot(true);
    m_next.setInterval(200);
    connect(&m_next, &QTimer::timeout, this, [this] {
        if (m_waiting)
            show();
    });
    connect(StreamPlayer::previews(), &PreviewSources::changed, this, &LivePreview::findSource);
}

void LivePreview::setCamera(const QString &camera)
{
    if (m_camera == camera)
        return;
    m_camera = camera;
    emit cameraChanged();
    if (m_sink)
        m_sink->setVideoFrame({}); // never the previous camera's picture
    findSource();
}

void LivePreview::setVideoSink(QVideoSink *sink)
{
    if (m_sink == sink)
        return;
    m_sink = sink;
    emit videoSinkChanged();
    show();
}

void LivePreview::findSource()
{
    StreamPlayer *best = nullptr;
    if (!m_camera.isEmpty())
        for (StreamPlayer *p : StreamPlayer::previews()->players)
            if (p->previewKey() == m_camera && p->state() == StreamPlayer::State::Streaming && p->videoSink()
                && (!best || (best->hidden() && !p->hidden()))) // out of sight = not drawn
                best = p;
    QVideoSink *from = best ? best->videoSink() : nullptr;
    const bool was = playing();
    m_source = best;
    if (m_from != from || !from) {
        disconnect(m_frames);
        m_from = from;
        if (from) {
            m_frames = connect(from, &QVideoSink::videoFrameChanged, this, [this] {
                if (m_next.isActive())
                    m_waiting = true;
                else
                    show();
            });
            show();
        }
    }
    if (was != playing())
        emit playingChanged();
}

void LivePreview::show()
{
    m_waiting = false;
    if (!m_sink || !m_from || m_sink == m_from)
        return;
    const QVideoFrame frame = m_from->videoFrame();
    if (!frame.isValid())
        return;
    m_sink->setVideoFrame(frame);
    m_next.start();
}

} // namespace rl
