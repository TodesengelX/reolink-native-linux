#include "TalkSession.h"

#include "core/Log.h"
#include "media/TalkEchoCanceller.h"
#include "media/VoiceChanger.h"

#include <QAudioDevice>
#include <QAudioFormat>
#include <QAudioSink>
#include <QAudioSource>
#include <QIODevice>
#include <QMediaDevices>
#include <QMetaObject>

namespace rl {

// Push-mode sink for QAudioSource: hands each chunk to the session.
class TalkMicSink : public QIODevice
{
public:
    explicit TalkMicSink(TalkSession *s) : m_session(s) { open(QIODevice::WriteOnly); }

protected:
    qint64 readData(char *, qint64) override { return -1; }
    qint64 writeData(const char *data, qint64 len) override
    {
        m_session->pushPcm(data, len);
        return len;
    }

private:
    TalkSession *m_session;
};

TalkSession::TalkSession(BaichuanControl::Params params, int channel, QObject *parent)
    : QObject(parent), m_params(std::move(params)), m_channel(channel)
{
}

TalkSession::~TalkSession()
{
    stop();
    if (m_thread.joinable())
        m_thread.join();
}

void TalkSession::start()
{
    if (m_thread.joinable())
        return;
    emit stateChanged(Opening, QString());
    m_thread = std::thread([this] { worker(); });
}

void TalkSession::stop()
{
    {
        std::lock_guard lock(m_mutex);
        m_stop = true;
    }
    m_cv.notify_all();
    stopMic();
}

void TalkSession::pushPcm(const char *data, qint64 len)
{
    if (m_muted)
        return;
    {
        std::lock_guard lock(m_mutex);
        if (m_stop)
            return;
        m_pcm.append(data, len);
        if (m_maxPcm > 0 && m_pcm.size() > m_maxPcm) // a stalled send: keep the newest
            m_pcm.remove(0, m_pcm.size() - m_maxPcm);
    }
    m_cv.notify_one();
}

void TalkSession::startMic(const bctalk::AudioConfig &cfg)
{
    {
        std::lock_guard lock(m_mutex);
        if (m_stop)
            return;
    }
    auto fail = [this](const QString &why) {
        {
            std::lock_guard lock(m_mutex);
            m_micFailed = true;
            m_micError = why;
        }
        m_cv.notify_all();
    };
    QAudioFormat fmt;
    fmt.setSampleRate(cfg.sampleRate);
    fmt.setChannelCount(cfg.soundTrack == QLatin1String("stereo") ? 2 : 1);
    fmt.setSampleFormat(QAudioFormat::Int16);
    const QAudioDevice dev = QMediaDevices::defaultAudioInput();
    if (dev.isNull())
        return fail(tr("No microphone found"));
    if (!dev.isFormatSupported(fmt))
        return fail(tr("The microphone can't record %1 Hz audio").arg(cfg.sampleRate));
    m_sink = std::make_unique<TalkMicSink>(this);
    m_source = std::make_unique<QAudioSource>(dev, fmt);
    m_source->start(m_sink.get());
    if (m_source->error() != QAudio::NoError) {
        stopMic();
        return fail(tr("The microphone couldn't start"));
    }
    qCInfo(lcProto) << m_params.host << "talk: microphone" << dev.description() << cfg.sampleRate
                    << "Hz";
}

void TalkSession::setListening(bool on)
{
    m_listening = on;
    if (!on && m_speaker) {
        m_speaker->stop();
        m_speaker.reset();
        m_speakerIo = nullptr;
    }
}

void TalkSession::playMix(const QByteArray &nearEnd, const QByteArray &farEnd)
{
    // Far end first, then the near end comes out without our own voice. It
    // runs whether or not we're listening, so the canceller keeps adapting.
    const int channels = m_cfg.soundTrack == QLatin1String("stereo") ? 2 : 1;
    if (!m_aec)
        m_aec = std::make_unique<TalkEchoCanceller>(m_cfg.sampleRate, channels);
    const QByteArray pcm = m_aec->process(nearEnd, farEnd);
    if (!m_listening || pcm.isEmpty())
        return;
    if (!m_speaker) {
        QAudioFormat fmt;
        fmt.setSampleRate(m_cfg.sampleRate);
        fmt.setChannelCount(m_cfg.soundTrack == QLatin1String("stereo") ? 2 : 1);
        fmt.setSampleFormat(QAudioFormat::Int16);
        const QAudioDevice dev = QMediaDevices::defaultAudioOutput();
        if (dev.isNull() || !dev.isFormatSupported(fmt))
            return;
        m_speaker = std::make_unique<QAudioSink>(dev, fmt);
        m_speaker->setBufferSize(m_cfg.sampleRate * 2 / 2); // ~0.5 s
        m_speakerIo = m_speaker->start();
        if (!m_speakerIo) {
            m_speaker.reset();
            return;
        }
    }
    m_speakerIo->write(pcm);
}

void TalkSession::stopMic()
{
    if (m_source) {
        m_source->stop();
        m_source.reset();
    }
    m_sink.reset();
}

void TalkSession::finish(const QString &error)
{
    QMetaObject::invokeMethod(
        this,
        [this, error] {
            stopMic();
            setListening(false);
            m_aec.reset();
            emit stateChanged(Idle, error);
        },
        Qt::QueuedConnection);
}

void TalkSession::worker()
{
    const int ch = m_channel;
    BaichuanControl bc(m_params);
    if (!bc.open()) {
        const auto k = bc.lastFailure();
        finish(k == BaichuanControl::FailureKind::Auth || k == BaichuanControl::FailureKind::Locked
                       || k == BaichuanControl::FailureKind::Denied || k == BaichuanControl::FailureKind::Refused
                   ? tr("Login refused")
                   : tr("Couldn't connect to the device"));
        return;
    }
    // The ability must list at least one audio config.
    quint16 status = 0;
    const QByteArray abilityXml = bc.transact(bctalk::kCmdTalkAbility, ch, QByteArray(), &status);
    const bctalk::TalkAbility ability = bctalk::parseTalkAbility(abilityXml);
    if (status != 200 || ability.configs.isEmpty()) {
        qCInfo(lcProto) << m_params.host << "talk: no ability on channel" << ch << "status" << status;
        bc.close();
        finish(tr("This camera doesn't offer two-way talk"));
        return;
    }
    const bctalk::AudioConfig cfg = ability.configs.first();
    const int block = bctalk::talkBlockBytes(cfg);
    if (cfg.samplePrecision != 16 || block <= 0 || block > 40000) {
        // Rejects blocks over 40000 bytes (-109); the ADPCM coder reads
        // 16-bit samples.
        qCWarning(lcProto) << m_params.host << "talk: unsupported audio config" << cfg.samplePrecision
                           << cfg.lengthPerEncoder;
        bc.close();
        finish(tr("Unsupported talk audio format"));
        return;
    }
    // 2 (mixAudioStream) when listed.
    const QString mode = ability.audioStreamModes.contains(QLatin1String("mixAudioStream"))
                             ? QStringLiteral("mixAudioStream")
                             : QStringLiteral("followVideoStream");
    bc.transact(bctalk::kCmdTalkOpen, ch, bctalk::talkConfigBody(ch, QStringLiteral("FDX"), mode, cfg),
                &status);
    if (status != 200) {
        qCWarning(lcProto) << m_params.host << "talk: open refused, status" << status;
        bc.close();
        finish(status == 0 ? tr("The device didn't answer") : tr("The device refused talk (busy?)"));
        return;
    }
    m_mix = mode == QLatin1String("mixAudioStream");
    qCInfo(lcProto) << m_params.host << "talk open, channel" << ch << mode << cfg.audioType
                    << cfg.sampleRate << "Hz block" << block;
    {
        std::lock_guard lock(m_mutex);
        m_maxPcm = cfg.sampleRate * 2 * (cfg.soundTrack == QLatin1String("stereo") ? 2 : 1); // 1 s
    }
    QMetaObject::invokeMethod(
        this,
        [this, cfg] {
            m_cfg = cfg;
            startMic(cfg);
            emit stateChanged(Talking, QString());
        },
        Qt::QueuedConnection);

    const QByteArray ext = bctalk::talkStreamExtension(ch);
    int valpred = 0;
    int index = 0;
    QString error;
    qint64 sentBlocks = 0;
    qint64 received = 0; // messages the device sent back while talking
    // The microphone audio is taken in 2048-byte chunks, goes through the
    // chosen voice and is gathered into encoder blocks.
    constexpr int kChunk = 2048;
    VoiceChanger voice(cfg.sampleRate, cfg.soundTrack == QLatin1String("stereo") ? 2 : 1);
    QByteArray ready; // processed PCM not yet a whole block
    for (;;) {
        QByteArray chunk;
        {
            std::unique_lock lock(m_mutex);
            m_cv.wait_for(lock, std::chrono::milliseconds(100),
                          [&] { return m_stop || m_micFailed || m_pcm.size() >= kChunk; });
            if (m_micFailed) {
                error = m_micError;
                break;
            }
            if (m_stop)
                break;
            const int whole = int(m_pcm.size() / kChunk) * kChunk;
            chunk = m_pcm.left(whole);
            m_pcm.remove(0, whole);
        }
        voice.process(reinterpret_cast<qint16 *>(chunk.data()), int(chunk.size() / 2),
                      VoiceChanger::Voice(m_voice.load()));
        ready += chunk;
        const int whole = int(ready.size() / block) * block;
        for (int at = 0; at < whole; at += block) {
            const QByteArray frame = bctalk::talkAudioFrame(ready.mid(at, block), valpred, index);
            if (!bc.sendRaw(bctalk::kCmdTalkStream, ext, frame)) {
                error = tr("Connection to the device lost");
                break;
            }
            ++sentBlocks;
        }
        ready.remove(0, whole);
        if (!error.isEmpty())
            break;
        // mixAudioStream frames: the camera microphone goes to the speaker,
        // echo-cancelled against the far end (TalkEchoCanceller).
        received += bc.readIncoming([this](quint32 cmd, const QByteArray &media) {
            bctalk::MixFrame mf;
            if (cmd != bctalk::kCmdTalkStream || !m_mix || !bctalk::parseMixFrame(media, &mf))
                return;
            QMetaObject::invokeMethod(
                this, [this, mf] { playMix(mf.nearEnd, mf.farEnd); }, Qt::QueuedConnection);
        });
        if (!bc.isOpen()) {
            error = tr("Connection to the device lost");
            break;
        }
    }
    if (bc.isOpen()) {
        bc.transact(bctalk::kCmdTalkClose, ch, QByteArray(), &status);
        bc.close();
    }
    qCInfo(lcProto) << m_params.host << "talk closed, channel" << ch << "blocks sent" << sentBlocks
                    << "messages received" << received
                    << (error.isEmpty() ? QString() : error);
    finish(error);
}

} // namespace rl
