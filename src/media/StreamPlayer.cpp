#include "StreamPlayer.h"

#include "core/Log.h"
#include "core/Paths.h"
#include "media/AvFrameVideoBuffer.h"
#include "media/StreamRetry.h"
#include "protocol/BcLoginGuard.h"

#include <QMutex>
#include <QMutexLocker>
#include <QAudioDevice>
#include <QAudioFormat>
#include <QAudioSink>
#include <QDateTime>
#include <QDeadlineTimer>
#include <QImage>
#include <QRegularExpression>
#include <QElapsedTimer>
#include <QSettings>
#include <QThread>
#include <QUrl>
#include <QMediaDevices>
#include <QUrlQuery>
#include <QVideoFrame>
#include <QVideoFrameFormat>

#include <cmath>
#include <cstring>
#include <optional>
#include <vector>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/display.h>
#include <libavutil/hwcontext.h>
#include <libavutil/imgutils.h>
#include <libavutil/pixdesc.h>
#include <libavutil/time.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

namespace rl {

// Decoded PCM handed from the decode worker to the GUI-thread audio output.
// Capped so a sound card clock running slower than the camera's can't build up
// latency: past the cap the oldest audio is dropped.
class AudioRing
{
public:
    explicit AudioRing(const QAudioFormat &f) : format(f) {}
    const QAudioFormat format;

    void push(const char *data, qsizetype n)
    {
        QMutexLocker lock(&m_mutex);
        m_buf.append(data, n);
        const qsizetype cap = format.bytesForDuration(400000);
        if (m_buf.size() > cap) {
            const qsizetype frame = qMax(1, format.bytesPerFrame());
            m_buf.remove(0, (m_buf.size() - cap) / frame * frame);
        }
    }
    // Always fills `n` bytes: buffered audio first, then silence, so the output
    // never starves into an idle/stopped state between network bursts.
    qint64 pop(char *out, qint64 n)
    {
        QMutexLocker lock(&m_mutex);
        const qint64 take = qMin<qint64>(n, m_buf.size());
        std::memcpy(out, m_buf.constData(), static_cast<size_t>(take));
        m_buf.remove(0, take);
        std::memset(out + take, 0, static_cast<size_t>(n - take));
        return n;
    }
    void clear()
    {
        QMutexLocker lock(&m_mutex);
        m_buf.clear();
    }

private:
    QMutex m_mutex;
    QByteArray m_buf;
};

namespace {

// Pull-mode source for QAudioSink over an AudioRing.
class AudioPullDevice : public QIODevice
{
public:
    AudioPullDevice(std::shared_ptr<AudioRing> ring, QObject *parent)
        : QIODevice(parent), m_ring(std::move(ring)) {}
    bool isSequential() const override { return true; }
    qint64 bytesAvailable() const override
    {
        return m_ring->format.bytesForDuration(100000) + QIODevice::bytesAvailable();
    }

protected:
    qint64 readData(char *data, qint64 maxlen) override { return m_ring->pop(data, maxlen); }
    qint64 writeData(const char *, qint64) override { return -1; }

private:
    std::shared_ptr<AudioRing> m_ring;
};

// 48 kHz stereo 16-bit where the default output takes it (PulseAudio/PipeWire
// do), else the device's own preferred format.
QAudioFormat chooseAudioFormat()
{
    QAudioFormat f;
    f.setSampleRate(48000);
    f.setChannelCount(2);
    f.setSampleFormat(QAudioFormat::Int16);
    const QAudioDevice dev = QMediaDevices::defaultAudioOutput();
    if (!dev.isNull() && !dev.isFormatSupported(f)) {
        f = dev.preferredFormat();
        if (f.sampleFormat() != QAudioFormat::Float)
            f.setSampleFormat(QAudioFormat::Int16);
    }
    return f;
}

constexpr int kOpenTimeoutMs = 10000;
constexpr int kReadStallTimeoutMs = 10000; // §5.8 watchdog: no packet in 10s → reconnect
constexpr qint64 kDecodedFrameStallTimeoutUs = 15000000; // packets but no usable frames → reconnect
constexpr int kBackoffStartMs = 1000;
constexpr int kBackoffCapMs = 30000;
// A GPU-decoded stream hidden this long drops to keyframes too: a short hide
// (a glance at another desktop) comes back on the very next frame, a long one
// (minimized for the night) stops paying for full decoding.
constexpr qint64 kLongHiddenUs = 20000000;
// Time a stopping session gets to close politely (RTSP TEARDOWN).
constexpr int kCloseTimeoutMs = 1000;

// Workers still running (they are detached); see StreamPlayer::waitForWorkers.
std::atomic<int> g_liveWorkers{0};

using Session = StreamPlayer::Session;
using State = StreamPlayer::State;

// The abort flag of the session this worker thread is running, if any. FFmpeg
// logs on the thread that called it, so ffmpegLog can tell what it says while
// a stream is being stopped (a packet cut short, "missing picture in access
// unit") from a real problem.
thread_local const std::atomic<bool> *t_sessionAbort = nullptr;

bool isLiveUrl(const QString &source)
{
    return source.startsWith(QLatin1String("rtsp://")) ||
           source.startsWith(QLatin1String("rtmp://")) ||
           source.startsWith(QLatin1String("tcp://")) ||
           source.startsWith(QLatin1String("udp://"));
}

// Never log credentials — they appear both as userinfo (rtsp://user:pass@host)
// and as query params (the http-flv playback URL: ...&user=X&password=Y).
QString redacted(const QString &source)
{
    QUrl u(source);
    if (!u.isValid())
        return source;
    bool changed = !u.userInfo().isEmpty();
    QUrlQuery q(u);
    for (const QString &key : {QStringLiteral("user"), QStringLiteral("password"),
                               QStringLiteral("token")}) {
        if (q.hasQueryItem(key)) {
            q.removeAllQueryItems(key);
            changed = true;
        }
    }
    if (!changed)
        return source;
    u.setQuery(q);
    return u.toDisplayString(QUrl::RemoveUserInfo);
}

// Determine how the sink should rotate a stream's frames for upright display.
//
// Priority order:
//  1. A display-matrix in the stream side-data (standard rotation signalling;
//     Reolink sends none, but other sources may).
//  2. Declared-vs-decoded swap test [primary]. Some Reolink cameras (Duo 3-class)
//     transmit the main stream transposed — the true image is landscape (GetEnc
//     declares e.g. 7680x2160) but it decodes as 2160x7680 portrait, so the coded
//     width stays within the HEVC level cap. No orientation metadata rides along
//     on RTSP/FLV, so we reconcile the two: if the decoded frame is exactly the
//     declared size transposed, the stream is rotated and we correct it. This is
//     self-calibrating — it leaves already-landscape sub streams and genuine
//     corridor-mode portrait feeds (declared == decoded) untouched, unlike a
//     resolution threshold. `expected` is the GetEnc size for THIS stream.
//  3. Extreme-portrait heuristic [fallback], for raw-URL playback with no NVR
//     session to supply a declared size.
//
// Direction is Clockwise270 (verified on an RLN8-410). Nothing on the wire
// encodes winding direction, so this is a per-model constant, not inferred.
QtVideo::Rotation streamRotation(const AVStream *stream, QSize expected)
{
    // The DISPLAYMATRIX side data moved to codecpar->coded_side_data in FFmpeg 6.1
    // (libavcodec 60.15); older builds (e.g. the Flatpak runtime's FFmpeg) expose
    // it via the now-deprecated av_stream_get_side_data. Support both.
    const int32_t *dm = nullptr;
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(60, 15, 100)
    const AVPacketSideData *sd =
        stream->codecpar->coded_side_data
            ? av_packet_side_data_get(stream->codecpar->coded_side_data,
                                      stream->codecpar->nb_coded_side_data,
                                      AV_PKT_DATA_DISPLAYMATRIX)
            : nullptr;
    if (sd && sd->size >= 9 * static_cast<int>(sizeof(int32_t)))
        dm = reinterpret_cast<const int32_t *>(sd->data);
#else
    size_t dmSize = 0;
    const uint8_t *raw = av_stream_get_side_data(stream, AV_PKT_DATA_DISPLAYMATRIX, &dmSize);
    if (raw && dmSize >= 9 * sizeof(int32_t))
        dm = reinterpret_cast<const int32_t *>(raw);
#endif
    if (dm) {
        // av_display_rotation_get returns the CCW angle; the clockwise display
        // rotation is its negation, normalized to [0,360).
        int cw = static_cast<int>(std::llround(-av_display_rotation_get(dm)));
        cw = ((cw % 360) + 360) % 360;
        switch (cw) {
        case 90:
            return QtVideo::Rotation::Clockwise90;
        case 180:
            return QtVideo::Rotation::Clockwise180;
        case 270:
            return QtVideo::Rotation::Clockwise270;
        default:
            return QtVideo::Rotation::None;
        }
    }

    const int w = stream->codecpar->width;
    const int h = stream->codecpar->height;

    // When the NVR told us the declared size, rotate iff the decoded frame is
    // its exact transpose AND the decoded frame is portrait. Cameras transmit
    // transposed as portrait (a landscape sensor turned sideways — Duo 3), so
    // an upright LANDSCAPE stream whose declared size merely looks transposed
    // is metadata being wrong, not a rotated picture: hub-attached doorbells
    // report exactly that, and rotating them broke their view (issue #3).
    if (expected.isValid()) {
        if (w > 0 && h > w && expected.width() == h && expected.height() == w)
            return QtVideo::Rotation::Clockwise270;
        // A declared size that matches neither orientation tells us nothing
        // (a native-only Duo 3 declared a second HD profile, issue #57): fall
        // through to the extreme-portrait check instead of trusting it.
        if (w == expected.width() && h == expected.height())
            return QtVideo::Rotation::None;
    }

    // No declared size: fall back to the extreme-portrait signature. The 2x
    // threshold sits above a deliberate 9:16 portrait mount (1.78x).
    if (w > 0 && h > w * 2)
        return QtVideo::Rotation::Clockwise270;
    return QtVideo::Rotation::None;
}

QVideoFrameFormat::PixelFormat mapPixelFormat(int avFormat)
{
    switch (avFormat) {
    case AV_PIX_FMT_YUV420P:
    case AV_PIX_FMT_YUVJ420P:
        return QVideoFrameFormat::Format_YUV420P;
    case AV_PIX_FMT_NV12:
        return QVideoFrameFormat::Format_NV12;
    default:
        return QVideoFrameFormat::Format_Invalid;
    }
}

// Post a state change to the StreamPlayer on the GUI thread. backMutex guarantees
// the player is alive across the invokeMethod call; invokeMethod(context, fn)
// then cancels itself if the player is destroyed before the event is delivered.
void postState(const std::shared_ptr<Session> &s, State st, const QString &err, bool refused = false)
{
    // A packet source whose native login was refused ends in whatever error
    // the demuxer makes of the cut-off stream; runWorker reports the real
    // reason (reportAuthFailure) instead.
    if (st == State::Error && s->packetAuthError.load() && !s->authRejected.load())
        return;
    QMutexLocker lock(&s->backMutex);
    if (!s->player)
        return;
    StreamPlayer *p = s->player;
    QMetaObject::invokeMethod(
        p, [p, st, err, refused] { p->applyStateFromWorker(st, err, refused); }, Qt::QueuedConnection);
}

void postFramesTick(const std::shared_ptr<Session> &s)
{
    QMutexLocker lock(&s->backMutex);
    if (!s->player)
        return;
    StreamPlayer *p = s->player;
    QMetaObject::invokeMethod(p, [p] { emit p->framesDecodedChanged(); }, Qt::QueuedConnection);
}

// Deliver a decoded frame to the QML-owned sink, on the GUI thread where the sink
// lives and is destroyed (finding: cross-thread sink teardown race). Frames go
// through the session's one-place slot: while the GUI thread is busy, a newer
// frame replaces the waiting one instead of queueing behind it, so a stall
// holds one frame per stream (12 MB at 4K), not one per frame decoded.
void deliverFrame(const std::shared_ptr<Session> &s, QVideoFrame frame)
{
    if (!s->frameSlot.put(std::move(frame)))
        return; // a call is already queued; it will show this frame
    QMutexLocker lock(&s->backMutex);
    if (!s->player)
        return;
    StreamPlayer *p = s->player;
    QMetaObject::invokeMethod(
        p,
        [s, p] {
            std::optional<QVideoFrame> next = s->frameSlot.take();
            if (!next)
                return;
            // A session the player has since stopped (or replaced) must not
            // paint its last frame over the new stream.
            {
                QMutexLocker backLock(&s->backMutex);
                if (s->player != p)
                    return;
            }
            QMutexLocker sinkLock(&s->sinkMutex);
            if (s->sink)
                s->sink->setVideoFrame(*next);
        },
        Qt::QueuedConnection);
}

void postRecording(const std::shared_ptr<Session> &s, bool recording, const QString &path,
                   const QString &error)
{
    QMutexLocker lock(&s->backMutex);
    if (!s->player)
        return;
    StreamPlayer *p = s->player;
    QMetaObject::invokeMethod(
        p, [p, recording, path, error] { p->applyRecordingState(recording, path, error); },
        Qt::QueuedConnection);
}

// The device rejected the login: the player learns that first, then sees the
// Error, so a handler of the Error already knows not to try again.
void reportAuthFailure(const std::shared_ptr<Session> &s, int averror, const QString &err)
{
    const int kind = streamretry::authKind(averror);
    s->authKind.store(kind);
    s->authRejected.store(true);
    {
        QMutexLocker lock(&s->backMutex);
        if (!s->player)
            return;
        StreamPlayer *p = s->player;
        QMetaObject::invokeMethod(
            p, [p, s, kind] { p->applyAuthFromWorker(s.get(), kind); }, Qt::QueuedConnection);
    }
    postState(s, State::Error, err);
}

void postHasAudio(const std::shared_ptr<Session> &s, bool hasAudio)
{
    QMutexLocker lock(&s->backMutex);
    if (!s->player)
        return;
    StreamPlayer *p = s->player;
    QMetaObject::invokeMethod(p, [p, hasAudio] { p->applyHasAudio(hasAudio); },
                              Qt::QueuedConnection);
}

// Decodes the stream's audio track and resamples it to the output format. The
// resampler is set up from the first decoded frame, since RTSP/FLV codec
// parameters can leave the channel layout unspecified until then.
struct AudioDecoder {
    AVCodecContext *dec = nullptr;
    SwrContext *swr = nullptr;
    AVFrame *frame = nullptr;
    int outRate = 0;
    int outChannels = 0;
    AVSampleFormat outFmt = AV_SAMPLE_FMT_S16;
    int bytesPerSample = 2;
    bool swrFailed = false;
    std::vector<uint8_t> out;

    ~AudioDecoder()
    {
        swr_free(&swr);
        av_frame_free(&frame);
        avcodec_free_context(&dec);
    }

    bool open(const AVStream *st, const QAudioFormat &f)
    {
        return open(st->codecpar->codec_id, st->codecpar, st->time_base, f);
    }

    // `par` may be null when the codec configures itself in-band (ADTS AAC).
    bool open(AVCodecID id, const AVCodecParameters *par, AVRational timeBase, const QAudioFormat &f)
    {
        const AVCodec *codec = avcodec_find_decoder(id);
        if (!codec)
            return false;
        dec = avcodec_alloc_context3(codec);
        if (!dec || (par && avcodec_parameters_to_context(dec, par) < 0))
            return false;
        dec->pkt_timebase = timeBase;
        if (avcodec_open2(dec, codec, nullptr) < 0)
            return false;
        frame = av_frame_alloc();
        outRate = f.sampleRate();
        outChannels = f.channelCount();
        outFmt = f.sampleFormat() == QAudioFormat::Float ? AV_SAMPLE_FMT_FLT : AV_SAMPLE_FMT_S16;
        bytesPerSample = av_get_bytes_per_sample(outFmt);
        return frame != nullptr;
    }

    void decode(const AVPacket *pkt, AudioRing &ring)
    {
        if (avcodec_send_packet(dec, pkt) < 0)
            return;
        while (avcodec_receive_frame(dec, frame) == 0) {
            if (!swr && !swrFailed) {
                AVChannelLayout inLayout{}, outLayout{};
                if (frame->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC)
                    av_channel_layout_default(&inLayout, qMax(1, frame->ch_layout.nb_channels));
                else
                    av_channel_layout_copy(&inLayout, &frame->ch_layout);
                av_channel_layout_default(&outLayout, outChannels);
                if (swr_alloc_set_opts2(&swr, &outLayout, outFmt, outRate, &inLayout,
                                        static_cast<AVSampleFormat>(frame->format),
                                        frame->sample_rate, 0, nullptr) < 0
                    || swr_init(swr) < 0) {
                    swr_free(&swr);
                    swrFailed = true; // unconvertible; stay silent rather than retry per frame
                    qCWarning(lcMedia) << "audio: can't resample"
                                       << av_get_sample_fmt_name(static_cast<AVSampleFormat>(frame->format))
                                       << frame->sample_rate << "Hz";
                }
                av_channel_layout_uninit(&inLayout);
                av_channel_layout_uninit(&outLayout);
            }
            if (swr) {
                const int maxOut = swr_get_out_samples(swr, frame->nb_samples);
                out.resize(static_cast<size_t>(qMax(0, maxOut)) * outChannels * bytesPerSample);
                uint8_t *o = out.data();
                const int n = swr_convert(swr, &o, maxOut,
                                          const_cast<const uint8_t **>(frame->extended_data),
                                          frame->nb_samples);
                if (n > 0)
                    ring.push(reinterpret_cast<const char *>(out.data()),
                              static_cast<qsizetype>(n) * outChannels * bytesPerSample);
            }
            av_frame_unref(frame);
        }
    }
};

// Replace a stream's display matrix with a clockwise turn of `cw` degrees (0
// removes it). av_display_rotation_set() takes the clockwise angle here: the
// matrix reads back as -cw, and players (streamRotation below, ffplay, mpv)
// turn the picture by the negation of that. Checked on a Duo 3 recording.
void setDisplayRotation(AVStream *st, int cw)
{
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(60, 15, 100)
    AVCodecParameters *par = st->codecpar;
    av_packet_side_data_remove(par->coded_side_data, &par->nb_coded_side_data,
                               AV_PKT_DATA_DISPLAYMATRIX);
    if (cw == 0)
        return;
    int32_t matrix[9];
    av_display_rotation_set(matrix, cw);
    if (AVPacketSideData *sd = av_packet_side_data_new(&par->coded_side_data,
                                                       &par->nb_coded_side_data,
                                                       AV_PKT_DATA_DISPLAYMATRIX,
                                                       sizeof matrix, 0))
        memcpy(sd->data, matrix, sizeof matrix);
#else
    if (cw == 0)
        return; // older FFmpeg: a fresh stream carries no matrix to remove
    int32_t matrix[9];
    av_display_rotation_set(matrix, cw);
    if (uint8_t *sd = av_stream_new_side_data(st, AV_PKT_DATA_DISPLAYMATRIX, sizeof matrix))
        memcpy(sd, matrix, sizeof matrix);
#endif
}

// Stream-copy recorder: taps the live demux, muxing video packets into an MP4
// without re-encoding (DESIGN §5.5). Starts on the next keyframe and rebases
// timestamps so the file begins at t=0.
struct Recorder {
    AVFormatContext *oc = nullptr;
    int outIndex = -1;
    int inIndex = -1;
    AVRational inTb{};
    bool waitingKey = true;
    qint64 startTs = AV_NOPTS_VALUE;
    // A raw elementary stream (native Baichuan) carries no timing: the demuxer
    // makes up near-zero timestamps and the file played back many times too
    // fast (10 s of Duo 3 HD came out as 0.001 s). Live packets arrive in real
    // time, so their arrival time is their timestamp.
    bool wallClock = false;
    qint64 startWallUs = 0;
    qint64 lastWallTs = AV_NOPTS_VALUE;
    QString path;

    bool active() const { return oc != nullptr; }

    // displayCw: clockwise turn that shows the picture upright (0 = none),
    // written as the file's display matrix so players turn it the same way.
    bool open(const QString &outPath, const AVStream *in, int displayCw = 0,
              bool useWallClock = false)
    {
        path = outPath;
        wallClock = useWallClock;
        lastWallTs = AV_NOPTS_VALUE;
        inIndex = in->index;
        inTb = in->time_base;
        const QByteArray p = outPath.toUtf8();
        if (avformat_alloc_output_context2(&oc, nullptr, "mp4", p.constData()) < 0 || !oc)
            return false;
        AVStream *out = avformat_new_stream(oc, nullptr);
        if (!out || avcodec_parameters_copy(out->codecpar, in->codecpar) < 0)
            return false;
        out->codecpar->codec_tag = 0; // let the muxer choose (avc1/hvc1)
        setDisplayRotation(out, displayCw);
        outIndex = out->index;
        if (!(oc->oformat->flags & AVFMT_NOFILE) &&
            avio_open(&oc->pb, p.constData(), AVIO_FLAG_WRITE) < 0)
            return false;
        AVDictionary *opts = nullptr;
        av_dict_set(&opts, "movflags", "+faststart", 0);
        const int rc = avformat_write_header(oc, &opts);
        av_dict_free(&opts);
        if (rc < 0)
            return false;
        waitingKey = true;
        startTs = AV_NOPTS_VALUE;
        return true;
    }

    void write(const AVPacket *src)
    {
        if (src->stream_index != inIndex)
            return;
        if (waitingKey) {
            if (!(src->flags & AV_PKT_FLAG_KEY))
                return; // start on a keyframe so the file is decodable
            waitingKey = false;
            startTs = src->pts != AV_NOPTS_VALUE ? src->pts : src->dts;
            startWallUs = av_gettime_relative();
        }
        AVPacket *pkt = av_packet_clone(src); // original continues to the decoder
        if (!pkt)
            return;
        pkt->stream_index = outIndex;
        const AVRational outTb = oc->streams[outIndex]->time_base;
        if (wallClock) {
            qint64 ts = av_rescale_q(av_gettime_relative() - startWallUs, AVRational{1, 1000000},
                                     outTb);
            if (lastWallTs != AV_NOPTS_VALUE && ts <= lastWallTs)
                ts = lastWallTs + 1; // keep dts strictly increasing
            lastWallTs = ts;
            pkt->pts = pkt->dts = ts; // no B-frames on these streams
            pkt->duration = 0;
            pkt->pos = -1;
            av_interleaved_write_frame(oc, pkt);
            av_packet_free(&pkt);
            return;
        }
        const qint64 off = startTs == AV_NOPTS_VALUE ? 0 : startTs;
        const auto rnd = static_cast<AVRounding>(AV_ROUND_NEAR_INF | AV_ROUND_PASS_MINMAX);
        if (pkt->pts != AV_NOPTS_VALUE)
            pkt->pts = av_rescale_q_rnd(pkt->pts - off, inTb, outTb, rnd);
        if (pkt->dts != AV_NOPTS_VALUE)
            pkt->dts = av_rescale_q_rnd(pkt->dts - off, inTb, outTb, rnd);
        pkt->duration = av_rescale_q(pkt->duration, inTb, outTb);
        pkt->pos = -1;
        av_interleaved_write_frame(oc, pkt); // takes ownership of pkt's contents
        av_packet_free(&pkt);
    }

    // Writes the trailer and closes; returns the path (empty on nothing recorded).
    QString finalize()
    {
        if (!oc)
            return {};
        QString result;
        if (!waitingKey) { // at least one frame was written
            av_write_trailer(oc);
            result = path;
        }
        if (!(oc->oformat->flags & AVFMT_NOFILE) && oc->pb)
            avio_closep(&oc->pb);
        avformat_free_context(oc);
        oc = nullptr;
        return result;
    }
};

struct InterruptContext {
    Session *session = nullptr;
    QDeadlineTimer deadline;
    // Set while closing: abort no longer interrupts, so the close can still send
    // RTSP TEARDOWN (bounded by `deadline`). FFmpeg checks this callback before
    // every write, so an aborted session used to skip TEARDOWN entirely.
    bool closing = false;

    static int callback(void *opaque)
    {
        auto *ctx = static_cast<InterruptContext *>(opaque);
        if (!ctx->closing && ctx->session->abort.load(std::memory_order_relaxed))
            return 1;
        return ctx->deadline.hasExpired() ? 1 : 0;
    }
};

void abortableSleepUs(Session *s, qint64 waitUs)
{
    for (qint64 remaining = waitUs;
         remaining > 0 && !s->abort.load(std::memory_order_relaxed); remaining -= 10000)
        av_usleep(static_cast<unsigned>(qMin<qint64>(remaining, 10000)));
}

// Convert one AVFrame to a QVideoFrame and hand it to the sink. Returns false on
// an unrecoverable mapping failure (frame dropped). `out` may be left blank:
// where Qt allows it, the QVideoFrame takes over the AVFrame's buffers instead
// of copying the picture (saves a 12 MB allocation and copy per 4K frame).
bool emitFrame(const std::shared_ptr<Session> &s, AVFrame *out,
               QVideoFrameFormat::PixelFormat outFormat, QtVideo::Rotation rotation)
{
    QVideoFrameFormat format(QSize(out->width, out->height), outFormat);
    // Full-range (JPEG) YUV must be tagged or the sink renders it as limited range.
    if (out->color_range == AVCOL_RANGE_JPEG || out->format == AV_PIX_FMT_YUVJ420P)
        format.setColorRange(QVideoFrameFormat::ColorRange_Full);

    if (canWrapAvFrames()) {
        QVideoFrame wrapped = wrapAvFrame(out, format);
        if (wrapped.isValid()) {
            if (rotation != QtVideo::Rotation::None)
                wrapped.setRotation(rotation);
            deliverFrame(s, std::move(wrapped));
            return true;
        }
    }

    // Copy path: Qt before 6.8, or a frame the wrapper won't take
    // (bottom-up).
    QVideoFrame videoFrame(format);
    // Rotation is honored at the frame level by the sink/renderer (the format's
    // rotation is not); set it here so cameras that transmit the main stream
    // rotated (portrait) are presented upright.
    if (rotation != QtVideo::Rotation::None)
        videoFrame.setRotation(rotation);
    if (!videoFrame.map(QVideoFrame::WriteOnly))
        return false;
    for (int plane = 0; plane < videoFrame.planeCount(); ++plane) {
        const int planeHeight = plane == 0 ? out->height : (out->height + 1) / 2;
        // linesize may be negative for bottom-up frames; qAbs stops the memcpy
        // size from wrapping to ~2^64.
        const int rowBytes = qMin(videoFrame.bytesPerLine(plane), qAbs(out->linesize[plane]));
        for (int y = 0; y < planeHeight; ++y)
            memcpy(videoFrame.bits(plane) + y * videoFrame.bytesPerLine(plane),
                   out->data[plane] + y * out->linesize[plane], static_cast<size_t>(rowBytes));
    }
    videoFrame.unmap();
    deliverFrame(s, std::move(videoFrame));
    return true;
}

// ---- Hardware decode ------------------------------------------------------
// Offload H.264/H.265 decode to the GPU (VAAPI/CUDA/VDPAU), then transfer the
// surface back to system memory for the sink-upload path. This is not yet the
// zero-copy path (DMA-BUF→GL lands with the GPU render spike, DESIGN §5.2) but
// it already moves decode off the CPU, which is what lets a 16-tile grid scale.
// Any failure falls back to software decode, per-stream and silently.
// GPU decode, default on. Device Settings → System → "Hardware video decoding"
// turns it off (issue #44: a GPU busy with games stalls the camera views); the
// RL_HWDECODE environment variable, when set, overrides the setting. Read per
// stream open, so a change applies to the next stream that starts.
bool hwDecodeEnabled()
{
    const QByteArray env = qgetenv("RL_HWDECODE");
    if (!env.isEmpty())
        return env != "0";
    return QSettings().value(QStringLiteral("video/hardwareDecode"), true).toBool();
}

AVPixelFormat getHwFormat(AVCodecContext *ctx, const AVPixelFormat *fmts)
{
    const auto want = static_cast<AVPixelFormat>(reinterpret_cast<intptr_t>(ctx->opaque));
    for (const AVPixelFormat *p = fmts; *p != AV_PIX_FMT_NONE; ++p)
        if (*p == want)
            return *p;
    // Wanted GPU surface not offered (or hwaccel init failed and ffmpeg is
    // re-asking): pick the first SOFTWARE format, not fmts[0] — the list leads
    // with hw formats, and returning a refused one loops the failure (e.g. VAAPI
    // rejecting 2160x7680, which exceeds its 4352 max height).
    for (const AVPixelFormat *p = fmts; *p != AV_PIX_FMT_NONE; ++p) {
        const AVPixFmtDescriptor *d = av_pix_fmt_desc_get(*p);
        if (d && !(d->flags & AV_PIX_FMT_FLAG_HWACCEL))
            return *p;
    }
    return fmts[0];
}

// Error text for a decoder that won't open. FFmpeg builds without the native
// H.264 decoder (Fedora's ffmpeg-free, the Flatpak runtime's LGPL build) fall
// back to it, and it fails whenever the Cisco binary isn't installed — a bare
// "could not open decoder" there sent people hunting in the wrong place.
QString decoderOpenError(const AVCodec *codec)
{
    const QString name = QString::fromUtf8(codec->name);
    qCWarning(lcMedia) << "could not open decoder" << name;
    if (name == QLatin1String("libopenh264"))
        return QStringLiteral("could not open decoder (libopenh264) — this FFmpeg lacks the "
                              "native H.264 decoder; install a full FFmpeg build");
    return QStringLiteral("could not open decoder (%1)").arg(name);
}

// Configures dec for hardware decode; returns the hw pixel format (or NONE).
AVPixelFormat setupHwDecode(AVCodecContext *dec, const AVCodec *codec, AVBufferRef **hwCtx)
{
    static const AVHWDeviceType order[] = {AV_HWDEVICE_TYPE_VAAPI, AV_HWDEVICE_TYPE_CUDA,
                                           AV_HWDEVICE_TYPE_VDPAU};
    // A device type that wouldn't start is skipped for the rest of the run: on
    // NVIDIA, VAAPI failed and logged the same two warnings for every stream
    // before CUDA took over.
    static std::atomic<bool> unusable[std::size(order)];
    for (size_t t = 0; t < std::size(order); ++t) {
        const AVHWDeviceType type = order[t];
        if (unusable[t].load())
            continue;
        AVPixelFormat pixfmt = AV_PIX_FMT_NONE;
        for (int i = 0;; ++i) {
            const AVCodecHWConfig *cfg = avcodec_get_hw_config(codec, i);
            if (!cfg)
                break;
            if ((cfg->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX) &&
                cfg->device_type == type) {
                pixfmt = cfg->pix_fmt;
                break;
            }
        }
        if (pixfmt == AV_PIX_FMT_NONE)
            continue;
        AVBufferRef *ctx = nullptr;
        if (av_hwdevice_ctx_create(&ctx, type, nullptr, nullptr, 0) < 0) {
            if (!unusable[t].exchange(true))
                qCInfo(lcMedia) << "hw decode:" << av_hwdevice_get_type_name(type)
                                << "unavailable; not tried again this run";
            continue;
        }
        *hwCtx = ctx;
        dec->hw_device_ctx = av_buffer_ref(ctx);
        dec->opaque = reinterpret_cast<void *>(static_cast<intptr_t>(pixfmt));
        dec->get_format = getHwFormat;
        qCInfo(lcMedia) << "hw decode via" << av_hwdevice_get_type_name(type);
        return pixfmt;
    }
    return AV_PIX_FMT_NONE;
}

// AVIOContext read callback for a custom packet source (native Baichuan): pull
// elementary-stream bytes from the session's blocking reader.
int avioReadThunk(void *opaque, uint8_t *buf, int size)
{
    auto *s = static_cast<Session *>(opaque);
    if (s->abort.load())
        return AVERROR_EOF;
    const int n = s->readPacket(buf, size);
    if (streamretry::isAuthFailure(n)) {
        // The native login was refused: the stream simply ends here, and
        // runWorker reports it as a login failure, without retrying.
        s->packetAuthError.store(n);
        return AVERROR_EOF;
    }
    return n;
}

// One open→decode session. Returns true when the caller should retry (reconnect).
// The login a URL carries (RTSP user:password@, FLV &user=&password=), for
// the account's guard (bc::LoginGuard). None for a token URL: a token is not
// the password, and a stale one is refreshed instead (refreshPlaybackToken).
struct UrlLogin {
    QString host, username, password;
    bool valid() const { return !host.isEmpty() && !username.isEmpty(); }
};
UrlLogin urlLogin(const QString &source)
{
    const QUrl u(source);
    UrlLogin out;
    out.host = u.host();
    out.username = u.userName();
    out.password = u.password();
    if (out.username.isEmpty()) {
        const QUrlQuery q(u);
        if (q.hasQueryItem(QStringLiteral("token")))
            return {};
        out.username = q.queryItemValue(QStringLiteral("user"), QUrl::FullyDecoded);
        out.password = q.queryItemValue(QStringLiteral("password"), QUrl::FullyDecoded);
    }
    return out;
}

int refusalError(bc::LoginRefusal why)
{
    switch (why) {
    case bc::LoginRefusal::Password: return AVERROR_HTTP_UNAUTHORIZED;
    case bc::LoginRefusal::Locked: return streamretry::kLoginLocked;
    case bc::LoginRefusal::Denied: return streamretry::kLoginDenied;
    case bc::LoginRefusal::Other: return streamretry::kLoginRefused;
    case bc::LoginRefusal::None: break;
    }
    return 0;
}

bool runSession(const std::shared_ptr<Session> &s)
{
    t_sessionAbort = &s->abort;
    struct AbortFlagGuard {
        ~AbortFlagGuard() { t_sessionAbort = nullptr; }
    } abortFlagGuard;
    const QString source = s->source;
    const QByteArray url = source.toUtf8();
    // A custom packet source (native Baichuan) is treated as live: real-time paced
    // by the device, no URL to open.
    const bool packetSource = static_cast<bool>(s->readPacket);
    const bool live = packetSource || isLiveUrl(source);

    // The open's deadline starts once the login's turn is granted (below): a
    // pane that waited for another login still gets its whole open timeout.
    InterruptContext interrupt{s.get(), QDeadlineTimer(kOpenTimeoutMs)};
    QElapsedTimer openTimer; // for the "opened" line: where startup time goes
    openTimer.start();
    qint64 connectMs = 0, infoMs = 0;

    AVFormatContext *fmt = avformat_alloc_context();
    fmt->interrupt_callback.callback = &InterruptContext::callback;
    fmt->interrupt_callback.opaque = &interrupt;

    // Custom-IO cleanup must outlive fmt close (avformat_close_input leaves a
    // caller-supplied AVIOContext alone), so this guard is declared first.
    AVIOContext *avioCtx = nullptr;
    struct AvioGuard {
        AVIOContext **pb;
        ~AvioGuard()
        {
            if (*pb) {
                av_freep(&(*pb)->buffer);
                avio_context_free(pb);
            }
        }
    } avioGuard{&avioCtx};

    AVDictionary *opts = nullptr;
    const AVInputFormat *ifmt = nullptr;
    if (packetSource) {
        constexpr int kAvioBuf = 1 << 16;
        avioCtx = avio_alloc_context(static_cast<unsigned char *>(av_malloc(kAvioBuf)), kAvioBuf,
                                     0, s.get(), &avioReadThunk, nullptr, nullptr);
        fmt->pb = avioCtx;
        fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
        ifmt = av_find_input_format(s->forcedFormat.toUtf8().constData());
        // Raw elementary stream over non-seekable IO: a big probesize lets the
        // parser find the SPS/VPS in the first I-frame (can be ~600 KB) so the size
        // isn't "unspecified". Keep analyzeduration SHORT — the codec params are all
        // in the first IDR, and waiting to estimate the framerate over many frames
        // adds seconds of startup latency on a realtime live stream (playback is
        // unaffected since its frames arrive faster than realtime).
        av_dict_set(&opts, "probesize", "4000000", 0);
        // Sped up, the first two pictures must do: there is about one a second.
        av_dict_set(&opts, "analyzeduration", s->speed.load() > 1.0 ? "1" : "300000", 0);
        // No frame-rate estimate either: the raw demuxer would read ~20
        // frames for it, and sped-up playback (I-frames only, about two a
        // second) took 5-10 s to show its first picture. The player paces by
        // arrival, not by the stream's rate.
        av_dict_set(&opts, "fpsprobesize", "0", 0);
    } else if (live) {
        av_dict_set(&opts, "rtsp_transport", "tcp", 0);
        // Don't spend seconds estimating the framerate — the codec params
        // arrive in the SDP/first IDR, so cap the probe to show live video
        // sooner.
        av_dict_set(&opts, "analyzeduration", "500000", 0);
        av_dict_set(&opts, "probesize", "500000", 0);
    }
    // Reolink devices serve HTTPS (playback FLV, snapshots) with a
    // SELF-SIGNED certificate — there is no CA to validate against on a LAN
    // appliance, and the HTTP-CGI transport has always accepted it
    // (CURLOPT_SSL_VERIFYPEER 0). FFmpeg 8.0 flipped tls_verify's default
    // from 0 to 1, so the media path started rejecting the same certificate
    // the rest of the app accepts: playback died with "Peer certificate
    // failed verification" and retried into a black screen. State the
    // project's existing posture explicitly rather than depending on a
    // library default that moved under us.
    if (!packetSource && (url.startsWith("https://") || url.startsWith("rtsps://")))
        av_dict_set(&opts, "tls_verify", "0", 0);
    // Qt Multimedia resets FFmpeg's logging when it loads, after main() ran:
    // claim it again before each open so FFmpeg's errors reach the app log.
    StreamPlayer::routeFfmpegLogs();
    // A URL with the device's username and password is a login: it takes the
    // account's turn (one login in flight, the gap after a refusal) and
    // doesn't go at all once the account is blocked (bc::LoginGuard).
    const UrlLogin login = packetSource ? UrlLogin{} : urlLogin(source);
    std::optional<bc::LoginTurn> turn;
    if (login.valid()) {
        // Waits at most bc::kTurnWaitMs, and stop() ends the wait (s->abort).
        turn.emplace(login.host, login.username, login.password, s->abort);
        if (turn->pass() == bc::LoginGuard::Pass::Ended) {
            av_dict_free(&opts);
            if (turn->why() == bc::LoginRefusal::None)
                return false; // stopped while waiting
            const int code = refusalError(turn->why());
            reportAuthFailure(s, code, QStringLiteral("not opened: the device refused this login already"));
            return false;
        }
        if (turn->pass() == bc::LoginGuard::Pass::Released) {
            // Another login got no answer (or the wait ran out): send nothing
            // now, as the native paths do. The reconnect backoff tries again
            // with a fresh turn, whose answer is reported.
            av_dict_free(&opts);
            qCDebug(lcMedia).noquote() << s->logName << "not opened: another login to the device got no answer";
            return !s->abort.load();
        }
        interrupt.deadline = QDeadlineTimer(kOpenTimeoutMs);
        openTimer.restart();
    }
    int rc = avformat_open_input(&fmt, packetSource ? nullptr : url.constData(), ifmt, &opts);
    av_dict_free(&opts);
    connectMs = openTimer.elapsed();
    bool countedAuth = true;
    if (turn && turn->mayLogIn()) {
        // A 401 is the login refused; an open is it accepted. Anything else
        // (404, timeout, 403) says nothing about the login.
        if (rc == AVERROR_HTTP_UNAUTHORIZED)
            countedAuth = turn->answer(bc::LoginRefusal::Password);
        else if (rc >= 0)
            turn->answer(bc::LoginRefusal::None);
        turn->finish();
    }
    if (rc < 0) {
        char buf[AV_ERROR_MAX_STRING_SIZE]{};
        av_strerror(rc, buf, sizeof(buf));
        // A 401 the guard ignored (from before a validated login, or for an
        // old password) is a plain failure: it says nothing now.
        if (streamretry::isAuthFailure(rc) && countedAuth) {
            reportAuthFailure(s, rc, QString::fromUtf8(buf));
            return false;
        }
        postState(s, State::Error, QString::fromUtf8(buf), rc == AVERROR(ECONNREFUSED));
        return streamretry::retryAfterOpenFailure(streamretry::isAuthFailure(rc) ? AVERROR(EAGAIN) : rc,
                                                  live, packetSource, s->retryOnError.load());
    }

    // Closing sends RTSP TEARDOWN. Without it the camera only learns the session
    // is gone when the TCP connection drops, and some firmware (seen on an
    // RLC-410S) never does: it keeps streaming every abandoned session's RTP
    // into later connections, where the interleaved packets decode as green
    // garbage. So give the close a short window even when stopping on abort.
    struct FmtGuard {
        AVFormatContext *ctx;
        InterruptContext *interrupt;
        ~FmtGuard()
        {
            interrupt->closing = true;
            interrupt->deadline = QDeadlineTimer(kCloseTimeoutMs);
            avformat_close_input(&ctx);
        }
    } fmtGuard{fmt, &interrupt};

    interrupt.deadline = QDeadlineTimer(kOpenTimeoutMs);
    if (avformat_find_stream_info(fmt, nullptr) < 0) {
        postState(s, State::Error, QStringLiteral("could not read stream info"));
        return !packetSource && (live || s->retryOnError.load());
    }
    infoMs = openTimer.elapsed() - connectMs;

    const int videoIndex = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (videoIndex < 0) {
        postState(s, State::Error, QStringLiteral("no video stream"));
        return false;
    }
    AVStream *stream = fmt->streams[videoIndex];
    const QtVideo::Rotation rotation = streamRotation(stream, s->expectedSize);

    const AVCodec *codec = avcodec_find_decoder(stream->codecpar->codec_id);
    if (!codec) {
        postState(s, State::Error, QStringLiteral("unsupported codec"));
        return false;
    }
    AVCodecContext *dec = avcodec_alloc_context3(codec);
    struct DecGuard {
        AVCodecContext *ctx;
        ~DecGuard() { avcodec_free_context(&ctx); }
    } decGuard{dec};

    avcodec_parameters_to_context(dec, stream->codecpar);
    AVBufferRef *hwCtx = nullptr;
    AVPixelFormat hwPixFmt = AV_PIX_FMT_NONE;
    if (hwDecodeEnabled())
        hwPixFmt = setupHwDecode(dec, codec, &hwCtx);
    // Software: as many threads as FFmpeg likes. Hardware: one. The GPU does
    // the work, and each extra thread needs more decode surfaces: with 16,
    // NVDEC wanted 37 against its limit of 32, refused, and the stream was
    // decoded in software after all (#62).
    dec->thread_count = hwPixFmt != AV_PIX_FMT_NONE ? 1 : 0;
    struct HwGuard {
        AVBufferRef **ctx;
        ~HwGuard() { av_buffer_unref(ctx); }
    } hwGuard{&hwCtx};

    if (avcodec_open2(dec, codec, nullptr) < 0) {
        // Hardware path can fail at open on some driver/profile combos; retry
        // software before giving up.
        if (hwPixFmt != AV_PIX_FMT_NONE) {
            qCInfo(lcMedia).noquote() << s->logName << "hw decoder open failed — software fallback";
            av_buffer_unref(&dec->hw_device_ctx);
            av_buffer_unref(&hwCtx);
            dec->get_format = nullptr;
            dec->opaque = nullptr;
            hwPixFmt = AV_PIX_FMT_NONE;
            dec->thread_count = 0;
            if (avcodec_open2(dec, codec, nullptr) < 0) {
                postState(s, State::Error, decoderOpenError(codec));
                return false;
            }
        } else {
            postState(s, State::Error, decoderOpenError(codec));
            return false;
        }
    }

    qCInfo(lcMedia).noquote() << s->logName << "opened:" << codec->name << stream->codecpar->width
                    << "x" << stream->codecpar->height
                    << (hwPixFmt != AV_PIX_FMT_NONE ? "[hw]" : "[sw]") << "in" << openTimer.elapsed()
                    << "ms (connect" << connectMs << "ms, stream info" << infoMs << "ms)";

    // Audio track (Reolink RTSP/FLV carry AAC when the camera's audio is on).
    // Opened up front so the UI knows a speaker toggle has something to play;
    // decoded only while audio is enabled.
    const int audioIndex = s->audioRing
        ? av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, videoIndex, nullptr, 0) : -1;
    AudioDecoder audio;
    const bool hasAudio = audioIndex >= 0 && audio.open(fmt->streams[audioIndex], s->audioRing->format);
    if (audioIndex >= 0) {
        const AVCodecParameters *ap = fmt->streams[audioIndex]->codecpar;
        qCInfo(lcMedia).noquote() << s->logName << "audio:" << avcodec_get_name(ap->codec_id)
                        << ap->sample_rate << "Hz" << (hasAudio ? "" : "(no decoder)");
    }
    // A packet source's audio comes in apart from the demuxer (SideAudio), which
    // reports it itself; the raw video stream never has a track to report.
    if (!packetSource)
        postHasAudio(s, hasAudio);

    AVPacket *packet = av_packet_alloc();
    AVFrame *frame = av_frame_alloc();
    AVFrame *hwTransfer = av_frame_alloc();
    AVFrame *converted = av_frame_alloc();
    SwsContext *sws = nullptr;
    struct LoopGuard {
        AVPacket *p;
        AVFrame *f1, *f2, *f3;
        SwsContext **s;
        ~LoopGuard()
        {
            av_packet_free(&p);
            av_frame_free(&f1);
            av_frame_free(&f2);
            av_frame_free(&f3);
            sws_freeContext(*s);
        }
    } loopGuard{packet, frame, hwTransfer, converted, &sws};

    // Each reconnect is a new decoder/session. It must report Streaming again
    // after its first frame so clients can restore the video surface.
    bool streaming = false;
    qint64 lastGoodFrameUs = av_gettime_relative();
    qint64 playbackStartUs = 0;
    qint64 firstPtsUs = AV_NOPTS_VALUE;
    double pacedSpeed = 1.0; // speed the current pacing anchor was taken at

    // What arrived since the last shown frame, for the no-decodable-frame
    // warning: whether video stopped coming (an NVR once sent only audio for
    // two minutes), the decoder refused it, or its frames were damaged.
    struct Stats {
        int video = 0, keyframes = 0, audio = 0, skipped = 0;
        int sendErrors = 0, decoded = 0, corrupt = 0, unusable = 0;
        int lastSendError = 0;
    } stats;

    // File pacing: map the stream clock onto the wall clock (live is paced
    // by the network).
    auto paceTo = [&](int64_t pts) {
        if (live || pts == AV_NOPTS_VALUE)
            return;
        const qint64 ptsUs = av_rescale_q(pts, stream->time_base, AVRational{1, 1000000});
        // A speed change re-anchors at this frame so the picture doesn't jump.
        const double speed = s->speed.load();
        if (firstPtsUs == static_cast<qint64>(AV_NOPTS_VALUE) || ptsUs < firstPtsUs
            || speed != pacedSpeed) {
            firstPtsUs = ptsUs;
            playbackStartUs = av_gettime_relative();
            pacedSpeed = speed;
        }
        const qint64 waitUs = (playbackStartUs + qint64((ptsUs - firstPtsUs) / speed))
                              - av_gettime_relative();
        if (waitUs > 0 && waitUs < 2000000)
            abortableSleepUs(s.get(), waitUs);
    };

    // A frame made it through: to the sink, or decoded for a hidden window.
    // Either way the stream is healthy, so the stall watchdog stays quiet and
    // the state reads Streaming.
    auto frameDone = [&]() {
        lastGoodFrameUs = av_gettime_relative();
        stats = Stats{};
        const qint64 n = s->framesDecoded.fetch_add(1) + 1;
        if (!streaming) {
            streaming = true;
            postState(s, State::Streaming, QString());
            qCInfo(lcMedia).noquote() << s->logName << "first frame delivered"
                            << openTimer.elapsed() << "ms after connecting";
        }
        // The first frame too, so a framesDecoded > 0 binding shows the
        // picture at once rather than after 100 frames.
        if (n == 1 || n % 100 == 0)
            postFramesTick(s);
    };

    // Drain one decoded frame at a time; shared by the normal and flush paths.
    bool swFallbackLogged = false;
    auto receiveFrames = [&]() {
        while (avcodec_receive_frame(dec, frame) == 0 && !s->abort.load()) {
            ++stats.decoded;
            // Don't render frames the decoder knows are damaged (missing slices or
            // references — e.g. Reolink's flawed RTSP output for 8K duo mains).
            // A brief freeze beats a band of macroblock garbage.
            if ((frame->flags & AV_FRAME_FLAG_CORRUPT) || frame->decode_error_flags) {
                ++stats.corrupt;
                av_frame_unref(frame);
                continue;
            }
            // Hardware frames live on the GPU; pull them into system memory.
            AVFrame *decoded = frame;
            if (hwPixFmt != AV_PIX_FMT_NONE && frame->format != hwPixFmt && !swFallbackLogged) {
                // The decoder opened for the GPU but couldn't set it up for
                // this stream; FFmpeg carries on in software.
                swFallbackLogged = true;
                qCInfo(lcMedia).noquote() << s->logName
                                << "hardware decoder refused this stream; decoding in software";
            }
            // Nobody can see the window: the GPU keeps decoding, so the
            // references stay valid and the picture is back on the next
            // frame, but the frame is never copied out or drawn.
            if (hwPixFmt != AV_PIX_FMT_NONE && frame->format == hwPixFmt
                && s->hidden.load(std::memory_order_relaxed)) {
                paceTo(frame->pts);
                s->hiddenFrames.fetch_add(1, std::memory_order_relaxed);
                frameDone();
                av_frame_unref(frame);
                continue;
            }
            if (hwPixFmt != AV_PIX_FMT_NONE && frame->format == hwPixFmt) {
                if (av_hwframe_transfer_data(hwTransfer, frame, 0) < 0) {
                    ++stats.unusable;
                    av_frame_unref(frame);
                    continue;
                }
                hwTransfer->pts = frame->pts; // transfer drops timing metadata
                decoded = hwTransfer;
            }

            const QVideoFrameFormat::PixelFormat qtFormat = mapPixelFormat(decoded->format);
            AVFrame *out = decoded;
            QVideoFrameFormat::PixelFormat outFormat = qtFormat;
            if (qtFormat == QVideoFrameFormat::Format_Invalid) {
                sws = sws_getCachedContext(sws, decoded->width, decoded->height,
                                           static_cast<AVPixelFormat>(decoded->format),
                                           decoded->width, decoded->height, AV_PIX_FMT_YUV420P,
                                           SWS_BILINEAR, nullptr, nullptr, nullptr);
                if (!sws) {
                    ++stats.unusable;
                    if (decoded == hwTransfer)
                        av_frame_unref(hwTransfer);
                    av_frame_unref(frame);
                    continue; // swscale can't ingest this pixel format; drop
                }
                converted->width = decoded->width;
                converted->height = decoded->height;
                converted->format = AV_PIX_FMT_YUV420P;
                if (av_frame_get_buffer(converted, 0) < 0) {
                    ++stats.unusable;
                    if (decoded == hwTransfer)
                        av_frame_unref(hwTransfer);
                    av_frame_unref(frame);
                    continue;
                }
                sws_scale(sws, decoded->data, decoded->linesize, 0, decoded->height,
                          converted->data, converted->linesize);
                out = converted;
                outFormat = QVideoFrameFormat::Format_YUV420P;
            }

            paceTo(decoded->pts);

            if (!emitFrame(s, out, outFormat, rotation))
                ++stats.unusable;
            else
                frameDone();
            if (out == converted)
                av_frame_unref(converted);
            if (decoded == hwTransfer)
                av_frame_unref(hwTransfer);
            av_frame_unref(frame);
        }
    };

    Recorder recorder;
    bool needKeyframe = false; // video packets skipped since the last keyframe
    bool lastWasKey = false;   // the video packet before this one was a keyframe
    bool sawInter = false;     // and whether the stream has had any others
    // The keyframe the decoder was drained after: frames that build on it
    // need it decoded again.
    AVPacket *drainedKey = av_packet_alloc();
    struct DrainedKeyGuard {
        AVPacket *&p;
        ~DrainedKeyGuard() { av_packet_free(&p); }
    } drainedKeyGuard{drainedKey};
    qint64 hiddenSinceUs = 0;  // when the window was last seen to go hidden
    // Opens/closes the recorder to match the requested state. Called each packet.
    auto syncRecording = [&]() {
        if (s->recordRequested.load() && !recorder.active()) {
            QString path;
            {
                QMutexLocker lock(&s->recMutex);
                path = s->recPath;
            }
            // Turn the file the way the camera is shown: the automatic fix for
            // a transposed stream (`rotation`) plus the manual view rotation.
            // Both are clockwise (Qt 6 VideoOutput.orientation turns the
            // picture clockwise on screen).
            const int autoCw = rotation == QtVideo::Rotation::Clockwise90 ? 90
                             : rotation == QtVideo::Rotation::Clockwise180 ? 180
                             : rotation == QtVideo::Rotation::Clockwise270 ? 270 : 0;
            const int cw = (((autoCw + s->viewRotation.load()) % 360) + 360) % 360;
            if (recorder.open(path, stream, cw, /*useWallClock=*/!s->forcedFormat.isEmpty())) {
                s->recording.store(true);
                postRecording(s, true, path, QString());
                qCInfo(lcMedia).noquote() << s->logName << "recording to" << '"' + path + '"'
                                << "turned" << cw << "degrees clockwise";
            } else {
                recorder.finalize();
                s->recordRequested.store(false);
                postRecording(s, false, QString(), QStringLiteral("could not open recording file"));
            }
        } else if (!s->recordRequested.load() && recorder.active()) {
            const QString saved = recorder.finalize();
            s->recording.store(false);
            postRecording(s, false, saved, saved.isEmpty()
                                               ? QStringLiteral("no frames captured")
                                               : QString());
        }
    };
    // Finalize on any session exit (EOF, reconnect, stop). Recording does not
    // survive a reconnect — it saves what it has and disarms.
    auto finalizeRecording = [&]() {
        if (!recorder.active())
            return;
        const QString saved = recorder.finalize();
        s->recording.store(false);
        s->recordRequested.store(false);
        postRecording(s, false, saved,
                      saved.isEmpty() ? QStringLiteral("no frames captured") : QString());
    };

    while (!s->abort.load()) {
        interrupt.deadline = QDeadlineTimer(kReadStallTimeoutMs);
        rc = av_read_frame(fmt, packet);
        if (rc == AVERROR_EOF) {
            avcodec_send_packet(dec, nullptr); // flush: drain buffered frames
            receiveFrames();
            if (!live && s->loop.load()) {
                if (av_seek_frame(fmt, videoIndex, 0, AVSEEK_FLAG_BACKWARD) >= 0) {
                    avcodec_flush_buffers(dec);
                    firstPtsUs = AV_NOPTS_VALUE;
                    continue;
                }
                // Non-seekable input can't loop; fall through to a reconnect.
            }
            finalizeRecording();
            return live && !packetSource; // a custom source is one-shot: don't retry
        }
        if (rc < 0) {
            postState(s, State::Error, QStringLiteral("read error / stalled"));
            finalizeRecording();
            return !packetSource && (live || s->retryOnError.load());
        }
        // A live socket can keep producing packets that the decoder cannot turn
        // into frames (e.g. damaged/stale H.264 references). The read-stall
        // interrupt won't fire in that case, so use decoded-frame progress as a
        // second watchdog and rebuild the whole demux/decode session. Custom
        // packet sources are one-shot and may resume after a long wait (e.g. a
        // Baichuan playback seek); let their returned packets reach the decoder.
        if (!packetSource && live
            && av_gettime_relative() - lastGoodFrameUs >= kDecodedFrameStallTimeoutUs) {
            char sendError[AV_ERROR_MAX_STRING_SIZE]{};
            if (stats.lastSendError)
                av_strerror(stats.lastSendError, sendError, sizeof sendError);
            qCWarning(lcMedia).nospace().noquote()
                << s->logName << " no decodable frame for 15s — reconnecting (since the last frame: "
                << stats.video << " video packets, " << stats.keyframes << " keyframes, "
                << stats.audio << " audio packets; skipped " << stats.skipped
                << " waiting for a keyframe; decoder refused " << stats.sendErrors
                << (stats.lastSendError ? QStringLiteral(" (%1)").arg(QString::fromUtf8(sendError))
                                        : QString())
                << "; decoded " << stats.decoded << " frames, " << stats.corrupt << " damaged, "
                << stats.unusable << " unusable)";
            postState(s, State::Error, QStringLiteral("no decoded frames / stalled"));
            finalizeRecording();
            return true;
        }
        if (hasAudio && packet->stream_index == audioIndex) {
            ++stats.audio;
            if (s->audioEnabled.load(std::memory_order_relaxed))
                audio.decode(packet, *s->audioRing);
            av_packet_unref(packet);
            continue;
        }
        if (packet->stream_index != videoIndex) {
            av_packet_unref(packet);
            continue;
        }
        syncRecording();
        if (recorder.active())
            recorder.write(packet); // stream-copy before the packet is consumed
        // In the background only keyframes are decoded; a P-frame decoded after
        // skipped ones would smear, so after any skip wait for the next keyframe.
        // A hidden window counts as background for software decoding. A GPU
        // decoder keeps decoding and skips the copy instead (see
        // receiveFrames), until it has been hidden for kLongHiddenUs.
        bool backgroundKey = false;
        bool fastKey = false;
        {
            const bool hiddenNow = s->hidden.load(std::memory_order_relaxed);
            if (!hiddenNow)
                hiddenSinceUs = 0;
            else if (hiddenSinceUs == 0)
                hiddenSinceUs = av_gettime_relative();
            const bool longHidden =
                hiddenNow && av_gettime_relative() - hiddenSinceUs >= kLongHiddenUs;
            const bool softwareFrames = hwPixFmt == AV_PIX_FMT_NONE || swFallbackLogged;
            const bool keyframesOnly = s->background.load(std::memory_order_relaxed)
                || (hiddenNow && (softwareFrames || longHidden));
            const bool keyPacket = packet->flags & AV_PKT_FLAG_KEY;
            backgroundKey = keyPacket && keyframesOnly;
            // Sped-up playback is mostly keyframes too, a second or more
            // apart: held back, the first picture took over 10 s. A device
            // that does send the frames between keeps them: only a run of
            // keyframes is shown one by one.
            fastKey = keyPacket && packetSource && softwareFrames
                && s->speed.load() > 1.0 && (lastWasKey || !sawInter);
            lastWasKey = keyPacket;
            sawInter = sawInter || !keyPacket;
            ++stats.video;
            if (keyPacket) {
                ++stats.keyframes;
                needKeyframe = false;
            }
            if (!keyPacket && (needKeyframe || keyframesOnly)) {
                ++stats.skipped;
                needKeyframe = true;
                av_packet_unref(packet);
                continue;
            }
        }
        if (drainedKey->size > 0) {
            if (!(packet->flags & AV_PKT_FLAG_KEY)) {
                avcodec_send_packet(dec, drainedKey);
                receiveFrames();
            }
            av_packet_unref(drainedKey);
        }
        if (fastKey)
            av_packet_ref(drainedKey, packet);
        rc = avcodec_send_packet(dec, packet);
        av_packet_unref(packet);
        if (rc < 0 && rc != AVERROR(EAGAIN)) {
            ++stats.sendErrors;
            stats.lastSendError = rc;
            continue; // tolerate bitstream hiccups on live sources
        }
        receiveFrames();
        // A frame-threaded decoder (software, thread_count auto) holds back
        // about one frame per thread before it returns any. Fed only keyframes,
        // every 4 s or so, a stream that starts in the background showed
        // nothing and the 15 s watchdog reconnected it until it came into view.
        // Drain each such keyframe out now, then reset the decoder; the
        // next frame decoded is a keyframe again.
        if (backgroundKey || fastKey) {
            avcodec_send_packet(dec, nullptr);
            receiveFrames();
            avcodec_flush_buffers(dec);
            needKeyframe = backgroundKey;
        }
    }
    finalizeRecording(); // clean stop
    return false;
}

void runWorker(std::shared_ptr<Session> s)
{
    struct LiveGuard { // counted up in start(), before the thread exists
        ~LiveGuard() { --g_liveWorkers; }
    } liveGuard;
    int backoffMs = kBackoffStartMs;
    // Live sources reconnect indefinitely; a non-live retry (playback FLV on a
    // busy NVR) is capped so it can't loop forever.
    const bool live = isLiveUrl(s->source);
    const QString &label = s->logName;
    QElapsedTimer running;
    running.start();
    int retriesLeft = 6;
    int reconnects = 0;
    while (!s->abort.load()) {
        const qint64 framesBefore = s->framesDecoded.load();
        const bool retry = runSession(s);
        if (const int code = s->packetAuthError.load(); code != 0 && !s->abort.load())
            reportAuthFailure(s, code, streamretry::nativeLoginFailureText(code));
        if (s->authRejected.load() && !s->abort.load()) {
            // Each attempt counts towards the device's lockout: stop here
            // until someone asks again (Retry, a reconnect, a new password).
            qCWarning(lcMedia).noquote() << label
                                         << "login rejected; not retrying until asked to";
            break;
        }
        if (s->abort.load() || !retry)
            break;
        if (s->framesDecoded.load() - framesBefore > 100) {
            backoffMs = kBackoffStartMs;
            retriesLeft = 6; // made progress; reset the budget
        }
        if (!live && --retriesLeft <= 0)
            break;
        postState(s, State::Connecting, QStringLiteral("reconnecting"));
        qCDebug(lcMedia).noquote() << label << "reconnecting in" << backoffMs
                                   << QStringLiteral("ms (attempt %1)").arg(++reconnects);
        QDeadlineTimer wait(backoffMs);
        while (!wait.hasExpired() && !s->abort.load())
            QThread::msleep(50);
        backoffMs = qMin(backoffMs * 2, kBackoffCapMs);
    }
    // A terminal non-retryable end (EOF/no-video) reads Stopped; a rejected
    // login stays Error, so nothing takes Stopped as "reconnect now".
    if (!s->abort.load() && !s->authRejected.load())
        postState(s, State::Stopped, QString());
    qCDebug(lcMedia).noquote() << label << (s->abort.load() ? "stopped" : "ended") << "after"
                               << running.elapsed() / 1000 << "s," << s->framesDecoded.load()
                               << "frames," << reconnects << "reconnects,"
                               << s->frameSlot.dropped() << "frames dropped while the GUI was busy,"
                               << s->hiddenFrames.load() << "not drawn while hidden";
}

// FFmpeg log callback; see StreamPlayer::routeFfmpegLogs. Runs on whatever
// thread FFmpeg logs from.
void ffmpegLog(void *avcl, int level, const char *fmt, va_list vl)
{
    if (level > av_log_get_level())
        return;
    // FFmpeg may build one line from several calls: collect up to the newline.
    thread_local QByteArray pending;
    thread_local int printPrefix = 1;
    char part[1024];
    av_log_format_line2(avcl, level, fmt, vl, part, sizeof part, &printPrefix);
    pending += part;
    if (!pending.endsWith('\n'))
        return;
    const QString message = QString::fromUtf8(pending).trimmed();
    pending.clear();
    if (message.isEmpty())
        return;

    // A broken stream can repeat one error every frame: say it once, then how often.
    static QMutex mutex;
    static QString last;
    static int repeats = 0;
    {
        QMutexLocker lock(&mutex);
        if (message == last) {
            if (++repeats % 500 == 0)
                qCWarning(lcMedia).noquote() << "ffmpeg: last message repeated" << repeats << "times";
            return;
        }
        if (repeats > 0)
            qCInfo(lcMedia).noquote() << "ffmpeg: previous message repeated" << repeats << "times";
        last = message;
        repeats = 0;
    }
    // "Immediate exit requested" is our own interrupt stopping a stream, and
    // anything said while a stream is being stopped is about the cut, not a fault.
    const bool stopping = t_sessionAbort && t_sessionAbort->load();
    if (level <= AV_LOG_WARNING && !stopping
        && !message.contains(QLatin1String("Immediate exit requested")))
        qCWarning(lcMedia).noquote() << "ffmpeg:" << message;
    else
        qCDebug(lcMedia).noquote() << "ffmpeg:" << message;
}

} // namespace

void StreamPlayer::routeFfmpegLogs()
{
    av_log_set_callback(ffmpegLog);
}

// applyStateFromWorker runs on the GUI thread (posted via invokeMethod).
void StreamPlayer::applyStateFromWorker(State state, const QString &error, bool refused)
{
    if (state == State::Error || state == State::Streaming)
        m_connectionRefused = refused;
    applyState(state, error);
}

void StreamPlayer::applyRecordingState(bool recording, const QString &path, const QString &error)
{
    if (m_recording != recording) {
        m_recording = recording;
        emit recordingChanged();
    }
    if (!recording) {
        if (!path.isEmpty())
            emit recordingSaved(path);
        else if (!error.isEmpty())
            emit recordingFailed(error);
    }
}

bool StreamPlayer::recording() const
{
    return m_recording;
}

bool StreamPlayer::startRecording(const QString &path)
{
    if (!m_session || m_state != State::Streaming)
        return false;
    QString out = path;
    if (out.isEmpty()) {
        const QString dir = Paths::recordingsDir();
        const QString stamp =
            QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_hhmmss"));
        out = dir + QStringLiteral("/clip_") + stamp + QStringLiteral(".mp4");
    }
    {
        QMutexLocker lock(&m_session->recMutex);
        m_session->recPath = out;
    }
    m_session->recordRequested.store(true);
    return true;
}

void StreamPlayer::stopRecording()
{
    if (m_session)
        m_session->recordRequested.store(false);
}

// Audio that arrives beside a packet source rather than through the demuxer:
// Baichuan carries AAC (ADTS) frames interleaved with the video, and the
// client hands them over on its own thread. Split with FFmpeg's AAC parser,
// decoded and resampled with the same AudioDecoder as demuxed audio, and played
// through the player's ring while the current session has audio enabled.
class SideAudio
{
public:
    ~SideAudio() { av_parser_close(m_parser); }

    // Called from start(): later audio belongs to this session.
    void attach(const std::shared_ptr<Session> &s)
    {
        QMutexLocker lock(&m_mutex);
        m_session = s;
        m_announced = false;
        m_unplayable = false;
    }

    void feed(const QByteArray &adts)
    {
        QMutexLocker lock(&m_mutex);
        const std::shared_ptr<Session> s = m_session.lock();
        if (!s || !s->audioRing || s->abort.load())
            return;
        if (adts.isEmpty()) {
            if (!m_unplayable) {
                m_unplayable = true;
                QMutexLocker back(&s->backMutex);
                if (StreamPlayer *p = s->player)
                    QMetaObject::invokeMethod(p, &StreamPlayer::sideAudioUnplayable, Qt::QueuedConnection);
            }
            return;
        }
        if (!m_announced) { // the speaker toggle now has something to play
            m_announced = true;
            postHasAudio(s, true);
        }
        if (!s->audioEnabled.load(std::memory_order_relaxed))
            return;
        if (!m_opened && !m_failed) {
            m_parser = av_parser_init(AV_CODEC_ID_AAC);
            m_opened = m_parser && m_dec.open(AV_CODEC_ID_AAC, nullptr, AVRational{1, 1000},
                                              s->audioRing->format);
            m_failed = !m_opened;
            if (m_failed)
                qCWarning(lcMedia) << "audio: can't open the AAC decoder for this stream";
        }
        if (!m_opened)
            return;
        const auto *data = reinterpret_cast<const uint8_t *>(adts.constData());
        int left = static_cast<int>(adts.size());
        AVPacket *pkt = av_packet_alloc();
        while (left > 0 && pkt) {
            uint8_t *out = nullptr;
            int outSize = 0;
            const int used = av_parser_parse2(m_parser, m_dec.dec, &out, &outSize, data, left,
                                              AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
            if (used < 0)
                break;
            data += used;
            left -= used;
            if (outSize > 0) {
                pkt->data = out;
                pkt->size = outSize;
                m_dec.decode(pkt, *s->audioRing);
            }
        }
        av_packet_free(&pkt);
    }

private:
    QMutex m_mutex;
    std::weak_ptr<Session> m_session;
    AudioDecoder m_dec;
    AVCodecParserContext *m_parser = nullptr;
    bool m_opened = false;
    bool m_failed = false;
    bool m_announced = false;
    bool m_unplayable = false;
};

StreamPlayer::StreamPlayer(QObject *parent) : QObject(parent) {}

std::function<void(const QByteArray &)> StreamPlayer::sideAudioSink()
{
    if (!m_sideAudio)
        m_sideAudio = std::make_shared<SideAudio>();
    return [side = m_sideAudio](const QByteArray &adts) { side->feed(adts); };
}

StreamPlayer::~StreamPlayer()
{
    setPreviewKey(QString());
    if (m_activeStop)
        m_activeStop();
    if (m_pendingStop)
        m_pendingStop();
    if (m_session) {
        // Null the back-pointer under the lock so no queued callback touches us
        // after this returns, then signal abort. The detached worker drops the
        // last Session reference on its own; we never join.
        {
            QMutexLocker lock(&m_session->backMutex);
            m_session->player = nullptr;
        }
        m_session->abort.store(true);
    }
}

void StreamPlayer::setSource(const QString &source)
{
    if (m_source == source && !m_pendingReader)
        return;
    stop();
    m_pendingReader = nullptr; // URL source supersedes any packet source
    m_pendingFormat.clear();
    m_pendingStop = nullptr;
    m_speedListener = nullptr;
    m_source = source;
    emit sourceChanged();
}

void StreamPlayer::setExpectedSize(const QSize &size)
{
    if (m_expectedSize == size)
        return;
    m_expectedSize = size;
    emit expectedSizeChanged();
}

void StreamPlayer::setViewRotation(int degrees)
{
    degrees = ((degrees % 360) + 360) % 360;
    if (m_viewRotation == degrees)
        return;
    m_viewRotation = degrees;
    if (m_session)
        m_session->viewRotation.store(degrees); // a recording opened later uses it
    emit viewRotationChanged();
}

void StreamPlayer::setBackground(bool on)
{
    if (m_background == on)
        return;
    m_background = on;
    if (m_session) {
        m_session->background.store(on);
        qCDebug(lcMedia).noquote() << m_session->logName
                                   << (on ? "in the background: keyframes only" : "in view: every frame");
    }
    emit backgroundChanged();
}

void StreamPlayer::setHidden(bool on)
{
    if (m_hidden == on)
        return;
    m_hidden = on;
    if (m_session) {
        m_session->hidden.store(on);
        qCDebug(lcMedia).noquote() << m_session->logName
                                   << (on ? "window hidden: not drawing" : "window shown: drawing again");
    }
    emit hiddenChanged();
}

void StreamPlayer::setPacketSource(std::function<int(unsigned char *, int)> reader,
                                   const QString &format, std::function<void()> onStop,
                                   const QString &label)
{
    stop();
    m_pendingReader = std::move(reader);
    m_pendingFormat = format;
    m_pendingLabel = label;
    m_pendingStop = std::move(onStop);
    m_speedListener = nullptr;
    m_source.clear();
    emit sourceChanged();
}

QString StreamPlayer::saveFrame(const QString &name, const QString &path)
{
    // While the window is hidden no frames reach the sink, so what it holds
    // is from before the hide: refuse rather than save an old picture as new.
    if (m_hidden && m_session) {
        qCInfo(lcMedia).noquote() << m_session->logName
                                  << "snapshot refused: the window is hidden, so the picture is not current";
        return {};
    }
    // The frame on screen: while streaming, or the picture a pause left.
    QVideoSink *sink = videoSink();
    if (!sink)
        return {};
    const QImage img = sink->videoFrame().toImage();
    if (img.isNull())
        return {};
    QString out = path;
    if (out.isEmpty()) {
        QString safe = name.isEmpty() ? QStringLiteral("capture") : name;
        safe.replace(QRegularExpression(QStringLiteral("[^\\w-]")), QStringLiteral("_"));
        out = Paths::recordingsDir() + u'/' + safe + u'_'
              + QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_hhmmss")) + QStringLiteral(".jpg");
    }
    return img.save(out, "JPG", 95) ? out : QString();
}

QVideoSink *StreamPlayer::videoSink() const
{
    return m_session ? m_session->sink.data() : m_pendingSink.data();
}

PreviewSources *StreamPlayer::previews()
{
    static PreviewSources sources;
    return &sources;
}

void StreamPlayer::setPreviewKey(const QString &key)
{
    if (m_previewKey == key)
        return;
    PreviewSources *sources = previews();
    if (m_previewKey.isEmpty()) {
        sources->players.append(this);
        for (const auto signal : {&StreamPlayer::stateChanged, &StreamPlayer::videoSinkChanged,
                                  &StreamPlayer::hiddenChanged})
            connect(this, signal, sources, &PreviewSources::changed);
    } else if (key.isEmpty()) {
        sources->players.removeOne(this);
        disconnect(this, nullptr, sources, nullptr);
    }
    m_previewKey = key;
    emit previewKeyChanged();
    emit sources->changed();
}

void StreamPlayer::setVideoSink(QVideoSink *sink)
{
    if (m_pendingSink == sink)
        return;
    m_pendingSink = sink;
    if (m_session) {
        QMutexLocker lock(&m_session->sinkMutex);
        m_session->sink = sink;
    }
    emit videoSinkChanged();
}

qint64 StreamPlayer::framesDecoded() const
{
    return m_session ? m_session->framesDecoded.load() : 0;
}

bool StreamPlayer::waitForWorkers(int timeoutMs)
{
    const QDeadlineTimer deadline(timeoutMs);
    while (g_liveWorkers.load() > 0 && !deadline.hasExpired())
        QThread::msleep(20);
    return g_liveWorkers.load() == 0;
}

void StreamPlayer::setLoop(bool loop)
{
    if (m_loop == loop)
        return;
    m_loop = loop;
    if (m_session)
        m_session->loop.store(loop);
    emit loopChanged();
}

void StreamPlayer::setRetryOnError(bool v)
{
    if (m_retryOnError == v)
        return;
    m_retryOnError = v;
    if (m_session)
        m_session->retryOnError.store(v);
    emit retryOnErrorChanged();
}

void StreamPlayer::setSpeed(double speed)
{
    speed = qBound(0.25, speed, 64.0);
    if (qFuzzyCompare(m_speed, speed))
        return;
    m_speed = speed;
    if (m_session)
        m_session->speed.store(speed);
    if (m_speedListener)
        m_speedListener(speed);
    emit speedChanged();
}

void StreamPlayer::setSpeedListener(std::function<void(double)> listener)
{
    m_speedListener = std::move(listener);
    if (m_speedListener)
        m_speedListener(m_speed);
}

void StreamPlayer::setPicType(int picType)
{
    if (picType == m_picType)
        return;
    m_picType = picType;
    emit picTypeChanged();
}

void StreamPlayer::setEncryptInfo(const QVariantMap &info)
{
    if (info == m_encryptInfo)
        return;
    m_encryptInfo = info;
    emit encryptInfoChanged();
}

void StreamPlayer::start()
{
    if (m_source.isEmpty() && !m_pendingReader)
        return;
    stop();
    setEncryptInfo({});
    setPicType(0);
    setAuthKind(0); // a new attempt, asked for
    m_connectionRefused = false;

    auto s = std::make_shared<Session>();
    s->player = this;
    s->source = m_source;
    s->readPacket = m_pendingReader;
    s->forcedFormat = m_pendingFormat;
    s->logName = !s->readPacket ? QLatin1Char('"') + redacted(m_source) + QLatin1Char('"')
               : !m_pendingLabel.isEmpty() ? m_pendingLabel
               : QStringLiteral("native %1 stream").arg(m_pendingFormat.isEmpty() ? QStringLiteral("video") : m_pendingFormat);
    s->expectedSize = m_expectedSize;
    s->viewRotation.store(m_viewRotation);
    s->background.store(m_background);
    s->hidden.store(m_hidden);
    s->loop.store(m_loop);
    s->retryOnError.store(m_retryOnError);
    s->speed.store(m_speed);
    if (!m_audioRing)
        m_audioRing = std::make_shared<AudioRing>(chooseAudioFormat());
    s->audioRing = m_audioRing;
    s->audioEnabled.store(m_audioEnabled);
    if (m_sideAudio)
        m_sideAudio->attach(s);
    {
        QMutexLocker lock(&s->sinkMutex);
        s->sink = m_pendingSink;
    }
    m_session = s;
    // Adopt the pending source's teardown as the running session's teardown, so the
    // stop() above (which tears down the previous session) doesn't kill this source.
    m_activeStop = std::move(m_pendingStop);
    m_pendingStop = nullptr;
    applyState(State::Connecting, QString());
    qCDebug(lcMedia).noquote() << "stream start" << s->logName
                               + (m_background ? QStringLiteral(" (background)") : QString())
                               + (m_hidden ? QStringLiteral(" (window hidden)") : QString());
    ++g_liveWorkers;
    std::thread(runWorker, s).detach();
}

void StreamPlayer::stop()
{
    // Unblock and tear down the running session's custom packet source (native
    // Baichuan). Its read() may be blocking the decode worker; this wakes it so
    // avformat unwinds. The pending (not-yet-started) source is left untouched.
    if (m_activeStop) {
        m_activeStop();
        m_activeStop = nullptr;
    }
    applyHasAudio(false); // the next session reports its own track
    if (!m_session)
        return;
    {
        QMutexLocker lock(&m_session->backMutex);
        m_session->player = nullptr; // stale callbacks become no-ops
    }
    m_session->abort.store(true);
    m_session.reset();
    if (m_recording) {
        m_recording = false;
        emit recordingChanged();
    }
    if (m_state != State::Idle)
        applyState(State::Stopped, QString());
}

void StreamPlayer::setAudioEnabled(bool on)
{
    if (m_audioEnabled == on)
        return;
    m_audioEnabled = on;
    if (m_session)
        m_session->audioEnabled.store(on);
    updateAudioOutput();
    emit audioEnabledChanged();
}

void StreamPlayer::setAuthKind(int kind)
{
    if (m_authKind == kind)
        return;
    m_authKind = kind;
    emit authRejectedChanged();
}

void StreamPlayer::applyAuthFromWorker(const Session *session, int kind)
{
    if (m_session.get() != session)
        return;
    setAuthKind(kind);
}

void StreamPlayer::rejectForLogin(int kind)
{
    stop();
    setAuthKind(kind);
    QString why;
    switch (kind) {
    case streamretry::AuthLocked: why = QStringLiteral("the device refused this login as locked"); break;
    case streamretry::AuthDenied: why = QStringLiteral("the device denied this login"); break;
    case streamretry::AuthRefused: why = QStringLiteral("the device keeps refusing this login"); break;
    default: why = QStringLiteral("the device rejected this login"); break;
    }
    applyState(State::Error, QStringLiteral("not opened: ") + why);
}

void StreamPlayer::applyHasAudio(bool hasAudio)
{
    if (m_hasAudio == hasAudio)
        return;
    m_hasAudio = hasAudio;
    updateAudioOutput();
    emit hasAudioChanged();
}

void StreamPlayer::updateAudioOutput()
{
    const bool want = m_audioEnabled && m_hasAudio && m_audioRing;
    if (want && !m_audioSink) {
        m_audioRing->clear(); // start from live audio, not whatever queued earlier
        m_audioSink = new QAudioSink(QMediaDevices::defaultAudioOutput(), m_audioRing->format, this);
        m_audioSink->setBufferSize(m_audioRing->format.bytesForDuration(150000));
        m_audioDevice = new AudioPullDevice(m_audioRing, this);
        m_audioDevice->open(QIODevice::ReadOnly);
        m_audioSink->start(m_audioDevice);
        qCInfo(lcMedia) << "audio output on:" << m_audioRing->format.sampleRate() << "Hz"
                        << m_audioRing->format.channelCount() << "ch, state" << m_audioSink->state()
                        << m_audioSink->error();
    } else if (!want && m_audioSink) {
        m_audioSink->stop();
        delete m_audioSink;
        m_audioSink = nullptr;
        delete m_audioDevice;
        m_audioDevice = nullptr;
        qCInfo(lcMedia) << "audio output off";
    }
}

void StreamPlayer::applyState(State state, const QString &error)
{
    if (m_errorString != error) {
        m_errorString = error;
        emit errorStringChanged();
    }
    if (m_state != state) {
        m_state = state;
        emit stateChanged();
    }
}

} // namespace rl
