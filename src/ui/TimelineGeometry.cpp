#include "ui/TimelineGeometry.h"

#include <algorithm>
#include <cmath>

namespace rl::timeline {

void SpanIndex::assign(std::vector<Span> spans)
{
    // Stable, so spans starting together keep the caller's order.
    std::stable_sort(spans.begin(), spans.end(),
                     [](const Span &a, const Span &b) { return a.start < b.start; });
    m_spans = std::move(spans);
    m_maxEnd.resize(m_spans.size());
    m_maxArg.resize(m_spans.size());
    double best = -1e300;
    int arg = -1;
    for (size_t i = 0; i < m_spans.size(); ++i) {
        if (m_spans[i].end > best) {
            best = m_spans[i].end;
            arg = int(i);
        }
        m_maxEnd[i] = best;
        m_maxArg[i] = arg;
    }
}

std::pair<size_t, size_t> SpanIndex::candidates(double from, double to) const
{
    const size_t first = size_t(std::lower_bound(m_maxEnd.begin(), m_maxEnd.end(), from) - m_maxEnd.begin());
    const size_t last = size_t(std::upper_bound(m_spans.begin(), m_spans.end(), to,
                                                [](double t, const Span &s) { return t < s.start; })
                               - m_spans.begin());
    return {first, std::max(first, last)};
}

int SpanIndex::near(double sec, double tolerance) const
{
    if (m_spans.empty())
        return -1;
    // Spans starting at or before `sec` are [0, after).
    const auto [first, after] = candidates(sec, sec);
    int containing = -1;
    for (size_t i = first; i < after; ++i) {
        const Span &s = m_spans[i];
        if (sec >= s.start && sec <= s.end && (containing < 0 || s.index < containing))
            containing = s.index;
    }
    if (containing >= 0)
        return containing;

    // In a gap: the latest-ending earlier span against the next one to start.
    double bestDist = tolerance;
    int best = -1;
    if (after > 0) {
        const double d = sec - m_maxEnd[after - 1];
        if (d < bestDist) {
            bestDist = d;
            best = m_spans[size_t(m_maxArg[after - 1])].index;
        }
    }
    if (after < m_spans.size()) {
        const double d = m_spans[after].start - sec;
        if (d < bestDist || (d == bestDist && best >= 0))
            best = m_spans[after].index;
    }
    return best;
}

void appendBars(const SpanIndex &index, const Mapping &map, double minWidth, double leftPad,
                std::vector<Bar> &out)
{
    const double pps = map.pxPerSec();
    if (pps <= 0 || map.width <= 0 || index.isEmpty())
        return;
    // A span ending just before the view can still reach into it through its
    // minimum width.
    const double slack = (minWidth + leftPad + 1) / pps;
    const double from = map.viewStart - slack;
    const double to = map.viewStart + map.span + slack;
    const auto [first, last] = index.candidates(from, to);
    // Clip a little outside the item so huge zoomed-in bars stay in float
    // range and their ends stay off screen.
    const double lo = -8, hi = map.width + 8;
    const size_t runStart = out.size();
    for (size_t i = first; i < last; ++i) {
        const Span &s = index.spans()[i];
        if (s.argb == 0 || s.end < from)
            continue;
        const double x0 = map.x(s.start) - leftPad;
        const double x1 = std::max(x0 + minWidth, map.x(s.end));
        if (x1 < lo || x0 > hi)
            continue;
        const Bar bar{float(std::max(lo, x0)), float(std::min(hi, x1)), s.argb};
        // Sorted by start, so a bar can only join the previous one.
        if (out.size() > runStart) {
            Bar &prev = out.back();
            if (prev.argb == bar.argb && bar.x0 <= prev.x1) {
                prev.x1 = std::max(prev.x1, bar.x1);
                continue;
            }
        }
        out.push_back(bar);
    }
}

std::vector<double> tickSeconds(double from, double to, double step)
{
    std::vector<double> out;
    if (!(step > 0) || to < from)
        return out;
    const double k0 = std::ceil(from / step);
    const double k1 = std::floor(to / step);
    if (k1 - k0 > 100000)   // a nonsense step for the width; draw nothing
        return out;
    for (double k = k0; k <= k1; k += 1)
        out.push_back(k * step);
    return out;
}

double secondOfDay(double sec)
{
    return std::fmod(std::fmod(sec, 86400.0) + 86400.0, 86400.0);
}

} // namespace rl::timeline
