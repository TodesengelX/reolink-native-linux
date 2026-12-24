#include "device/PlaybackSearchGate.h"

#include <QtTest>

// One playback day search per camera lens, the newest request wins (audit
// P3: a slow day A search finishing after day B's put A's bars under B).
class TestPlaybackSearchGate : public QObject
{
    Q_OBJECT

    using Token = PlaybackSearchGate::Token;

private slots:
    void idleSlotStartsAtOnce()
    {
        PlaybackSearchGate gate;
        Token started = 0;
        const Token t = gate.request("cam", "A", [&](Token tok) { started = tok; });
        QVERIFY(t != 0);
        QCOMPARE(started, t);
        QVERIFY(gate.isRunning("cam", t));
        QVERIFY(gate.finish("cam", t));
        QVERIFY(!gate.isRunning("cam", t));
    }

    void latestRequestWins()
    {
        PlaybackSearchGate gate;
        QStringList sent;
        QHash<QString, Token> tokens;
        auto ask = [&](const QString &day) {
            return gate.request("cam", day, [&, day](Token tok) {
                sent << day;
                tokens[day] = tok;
            });
        };
        ask("A");
        QCOMPARE(ask("B"), Token(0)); // waits behind A
        QCOMPARE(ask("C"), Token(0)); // replaces B
        QCOMPARE(sent, QStringList({"A"}));
        QVERIFY(gate.hasWaiting("cam"));
        // A's result is stale; C starts, B never goes out.
        QVERIFY(!gate.finish("cam", tokens["A"]));
        QCOMPARE(sent, QStringList({"A", "C"}));
        QVERIFY(!gate.hasWaiting("cam"));
        QVERIFY(gate.finish("cam", tokens["C"]));
    }

    void staleTokenIsDropped()
    {
        PlaybackSearchGate gate;
        Token a = 0, b = 0;
        gate.request("cam", "A", [&](Token t) { a = t; });
        gate.request("cam", "B", [&](Token t) { b = t; });
        QVERIFY(!gate.finish("cam", a)); // starts B
        QVERIFY(b != 0 && b != a);
        // A second report of A (a late duplicate) changes nothing.
        QVERIFY(!gate.finish("cam", a));
        QVERIFY(gate.isRunning("cam", b));
        QVERIFY(!gate.finish("cam", 0));
        QVERIFY(!gate.finish("other", b));
        QVERIFY(gate.finish("cam", b));
    }

    void sameDayAgainWaits()
    {
        // The pending reload is stored without a date compare, so asking
        // again for the running day searches it once more after the first,
        // whose result is dropped.
        PlaybackSearchGate gate;
        int starts = 0;
        Token first = 0, second = 0;
        gate.request("cam", "A", [&](Token t) { ++starts; first = t; });
        QCOMPARE(gate.request("cam", "A", [&](Token t) { ++starts; second = t; }), Token(0));
        QCOMPARE(starts, 1);
        QVERIFY(gate.hasWaiting("cam"));
        QVERIFY(!gate.finish("cam", first));
        QCOMPARE(starts, 2);
        QVERIFY(second != 0 && second != first);
        QVERIFY(gate.finish("cam", second));
    }

    void backToRunningDayStillWaits()
    {
        // A -> B -> A: the second A replaces B and runs after the first A.
        PlaybackSearchGate gate;
        QStringList sent;
        Token a = 0, a2 = 0;
        gate.request("cam", "A", [&](Token t) { sent << "A"; a = t; });
        gate.request("cam", "B", [&](Token) { sent << "B"; });
        gate.request("cam", "A", [&](Token t) { sent << "A2"; a2 = t; });
        QVERIFY(gate.hasWaiting("cam"));
        QVERIFY(!gate.finish("cam", a));
        QCOMPARE(sent, QStringList({"A", "A2"}));
        QVERIFY(gate.finish("cam", a2));
    }

    void retryKeepsItsToken()
    {
        // A retry or transport fallback runs under the same token; a click
        // during it waits, and the retry's result is then stale.
        PlaybackSearchGate gate;
        Token a = 0, b = 0;
        gate.request("cam", "A", [&](Token t) { a = t; });
        // ... A's first try fails and is retried with `a` (no finish) ...
        QVERIFY(gate.isRunning("cam", a));
        gate.request("cam", "B", [&](Token t) { b = t; });
        QCOMPARE(b, Token(0));
        QVERIFY(gate.isRunning("cam", a)); // the retry is still the running one
        QVERIFY(!gate.finish("cam", a));   // retry done: stale, B starts
        QVERIFY(b != 0);
        QVERIFY(gate.finish("cam", b));
    }

    void slotsAreIndependent()
    {
        PlaybackSearchGate gate;
        Token l0 = 0, l1 = 0;
        gate.request("cam/0", "A", [&](Token t) { l0 = t; });
        gate.request("cam/1", "A", [&](Token t) { l1 = t; });
        QVERIFY(l0 && l1 && l0 != l1);
        QVERIFY(gate.finish("cam/1", l1));
        QVERIFY(gate.finish("cam/0", l0));
    }

    void startMayFinishSynchronously()
    {
        // An early failure (device not ready) finishes inside start; the
        // waiting search behind it then starts in turn.
        PlaybackSearchGate gate;
        Token a = 0;
        QStringList sent;
        gate.request("cam", "A", [&](Token t) { a = t; sent << "A"; });
        gate.request("cam", "B", [&](Token t) {
            sent << "B";
            QVERIFY(gate.finish("cam", t)); // fails at once, nothing waits
        });
        QVERIFY(!gate.finish("cam", a));
        QCOMPARE(sent, QStringList({"A", "B"}));
        QVERIFY(!gate.hasWaiting("cam"));
        // The slot is free again.
        Token c = 0;
        QVERIFY(gate.request("cam", "C", [&](Token t) { c = t; }) != 0);
        QVERIFY(gate.finish("cam", c));
    }
};

QTEST_GUILESS_MAIN(TestPlaybackSearchGate)
#include "test_playback_search_gate.moc"
