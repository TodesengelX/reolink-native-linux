#include "MotionTrack.h"

#include "core/Log.h"
#include "media/StreamPlayer.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QFontMetrics>
#include <QHash>
#include <QPainter>
#include <QThread>
#include <QTransform>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
}

namespace rl {

namespace {

constexpr int kMaxTargets = 256;
constexpr qint64 kIdleTimeoutMs = 30000;     // no frame for this long: the device is done
constexpr qint64 kMaxFrameGapUs = 5000000;   // a larger jump is a gap, not frame time

// Frame size * box / the list's size, integer division, 0 when the list has
// no size.
MotionTrackComposer::Target scaled(const AiTlvParser::Box &b, const AiTlvParser::List &l, int W, int H)
{
    MotionTrackComposer::Target t;
    t.x = l.width ? quint16(uint(W) * b.x / l.width) : 0;
    t.y = l.height ? quint16(uint(H) * b.y / l.height) : 0;
    t.w = l.width ? quint16(uint(W) * b.w / l.width) : 0;
    t.h = l.height ? quint16(uint(H) * b.h / l.height) : 0;
    return t;
}

bool overlaps(const MotionTrackComposer::Target &a, const MotionTrackComposer::Target &b)
{
    return a.x + a.w > b.x && b.x + b.w > a.x && a.y + a.h > b.y && b.y + b.h > a.y;
}

} // namespace

void MotionTrackComposer::feed(const QImage &frame, const AiTlvParser::Frame &ai, qint64 ms)
{
    if (frame.isNull() || !ai.any())
        return;
    const int W = frame.width();
    const int H = frame.height();
    if (!m_bg.isNull() && m_bg.size() == frame.size()) {
        QPainter p(&m_bg);
        for (const AiTlvParser::List &l : ai.lists) {
            for (const AiTlvParser::Box &b : l.boxes) {
                Target t = scaled(b, l, W, H);
                bool clash = false;
                for (const Target &k : std::as_const(m_targets)) {
                    if (overlaps(k, t)) {
                        clash = true;
                        break;
                    }
                }
                if (clash || m_targets.size() >= kMaxTargets)
                    continue;
                t.ms = ms;
                m_targets.append(t);
                const QRect r = QRect(t.x, t.y, t.w, t.h).intersected(m_bg.rect());
                if (!r.isEmpty())
                    p.drawImage(r.topLeft(), frame, r);
            }
        }
        return;
    }
    // First frame with targets (or the picture size changed): it is the
    // background, and all its boxes are kept without the overlap test.
    m_bg = frame.convertToFormat(QImage::Format_RGB32);
    m_rotated = ai.rotated;
    m_targets.clear();
    for (const AiTlvParser::List &l : ai.lists) {
        for (const AiTlvParser::Box &b : l.boxes) {
            if (m_targets.size() >= kMaxTargets)
                break;
            Target t = scaled(b, l, W, H);
            t.ms = ms;
            m_targets.append(t);
        }
    }
}

QImage MotionTrackComposer::picture(bool timestamps, qint64 clipStartMs) const
{
    if (m_bg.isNull())
        return {};
    QImage img = m_rotated ? m_bg.transformed(QTransform().rotate(-90)) : m_bg;
    if (!timestamps)
        return img;
    // 60 px, anti-aliased, centred; black one pixel lower, then white.
    // Unrotated: (x + w/2, y). Rotated: (y + h/2, width - x - w).
    QPainter p(&img);
    p.setRenderHint(QPainter::TextAntialiasing);
    QFont f = p.font();
    f.setPixelSize(60);
    p.setFont(f);
    const QFontMetrics fm(f);
    const int W = m_bg.width();
    for (const Target &t : m_targets) {
        if (t.ms == 0) // Only targets with a time (utc != 0) get a label
            continue;
        const QString s = QDateTime::fromMSecsSinceEpoch(clipStartMs + t.ms)
                              .toString(QStringLiteral("HH:mm:ss"));
        float x, y;
        if (m_rotated) {
            x = t.y + t.h / 2;
            y = W - t.x - t.w;
        } else {
            x = t.x + t.w / 2;
            y = t.y;
        }
        const float left = x - fm.horizontalAdvance(s) / 2.0f;
        p.setPen(Qt::black);
        p.drawText(QPointF(left, y + 1), s);
        p.setPen(Qt::white);
        p.drawText(QPointF(left, y), s);
    }
    return img;
}

namespace {

// Decodes the pulled frames in order and hands each picture that carries AI
// boxes to the composer with its time. The AI data is matched to the decoded
// picture through the packet's pts (its index).
struct TrackState {
    const MotionTrack::Request *req = nullptr;
    const std::function<void(double)> *progress = nullptr;
    QElapsedTimer *clock = nullptr;

    AiTlvParser parser;
    MotionTrackComposer composer;
    AVCodecContext *dec = nullptr;
    AVFrame *fr = nullptr;
    SwsContext *sws = nullptr;
    qint64 index = 0;
    QHash<qint64, QPair<AiTlvParser::Frame, qint64>> pending; // pts -> (ai, ms)

    bool haveMicros = false;
    quint32 lastMicros = 0;
    qint64 streamUs = 0;
    std::atomic<bool> done{false};
    std::atomic<bool> failed{false};
    std::atomic<qint64> lastFrameMs{0};
    std::atomic<qint64> frames{0};
    qint64 lastProgressMs = 0;
    QString error;

    ~TrackState()
    {
        if (sws)
            sws_freeContext(sws);
        av_frame_free(&fr);
        avcodec_free_context(&dec);
    }

    bool openDecoder(BcMediaParser::Codec codec)
    {
        const AVCodec *c = avcodec_find_decoder(codec == BcMediaParser::Codec::H265 ? AV_CODEC_ID_HEVC
                                                                                     : AV_CODEC_ID_H264);
        dec = c ? avcodec_alloc_context3(c) : nullptr;
        fr = av_frame_alloc();
        if (!dec || !fr || avcodec_open2(dec, c, nullptr) < 0) {
            error = QStringLiteral("no decoder");
            failed.store(true);
            return false;
        }
        return true;
    }

    QImage toImage(const AVFrame *f)
    {
        sws = sws_getCachedContext(sws, f->width, f->height, AVPixelFormat(f->format), f->width,
                                   f->height, AV_PIX_FMT_RGB32, SWS_BILINEAR, nullptr, nullptr, nullptr);
        if (!sws)
            return {};
        QImage img(f->width, f->height, QImage::Format_RGB32);
        uint8_t *dst[4] = {img.bits(), nullptr, nullptr, nullptr};
        int stride[4] = {int(img.bytesPerLine()), 0, 0, 0};
        sws_scale(sws, f->data, f->linesize, 0, f->height, dst, stride);
        return img;
    }

    void drain()
    {
        while (avcodec_receive_frame(dec, fr) >= 0) {
            const qint64 pts = fr->best_effort_timestamp != AV_NOPTS_VALUE ? fr->best_effort_timestamp
                                                                            : fr->pts;
            const auto it = pending.constFind(pts);
            if (it != pending.constEnd()) {
                if (it->first.any())
                    composer.feed(toImage(fr), it->first, it->second);
                pending.erase(it);
            }
            av_frame_unref(fr);
        }
        // Entries the decoder dropped (broken references) must not pile up.
        if (pending.size() > 64) {
            const qint64 floor = index - 64;
            pending.removeIf([floor](const auto &it) { return it.key() < floor; });
        }
    }

    qint64 nextUs(const BcMediaParser::VideoFrame &f)
    {
        if (!haveMicros || f.microseconds == 0) {
            haveMicros = f.microseconds != 0;
            lastMicros = f.microseconds;
            return streamUs;
        }
        qint64 d = qint64(f.microseconds) - qint64(lastMicros);
        if (d < -(qint64(1) << 31))
            d += qint64(1) << 32;
        lastMicros = f.microseconds;
        if (d <= 0 || d > kMaxFrameGapUs)
            d = 0;
        return streamUs + d;
    }

    void onFrame(const BcMediaParser::VideoFrame &f)
    {
        if (done.load() || failed.load())
            return;
        lastFrameMs.store(clock->elapsed());
        if (!dec) {
            if (!f.keyFrame || !openDecoder(f.codec))
                return;
        }
        streamUs = nextUs(f);
        const double span = double(req->endEpoch - req->startEpoch);
        if (streamUs / 1e6 >= span) {
            done.store(true);
            return;
        }
        // Every frame's TLV data is parsed; one without any has no boxes.
        const AiTlvParser::Frame ai = f.tlv.isEmpty() ? AiTlvParser::Frame() : parser.parse(f.tlv);

        AVPacket *pkt = av_packet_alloc();
        if (!pkt || av_new_packet(pkt, f.annexB.size()) < 0) {
            av_packet_free(&pkt);
            return;
        }
        memcpy(pkt->data, f.annexB.constData(), f.annexB.size());
        pkt->pts = pkt->dts = index;
        if (f.keyFrame)
            pkt->flags |= AV_PKT_FLAG_KEY;
        pending.insert(index, qMakePair(ai, streamUs / 1000));
        ++index;
        if (avcodec_send_packet(dec, pkt) >= 0)
            drain();
        av_packet_free(&pkt);
        frames.fetch_add(1);

        const qint64 now = clock->elapsed();
        if (now - lastProgressMs >= 250 && *progress) {
            lastProgressMs = now;
            (*progress)(qBound(0.0, streamUs / 1e6 / span, 1.0));
        }
    }

    void flush()
    {
        if (!dec)
            return;
        avcodec_send_packet(dec, nullptr);
        drain();
    }
};

} // namespace

MotionTrack::Result MotionTrack::run(const Request &req, const std::atomic<bool> &cancel,
                                     const std::function<void(double)> &progress)
{
    Result r;
    if (req.endEpoch <= req.startEpoch || req.params.startEpoch <= 0) {
        r.error = QStringLiteral("empty range");
        return r;
    }
    StreamPlayer::routeFfmpegLogs();
    QElapsedTimer clock;
    clock.start();
    TrackState s;
    s.req = &req;
    s.progress = &progress;
    s.clock = &clock;

    auto client = std::make_shared<BaichuanClient>(req.params);
    client->setSpeed(0); // unpaced: as fast as the device sends
    client->setFrameSink([&s](const BcMediaParser::VideoFrame &f) { s.onFrame(f); });
    client->start();
    bool endedEarly = false;
    while (true) {
        QThread::msleep(100);
        if (cancel.load()) {
            r.cancelled = true;
            break;
        }
        if (s.done.load() || s.failed.load())
            break;
        if (client->finished()) {
            endedEarly = true;
            break;
        }
        if (clock.elapsed() - s.lastFrameMs.load() > kIdleTimeoutMs) {
            endedEarly = true;
            break;
        }
    }
    client->stop();
    const bool encrypted = client->encrypted();
    client.reset(); // joins the worker: the sink is idle from here on

    if (r.cancelled) {
        r.error = QStringLiteral("cancelled");
        return r;
    }
    s.flush();
    if (s.frames.load() == 0) {
        r.error = s.failed.load() ? s.error
                  : encrypted     ? QStringLiteral("The file is encrypted.")
                                  : QStringLiteral("no recording in this range");
        return r;
    }
    if (!s.composer.hasPicture()) {
        r.noTrack = true;
        r.error = QStringLiteral("no motion track in this file");
        qCInfo(lcMedia) << "motion track: no AI boxes in" << s.frames.load() << "frames";
        return r;
    }
    const QImage img = s.composer.picture(req.timestamps, req.startEpoch * 1000);
    if (!img.save(req.path, "JPG", 100)) {
        r.error = QStringLiteral("cannot write %1").arg(req.path);
        return r;
    }
    r.ok = true;
    qCInfo(lcMedia) << "motion track:" << s.composer.targets().size() << "targets from"
                    << s.frames.load() << "frames in" << clock.elapsed() / 1000.0 << "s"
                    << (endedEarly ? "(device stopped early)" : "") << "->" << req.path;
    return r;
}

} // namespace rl
