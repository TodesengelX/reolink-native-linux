#include "BaichuanReplayV2.h"

#include <QDateTime>

#include <algorithm>

//  Playback by time, V2: the ReplayByTimeV2 and ReplaySeekV2 bodies (seq = the
//  time plus an open count), written with no indent and "\n" line breaks.

namespace bcreplay {

int v2PlaySpeed(double speed)
{
    return speed >= 1.0 && speed <= 32.0 ? int(speed) : 1;
}

int v1PlaySpeed(double speed)
{
    return speed >= 1.0 && speed <= 32.0 ? int(speed) : 0;
}

namespace {

constexpr int kMaxItems = 100;

QByteArray el(const char *tag, qint64 v)
{
    return QByteArray("<") + tag + ">" + QByteArray::number(v) + "</" + tag + ">\n";
}

QByteArray el(const char *tag, const QByteArray &v)
{
    return QByteArray("<") + tag + ">" + v + "</" + tag + ">\n";
}

QByteArray elU(const char *tag, quint64 v)
{
    return QByteArray("<") + tag + ">" + QByteArray::number(v) + "</" + tag + ">\n";
}

QByteArray timeBlock(const char *tag, const QDateTime &t)
{
    return QByteArray("<") + tag + ">\n" + el("year", t.date().year()) + el("month", t.date().month())
        + el("day", t.date().day()) + el("hour", t.time().hour()) + el("minute", t.time().minute())
        + el("second", t.time().second()) + "</" + tag + ">\n";
}

int secondOfDay(qint64 epoch)
{
    const QTime t = QDateTime::fromSecsSinceEpoch(epoch).time();
    return t.hour() * 3600 + t.minute() * 60 + t.second();
}

struct Day {
    QDate date;
    qint64 start = 0;
    qint64 end = 0; // the next day's start
};

Day dayOf(qint64 epoch)
{
    Day d;
    d.date = QDateTime::fromSecsSinceEpoch(epoch).date();
    d.start = QDateTime(d.date, QTime(0, 0)).toSecsSinceEpoch();
    d.end = QDateTime(d.date.addDays(1), QTime(0, 0)).toSecsSinceEpoch();
    return d;
}

// The spans to play from `play`: the files that end at or after it, in start
// order, each ending where the next begins if they overlap (at most 100),
// then clipped to the day; a span reaching midnight ends a second before.
QList<Span> spansFrom(qint64 play, const QList<Span> &files, const Day &day)
{
    QList<Span> from;
    for (const Span &f : files)
        if (f.end >= play)
            from.append(f);
    std::sort(from.begin(), from.end(), [](const Span &a, const Span &b) { return a.start < b.start; });
    QList<Span> out;
    for (int i = 0; i < from.size() && i < kMaxItems; ++i) {
        qint64 s = from.at(i).start, e = from.at(i).end;
        if (i + 1 < from.size() && e > from.at(i + 1).start)
            e = from.at(i + 1).start;
        s = std::max(s, day.start);
        e = std::min(e, day.end);
        if (e <= s)
            continue;
        if (e == day.end)
            e = day.end - 1;
        if (e > s)
            out.append({s, e});
    }
    return out;
}

// One <duration> per stream with spans left.
QByteArray durationList(const Day &day, const QList<std::pair<Channel, QList<Span>>> &groups)
{
    QByteArray x = "<durationList>\n" + el("year", day.date.year()) + el("month", day.date.month())
        + el("day", day.date.day());
    for (const auto &[ch, spans] : groups) {
        if (spans.isEmpty())
            continue;
        x += "<duration>\n" + el("channelId", ch.channel);
        if (!ch.uid.isEmpty())
            x += el("uid", ch.uid.left(31));
        if (ch.logicChnBitmap)
            x += elU("logicChnBitmap", ch.logicChnBitmap);
        x += el("streamType", ch.streamName) + "<times>\n";
        for (const Span &s : spans)
            x += "<i>\n" + el("s", secondOfDay(s.start)) + el("e", secondOfDay(s.end)) + "</i>\n";
        x += "</times>\n</duration>\n";
    }
    return x + "</durationList>\n";
}
// Each stream's spans from `at`, in order (channel, then the first lens's
// group before the second's); empty when none has any.
QList<std::pair<Channel, QList<Span>>> groupsFrom(qint64 at, const QList<Stream> &streams, const Day &day)
{
    QList<std::pair<Channel, QList<Span>>> out;
    for (const Stream &st : streams) {
        const QList<Span> spans = spansFrom(at, st.files, day);
        if (!spans.isEmpty())
            out.append({st.ch, spans});
    }
    std::stable_sort(out.begin(), out.end(), [](const auto &a, const auto &b) {
        return a.first.channel < b.first.channel;
    });
    return out;
}
const QByteArray kHead = "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n";

} // namespace

QByteArray openXml(int seq, qint64 play, double speed, const Channel &ch, const QList<Span> &files)
{
    return openXml(seq, play, speed, QList<Stream>{{ch, files}});
}

QByteArray openXml(int seq, qint64 play, double speed, const QList<Stream> &streams)
{
    const Day day = dayOf(play);
    const qint64 start = std::clamp(play, day.start, day.end - 1);
    const auto groups = groupsFrom(play, streams, day);
    if (groups.isEmpty())
        return {};
    return kHead + "<ReplayByTimeV2 version=\"1.1\">\n" + el("seq", seq)
        + timeBlock("startTime", QDateTime::fromSecsSinceEpoch(start))
        + timeBlock("endTime", QDateTime::fromSecsSinceEpoch(day.end - 1))
        + el("playSpeed", v2PlaySpeed(speed)) + el("streamType", groups.first().first.streamName) // the first duration's (channels[0])
        + durationList(day, groups) + "</ReplayByTimeV2>\n</body>\n";
}

QByteArray seekXml(int seq, qint64 to, const Channel &ch, const QList<Span> &files)
{
    return seekXml(seq, to, QList<Stream>{{ch, files}});
}

QByteArray seekXml(int seq, qint64 to, const QList<Stream> &streams)
{
    const Day day = dayOf(to);
    const auto groups = groupsFrom(to, streams, day);
    if (groups.isEmpty())
        return {};
    return kHead + "<ReplaySeekV2 version=\"1.1\">\n" + el("seq", seq)
        + timeBlock("seekTime", QDateTime::fromSecsSinceEpoch(to))
        + durationList(day, groups) + "</ReplaySeekV2>\n</body>\n";
}

namespace {

// The clip's one-item <durationList>. The open writer puts <logicChnBitmap>
// before <streamType>, the seek writer after it.
QByteArray clipDurationList(const Channel &ch, const Clip &clip, bool seek)
{
    const QDateTime s = QDateTime::fromSecsSinceEpoch(clip.start);
    const QDateTime e = QDateTime::fromSecsSinceEpoch(clip.end);
    const qint64 days = s.date().daysTo(e.date());
    QByteArray x = "<durationList>\n" + el("year", s.date().year()) + el("month", s.date().month())
        + el("day", s.date().day()) + "<duration>\n" + el("channelId", ch.channel);
    if (!ch.uid.isEmpty())
        x += el("uid", ch.uid.left(31));
    if (ch.logicChnBitmap && !seek)
        x += elU("logicChnBitmap", ch.logicChnBitmap);
    x += el("streamType", ch.streamName);
    if (ch.logicChnBitmap && seek)
        x += elU("logicChnBitmap", ch.logicChnBitmap);
    x += "<times>\n<i>\n" + el("s", secondOfDay(clip.start))
        + el("e", secondOfDay(clip.end));
    if (days != 0)
        x += el("offsetOfEnd", int(days));
    return x + "</i>\n</times>\n</duration>\n</durationList>\n";
}

} // namespace

QByteArray clipOpenXml(int seq, qint64 play, double speed, const Channel &ch, const Clip &clip)
{
    if (clip.end <= clip.start)
        return {};
    const Day day = dayOf(play);
    const QDateTime endTime(day.date, QTime(23, 59, 59));
    // The seconds the clip (the event's end) runs past endTime, written as
    // <eOffset> between
    // </startTime> and <endTime> when >= 1. <sOffset> needs play before
    // start, which the player never asks for.
    const qint64 eOffset = clip.end - endTime.toSecsSinceEpoch();
    return kHead + "<ReplayByTimeV2 version=\"1.1\">\n" + el("seq", seq)
        + timeBlock("startTime", QDateTime::fromSecsSinceEpoch(play))
        + (eOffset >= 1 ? el("eOffset", int(eOffset)) : QByteArray())
        + timeBlock("endTime", endTime)
        + el("playSpeed", v2PlaySpeed(speed)) + el("streamType", ch.streamName)
        + clipDurationList(ch, clip, false) + "</ReplayByTimeV2>\n</body>\n";
}

QByteArray clipSeekXml(int seq, qint64 to, const Channel &ch, const Clip &clip)
{
    if (clip.end <= clip.start)
        return {};
    return kHead + "<ReplaySeekV2 version=\"1.1\">\n" + el("seq", seq)
        + timeBlock("seekTime", QDateTime::fromSecsSinceEpoch(to))
        + clipDurationList(ch, clip, true) + "</ReplaySeekV2>\n</body>\n";
}

int streamTypeOf(const QByteArray &n)
{
    return n == "mainStream" ? 0 : n == "subStream" ? 1 : n == "mobileStream" ? 2
         : n == "externStream" ? 4 : n == "featureTrack" ? 6 : -1;
}

} // namespace bcreplay
