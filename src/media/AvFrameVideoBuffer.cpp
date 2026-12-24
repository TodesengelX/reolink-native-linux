#include "AvFrameVideoBuffer.h"

#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
#include <QAbstractVideoBuffer>
#endif

#include <memory>

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/pixdesc.h>
}

namespace rl {

#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
namespace {

// Owns one AVFrame reference for the life of the QVideoFrame. Read-only:
// the pixels may still be shared with the decoder's buffer pool.
class AvFrameVideoBuffer final : public QAbstractVideoBuffer
{
public:
    AvFrameVideoBuffer(AVFrame *frame, const QVideoFrameFormat &format)
        : m_frame(frame), m_format(format) {}
    ~AvFrameVideoBuffer() override { av_frame_free(&m_frame); }

    MapData map(QVideoFrame::MapMode mode) override
    {
        MapData d;
        if (mode != QVideoFrame::ReadOnly)
            return d;
        const AVPixFmtDescriptor *desc =
            av_pix_fmt_desc_get(static_cast<AVPixelFormat>(m_frame->format));
        if (!desc)
            return d;
        const int planes = av_pix_fmt_count_planes(static_cast<AVPixelFormat>(m_frame->format));
        for (int p = 0; p < planes && p < 4; ++p) {
            const int h = p == 0 ? m_frame->height
                                 : -((-m_frame->height) >> desc->log2_chroma_h); // round up
            d.data[p] = m_frame->data[p];
            d.bytesPerLine[p] = m_frame->linesize[p];
            d.dataSize[p] = m_frame->linesize[p] * h;
        }
        d.planeCount = planes;
        return d;
    }

    QVideoFrameFormat format() const override { return m_format; }

private:
    AVFrame *m_frame;
    QVideoFrameFormat m_format;
};

} // namespace
#endif

QVideoFrame wrapAvFrame(AVFrame *frame, const QVideoFrameFormat &format)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    if (!frame || !frame->buf[0] || frame->width <= 0 || frame->height <= 0)
        return {};
    const auto fmt = static_cast<AVPixelFormat>(frame->format);
    const bool known = (fmt == AV_PIX_FMT_YUV420P || fmt == AV_PIX_FMT_YUVJ420P)
                           ? format.pixelFormat() == QVideoFrameFormat::Format_YUV420P
                       : fmt == AV_PIX_FMT_NV12 ? format.pixelFormat() == QVideoFrameFormat::Format_NV12
                                                : false;
    if (!known)
        return {};
    const int planes = av_pix_fmt_count_planes(fmt);
    for (int p = 0; p < planes; ++p)
        if (frame->linesize[p] <= 0 || !frame->data[p])
            return {}; // bottom-up or odd layout: the caller copies
    AVFrame *own = av_frame_alloc();
    if (!own)
        return {};
    av_frame_move_ref(own, frame);
    return QVideoFrame(std::make_unique<AvFrameVideoBuffer>(own, format));
#else
    Q_UNUSED(frame);
    Q_UNUSED(format);
    return {};
#endif
}

} // namespace rl
