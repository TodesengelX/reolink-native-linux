#include "SoftwarePicture.h"

#include <QQuickWindow>
#include <QSGImageNode>
#include <QSGRendererInterface>
#include <QThreadPool>
#include <QTransform>
#include <QVideoFrameFormat>
#include <QVideoSink>
#include <QtConcurrentRun>

extern "C" {
#include <libavutil/pixfmt.h>
#include <libswscale/swscale.h>
}

namespace rl {

// One item's conversions never overlap, so its scaler needs no lock.
struct SoftwarePicture::Scaler
{
    SwsContext *sws = nullptr;
    ~Scaler() { sws_freeContext(sws); }

    // `size` is the picture's before turning. Never larger than needed: a 4K
    // frame in a small tile is scaled down on the way out of YUV.
    QImage run(QVideoFrame frame, QSize size, int degrees)
    {
        QImage out = scaled(frame, size);
        if (out.isNull()) // a format the app doesn't make itself
            out = plainImage(frame).scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        if (degrees != 0)
            out = out.transformed(QTransform().rotate(degrees));
        return out;
    }

private:
    static QImage plainImage(QVideoFrame frame)
    {
        frame.setRotation(QtVideo::Rotation::None); // turned by run()
        return frame.toImage().convertToFormat(QImage::Format_RGB32);
    }

    QImage scaled(QVideoFrame &frame, QSize size)
    {
        const QVideoFrameFormat format = frame.surfaceFormat();
        AVPixelFormat from = AV_PIX_FMT_NONE;
        if (format.pixelFormat() == QVideoFrameFormat::Format_YUV420P)
            from = AV_PIX_FMT_YUV420P;
        else if (format.pixelFormat() == QVideoFrameFormat::Format_NV12)
            from = AV_PIX_FMT_NV12;
        else
            return {};
        sws = sws_getCachedContext(sws, frame.width(), frame.height(), from, size.width(),
                                   size.height(), AV_PIX_FMT_BGRA, SWS_BILINEAR, nullptr, nullptr,
                                   nullptr);
        if (!sws || !frame.map(QVideoFrame::ReadOnly))
            return {};
        // Colours as Qt's own drawing picks them: BT.709 above SD when the
        // stream doesn't say.
        const bool hd = format.colorSpace() == QVideoFrameFormat::ColorSpace_Undefined
                            ? frame.height() > 576
                            : format.colorSpace() != QVideoFrameFormat::ColorSpace_BT601;
        const int *matrix = sws_getCoefficients(hd ? SWS_CS_ITU709 : SWS_CS_ITU601);
        const int full = format.colorRange() == QVideoFrameFormat::ColorRange_Full ? 1 : 0;
        sws_setColorspaceDetails(sws, matrix, full, matrix, 1, 0, 1 << 16, 1 << 16);

        QImage out(size, QImage::Format_RGB32);
        if (!out.isNull()) {
            const uint8_t *data[4] = {};
            int stride[4] = {};
            for (int p = 0; p < frame.planeCount() && p < 4; ++p) {
                data[p] = frame.bits(p);
                stride[p] = frame.bytesPerLine(p);
            }
            uint8_t *to[4] = {out.bits()};
            const int toStride[4] = {int(out.bytesPerLine())};
            sws_scale(sws, data, stride, 0, frame.height(), to, toStride);
        }
        frame.unmap();
        return out;
    }
};

// Half the processor at most, so many cameras can't stall the rest of the app.
static QThreadPool *pool()
{
    static QThreadPool p;
    static const bool ready = [] {
        p.setMaxThreadCount(qMax(1, QThread::idealThreadCount() / 2));
        return true;
    }();
    Q_UNUSED(ready);
    return &p;
}

SoftwarePicture::SoftwarePicture(QQuickItem *parent) : QQuickItem(parent) {}

SoftwarePicture::~SoftwarePicture() = default; // a running job owns all it uses

void SoftwarePicture::componentComplete()
{
    QQuickItem::componentComplete();
    checkActive();
}

void SoftwarePicture::itemChange(ItemChange change, const ItemChangeData &data)
{
    QQuickItem::itemChange(change, data);
    if (change == ItemSceneChange && data.window) {
        checkActive();
        if (m_active) // the zoom may change while the picture stands still
            connect(data.window, &QQuickWindow::afterAnimating, this, &SoftwarePicture::convert,
                    Qt::UniqueConnection);
    } else if (change == ItemVisibleHasChanged && data.boolValue && m_active) {
        // Frames that came while hidden weren't converted: don't flash an old
        // picture, perhaps another camera's.
        if (m_frame != m_done) {
            m_image = {};
            m_imageChanged = true;
            update();
        }
        convert();
    }
}

void SoftwarePicture::checkActive()
{
    if (m_active || !isComponentComplete() || !window() || !parentItem())
        return;
    const QSGRendererInterface *renderer = window()->rendererInterface();
    if (!renderer || renderer->graphicsApi() != QSGRendererInterface::Software)
        return;
    auto *sink = qobject_cast<QVideoSink *>(parentItem()->property("videoSink").value<QObject *>());
    if (!sink)
        return;
    m_output = parentItem();
    m_sink = sink;
    m_scaler = std::make_shared<Scaler>();
    m_active = true;
    setFlag(ItemHasContents);
    connect(&m_job, &QFutureWatcherBase::finished, this, &SoftwarePicture::converted);
    connect(sink, &QVideoSink::videoFrameChanged, this, &SoftwarePicture::frameArrived);
    connect(window(), &QQuickWindow::afterAnimating, this, &SoftwarePicture::convert,
            Qt::UniqueConnection);
    // The output's place for the picture (VideoOutput's class is private).
    connect(m_output, SIGNAL(contentRectChanged()), this, SLOT(update()));
    emit activeChanged();
    frameArrived();
}

QRectF SoftwarePicture::contentRect() const
{
    return m_output ? m_output->property("contentRect").toRectF() : QRectF();
}

int SoftwarePicture::rotation() const
{
    const int turned = int(m_frame.rotation())
                       + (m_output ? m_output->property("orientation").toInt() : 0);
    return ((turned % 360) + 360) % 360;
}

// The pixels the picture covers on screen, zoom included, up to the frame's own.
QSize SoftwarePicture::targetSize() const
{
    const QRectF shown = m_output->mapRectToScene(contentRect());
    QSizeF size = shown.size() * window()->effectiveDevicePixelRatio();
    if (rotation() % 180 != 0)
        size.transpose();
    return QSize(qBound(1, qRound(size.width()), m_frame.width()),
                 qBound(1, qRound(size.height()), m_frame.height()));
}

void SoftwarePicture::frameArrived()
{
    m_frame = m_sink ? m_sink->videoFrame() : QVideoFrame();
    if (!m_frame.isValid()) {
        m_done = {};
        m_image = {};
        m_imageChanged = true;
        update();
        return;
    }
    convert();
}

void SoftwarePicture::convert()
{
    if (!m_output || !window() || !isVisible() || m_job.isRunning() || !m_frame.isValid()
        || contentRect().isEmpty())
        return;
    const QSize size = targetSize();
    const int degrees = rotation();
    if (m_frame == m_done && size == m_doneSize && degrees == m_doneRotation)
        return;
    m_done = m_frame;
    m_doneSize = size;
    m_doneRotation = degrees;
    m_job.setFuture(QtConcurrent::run(pool(), [scaler = m_scaler, frame = m_frame, size, degrees] {
        return scaler->run(frame, size, degrees);
    }));
}

void SoftwarePicture::converted()
{
    if (m_frame.isValid()) { // not cleared meanwhile
        m_image = m_job.result();
        m_imageChanged = true;
        update();
    }
    convert(); // a newer frame may be waiting; the ones between are dropped
}

QSGNode *SoftwarePicture::updatePaintNode(QSGNode *old, UpdatePaintNodeData *)
{
    auto *node = static_cast<QSGImageNode *>(old);
    const QRectF rect = contentRect();
    if (m_image.isNull() || rect.isEmpty()) {
        delete node;
        m_imageChanged = true; // a new node needs the picture again
        return nullptr;
    }
    if (!node) {
        node = window()->createImageNode();
        node->setOwnsTexture(true);
        node->setFiltering(QSGTexture::Linear);
        m_imageChanged = true;
    }
    if (m_imageChanged) {
        node->setTexture(window()->createTextureFromImage(m_image));
        node->setSourceRect(QRectF(QPointF(), m_image.size()));
        m_imageChanged = false;
    }
    node->setRect(rect);
    return node;
}

} // namespace rl
