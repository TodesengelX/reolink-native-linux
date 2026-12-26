#pragma once

#include "media/BcMediaParser.h"
#include "protocol/BcCrypto.h"
#include "protocol/BaichuanReplayV2.h"

#include <QByteArray>
#include <QList>
#include <QMutex>
#include <QString>
#include <QWaitCondition>

#include <atomic>
#include <functional>
#include <memory>
#include <thread>

class QTcpSocket;

// Native Reolink "Baichuan" (BC, TCP 9000) client — the only transport that
// streams the HEVC main stream in real time for both live and recorded
// playback (HTTP-FLV is H.264-only on NVR firmware and the cmd=Download
// endpoint is throttled below realtime).
// Runs its network loop on a detached worker thread and exposes a blocking
// read() that yields a raw H.264/H.265 Annex-B elementary stream, designed to
// back a libavformat AVIOContext so StreamPlayer's existing decode path is
// reused as-is.
// Framing/crypto from the documented wire format + MIT
// reolink_aio / reolink-aio-ts; the recorded-playback command flow (search
// cmd 14 -> list cmd 15 -> replay cmd 5, with cmd 93 keep-alive)
// reverse-engineered against an RLN8-410. No AGPL neolink code.
namespace rl {

class BaichuanClient
{
public:
    struct Params {
        QString host;
        int port = 9000;
        QString username;
        QString password;
        int channel = 0;
        QString uid;                    // camera UID (from GetChannelstatus)
        bool mainStream = true;
        // Live only: the stream index to open instead of main/sub (2
        // mobileStream, 4 externStream: a dual-lens camera's second lens
        // behind an NVR). -1 = from mainStream (0 main, 1 sub).
        int streamType = -1;
        qint64 startEpoch = 0;          // 0 => live preview; else recorded playback from here
        // Recorded playback of encrypted files (RecEncCfg): an accepted
        // encryption code, sent as 508 RecDecKey on this connection before
        // the by-time request. Empty = none.
        QString decryptCode;
        QString decryptFileName;
        // The camera's own SD card through its Home Hub / NVR (host
        // <replayIpcVersion> bit 0). Cmd 5 by file name, cmd 7 to close, each
        // led by an <Extension><channelId>. sdFiles = that day's SD search,
        // in time order.
        struct SdFile {
            QString name;
            qint64 start = 0; // POSIX seconds, as the search's segments
            qint64 end = 0;
        };
        bool sdRecord = false;
        QList<SdFile> sdFiles;
        // Recorded playback by time V2 (wire 381/382/383, BaichuanReplayV2.h)
        // instead of 143 (or of cmd 5 in SD mode): the device reports it.
        // replayFiles = the page's playable files, in this client's (device)
        // epochs; replayUid = the <uid> to send (a Home Hub's camera only).
        bool replayV2 = false;
        QList<bcreplay::Span> replayFiles;
        QString replayUid;
        // V2 only: a dual-lens camera's second lens in the same request (-1 =
        // none) with its own playing files. Its frames come out of
        // readSecond(), split from the first lens's by the media
        // <Extension>'s <streamType> (seen on an RLN8-410).
        int secondStreamType = -1;
        QList<bcreplay::Span> secondFiles;
        // V2 only: the Event History player's one event (bcreplay::Clip,
        // device epochs) instead of replayFiles, with its <logicChnBitmap>.
        bcreplay::Clip clip;
        quint64 logicChnBitmap = 0;
    };

    explicit BaichuanClient(Params params);
    ~BaichuanClient();

    // Receive the stream's AAC audio (ADTS frames), on the worker thread. Set
    // before start(). Without one, audio is dropped as before. An empty array
    // stands for a frame in a format we can't play (ADPCM).
    void setAudioSink(std::function<void(const QByteArray &adts)> sink) { m_audioSink = std::move(sink); }

    // Spawn the worker (connect + login + start the stream). Non-blocking.
    void start();
    // Signal the worker to stop and unblock any pending read(). Never joins on the
    // caller thread.
    void stop();

    // Seek an active recorded-playback session to a new instant, in place (reissues
    // the by-time command on the same connection — no reconnect/re-login). Returns
    // false if the session has already ended (caller should start a fresh one).
    bool seek(qint64 startEpoch);
    // True from seek() until the first frame of the new position is delivered,
    // so the UI can hold the playhead instead of running ahead of the picture.
    bool seeking() const { return m_seeking.load(); }
    // The recording time (POSIX seconds, request clock) of the latest I-frame
    // played, 0 before one: the UI's playhead follows it.
    qint64 playTime() const { return m_playTime.load(); }
    // Recorded-playback speed (1 = real time; 0 = unpaced, as fast as the
    // device sends, for exporting); takes effect on the next frame.
    void setSpeed(double speed) { m_speed.store(speed >= 0 ? speed : 1.0); }
    // V2: the playable files changed (filter, another day loaded).
    void setReplayFiles(const QList<bcreplay::Span> &files);
    void setSecondReplayFiles(const QList<bcreplay::Span> &files);
    // The second lens's Annex-B, like read(). detachSecond() drops it from
    // then on (its player went away), so the first lens never waits on it.
    int readSecond(unsigned char *buf, int size);
    void detachSecond();
    // Hand each video frame to `sink` (on the worker thread) instead of queueing
    // it for read(). Set before start(). Used by ClipExporter.
    void setFrameSink(std::function<void(const BcMediaParser::VideoFrame &)> sink)
    {
        m_frameSink = std::move(sink);
    }
    // A 431 to the playback request (error 1105): the recording is encrypted
    // with a code this connection hasn't given. `handler` gets the reply's
    // <RecordPrompt> {prompt, fileName} on the worker thread, just before the
    // stream ends. Set before start().
    void setEncryptedHandler(std::function<void(const QString &prompt, const QString &fileName)> handler)
    {
        m_encryptedHandler = std::move(handler);
    }
    // The frames' TLV picture type (AiTlvParser::Frame::picType), on the
    // worker thread: once from the first frame that carries TLV data, then
    // whenever it changes. Set before start(). Costs a TLV parse per frame,
    // so only set it where a fisheye picture is possible.
    void setPicTypeHandler(std::function<void(int picType)> handler) { m_picTypeHandler = std::move(handler); }
    // True once the device refused playback with 431.
    bool encrypted() const { return m_encrypted.load(); }

    // The worker has stopped producing (stream ended, connection lost or stop()).
    bool finished();

    // Blocking read of decoded Annex-B bytes (for an AVIOContext read callback).
    // Returns the number of bytes written, 0 on clean end, or <0 on abort/error:
    // AVERROR_HTTP_UNAUTHORIZED when the device rejected the password
    // (401/414/419), streamretry::kLoginLocked when it refused the login as
    // locked (407), else AVERROR_EOF.
    int read(unsigned char *buf, int size);

    // "h264" / "hevc" once known (after the first frame); empty until then.
    QString ffmpegFormat();

private:
    void run();                                    // worker entry
    bool connectAndLogin(QTcpSocket &sock, QByteArray &aesKey);
    bool startStream(QTcpSocket &sock, const QByteArray &aesKey);
    bool sendPlayback(QTcpSocket &sock, const QByteArray &aesKey, qint64 startEpoch, bool reopen = false);
    // SD mode (Params::sdRecord): close the open file (cmd 7), then open the
    // one holding startEpoch (cmd 5). Returns the file's index, -1 if none.
    int sendSdPlayback(QTcpSocket &sock, const QByteArray &aesKey, qint64 startEpoch);
    void sendSdClose(QTcpSocket &sock, const QByteArray &aesKey);
    // V2: 381 when nothing is open (or `reopen`, after a 382), else 383.
    bool sendReplayV2(QTcpSocket &sock, const QByteArray &aesKey, qint64 startEpoch, bool reopen);
    void sendReplayV2Close(QTcpSocket &sock, const QByteArray &aesKey);
    void pumpMedia(QTcpSocket &sock, const QByteArray &aesKey, quint16 streamMsgNum);
    void pushAnnexB(const QByteArray &bytes);
    void sendDecryptKey(QTcpSocket &sock, const QByteArray &aesKey, QByteArray &netBuf);

    Params m_p;
    std::thread m_thread;
    std::atomic<bool> m_abort{false};
    std::function<void(const QByteArray &)> m_audioSink;
    std::function<void(const BcMediaParser::VideoFrame &)> m_frameSink;
    std::function<void(const QString &, const QString &)> m_encryptedHandler;
    std::function<void(int)> m_picTypeHandler;
    std::atomic<bool> m_encrypted{false};
    std::atomic<int> m_loginRejected{0}; // see read(); 0 = not refused

    QMutex m_mutex;
    QWaitCondition m_cond;
    QByteArray m_ring;        // decoded Annex-B awaiting the reader
    QByteArray m_ring2;       // the second lens's, for readSecond()
    bool m_secondDetached = false;
    void pushSecond(const QByteArray &bytes);
    bool m_finished = false;  // worker done producing
    qint64 m_seekEpoch = 0;   // pending in-place seek target (0 = none)
    std::atomic<bool> m_seeking{false};
    std::atomic<qint64> m_playTime{0};
    std::atomic<double> m_speed{1.0};
    QString m_format;         // "h264"/"hevc", guarded by m_mutex
    bool m_started = false;
    QByteArray m_loginTail;   // socket bytes buffered past the login reply
    QByteArray m_streamTail;  // socket bytes buffered past the stream-start reply
    bc::Cipher m_cipher = bc::Cipher::Aes; // what the device chose at login
    int m_sdFile = -1;        // SD mode: index of the open sdFiles entry
    bool m_v2Open = false;    // V2: a 381 is open on this connection
    int m_v2Opens = 0;        // V2: requests sent (seq = time() + this)
};

} // namespace rl
