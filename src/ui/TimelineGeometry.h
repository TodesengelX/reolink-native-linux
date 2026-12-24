#pragma once

#include <QtGlobal>
#include <utility>
#include <vector>

// Pure geometry for the playback timeline (no Qt Quick): which recordings or
// markers fall inside the view, the recording a click lands on, the tick
// seconds, and the coloured bars to draw. TimelineTrack draws with it; the
// unit tests check it without a window.
namespace rl::timeline {

// One recording or detection marker. Seconds are from the shown day's
// midnight (earlier loaded days are negative). `index` is its position in the
// list QML handed over, so a hit can return the original entry.
struct Span {
    double start = 0;
    double end = 0;
    quint32 argb = 0;   // straight (not premultiplied) ARGB, 0 = not drawn
    int index = 0;
};

// Spans sorted by start with a running maximum of their ends, so a view or
// a click is found with binary searches instead of a walk over the day.
class SpanIndex
{
public:
    void assign(std::vector<Span> spans);
    void clear() { m_spans.clear(); m_maxEnd.clear(); m_maxArg.clear(); }
    const std::vector<Span> &spans() const { return m_spans; }
    bool isEmpty() const { return m_spans.empty(); }

    // [first, last) of the sorted spans that can touch [from, to]. Some in
    // the range may still end before `from` (an earlier long span keeps the
    // running maximum up); callers skip those.
    std::pair<size_t, size_t> candidates(double from, double to) const;

    // The span a click at `sec` belongs to: the one containing it (the
    // earliest in the original list when several do), else the nearest one
    // closer than `tolerance` seconds, an upcoming one winning a tie.
    // Returns its original index, or -1.
    int near(double sec, double tolerance) const;

private:
    std::vector<Span> m_spans;
    std::vector<double> m_maxEnd;   // max end over spans[0..i]
    std::vector<int> m_maxArg;      // which sorted span holds that max
};

// Seconds <-> pixels for the visible window.
struct Mapping {
    double viewStart = 0;
    double span = 86400;    // seconds across the width
    double width = 0;
    double pxPerSec() const { return span > 0 ? width / span : 0; }
    double x(double sec) const { return (sec - viewStart) * pxPerSec(); }
    double sec(double px) const { return width > 0 ? viewStart + px / width * span : viewStart; }
};

// A horizontal bar to draw, in item pixels.
struct Bar {
    float x0 = 0;
    float x1 = 0;
    quint32 argb = 0;
};

// The visible spans of `index` as bars. Each bar starts `leftPad` px before
// its start and is at least `minWidth` px wide (short clips stay visible and
// aimable). Bars are clipped to a little past the item's edges, and
// overlapping or touching bars of one colour are merged into one, so a whole
// day at day zoom is a handful of bars instead of one per recording.
void appendBars(const SpanIndex &index, const Mapping &map, double minWidth, double leftPad,
                std::vector<Bar> &out);

// Tick seconds from the first multiple of `step` at or after `from` up to
// `to` (inclusive), computed as k * step so long ranges don't drift.
std::vector<double> tickSeconds(double from, double to, double step);

// Seconds into a 24-hour day for a strip second (negative = earlier days).
double secondOfDay(double sec);

} // namespace rl::timeline
