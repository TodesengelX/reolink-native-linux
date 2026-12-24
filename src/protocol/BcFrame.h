#pragma once

#include <QByteArray>
#include <QtGlobal>

// Shared rules for cutting Baichuan messages out of a TCP byte stream. The
// three readers (BaichuanControl, BaichuanSession, BaichuanClient) each parse
// their own header fields, but they agree on what a frame start looks like
// and how to recover from bytes that are not one.
// The magic always starts a frame, the reverse magic only on cmd 109, and
// after a bad start the search resumes one byte on.
namespace rl::bc {

// The first four header bytes, little-endian on the wire.
constexpr quint32 kFrameMagic = 0x0ABCDEF0;
constexpr quint32 kFrameMagicRev = 0x0FEDCBA0;
// The only command the reverse magic is accepted on.
constexpr quint32 kReverseMagicCmd = 109;

// The largest body we accept. Our readers assemble whole replies (time-lapse
// and cover downloads, media frames of 4K/12MP I-frames, a few MB each) in
// one buffer. A length above this is a corrupt header.
constexpr quint32 kMaxFrameBody = 16u * 1024u * 1024u;

enum class FrameStart {
    Valid,    // a frame starts here
    NeedMore, // too few bytes to tell
    Invalid,  // not a frame start
};

// Whether a frame starts at `at` in `buf`.
FrameStart checkFrameStart(const QByteArray &buf, qsizetype at = 0);

// A frame starts at the front of `buf`.
inline bool startsWithMagic(const QByteArray &buf)
{
    return checkFrameStart(buf) == FrameStart::Valid;
}

// Drops bytes from the front of `buf` until it starts where a frame may
// start, searching from offset `from`: a valid start, or one that needs more
// bytes to tell. With none, it keeps only the last 3 bytes, which may be the
// start of a magic split across reads. Returns how many bytes were dropped.
qsizetype resyncFrame(QByteArray &buf, qsizetype from = 0);

} // namespace rl::bc
