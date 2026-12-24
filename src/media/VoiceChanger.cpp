#include "media/VoiceChanger.h"

#include <algorithm>
#include <cmath>

namespace rl {

namespace {
constexpr double kTau = 6.283185307179586;

constexpr double kDeepPitch = 0.72;
constexpr double kSqueakyPitch = 1.7;
constexpr double kPitchWindow = 0.045; // seconds each tap travels

constexpr double kRobotHz = 55.0;       // buzz of the ring modulator
constexpr double kRobotComb = 0.009;    // seconds; the metal tube ring
constexpr float kRobotRing = 0.55f;

constexpr double kRadioLowHz = 450.0;   // below and above this a small
constexpr double kRadioHighHz = 2600.0; // radio speaker has nothing
constexpr float kRadioDrive = 5.0f;

constexpr double kCaveDelay = 0.21; // seconds between echoes
constexpr float kCaveFade = 0.5f;

// Rounds off peaks instead of cutting them.
float softClip(float v) { return std::tanh(v); }

// Weight of a one-pole low-pass at this frequency.
float poleWeight(double hz, int rate) { return float(1.0 - std::exp(-kTau * hz / rate)); }
} // namespace

VoiceChanger::VoiceChanger(int sampleRate, int channels)
    : m_rate(std::max(sampleRate, 8000)), m_channels(size_t(std::max(channels, 1)))
{
    reset();
}

void VoiceChanger::reset()
{
    for (Channel &c : m_channels) {
        c = Channel();
        c.delay.assign(size_t(m_rate), 0.0f);
    }
}

void VoiceChanger::push(Channel &c, float v)
{
    c.delay[c.at] = v;
    c.at = (c.at + 1) % c.delay.size();
}

// The sound this many samples back, between two samples if need be.
float VoiceChanger::ago(const Channel &c, double samples)
{
    const size_t n = c.delay.size();
    const size_t whole = size_t(samples);
    const float part = float(samples - double(whole));
    const float a = c.delay[(c.at + 2 * n - 1 - whole) % n];
    const float b = c.delay[(c.at + 2 * n - 2 - whole) % n];
    return a + (b - a) * part;
}

// Two read taps glide through the recent sound, which raises or lowers the
// pitch. They sit half a window apart and each fades out before it jumps back.
float VoiceChanger::pitched(Channel &c, float in, double ratio) const
{
    push(c, in);
    const double window = kPitchWindow * m_rate;
    c.phase += (1.0 - ratio) / window;
    c.phase -= std::floor(c.phase);
    const double other = c.phase < 0.5 ? c.phase + 0.5 : c.phase - 0.5;
    const double fade = std::sin(kTau / 2 * c.phase);
    const float w = float(fade * fade);
    return ago(c, c.phase * window) * w + ago(c, other * window) * (1.0f - w);
}

float VoiceChanger::robot(Channel &c, float in) const
{
    c.phase += kRobotHz / m_rate;
    c.phase -= std::floor(c.phase);
    const float buzz = in * float(std::sin(kTau * c.phase)) * 1.4f;
    const float out = buzz + kRobotRing * ago(c, kRobotComb * m_rate);
    push(c, out);
    return out;
}

float VoiceChanger::walkieTalkie(Channel &c, float in) const
{
    c.low += poleWeight(kRadioHighHz, m_rate) * (in - c.low);
    c.bass += poleWeight(kRadioLowHz, m_rate) * (c.low - c.bass);
    return softClip((c.low - c.bass) * kRadioDrive) * 0.6f;
}

float VoiceChanger::cave(Channel &c, float in) const
{
    const float out = in + kCaveFade * ago(c, kCaveDelay * m_rate);
    push(c, out);
    return out * 0.8f;
}

void VoiceChanger::process(qint16 *samples, int count, Voice voice)
{
    if (voice != m_voice) {
        m_voice = voice;
        reset();
    }
    if (voice <= Original || voice >= VoiceCount)
        return;
    for (int i = 0; i < count; ++i) {
        Channel &c = m_channels[size_t(i) % m_channels.size()];
        const float in = samples[i] / 32768.0f;
        float out = in;
        switch (voice) {
        case Deep: out = pitched(c, in, kDeepPitch); break;
        case Robot: out = robot(c, in); break;
        case Squeaky: out = pitched(c, in, kSqueakyPitch); break;
        case WalkieTalkie: out = walkieTalkie(c, in); break;
        case Cave: out = cave(c, in); break;
        default: break;
        }
        samples[i] = qint16(std::lround(softClip(out) * 32767.0f));
    }
}

} // namespace rl
