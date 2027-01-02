#include "media/AvFrameVideoBuffer.h"
#include "media/LatestFrameSlot.h"
#include "media/LivePreview.h"
#include "media/StreamPlayer.h"

#include <QImage>
#include <QTest>
#include <QThread>
#include <QVideoFrame>
#include <QVideoSink>

#include <atomic>
#include <cstring>
#include <memory>

extern "C" {
#include <libavutil/frame.h>
}

using namespace rl;

class TestFrameSlot : public QObject
{
    Q_OBJECT

private slots:
    // A preview shows the picture of a player that is already running for its
    // camera, switches with the camera, and lets go when the player ends.
    void previewSharesARunningPicture()
    {
        const auto frame = [](int width) {
            return QVideoFrame(QVideoFrameFormat(QSize(width, 48), QVideoFrameFormat::Format_NV12));
        };
        QVideoSink big1, big2, small;
        auto first = std::make_unique<StreamPlayer>();
        StreamPlayer second;
        first->setVideoSink(&big1);
        second.setVideoSink(&big2);
        first->setPreviewKey(QStringLiteral("1:0"));
        second.setPreviewKey(QStringLiteral("1:1"));
        big1.setVideoFrame(frame(64));
        big2.setVideoFrame(frame(96));

        LivePreview preview;
        preview.setVideoSink(&small);
        preview.setCamera(QStringLiteral("1:0"));
        QVERIFY(!preview.playing()); // not streaming yet
        first->applyStateFromWorker(StreamPlayer::State::Streaming, {});
        second.applyStateFromWorker(StreamPlayer::State::Streaming, {});
        QVERIFY(preview.playing());
        QCOMPARE(small.videoFrame().width(), 64); // at once, no wait for a new one

        big1.setVideoFrame(frame(128));
        big1.setVideoFrame(frame(160)); // held back, but the newest one does arrive
        QCOMPARE(small.videoFrame().width(), 64);
        QTRY_COMPARE_WITH_TIMEOUT(small.videoFrame().width(), 160, 2000);

        preview.setCamera(QStringLiteral("1:1"));
        QCOMPARE(small.videoFrame().width(), 96);
        preview.setCamera(QStringLiteral("1:0"));
        QVERIFY(preview.playing());
        first.reset();
        QVERIFY(!preview.playing());
    }

    // While the GUI thread is busy, N frames put leave one waiting (the
    // newest), N-1 counted as dropped, and only the first put asks for a
    // delivery call.
    void stalledGuiKeepsNewestOnly()
    {
        LatestFrameSlot<int> slot;
        int posts = 0;
        for (int i = 1; i <= 10; ++i)
            posts += slot.put(i) ? 1 : 0;
        QCOMPARE(posts, 1);
        QCOMPARE(slot.dropped(), quint64(9));
        const std::optional<int> got = slot.take();
        QVERIFY(got.has_value());
        QCOMPARE(*got, 10);
        QVERIFY(!slot.take().has_value());
    }

    // Once the queued call has taken the frame, the next put posts again;
    // frames taken as fast as they come are never dropped.
    void eachTakeReArms()
    {
        LatestFrameSlot<int> slot;
        for (int i = 0; i < 5; ++i) {
            QVERIFY(slot.put(i));
            QCOMPARE(*slot.take(), i);
        }
        QCOMPARE(slot.dropped(), quint64(0));
        // A take that finds nothing (its frame already shown) still re-arms.
        QVERIFY(slot.put(7));
        QCOMPARE(*slot.take(), 7);
        QVERIFY(!slot.take().has_value());
        QVERIFY(slot.put(8));
    }

    // A real producer thread against a slow consumer: every frame is either
    // delivered or counted as dropped, the last one is always delivered, and
    // no more than one delivery call is ever outstanding.
    void threadedProducer()
    {
        LatestFrameSlot<int> slot;
        std::atomic<int> outstanding{0};
        std::atomic<int> maxOutstanding{0};
        constexpr int kFrames = 2000;
        QThread *producer = QThread::create([&] {
            for (int i = 1; i <= kFrames; ++i) {
                if (slot.put(i)) {
                    const int now = ++outstanding;
                    int seen = maxOutstanding.load();
                    while (now > seen && !maxOutstanding.compare_exchange_weak(seen, now)) {}
                }
            }
        });
        producer->start();
        int delivered = 0;
        int last = 0;
        while (!producer->isFinished() || outstanding.load() > 0) {
            if (outstanding.load() == 0) {
                QThread::usleep(50);
                continue;
            }
            QThread::usleep(200); // the GUI thread is busy drawing
            --outstanding;
            if (const std::optional<int> f = slot.take()) {
                QVERIFY(*f > last);
                last = *f;
                ++delivered;
            }
        }
        producer->wait();
        delete producer;
        QCOMPARE(last, kFrames);
        QCOMPARE(quint64(delivered) + slot.dropped(), quint64(kFrames));
        QCOMPARE(maxOutstanding.load(), 1);
    }

    // A wrapped frame maps to the AVFrame's own planes and strides.
    void wrapYuv420p() { checkWrap(AV_PIX_FMT_YUV420P, QVideoFrameFormat::Format_YUV420P, 3); }
    void wrapNv12() { checkWrap(AV_PIX_FMT_NV12, QVideoFrameFormat::Format_NV12, 2); }

    // A wrapped frame converts to the same picture as a copied one (the
    // path a snapshot and the CPU fallback take).
    void wrappedMatchesCopy()
    {
        if (!canWrapAvFrames())
            QSKIP("Qt older than 6.8: frames are always copied");
        constexpr int w = 64, h = 36;
        AVFrame *f = makeFrame(AV_PIX_FMT_NV12, w, h);
        QVERIFY(f);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                f->data[0][y * f->linesize[0] + x] = uint8_t(16 + (x * 3 + y * 2) % 200);
        for (int y = 0; y < h / 2; ++y)
            for (int x = 0; x < w; ++x)
                f->data[1][y * f->linesize[1] + x] = uint8_t(x % 2 ? 90 + y : 160 - y);
        const QVideoFrameFormat fmt(QSize(w, h), QVideoFrameFormat::Format_NV12);
        QVideoFrame copied(fmt);
        QVERIFY(copied.map(QVideoFrame::WriteOnly));
        for (int p = 0; p < 2; ++p)
            for (int y = 0; y < (p ? h / 2 : h); ++y)
                memcpy(copied.bits(p) + y * copied.bytesPerLine(p),
                       f->data[p] + y * f->linesize[p], w);
        copied.unmap();
        QVideoFrame wrapped = wrapAvFrame(f, fmt);
        av_frame_free(&f);
        QVERIFY(wrapped.isValid());
        const QImage a = copied.toImage(), b = wrapped.toImage();
        QVERIFY(!a.isNull());
        QCOMPARE(b.size(), a.size());
        QCOMPARE(b.convertToFormat(QImage::Format_RGB32), a.convertToFormat(QImage::Format_RGB32));
    }

    // The wrapper refuses what it can't show as-is; the caller copies.
    void wrapRefusals()
    {
        if (!canWrapAvFrames())
            QSKIP("Qt older than 6.8: frames are always copied");
        AVFrame *f = makeFrame(AV_PIX_FMT_NV12, 64, 36);
        // Format mismatch between the AVFrame and the requested Qt format.
        QVERIFY(!wrapAvFrame(f, QVideoFrameFormat(QSize(64, 36), QVideoFrameFormat::Format_YUV420P))
                     .isValid());
        QVERIFY(f->buf[0]); // left untouched
        // A bottom-up picture (negative linesize).
        f->data[0] += f->linesize[0] * 35;
        f->linesize[0] = -f->linesize[0];
        QVERIFY(!wrapAvFrame(f, QVideoFrameFormat(QSize(64, 36), QVideoFrameFormat::Format_NV12))
                     .isValid());
        QVERIFY(f->buf[0]);
        av_frame_free(&f);
    }

private:
    static AVFrame *makeFrame(AVPixelFormat fmt, int w, int h)
    {
        AVFrame *f = av_frame_alloc();
        f->format = fmt;
        f->width = w;
        f->height = h;
        if (av_frame_get_buffer(f, 0) < 0)
            av_frame_free(&f);
        return f;
    }

    void checkWrap(AVPixelFormat fmt, QVideoFrameFormat::PixelFormat qfmt, int planes)
    {
        if (!canWrapAvFrames())
            QSKIP("Qt older than 6.8: frames are always copied");
        constexpr int w = 64, h = 35; // odd height: chroma rounds up
        AVFrame *f = makeFrame(fmt, w, h);
        QVERIFY(f);
        uint8_t *data[4] = {};
        int lines[4] = {};
        for (int p = 0; p < planes; ++p) {
            data[p] = f->data[p];
            lines[p] = f->linesize[p];
            data[p][0] = uint8_t(0x10 + p);
        }
        QVideoFrame vf = wrapAvFrame(f, QVideoFrameFormat(QSize(w, h), qfmt));
        QVERIFY(vf.isValid());
        QVERIFY(!f->buf[0]); // ownership moved into the QVideoFrame
        av_frame_free(&f);
        QCOMPARE(vf.size(), QSize(w, h));
        QCOMPARE(vf.pixelFormat(), qfmt);
        QVERIFY(!vf.map(QVideoFrame::WriteOnly)); // shared with the decoder: read only
        QVERIFY(vf.map(QVideoFrame::ReadOnly));
        QCOMPARE(vf.planeCount(), planes);
        for (int p = 0; p < planes; ++p) {
            QCOMPARE(vf.bits(p), static_cast<const uchar *>(data[p])); // no copy
            QCOMPARE(vf.bytesPerLine(p), lines[p]);
            QCOMPARE(vf.bits(p)[0], uchar(0x10 + p));
            const int rows = p == 0 ? h : (h + 1) / 2;
            QCOMPARE(vf.mappedBytes(p), lines[p] * rows);
        }
        vf.unmap();
        // A copy of the QVideoFrame shares the buffer; the last one frees it.
        QVideoFrame copy = vf;
        vf = QVideoFrame();
        QVERIFY(copy.map(QVideoFrame::ReadOnly));
        QCOMPARE(copy.bits(0)[0], uchar(0x10));
        copy.unmap();
    }
};

QTEST_MAIN(TestFrameSlot) // QVideoFrame::toImage wants a QGuiApplication
#include "test_frame_slot.moc"
