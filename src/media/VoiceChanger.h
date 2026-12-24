#pragma once
#include <QtGlobal>

#include <vector>

namespace rl {

// Fun voices for two-way talk. The microphone audio is changed on this
// computer before it is sent, so any camera that can talk can use them.
// Built from textbook effects: a two-tap delay-line pitch shifter, a ring
// modulator, first-order filters and a feedback echo.
class VoiceChanger
{
public:
    enum Voice { Original = 0, Deep, Robot, Squeaky, WalkieTalkie, Cave, VoiceCount };

    explicit VoiceChanger(int sampleRate, int channels = 1);

    // Changes interleaved 16-bit samples in place. Picking another voice
    // starts it clean, without the last one's echo.
    void process(qint16 *samples, int count, Voice voice);

private:
    struct Channel
    {
        std::vector<float> delay; // the last second of sound
        size_t at = 0;            // where the next sample goes
        double phase = 0;         // pitch taps or ring modulator, 0..1
        float low = 0, bass = 0;  // walkie-talkie filters
    };

    float pitched(Channel &c, float in, double ratio) const;
    float robot(Channel &c, float in) const;
    float walkieTalkie(Channel &c, float in) const;
    float cave(Channel &c, float in) const;
    static float ago(const Channel &c, double samples);
    static void push(Channel &c, float v);
    void reset();

    int m_rate;
    std::vector<Channel> m_channels;
    Voice m_voice = Original;
};

} // namespace rl
