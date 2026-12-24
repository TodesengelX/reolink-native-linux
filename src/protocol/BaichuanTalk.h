#pragma once
#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVector>

namespace rl::bctalk {

constexpr quint32 kCmdTalkAbility = 10;
constexpr quint32 kCmdTalkClose = 11;
constexpr quint32 kCmdTalkOpen = 201;
constexpr quint32 kCmdTalkStream = 202;

struct AudioConfig {
    int priority = 0;
    QString audioType;      // adpcm | g711
    int sampleRate = 0;     // Hz
    int samplePrecision = 0; // bits
    int lengthPerEncoder = 0; // samples per encoded block
    QString soundTrack;     // mono | stereo
};

struct TalkAbility {
    QStringList duplex;          // FDX / HDX
    QStringList audioStreamModes;
    QVector<AudioConfig> configs;
};

TalkAbility parseTalkAbility(const QByteArray &xml);

// The cmd-201 body: <TalkConfig version="1.1"> channelId, duplex,
// audioStreamMode, <audioConfig> audioType sampleRate samplePrecision
// lengthPerEncoder soundTrack.
QByteArray talkConfigBody(int channel, const QString &duplex, const QString &streamMode,
                          const AudioConfig &cfg);

// The cmd-202 Extension: <binaryData>1</binaryData><channelId>N</channelId>.
QByteArray talkStreamExtension(int channel);

// samplePrecision * lengthPerEncoder / 8.
int talkBlockBytes(const AudioConfig &cfg);

// One cmd-202 binary payload from one PCM block: a "01wb" audio frame
// header, then the DVI block header (00 01, (len/2+2) as one byte, 00, the
// coder state before the block), then the ADPCM bytes. valpred/index carry
// the coder state from block to block (reset to 0 at open).
QByteArray talkAudioFrame(const QByteArray &pcmBlock, int &valpred, int &index);

// The extra header holds a TLV container (type 0xf9, u16 length) of TLVs (u8
// type, u16 length, value): 2 = "NONE", 3/4 = near-end offset/length, 5/6 =
// far-end offset/length into the payload. RLN8-410: near = camera microphone,
// far = what it played (the talk audio), 2048 bytes each.
struct MixFrame {
    QByteArray nearEnd;
    QByteArray farEnd;
};
bool parseMixFrame(const QByteArray &media, MixFrame *out);

} // namespace rl::bctalk
