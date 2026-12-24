#include "AudioFileCodec.h"

#include <QFile>
#include <QTemporaryDir>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
}

#include <memory>

namespace rl::audiofile {

namespace {

QString avErr(int code)
{
    char buf[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(code, buf, sizeof buf);
    return QString::fromUtf8(buf);
}

struct FmtIn { void operator()(AVFormatContext *c) const { avformat_close_input(&c); } };
struct Codec { void operator()(AVCodecContext *c) const { avcodec_free_context(&c); } };
struct Swr { void operator()(SwrContext *c) const { swr_free(&c); } };
struct Frame { void operator()(AVFrame *f) const { av_frame_free(&f); } };
struct Packet { void operator()(AVPacket *p) const { av_packet_free(&p); } };

constexpr int kStep[89] = {
    7,     8,     9,     10,    11,    12,    13,    14,    16,    17,    19,    21,    23,
    25,    28,    31,    34,    37,    41,    45,    50,    55,    60,    66,    73,    80,
    88,    97,    107,   118,   130,   143,   157,   173,   190,   209,   230,   253,   279,
    307,   337,   371,   408,   449,   494,   544,   598,   658,   724,   796,   876,   963,
    1060,  1166,  1282,  1411,  1552,  1707,  1878,  2066,  2272,  2499,  2749,  3024,  3327,
    3660,  4026,  4428,  4871,  5358,  5894,  6484,  7132,  7845,  8630,  9493,  10442, 11487,
    12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
constexpr int kIndex[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};

} // namespace

bool decodeToPcm(const QString &path, QByteArray *pcm, QString *error)
{
    pcm->clear();
    AVFormatContext *rawFmt = nullptr;
    int rc = avformat_open_input(&rawFmt, QFile::encodeName(path).constData(), nullptr, nullptr);
    if (rc < 0) {
        *error = avErr(rc);
        return false;
    }
    std::unique_ptr<AVFormatContext, FmtIn> fmt(rawFmt);
    if ((rc = avformat_find_stream_info(fmt.get(), nullptr)) < 0) {
        *error = avErr(rc);
        return false;
    }
    const AVCodec *dec = nullptr;
    const int si = av_find_best_stream(fmt.get(), AVMEDIA_TYPE_AUDIO, -1, -1, &dec, 0);
    if (si < 0 || !dec) {
        *error = QStringLiteral("no audio stream");
        return false;
    }
    std::unique_ptr<AVCodecContext, Codec> ctx(avcodec_alloc_context3(dec));
    if (!ctx || avcodec_parameters_to_context(ctx.get(), fmt->streams[si]->codecpar) < 0
        || (rc = avcodec_open2(ctx.get(), dec, nullptr)) < 0) {
        *error = rc < 0 ? avErr(rc) : QStringLiteral("decoder setup failed");
        return false;
    }
    if (ctx->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC)
        av_channel_layout_default(&ctx->ch_layout, ctx->ch_layout.nb_channels);
    AVChannelLayout mono = AV_CHANNEL_LAYOUT_MONO;
    SwrContext *rawSwr = nullptr;
    if (swr_alloc_set_opts2(&rawSwr, &mono, AV_SAMPLE_FMT_S16, kSampleRate, &ctx->ch_layout,
                            ctx->sample_fmt, ctx->sample_rate, 0, nullptr) < 0
        || swr_init(rawSwr) < 0) {
        swr_free(&rawSwr);
        *error = QStringLiteral("resampler setup failed");
        return false;
    }
    std::unique_ptr<SwrContext, Swr> swr(rawSwr);
    std::unique_ptr<AVPacket, Packet> pkt(av_packet_alloc());
    std::unique_ptr<AVFrame, Frame> frame(av_frame_alloc());
    auto convert = [&](const AVFrame *f) {
        const int inSamples = f ? f->nb_samples : 0;
        const int out = swr_get_out_samples(swr.get(), inSamples);
        if (out <= 0)
            return;
        const qsizetype at = pcm->size();
        pcm->resize(at + qsizetype(out) * 2);
        uint8_t *dst = reinterpret_cast<uint8_t *>(pcm->data() + at);
        const int got = swr_convert(swr.get(), &dst, out,
                                    f ? const_cast<const uint8_t **>(f->extended_data) : nullptr,
                                    inSamples);
        pcm->resize(at + qsizetype(qMax(got, 0)) * 2);
    };
    auto drain = [&]() {
        while (avcodec_receive_frame(ctx.get(), frame.get()) >= 0) {
            convert(frame.get());
            av_frame_unref(frame.get());
        }
    };
    while (av_read_frame(fmt.get(), pkt.get()) >= 0) {
        if (pkt->stream_index == si && avcodec_send_packet(ctx.get(), pkt.get()) >= 0)
            drain();
        av_packet_unref(pkt.get());
    }
    avcodec_send_packet(ctx.get(), nullptr);
    drain();
    convert(nullptr); // the resampler's tail
    if (pcm->isEmpty()) {
        *error = QStringLiteral("no audio decoded");
        return false;
    }
    return true;
}

void adpcmEncodeBlock(const qint16 *in, int samples, int &valpred, int &index, QByteArray &out)
{
    int step = kStep[index];
    bool high = true;
    int buffer = 0;
    for (int i = 0; i < samples; ++i) {
        int diff = int(in[i]) - valpred;
        const int sign = diff < 0 ? 8 : 0;
        if (sign)
            diff = -diff;
        int delta = 0;
        int vpdiff = step >> 3;
        if (diff >= step) {
            delta = 4;
            diff -= step;
            vpdiff += step;
        }
        step >>= 1;
        if (diff >= step) {
            delta |= 2;
            diff -= step;
            vpdiff += step;
        }
        step >>= 1;
        if (diff >= step) {
            delta |= 1;
            vpdiff += step;
        }
        valpred = sign ? qMax(valpred - vpdiff, -32768) : qMin(valpred + vpdiff, 32767);
        delta |= sign;
        index = qBound(0, index + kIndex[delta], 88);
        step = kStep[index];
        if (high)
            buffer = (delta << 4) & 0xf0;
        else
            out.append(char((delta & 0x0f) | buffer));
        high = !high;
    }
}

QByteArray adpcmEncode(const QByteArray &pcm)
{
    constexpr int kBlock = 2048; // fread(…, 0x800): 1024 samples per call
    QByteArray out;
    int valpred = 0; // The caller's state, zeroed before the loop
    int index = 0;
    for (qsizetype at = 0; at + kBlock <= pcm.size(); at += kBlock)
        adpcmEncodeBlock(reinterpret_cast<const qint16 *>(pcm.constData() + at), kBlock / 2,
                         valpred, index, out);
    return out;
}

bool aacEncode(const QByteArray &pcm, QByteArray *aac, QString *error)
{
    aac->clear();
    QTemporaryDir dir;
    if (!dir.isValid()) {
        *error = QStringLiteral("no temporary folder");
        return false;
    }
    const QByteArray outPath = QFile::encodeName(dir.filePath(QStringLiteral("reply.aac")));
    AVFormatContext *rawOut = nullptr;
    int rc = avformat_alloc_output_context2(&rawOut, nullptr, nullptr, outPath.constData());
    if (rc < 0 || !rawOut) {
        *error = avErr(rc);
        return false;
    }
    auto closeOut = [](AVFormatContext *c) {
        if (c->pb)
            avio_closep(&c->pb);
        avformat_free_context(c);
    };
    std::unique_ptr<AVFormatContext, decltype(closeOut)> out(rawOut, closeOut);
    const AVCodec *enc = avcodec_find_encoder(out->oformat->audio_codec);
    if (!enc) {
        *error = QStringLiteral("no AAC encoder");
        return false;
    }
    std::unique_ptr<AVCodecContext, Codec> ctx(avcodec_alloc_context3(enc));
    ctx->sample_rate = kSampleRate;
    av_channel_layout_default(&ctx->ch_layout, 1);
    ctx->sample_fmt = AV_SAMPLE_FMT_FLTP;
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(61, 13, 100) // FFmpeg 7.1
    const void *fmts = nullptr;
    int nFmts = 0;
    if (avcodec_get_supported_config(ctx.get(), enc, AV_CODEC_CONFIG_SAMPLE_FORMAT, 0, &fmts, &nFmts) >= 0
        && fmts && nFmts > 0)
        ctx->sample_fmt = static_cast<const AVSampleFormat *>(fmts)[0];
#else
    if (enc->sample_fmts)
        ctx->sample_fmt = enc->sample_fmts[0];
#endif
    ctx->bit_rate = 32768;
    ctx->time_base = AVRational{1, kSampleRate};
    if (out->oformat->flags & AVFMT_GLOBALHEADER)
        ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    if ((rc = avcodec_open2(ctx.get(), enc, nullptr)) < 0) {
        *error = avErr(rc);
        return false;
    }
    AVStream *st = avformat_new_stream(out.get(), nullptr);
    if (!st || avcodec_parameters_from_context(st->codecpar, ctx.get()) < 0) {
        *error = QStringLiteral("stream setup failed");
        return false;
    }
    st->time_base = ctx->time_base;
    if ((rc = avio_open(&out->pb, outPath.constData(), AVIO_FLAG_WRITE)) < 0
        || (rc = avformat_write_header(out.get(), nullptr)) < 0) {
        *error = avErr(rc);
        return false;
    }
    AVChannelLayout mono = AV_CHANNEL_LAYOUT_MONO;
    SwrContext *rawSwr = nullptr;
    if (swr_alloc_set_opts2(&rawSwr, &ctx->ch_layout, ctx->sample_fmt, kSampleRate, &mono,
                            AV_SAMPLE_FMT_S16, kSampleRate, 0, nullptr) < 0
        || swr_init(rawSwr) < 0) {
        swr_free(&rawSwr);
        *error = QStringLiteral("resampler setup failed");
        return false;
    }
    std::unique_ptr<SwrContext, Swr> swr(rawSwr);
    std::unique_ptr<AVFrame, Frame> frame(av_frame_alloc());
    std::unique_ptr<AVPacket, Packet> pkt(av_packet_alloc());
    const int frameSize = ctx->frame_size > 0 ? ctx->frame_size : 1024;
    auto writePackets = [&]() {
        while (avcodec_receive_packet(ctx.get(), pkt.get()) >= 0) {
            av_packet_rescale_ts(pkt.get(), ctx->time_base, st->time_base);
            pkt->stream_index = st->index;
            av_interleaved_write_frame(out.get(), pkt.get());
        }
    };
    const int total = int(pcm.size() / 2);
    for (int at = 0; at < total; at += frameSize) {
        const int n = qMin(frameSize, total - at);
        frame->nb_samples = n;
        frame->format = ctx->sample_fmt;
        av_channel_layout_copy(&frame->ch_layout, &ctx->ch_layout);
        frame->sample_rate = kSampleRate;
        if (av_frame_get_buffer(frame.get(), 0) < 0) {
            *error = QStringLiteral("frame setup failed");
            return false;
        }
        const uint8_t *src = reinterpret_cast<const uint8_t *>(pcm.constData()) + qsizetype(at) * 2;
        swr_convert(swr.get(), frame->data, n, &src, n);
        frame->pts = at;
        if (avcodec_send_frame(ctx.get(), frame.get()) >= 0)
            writePackets();
        av_frame_unref(frame.get());
    }
    avcodec_send_frame(ctx.get(), nullptr);
    writePackets();
    av_write_trailer(out.get());
    avio_closep(&out->pb);
    QFile f(QString::fromLocal8Bit(outPath));
    if (!f.open(QIODevice::ReadOnly)) {
        *error = QStringLiteral("AAC file missing");
        return false;
    }
    *aac = f.readAll();
    if (aac->isEmpty()) {
        *error = QStringLiteral("no AAC written");
        return false;
    }
    return true;
}

} // namespace rl::audiofile
