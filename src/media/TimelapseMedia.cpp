#include "TimelapseMedia.h"

#include "core/Log.h"
#include "media/ClipExporter.h"
#include "media/StreamPlayer.h"

#include <QFile>
#include <QVector>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/imgutils.h>
#include <libavutil/mem.h>
#include <libswscale/swscale.h>
}

namespace rl::timelapse {

namespace {

QString averr(int rc)
{
    char buf[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(rc, buf, sizeof buf);
    return QString::fromUtf8(buf);
}

struct Mp4Writer {
    AVFormatContext *oc = nullptr;
    AVStream *st = nullptr;
    bool header = false;

    bool open(const QString &path, const BcMediaParser::VideoFrame &f, QString *error)
    {
        const bool hevc = f.codec == BcMediaParser::Codec::H265;
        const QByteArray ps = ClipExporter::parameterSetsOf(f.annexB, hevc);
        if (ps.isEmpty())
            return false; // wait for a key frame that carries its parameter sets
        const QSize size = ClipExporter::codedSizeOf(f.annexB, hevc);
        const QByteArray p = path.toUtf8();
        StreamPlayer::routeFfmpegLogs();
        int rc = avformat_alloc_output_context2(&oc, nullptr, "mp4", p.constData());
        if (rc < 0 || !oc) {
            *error = QStringLiteral("mp4 muxer: %1").arg(averr(rc));
            return false;
        }
        st = avformat_new_stream(oc, nullptr);
        if (!st) {
            *error = QStringLiteral("mp4 muxer: no stream");
            return false;
        }
        st->time_base = AVRational{1, 1000};
        AVCodecParameters *par = st->codecpar;
        par->codec_type = AVMEDIA_TYPE_VIDEO;
        par->codec_id = hevc ? AV_CODEC_ID_HEVC : AV_CODEC_ID_H264;
        par->width = size.width();
        par->height = size.height();
        par->extradata = static_cast<uint8_t *>(av_mallocz(ps.size() + AV_INPUT_BUFFER_PADDING_SIZE));
        memcpy(par->extradata, ps.constData(), ps.size());
        par->extradata_size = ps.size();
        rc = avio_open(&oc->pb, p.constData(), AVIO_FLAG_WRITE);
        if (rc < 0) {
            *error = QStringLiteral("cannot write %1: %2").arg(path, averr(rc));
            return false;
        }
        rc = avformat_write_header(oc, nullptr);
        if (rc < 0) {
            *error = QStringLiteral("mp4 header: %1").arg(averr(rc));
            return false;
        }
        header = true;
        return true;
    }

    bool write(const BcMediaParser::VideoFrame &f, qint64 ms, QString *error)
    {
        AVPacket *pkt = av_packet_alloc();
        if (!pkt || av_new_packet(pkt, f.annexB.size()) < 0) {
            av_packet_free(&pkt);
            *error = QStringLiteral("out of memory");
            return false;
        }
        memcpy(pkt->data, f.annexB.constData(), f.annexB.size());
        pkt->stream_index = st->index;
        pkt->pts = pkt->dts = av_rescale_q(ms, AVRational{1, 1000}, st->time_base);
        if (f.keyFrame)
            pkt->flags |= AV_PKT_FLAG_KEY;
        const int rc = av_write_frame(oc, pkt);
        av_packet_free(&pkt);
        if (rc < 0) {
            *error = QStringLiteral("write: %1").arg(averr(rc));
            return false;
        }
        return true;
    }

    void close()
    {
        if (!oc)
            return;
        if (header)
            av_write_trailer(oc);
        if (oc->pb)
            avio_closep(&oc->pb);
        avformat_free_context(oc);
        oc = nullptr;
    }
};

} // namespace

bool muxBcMediaToMp4(const QString &in, const QString &out, int frameRate, QString *error)
{
    QFile f(in);
    if (!f.open(QIODevice::ReadOnly)) {
        *error = f.errorString();
        return false;
    }
    const qint64 stepMs = 1000 / qMax(1, frameRate);
    Mp4Writer w;
    BcMediaParser parser;
    qint64 frames = 0;
    qint64 ms = 0;
    bool failed = false;
    parser.onVideo = [&](const BcMediaParser::VideoFrame &v) {
        if (failed)
            return;
        if (!w.header) {
            if (!v.keyFrame)
                return;
            if (!w.open(out, v, error)) {
                failed = !error->isEmpty();
                return;
            }
        }
        if (!w.write(v, ms, error)) {
            failed = true;
            return;
        }
        ms += stepMs;
        ++frames;
    };
    while (!f.atEnd() && !failed)
        parser.append(f.read(1 << 20));
    w.close();
    if (failed || frames == 0) {
        if (error->isEmpty())
            *error = QStringLiteral("no video in the downloaded file");
        QFile::remove(out);
        return false;
    }
    qCInfo(lcMedia) << "time lapse: muxed" << frames << "frames at" << frameRate << "fps ->" << out;
    return true;
}

bool concatMp4(const QStringList &in, const QString &out, QString *error)
{
    StreamPlayer::routeFfmpegLogs();
    const QByteArray p = out.toUtf8();
    AVFormatContext *oc = nullptr;
    int rc = avformat_alloc_output_context2(&oc, nullptr, "mp4", p.constData());
    if (rc < 0 || !oc) {
        *error = QStringLiteral("mp4 muxer: %1").arg(averr(rc));
        return false;
    }
    AVStream *ost = nullptr;
    bool ok = true;
    qint64 offset = 0; // in ost->time_base after the header
    AVRational inTb{1, 1000};
    for (int i = 0; i < in.size() && ok; ++i) {
        AVFormatContext *ic = nullptr;
        const QByteArray ip = in.at(i).toUtf8();
        rc = avformat_open_input(&ic, ip.constData(), nullptr, nullptr);
        if (rc < 0 || avformat_find_stream_info(ic, nullptr) < 0) {
            *error = QStringLiteral("cannot read %1: %2").arg(in.at(i), averr(rc));
            avformat_close_input(&ic);
            ok = false;
            break;
        }
        const int vi = av_find_best_stream(ic, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
        if (vi < 0) {
            *error = QStringLiteral("no video in %1").arg(in.at(i));
            avformat_close_input(&ic);
            ok = false;
            break;
        }
        AVStream *ist = ic->streams[vi];
        if (!ost) {
            ost = avformat_new_stream(oc, nullptr);
            if (!ost || avcodec_parameters_copy(ost->codecpar, ist->codecpar) < 0) {
                *error = QStringLiteral("mp4 muxer: no stream");
                avformat_close_input(&ic);
                ok = false;
                break;
            }
            ost->codecpar->codec_tag = 0;
            ost->time_base = ist->time_base;
            inTb = ist->time_base;
            rc = avio_open(&oc->pb, p.constData(), AVIO_FLAG_WRITE);
            if (rc >= 0)
                rc = avformat_write_header(oc, nullptr);
            if (rc < 0) {
                *error = QStringLiteral("cannot write %1: %2").arg(out, averr(rc));
                avformat_close_input(&ic);
                ok = false;
                break;
            }
        }
        AVPacket *pkt = av_packet_alloc();
        qint64 first = AV_NOPTS_VALUE;
        qint64 last = 0;
        qint64 lastDur = 0;
        while (ok && av_read_frame(ic, pkt) >= 0) {
            if (pkt->stream_index == vi) {
                av_packet_rescale_ts(pkt, ist->time_base, ost->time_base);
                if (first == AV_NOPTS_VALUE)
                    first = pkt->dts != AV_NOPTS_VALUE ? pkt->dts : pkt->pts;
                if (pkt->pts != AV_NOPTS_VALUE)
                    pkt->pts += offset - first;
                if (pkt->dts != AV_NOPTS_VALUE) {
                    pkt->dts += offset - first;
                    last = qMax(last, pkt->dts);
                }
                lastDur = pkt->duration;
                pkt->stream_index = ost->index;
                pkt->pos = -1;
                if (av_interleaved_write_frame(oc, pkt) < 0) {
                    *error = QStringLiteral("write failed");
                    ok = false;
                }
            }
            av_packet_unref(pkt);
        }
        av_packet_free(&pkt);
        offset = last + qMax<qint64>(1, lastDur);
        avformat_close_input(&ic);
    }
    Q_UNUSED(inTb);
    if (oc->pb) {
        if (ok)
            av_write_trailer(oc);
        avio_closep(&oc->pb);
    }
    avformat_free_context(oc);
    if (!ok || !ost) {
        if (error->isEmpty())
            *error = QStringLiteral("nothing to save");
        QFile::remove(out);
        return false;
    }
    return true;
}

QImage decodeKeyFrame(const BcMediaParser::VideoFrame &frame)
{
    const AVCodecID id = frame.codec == BcMediaParser::Codec::H265 ? AV_CODEC_ID_HEVC : AV_CODEC_ID_H264;
    const AVCodec *codec = avcodec_find_decoder(id);
    if (!codec)
        return {};
    AVCodecContext *cc = avcodec_alloc_context3(codec);
    if (!cc || avcodec_open2(cc, codec, nullptr) < 0) {
        avcodec_free_context(&cc);
        return {};
    }
    QImage img;
    AVPacket *pkt = av_packet_alloc();
    AVFrame *fr = av_frame_alloc();
    if (pkt && fr && av_new_packet(pkt, frame.annexB.size()) >= 0) {
        memcpy(pkt->data, frame.annexB.constData(), frame.annexB.size());
        pkt->flags |= AV_PKT_FLAG_KEY;
        int rc = avcodec_send_packet(cc, pkt);
        if (rc >= 0)
            avcodec_send_packet(cc, nullptr); // drain: one frame in, one out
        if (rc >= 0 && avcodec_receive_frame(cc, fr) >= 0 && fr->width > 0 && fr->height > 0) {
            SwsContext *sws = sws_getContext(fr->width, fr->height, AVPixelFormat(fr->format), fr->width,
                                             fr->height, AV_PIX_FMT_RGB32, SWS_BILINEAR, nullptr, nullptr,
                                             nullptr);
            if (sws) {
                img = QImage(fr->width, fr->height, QImage::Format_RGB32);
                uint8_t *dst[4] = {img.bits(), nullptr, nullptr, nullptr};
                int dstStride[4] = {int(img.bytesPerLine()), 0, 0, 0};
                sws_scale(sws, fr->data, fr->linesize, 0, fr->height, dst, dstStride);
                sws_freeContext(sws);
            }
        }
    }
    av_frame_free(&fr);
    av_packet_free(&pkt);
    avcodec_free_context(&cc);
    return img;
}

} // namespace rl::timelapse
