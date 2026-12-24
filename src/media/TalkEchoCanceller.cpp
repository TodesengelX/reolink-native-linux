#include "TalkEchoCanceller.h"

#ifdef RL_HAVE_WEBRTC_APM
#include <modules/audio_processing/include/audio_processing.h>
#endif

namespace rl {

struct TalkEchoCanceller::Impl {
#ifdef RL_HAVE_WEBRTC_APM
#ifdef RL_WEBRTC_APM_V2
    rtc::scoped_refptr<webrtc::AudioProcessing> apm; // 2.x: reference counted
#else
    std::unique_ptr<webrtc::AudioProcessing> apm;
#endif
    webrtc::StreamConfig cfg;
#endif
};

bool TalkEchoCanceller::available()
{
#ifdef RL_HAVE_WEBRTC_APM
    return true;
#else
    return false;
#endif
}

TalkEchoCanceller::TalkEchoCanceller(int sampleRate, int channels) : d(std::make_unique<Impl>())
{
    m_frameBytes = sampleRate / 100 * channels * 2;
#ifdef RL_HAVE_WEBRTC_APM
#ifdef RL_WEBRTC_APM_V2
    d->apm = webrtc::AudioProcessingBuilder().Create();
#else
    d->apm.reset(webrtc::AudioProcessingBuilder().Create());
#endif
    if (d->apm) {
        webrtc::AudioProcessing::Config c;
        c.echo_canceller.enabled = true;
        c.echo_canceller.mobile_mode = false;
        d->apm->ApplyConfig(c);
        d->cfg = webrtc::StreamConfig(sampleRate, size_t(channels));
    }
#endif
}

TalkEchoCanceller::~TalkEchoCanceller() = default;

QByteArray TalkEchoCanceller::process(const QByteArray &nearEnd, const QByteArray &farEnd)
{
#ifdef RL_HAVE_WEBRTC_APM
    if (d->apm && m_frameBytes > 0 && farEnd.size() == nearEnd.size()) {
        m_near += nearEnd;
        m_far += farEnd;
        const int whole = int(m_near.size() / m_frameBytes) * m_frameBytes;
        QByteArray out(whole, Qt::Uninitialized);
        for (int at = 0; at < whole; at += m_frameBytes) {
            auto far = reinterpret_cast<int16_t *>(m_far.data() + at);
            d->apm->ProcessReverseStream(far, d->cfg, d->cfg, far);
            // Both ends come from the same device frame: no playout delay
            // between them to report.
            d->apm->set_stream_delay_ms(0);
            d->apm->ProcessStream(reinterpret_cast<const int16_t *>(m_near.constData() + at), d->cfg,
                                  d->cfg, reinterpret_cast<int16_t *>(out.data() + at));
        }
        m_near.remove(0, whole);
        m_far.remove(0, whole);
        return out;
    }
#endif
    Q_UNUSED(farEnd);
    return nearEnd;
}

} // namespace rl
