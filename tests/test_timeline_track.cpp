// The playback timeline's drawn layer (TimelineGeometry + TimelineTrack):
// seconds <-> pixels, the visible range on unsorted and overlapping spans,
// click hit-testing against the old QML segmentNear, bar merging, ticks.
#include "ui/TimelineGeometry.h"
#include "ui/TimelineTrack.h"

#include <QRandomGenerator>
#include <QtTest>

using namespace rl::timeline;

namespace {

// Timeline.qml's segmentNear before the C++ item, word for word.
int jsSegmentNear(const std::vector<Span> &segs, double sec, double toleranceSec)
{
    int best = -1;
    double bestDist = toleranceSec;
    for (size_t i = 0; i < segs.size(); ++i) {
        const Span &s = segs[i];
        if (sec >= s.start && sec <= s.end)
            return int(i);
        const double d = sec < s.start ? s.start - sec : sec - s.end;
        if (d < bestDist || (d == bestDist && best >= 0 && sec < s.start)) {
            best = int(i);
            bestDist = d;
        }
    }
    return best;
}

std::vector<Span> randomSpans(QRandomGenerator &rng, int n, double from, double to)
{
    std::vector<Span> out;
    for (int i = 0; i < n; ++i) {
        const double s = from + rng.generateDouble() * (to - from);
        const double len = 1 + rng.generateDouble() * (rng.bounded(4) == 0 ? 3600 : 120);
        out.push_back({s, s + len, 0xff00ff00u, i});
    }
    return out;
}

QVariantMap seg(double start, double end, const QString &type = QStringLiteral("timer"), bool encrypted = false)
{
    return {{QStringLiteral("start"), start}, {QStringLiteral("end"), end},
            {QStringLiteral("type"), type}, {QStringLiteral("encrypted"), encrypted}};
}

} // namespace

class TestTimelineTrack : public QObject
{
    Q_OBJECT
private slots:
    void mappingRoundTrip()
    {
        const Mapping m{-86400 + 3600, 600, 5120};   // 10 minutes of the previous day
        QCOMPARE(m.x(m.viewStart), 0.0);
        QCOMPARE(m.x(m.viewStart + 600), 5120.0);
        QVERIFY(qAbs(m.x(m.viewStart + 300) - 2560) < 1e-6);
        for (double px : {0.0, 1.5, 999.0, 5120.0})
            QVERIFY(qAbs(m.x(m.sec(px)) - px) < 1e-6);
        QCOMPARE(Mapping({0, 86400, 0}).sec(10), 0.0);  // no width yet: no division by zero
    }

    void candidatesCoverEveryVisibleSpan()
    {
        QRandomGenerator rng(7);
        for (int round = 0; round < 50; ++round) {
            // Multi-day strip: the previous day is negative seconds.
            std::vector<Span> spans = randomSpans(rng, 300, -86400, 2 * 86400);
            SpanIndex index;
            index.assign(spans);
            const double from = -86400 + rng.generateDouble() * 3 * 86400;
            const double to = from + rng.generateDouble() * 20000;
            const auto [first, last] = index.candidates(from, to);
            int inRange = 0;
            for (size_t i = first; i < last; ++i)
                if (index.spans()[i].end >= from && index.spans()[i].start <= to)
                    ++inRange;
            int expected = 0;
            for (const Span &s : spans)
                if (s.end >= from && s.start <= to)
                    ++expected;
            QCOMPARE(inRange, expected);
        }
    }

    void candidatesWithLongEarlySpan()
    {
        // A whole-day span first keeps the running max up: later views must
        // still see it, and short spans after it too.
        SpanIndex index;
        index.assign({{5000, 6000, 1, 0}, {0, 86400, 1, 1}, {7000, 7100, 1, 2}});
        const auto [first, last] = index.candidates(50000, 50100);
        QCOMPARE(first, size_t(0));   // sorted: [0,86400] first
        QCOMPARE(last, size_t(3));
        QCOMPARE(index.spans()[0].index, 1);
    }

    void nearMatchesOldQmlLogic()
    {
        QRandomGenerator rng(42);
        for (int round = 0; round < 40; ++round) {
            const std::vector<Span> spans = randomSpans(rng, 1 + int(rng.bounded(400)), -3600, 86400);
            SpanIndex index;
            index.assign(spans);
            for (int q = 0; q < 200; ++q) {
                const double sec = -7200 + rng.generateDouble() * 96000;
                const double tol = rng.generateDouble() * 900;
                const int js = jsSegmentNear(spans, sec, tol);
                const int ours = index.near(sec, tol);
                QCOMPARE(ours >= 0, js >= 0);
                if (js >= 0) {
                    // Overlapping spans may tie; the found one must be the same
                    // span or one at the same place.
                    QCOMPARE(spans[size_t(ours)].start, spans[size_t(js)].start);
                    QCOMPARE(spans[size_t(ours)].end, spans[size_t(js)].end);
                }
            }
        }
    }

    void nearRules()
    {
        SpanIndex index;
        index.assign({{100, 200, 1, 0}, {300, 400, 1, 1}, {150, 180, 1, 2}});
        QCOMPARE(index.near(160, 10), 0);   // inside two: the earlier in the list
        QCOMPARE(index.near(250, 60), 1);   // a tie: the upcoming one
        QCOMPARE(index.near(240, 60), 0);   // nearer the earlier one's end
        QCOMPARE(index.near(250, 50), -1);  // exactly the tolerance is too far
        QCOMPARE(index.near(450, 51), 1);
        QCOMPARE(SpanIndex().near(0, 100), -1);
    }

    void barsMergeAndClip()
    {
        SpanIndex index;
        // Two touching recordings of one colour, then one of another colour
        // and a short one that only reaches the view through its 3 px.
        index.assign({{0, 100, 0xff111111u, 0}, {100, 200, 0xff111111u, 1}, {150, 160, 0xff222222u, 2},
                      {1000, 1000.1, 0xff111111u, 3}, {5000, 6000, 0u, 4}});
        std::vector<Bar> bars;
        appendBars(index, {0, 1000, 1000}, 3, 0, bars);
        QCOMPARE(int(bars.size()), 3);
        QCOMPARE(bars[0].x0, 0.f);
        QCOMPARE(bars[0].x1, 200.f);          // merged
        QCOMPARE(bars[1].argb, 0xff222222u);  // other colour stays apart
        QCOMPARE(bars[2].x0, 1000.f);
        QCOMPARE(bars[2].x1, 1003.f);         // minimum width

        // Day zoom on a busy day: 1200 short clips become a few bars.
        std::vector<Span> busy;
        for (int i = 0; i < 1200; ++i)
            busy.push_back({i * 72.0, i * 72.0 + 30, 0xff111111u, i});
        index.assign(busy);
        bars.clear();
        appendBars(index, {0, 86400, 1280}, 3, 0, bars);
        QCOMPARE(int(bars.size()), 1);
        // Zoomed in, the far-off ends are clipped near the edges.
        index.assign({{-86400, 86400, 0xff111111u, 0}});
        bars.clear();
        appendBars(index, {40000, 300, 5120}, 3, 1, bars);
        QCOMPARE(int(bars.size()), 1);
        QCOMPARE(bars[0].x0, -8.f);
        QCOMPARE(bars[0].x1, 5128.f);
    }

    void ticks()
    {
        const std::vector<double> t = tickSeconds(-1800, 7200, 3600);
        QCOMPARE(int(t.size()), 3);
        QCOMPARE(t[0], 0.0);
        QCOMPARE(t[2], 7200.0);
        QCOMPARE(int(tickSeconds(10, 9, 60).size()), 0);
        QCOMPARE(int(tickSeconds(0, 100, 0).size()), 0);
        QCOMPARE(secondOfDay(-3600), 82800.0);
        QCOMPARE(secondOfDay(90000), 3600.0);
        // Many days at 10 s steps still land on exact multiples.
        const std::vector<double> fine = tickSeconds(-2 * 86400 + 5, 86400, 10);
        QCOMPARE(fine.back(), 86400.0);
        QCOMPARE(fine.front(), -172800.0 + 10);
    }

    void itemDrawsTheVisibleRange()
    {
        rl::TimelineTrack track;
        track.setWidth(1000);
        track.setAlarmColor(QColor("#2aa7ff"));
        track.setContinuousColor(QColor("#4a5a68"));
        track.setSegments({seg(0, 100), seg(200, 300, QStringLiteral("alarm")), seg(5000, 6000)});
        track.setViewStart(0);
        track.setVisibleSpan(1000);
        const auto bars = track.segmentBars();
        QCOMPARE(int(bars.size()), 2);
        QCOMPARE(bars[1].argb, QColor("#2aa7ff").rgba());
        // A colour set after the data still applies.
        track.setContinuousColor(QColor("#010203"));
        QCOMPARE(track.segmentBars()[0].argb, QColor("#010203").rgba());

        // segmentNear returns the original entry.
        const QVariantMap hit = track.segmentNear(250, 10).toMap();
        QCOMPARE(hit.value("type").toString(), QStringLiteral("alarm"));
        QVERIFY(!track.segmentNear(3000, 10).isValid());

        // An alarm recording inside a continuous one is drawn after it (on top).
        track.setSegments({seg(0, 500), seg(100, 120, QStringLiteral("alarm")), seg(130, 140)});
        const auto layered = track.segmentBars();
        QCOMPARE(int(layered.size()), 2);   // the two continuous ones merge
        QCOMPARE(layered[0].x1, 500.f);
        QCOMPARE(layered[1].argb, QColor("#2aa7ff").rgba());

        // Markers carry their colour; transparent / missing is not drawn.
        QVariantMap shown = seg(10, 20), hidden = seg(30, 40), bare = seg(50, 60);
        shown.insert("color", QColor("#e08a3c"));
        hidden.insert("color", QStringLiteral("transparent"));
        track.setEvents({shown, hidden, bare});
        QCOMPARE(int(track.eventBars().size()), 1);
        QCOMPARE(track.eventBars()[0].x0, 9.f);   // one pixel left of its start
    }

    void itemPlacesLocks()
    {
        rl::TimelineTrack track;
        track.setWidth(1000);
        track.setVisibleSpan(1000);
        track.setSegments({seg(0, 100, "timer", true), seg(200, 205, "timer", true), seg(300, 400)});
        QVERIFY(track.hasEncrypted());
        QCOMPARE(track.lockCount(), 1);      // the 5 px one is too narrow
        QCOMPARE(track.lockX(0), 50.0);
        const int rev = track.lockRevision();
        track.setViewStart(50);
        QVERIFY(track.lockRevision() != rev);
        QCOMPARE(track.lockX(0), 0.0);
    }
};

QTEST_MAIN(TestTimelineTrack)
#include "test_timeline_track.moc"
