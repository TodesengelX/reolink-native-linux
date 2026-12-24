// Sped-up playback: a device sends little but keyframes, a second or more
// apart. Each must be shown when it comes, not held back until the decoder's
// threads are all busy (the first picture took over 10 s), and a stream that
// does carry the frames between must lose none of them.
#include "media/StreamPlayer.h"

#include <QtTest>
#include <atomic>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/opt.h>
}

using namespace rl;

namespace {

// `count` H.264 pictures, each ended by an access unit delimiter, as
// BaichuanClient hands them over. Empty without an encoder.
QList<QByteArray> pictures(int count, int gop)
{
    QList<QByteArray> out;
    const AVCodec *codec = avcodec_find_encoder_by_name("libx264");
    if (!codec)
        return out;
    AVCodecContext *c = avcodec_alloc_context3(codec);
    c->width = 640;
    c->height = 360;
    c->pix_fmt = AV_PIX_FMT_YUV420P;
    c->time_base = {1, 25};
    c->gop_size = gop;
    c->max_b_frames = 0;
    c->thread_count = 1;
    av_opt_set(c->priv_data, "preset", "ultrafast", 0);
    av_opt_set(c->priv_data, "tune", "zerolatency", 0);
    AVFrame *f = av_frame_alloc();
    f->width = c->width;
    f->height = c->height;
    f->format = c->pix_fmt;
    AVPacket *p = av_packet_alloc();
    if (avcodec_open2(c, codec, nullptr) >= 0 && av_frame_get_buffer(f, 0) >= 0) {
        for (int i = 0; i < count; ++i) {
            if (av_frame_make_writable(f) < 0)
                break;
            for (int pl = 0; pl < 3; ++pl)
                memset(f->data[pl], 40 + i * 3, size_t(f->linesize[pl]) * (pl ? c->height / 2 : c->height));
            f->pts = i;
            if (avcodec_send_frame(c, f) < 0)
                break;
            while (avcodec_receive_packet(c, p) >= 0) {
                out.append(QByteArray(reinterpret_cast<const char *>(p->data), p->size)
                           + QByteArray::fromHex("0000000109f0"));
                av_packet_unref(p);
            }
        }
    }
    av_packet_free(&p);
    av_frame_free(&f);
    avcodec_free_context(&c);
    return out;
}

// Hands the pictures over one at a time, `gapMs` apart; then waits.
class Feed
{
public:
    Feed(QList<QByteArray> pics, int gapMs) : m_pics(std::move(pics)), m_gapMs(gapMs) {}
    int read(unsigned char *buf, int size)
    {
        if (m_pos >= m_cur.size()) {
            for (int waited = 0; !m_stop && (waited < m_gapMs || given.load() >= m_pics.size()); waited += 5)
                QThread::msleep(5);
            if (m_stop)
                return 0;
            m_cur = m_pics.at(given++);
            m_pos = 0;
        }
        const int n = qMin(size, int(m_cur.size()) - m_pos);
        memcpy(buf, m_cur.constData() + m_pos, size_t(n));
        m_pos += n;
        return n;
    }
    void stop() { m_stop = true; }
    std::atomic<int> given{0};

private:
    QList<QByteArray> m_pics;
    QByteArray m_cur;
    int m_pos = 0;
    int m_gapMs;
    std::atomic<bool> m_stop{false};
};

} // namespace

class TestFastPlayback : public QObject
{
    Q_OBJECT

private:
    static void play(StreamPlayer &player, const std::shared_ptr<Feed> &feed, double speed)
    {
        player.setSpeed(speed);
        player.setPacketSource([feed](unsigned char *b, int n) { return feed->read(b, n); },
                               QStringLiteral("h264"), [feed] { feed->stop(); });
        player.start();
    }

private slots:
    void initTestCase()
    {
        // The held-back pictures are the software decoder's.
        qputenv("RL_HWDECODE", "0");
    }

    void keyframesShowAsTheyCome()
    {
        const auto pics = pictures(40, 1);
        if (pics.isEmpty())
            QSKIP("no H.264 encoder");
        auto feed = std::make_shared<Feed>(pics, 60);
        StreamPlayer player;
        play(player, feed, 2.0);
        QTRY_VERIFY_WITH_TIMEOUT(player.framesDecoded() > 0, 5000);
        const int needed = feed->given.load();
        QVERIFY2(needed <= 5, qPrintable(QStringLiteral("%1 pictures before the first showed").arg(needed)));
        // And no later one is held back either: all are out once all are in.
        QTRY_VERIFY_WITH_TIMEOUT(player.framesDecoded() >= pics.size(), 6000);
        player.stop();
        QVERIFY(StreamPlayer::waitForWorkers(5000));
    }

    void framesBetweenAreKept()
    {
        const auto pics = pictures(80, 1000); // one keyframe, then only frames that build on it
        if (pics.isEmpty())
            QSKIP("no H.264 encoder");
        auto feed = std::make_shared<Feed>(pics, 10);
        StreamPlayer player;
        play(player, feed, 2.0);
        // All but what the decoder's threads (up to 16) still hold.
        QTRY_VERIFY_WITH_TIMEOUT(player.framesDecoded() >= 60, 6000);
        player.stop();
        QVERIFY(StreamPlayer::waitForWorkers(5000));
    }
};

QTEST_MAIN(TestFastPlayback)
#include "test_fast_playback.moc"
