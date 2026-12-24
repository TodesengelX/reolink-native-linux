#pragma once
#include <QByteArray>
#include <QString>

// Audio conversion for files uploaded to a device (the auto reply's "My
// Audio").
// adpcmEncode: the import step's PCM -> ADPCM: whole 2048-byte PCM blocks
// (the DVI/IMA coder, high nibble first, state kept across blocks); raw
// nibbles, no block header.
namespace rl::audiofile {

constexpr int kSampleRate = 16000;

bool decodeToPcm(const QString &path, QByteArray *pcm, QString *error);
QByteArray adpcmEncode(const QByteArray &pcm);
// `samples` 16-bit samples appended to `out` as samples/2 bytes;
// valpred/index carry the coder state to the next block.
void adpcmEncodeBlock(const qint16 *in, int samples, int &valpred, int &index, QByteArray &out);
bool aacEncode(const QByteArray &pcm, QByteArray *aac, QString *error);
// Bytes / (rate)
inline qint64 pcmDurationMs(const QByteArray &pcm) { return qint64(pcm.size()) * 1000 / (kSampleRate * 2); }

} // namespace rl::audiofile
