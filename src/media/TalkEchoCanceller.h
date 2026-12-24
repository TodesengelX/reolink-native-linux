#pragma once
#include <QByteArray>
#include <memory>

namespace rl {

// Echo cancelling for mixAudioStream talk audio. The device sends back its
// microphone (near end) together with what it played from us (far end), so
// our own voice can be taken out of what we hear.
// WebRTC's AudioProcessing does the same job here, fed with the same pair:
// the far end as the reverse stream, the near end as the capture stream, 10
// ms at a time. Without webrtc-audio-processing at build time the near end
// passes through unchanged.
class TalkEchoCanceller
{
public:
    TalkEchoCanceller(int sampleRate, int channels);
    ~TalkEchoCanceller();
    static bool available();
    // 16-bit PCM of one returned frame; returns the cancelled near end
    // (whole 10 ms frames; the rest waits for the next call).
    QByteArray process(const QByteArray &nearEnd, const QByteArray &farEnd);

private:
    struct Impl;
    std::unique_ptr<Impl> d;
    QByteArray m_near;
    QByteArray m_far;
    int m_frameBytes = 0;
};

} // namespace rl
