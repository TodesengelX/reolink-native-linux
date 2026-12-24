#pragma once
#include "protocol/BaichuanControl.h"
#include "protocol/BaichuanTalk.h"

#include <QObject>
#include <QString>
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

class QAudioSink;
class QAudioSource;
class QIODevice;

namespace rl {

class TalkMicSink;
class TalkEchoCanceller;

// Its own Baichuan session reads the talk ability (cmd 10), opens talk (cmd
// 201) with FDX, the first audio config and mixAudioStream when listed (else
// followVideoStream), then the microphone starts and its 16-bit PCM goes out
// in ADPCM blocks of samplePrecision*lengthPerEncoder/8 bytes (cmd 202) until
// stop() closes talk (cmd 11).
// The session socket lives on a worker thread; the microphone on the thread
// that made this object. Ends with stateChanged(Idle, error) either way.
class TalkSession : public QObject
{
    Q_OBJECT
public:
    enum State { Idle = 0, Opening = 1, Talking = 2 };

    TalkSession(BaichuanControl::Params params, int channel, QObject *parent = nullptr);
    ~TalkSession() override; // stops and waits for the worker

    void start();
    void stop();
    int channel() const { return m_channel; }

    // From the microphone (any thread).
    void pushPcm(const char *data, qint64 len);

    // The doorbell call screen's mute: talk stays open, the microphone audio
    // isn't sent.
    void setMuted(bool muted) { m_muted = muted; }
    bool muted() const { return m_muted; }
    // mixAudioStream: the device sends its microphone back over the talk
    // session, and that is played instead of the live stream's audio while
    // talking. Known once Talking.
    bool mixAudio() const { return m_mix; }
    // The VoiceChanger::Voice the microphone audio gets before it's sent.
    // Every talk starts as Original.
    void setVoice(int voice) { m_voice = voice; }
    int voice() const { return m_voice; }
    // Play the returned audio, owner thread.
    void setListening(bool on);

signals:
    void stateChanged(int state, const QString &error);

private:
    void worker();
    void startMic(const bctalk::AudioConfig &cfg);
    void stopMic();
    void finish(const QString &error); // worker -> owner thread
    void playMix(const QByteArray &nearEnd, const QByteArray &farEnd); // owner thread

    const BaichuanControl::Params m_params;
    const int m_channel;
    std::unique_ptr<QAudioSource> m_source; // owner thread
    std::unique_ptr<TalkMicSink> m_sink;    // owner thread
    std::unique_ptr<QAudioSink> m_speaker;  // owner thread; returned audio
    QIODevice *m_speakerIo = nullptr;       // owner thread
    bool m_listening = false;               // owner thread
    bctalk::AudioConfig m_cfg;              // owner thread, once Talking
    std::unique_ptr<TalkEchoCanceller> m_aec; // owner thread, mix mode
    std::atomic<bool> m_muted{false};
    std::atomic<bool> m_mix{false};
    std::atomic<int> m_voice{0};
    std::mutex m_mutex;
    std::condition_variable m_cv;
    QByteArray m_pcm;      // guarded by m_mutex
    int m_maxPcm = 0;      // guarded by m_mutex; drop older audio past this
    bool m_stop = false;   // guarded by m_mutex
    bool m_micFailed = false; // guarded by m_mutex
    QString m_micError;    // guarded by m_mutex
    std::thread m_thread;
};

} // namespace rl
