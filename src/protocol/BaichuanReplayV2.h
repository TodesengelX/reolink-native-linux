// Recorded playback by time, version 2 (wire 381 open, 382 close, 383 seek),
// for an NVR or hub that reports it (cmd-199 <replayVersion> bit 4).
// The request tells the device which spans to play (the playable files from
// the playhead on, clipped to the day), so it plays through them and skips
// the gaps, at <playSpeed>.
#pragma once

#include <QByteArray>
#include <QList>

namespace bcreplay {

struct Span {
    qint64 start = 0; // POSIX seconds, read as the device's local wall clock
    qint64 end = 0;
};

// What goes in <playSpeed>: the whole speed when 1..32, else 1 (V2 always
// writes it). V1 (cmd 5) writes the same value but only when 1..32:
// v1PlaySpeed returns 0 there for "omit".
int v2PlaySpeed(double speed);
int v1PlaySpeed(double speed);

// One channel's <duration> entry.
struct Channel {
    int channel = 0;
    QByteArray uid; // A Home Hub's camera only
    QByteArray streamName; // mainStream / subStream / mobileStream / externStream / featureTrack
    // Only the Event History player sets it: 1 << the event's logicChn, for a
    // channel that isn't binocular.
    quint64 logicChnBitmap = 0;
};

// One stream group of the request: a channel's stream and its playing files
// (a dual-lens camera plays both lenses in one request, one <duration> each).
struct Stream {
    Channel ch;
    QList<Span> files;
};

// The <ReplayByTimeV2> body for playing from `play` (wire 381). Empty when no
// file is left to play from there: the open then fails.
QByteArray openXml(int seq, qint64 play, double speed, const Channel &ch, const QList<Span> &files);
QByteArray openXml(int seq, qint64 play, double speed, const QList<Stream> &streams);
// The <ReplaySeekV2> body for moving to `to` (wire 383). Empty when no file
// is left to play from there: there is then no seek.
QByteArray seekXml(int seq, qint64 to, const Channel &ch, const QList<Span> &files);
QByteArray seekXml(int seq, qint64 to, const QList<Stream> &streams);

// The Event History player: one <duration> whose only item is the event,
// [start, end], not clipped to the day: <durationList> carries the event's
// start date and an event that ends on a later day adds <offsetOfEnd>. The
// open's <startTime> is `play`, its <endTime> that day's 23:59:59.
struct Clip {
    qint64 start = 0;
    qint64 end = 0;
};
QByteArray clipOpenXml(int seq, qint64 play, double speed, const Channel &ch, const Clip &clip);
QByteArray clipSeekXml(int seq, qint64 to, const Channel &ch, const Clip &clip);

// Of a stream name (main 0, sub 1, mobile 2, extern 4, featureTrack 6), -1
// when unknown.
int streamTypeOf(const QByteArray &streamName);

} // namespace bcreplay
