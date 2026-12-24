#pragma once

#include <QVideoFrame>
#include <QVideoFrameFormat>
#include <QtVersionChecks>

struct AVFrame;

namespace rl {

// Wrap a decoded system-memory AVFrame (YUV420P / NV12) as a QVideoFrame
// without copying its pixels: the QVideoFrame holds a reference to the
// AVFrame's buffers and drops it when Qt is done with the frame.
//
// `frame` is moved from (left blank, like av_frame_move_ref). Returns an
// invalid QVideoFrame when the frame can't be wrapped: a negative linesize
// (bottom-up picture), a pixel format the sink doesn't take, or a Qt older
// than 6.8 (no public buffer API) - the caller then copies instead.
QVideoFrame wrapAvFrame(AVFrame *frame, const QVideoFrameFormat &format);

// True when this build can wrap frames (Qt >= 6.8).
constexpr bool canWrapAvFrames()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    return true;
#else
    return false;
#endif
}

} // namespace rl
