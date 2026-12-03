#pragma once

#include <QMutex>
#include <QObject>
#include <QPointer>
#include <QSize>
#include <QString>
#include <QVideoSink>

#include <atomic>
#include <iterator>
#include <functional>
#include <memory>
#include <thread>

class QAudioSink;
class QIODevice;

namespace rl {

class AudioRing; // PCM hand-off from the decode worker to the audio output
class SideAudio; // decodes audio delivered outside the demuxer (Baichuan)

// One live/playback stream: FFmpeg demux + decode on a dedicated worker thread,
// frames delivered to a QML VideoOutput's QVideoSink (NV12/YUV420P upload path —
// DESIGN.md §5: the universal fallback; zero-copy VAAPI arrives with the GPU spike).
//
// Lifetime: the worker shares a heap-allocated Session (below). stop()/destruction
// signal abort and detach — they NEVER join on the GUI thread, so a stalled network
// read or DNS lookup can never freeze the UI. The Session outlives the StreamPlayer
// until the worker drops its reference; a mutex-guarded back-pointer makes stale
// frame/state callbacks safe no-ops after the StreamPlayer is gone.
//
// Sources: rtsp:// (live, TCP, low-latency flags), or any libavformat-openable
// URL/file (used by tests and the "direct stream" device kind).
class StreamPlayer : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString source READ source WRITE setSource NOTIFY sourceChanged)
    // GetEnc-declared display size of the stream being opened (optional). When the
    // decoded frame is this size transposed, the stream was transmitted rotated and
    // is corrected for display. Set alongside `source`; unset ⇒ heuristic fallback.
    Q_PROPERTY(QSize expectedSize READ expectedSize WRITE setExpectedSize NOTIFY expectedSizeChanged)
    // The camera's manual view rotation (degrees clockwise, as Qt 6
    // VideoOutput.orientation). Display ignores it; recordings use it so the
    // saved file is turned the way the camera is shown.
    Q_PROPERTY(int viewRotation READ viewRotation WRITE setViewRotation NOTIFY viewRotationChanged)
    // Kept connected but not on screen (Live View behind another tab): decode
    // only keyframes, so the last picture stays a few seconds fresh at a
    // fraction of the work. Back in the foreground, full decoding resumes at
    // the next keyframe. Recording is unaffected.
    Q_PROPERTY(bool background READ background WRITE setBackground NOTIFY backgroundChanged)
    Q_PROPERTY(QVideoSink *videoSink READ videoSink WRITE setVideoSink NOTIFY videoSinkChanged)
    Q_PROPERTY(State state READ state NOTIFY stateChanged)
    Q_PROPERTY(QString errorString READ errorString NOTIFY errorStringChanged)
    Q_PROPERTY(qint64 framesDecoded READ framesDecoded NOTIFY framesDecodedChanged)
    Q_PROPERTY(bool loop READ loop WRITE setLoop NOTIFY loopChanged)
    Q_PROPERTY(bool retryOnError READ retryOnError WRITE setRetryOnError NOTIFY retryOnErrorChanged)
    // Recorded-playback speed multiplier (1 = real time). Live sources ignore it.
    Q_PROPERTY(double speed READ speed WRITE setSpeed NOTIFY speedChanged)
    Q_PROPERTY(bool recording READ recording NOTIFY recordingChanged)
    // Play the stream's audio track (if it has one). Off by default; the
    // track is still demuxed but not decoded while off.
    Q_PROPERTY(bool audioEnabled READ audioEnabled WRITE setAudioEnabled NOTIFY audioEnabledChanged)
    // True once the running stream is known to carry a decodable audio track.
    Q_PROPERTY(bool hasAudio READ hasAudio NOTIFY hasAudioChanged)

public:
    enum class State { Idle, Connecting, Streaming, Error, Stopped };
    Q_ENUM(State)

    // Shared between the StreamPlayer and its detached worker thread.
    struct Session {
        std::atomic<bool> abort{false};
        std::atomic<bool> loop{false};
        std::atomic<qint64> framesDecoded{0};
        QString source;
        // How log lines name the stream: the quoted URL without credentials,
        // or a packet source's label (native streams have no URL).
        QString logName;
        QSize expectedSize; // declared size for rotation detection (see property)
        std::atomic<int> viewRotation{0}; // manual rotation, clockwise degrees (see property)
        std::atomic<bool> background{false}; // keyframes only (see property)

        // Custom packet source (native Baichuan): when set, the demuxer reads the
        // raw elementary stream via this blocking callback instead of opening a URL.
        // forcedFormat is the libavformat demuxer name ("h264"/"hevc").
        std::function<int(unsigned char *, int)> readPacket;
        QString forcedFormat;

        // Retry on connection error even for non-live sources (playback FLV on a
        // connection-limited NVR often needs a couple of attempts).
        std::atomic<bool> retryOnError{false};

        // Playback speed for file pacing (1 = real time).
        std::atomic<double> speed{1.0};

        // Recording taps this same demux session (DESIGN §5.5): no second stream.
        std::atomic<bool> recordRequested{false};
        std::atomic<bool> recording{false};
        QMutex recMutex;
        QString recPath;

        // Frame/state callbacks marshal to the GUI thread only while the player
        // is alive. backMutex guards `player`; the StreamPlayer destructor nulls
        // it under the lock before detaching, closing the lifetime race.
        QMutex backMutex;
        QPointer<StreamPlayer> player;

        // The sink is owned by QML; delivery hops to the GUI thread where it lives.
        QMutex sinkMutex;
        QPointer<QVideoSink> sink;

        // Audio: decoded + resampled PCM goes into audioRing (read by the
        // GUI-thread QAudioSink) only while audioEnabled.
        std::atomic<bool> audioEnabled{false};
        std::shared_ptr<AudioRing> audioRing;
    };

    explicit StreamPlayer(QObject *parent = nullptr);
    ~StreamPlayer() override;

    QString source() const { return m_source; }
    // Send FFmpeg's own messages (connection failures, decode errors) to the
    // app log instead of straight to stderr, so the log window has them. Cheap
    // and repeatable: Qt Multimedia resets FFmpeg's logging when it loads, so
    // this runs again before FFmpeg is used.
    static void routeFfmpegLogs();

    void setSource(const QString &source);

    QSize expectedSize() const { return m_expectedSize; }
    void setExpectedSize(const QSize &size);
    int viewRotation() const { return m_viewRotation; }
    void setViewRotation(int degrees);
    bool background() const { return m_background; }
    void setBackground(bool on);

    // Drive playback from a blocking packet callback (native Baichuan) instead of a
    // URL. `reader` fills a buffer with elementary-stream bytes (returns count, 0/EOF
    // to end); `format` is the demuxer ("h264"/"hevc"); `onStop` is invoked on
    // stop()/destruction to unblock and tear down the source. Set before start();
    // cleared by setSource(). Not a QML API.
    // `label` names the stream in the log, e.g. "192.168.1.10 ch 2 main (native)".
    void setPacketSource(std::function<int(unsigned char *, int)> reader, const QString &format,
                         std::function<void()> onStop, const QString &label = QString());
    // Feed for a packet source's audio, which arrives apart from the video
    // elementary stream: takes AAC (ADTS) frames from any thread and plays them
    // through this player's audio output while audioEnabled. Not a QML API.
    std::function<void(const QByteArray &adts)> sideAudioSink();

    QVideoSink *videoSink() const;
    void setVideoSink(QVideoSink *sink);

    State state() const { return m_state; }
    QString errorString() const { return m_errorString; }
    qint64 framesDecoded() const;

    bool loop() const { return m_loop; }
    void setLoop(bool loop);

    bool retryOnError() const { return m_retryOnError; }
    void setRetryOnError(bool v);

    double speed() const { return m_speed; }
    void setSpeed(double speed);
    // A packet source paces itself (native Baichuan): it is told the speed
    // here, now and on every change. Cleared by setSource()/setPacketSource().
    // Not a QML API.
    void setSpeedListener(std::function<void(double)> listener);

    bool audioEnabled() const { return m_audioEnabled; }
    void setAudioEnabled(bool on);
    bool hasAudio() const { return m_hasAudio; }

    Q_INVOKABLE void start();
    Q_INVOKABLE void stop();

    // Block until every (detached) stream worker has finished, or the timeout
    // passes. For app exit: stopped sessions need a moment to close cleanly
    // (RTSP TEARDOWN) before the process takes their threads down.
    static bool waitForWorkers(int timeoutMs);

    bool recording() const;
    // Begin/stop stream-copy recording of the live session to an MP4. An empty
    // path auto-names a file in the recordings dir. Returns false if not streaming.
    Q_INVOKABLE bool startRecording(const QString &path = QString());
    Q_INVOKABLE void stopRecording();

    // Called on the GUI thread by the worker (via QMetaObject::invokeMethod).
    // Public so the worker helpers can reach it; not part of the QML API.
    void applyStateFromWorker(State state, const QString &error);
    void applyRecordingState(bool recording, const QString &path, const QString &error);
    void applyHasAudio(bool hasAudio);

signals:
    void sourceChanged();
    void expectedSizeChanged();
    void viewRotationChanged();
    void backgroundChanged();
    void videoSinkChanged();
    void stateChanged();
    void errorStringChanged();
    void framesDecodedChanged();
    void loopChanged();
    void retryOnErrorChanged();
    void speedChanged();
    void recordingChanged();
    void audioEnabledChanged();
    void hasAudioChanged();
    void recordingSaved(const QString &path);
    void recordingFailed(const QString &error);

private:
    void applyState(State state, const QString &error);
    void updateAudioOutput(); // open/close the sink to match enabled && hasAudio

    QString m_source;
    QSize m_expectedSize;
    int m_viewRotation = 0;
    bool m_background = false;
    std::function<int(unsigned char *, int)> m_pendingReader;
    QString m_pendingFormat;
    QString m_pendingLabel; // log name for the pending packet source
    std::function<void()> m_pendingStop; // teardown for the not-yet-started source
    std::function<void()> m_activeStop;  // teardown for the running session's source
    bool m_loop = false;

    State m_state = State::Idle;
    QString m_errorString;
    bool m_recording = false;
    bool m_retryOnError = false;
    double m_speed = 1.0;
    std::function<void(double)> m_speedListener;
    bool m_audioEnabled = false;
    bool m_hasAudio = false;
    std::shared_ptr<AudioRing> m_audioRing; // created on first start()
    QAudioSink *m_audioSink = nullptr;      // only while audio is playing
    QIODevice *m_audioDevice = nullptr;     // pull-mode reader over m_audioRing
    std::shared_ptr<SideAudio> m_sideAudio; // created by sideAudioSink()

    // Set via QML before start(); copied into each new Session. Survives stop().
    QPointer<QVideoSink> m_pendingSink;

    // The current session; replaced on each start(). Held so we can signal abort
    // and read framesDecoded. The worker holds its own shared_ptr copy.
    std::shared_ptr<Session> m_session;
};

} // namespace rl
