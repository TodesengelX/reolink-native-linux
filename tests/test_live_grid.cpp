#include <QFile>
#include <QJSEngine>
#include <QtTest>

// The live grid's shape (src/ui/qml/pages/LiveGrid.js): a wide window gets
// wider grids, an ordinary one keeps the classic shape, 2 stays side by side,
// and a window near the point where two shapes are equal keeps its shape.

namespace {

// gridArea.gap in LiveViewPage.qml.
constexpr int kGap = 4;

} // namespace

class TestLiveGrid : public QObject
{
    Q_OBJECT

    QJSEngine m_js;

    QString shape(int n, int w, int h, int curCols = 0, int curRows = 0)
    {
        QJSValue current = QJSValue::NullValue;
        if (curCols > 0) {
            current = m_js.newArray(2);
            current.setProperty(0, curCols);
            current.setProperty(1, curRows);
        }
        const QJSValue r = m_js.globalObject().property(QStringLiteral("shapeFor"))
                               .call({n, w, h, kGap, current});
        if (r.isError())
            return r.toString();
        return QStringLiteral("%1x%2").arg(r.property(0).toInt()).arg(r.property(1).toInt());
    }

private slots:
    void initTestCase()
    {
        QFile f(QStringLiteral(RL_QML_DIR "/pages/LiveGrid.js"));
        QVERIFY(f.open(QIODevice::ReadOnly));
        QString src = QString::fromUtf8(f.readAll());
        src.remove(QStringLiteral(".pragma library"));
        const QJSValue r = m_js.evaluate(src, f.fileName());
        QVERIFY2(!r.isError(), qPrintable(r.toString()));
    }

    // The polygon privacy mask editor's geometry (PolygonMask.js).
    void polygonMaskGeometry()
    {
        QFile f(QStringLiteral(RL_QML_DIR "/dialogs/PolygonMask.js"));
        QVERIFY(f.open(QIODevice::ReadOnly));
        QString src = QString::fromUtf8(f.readAll());
        src.remove(QStringLiteral(".pragma library"));
        QJSEngine js;
        QVERIFY(!js.evaluate(src, f.fileName()).isError());
        const auto is = [&js](const char *expr) {
            const QJSValue r = js.evaluate(QString::fromLatin1(expr));
            if (r.isError())
                qWarning() << expr << r.toString();
            return !r.isError() && r.toBool();
        };
        js.evaluate(QStringLiteral("function P(l) { return l.map(function (a) { return { x: a[0], y: a[1] }; }); }"));
        QVERIFY(is("isConvex(defaultArea(2560, 1440))"));
        QVERIFY(is("isConvex(P([[0,0],[5,0],[10,0],[10,10],[0,10]]))"));   // a corner on an edge
        QVERIFY(is("!isConvex(P([[0,0],[10,0],[4,4],[0,10]]))"));          // dented
        QVERIFY(is("!isConvex(P([[0,0],[10,10],[10,0],[0,10]]))"));        // crossed
        QVERIFY(is("!isConvex(P([[0,10],[6,-8],[-9,3],[9,3],[-6,-8]]))")); // a star: every turn one way
        QVERIFY(is("!isConvex(P([[0,0],[10,0],[10,10],[10,10],[0,10]]))")); // a repeat
        // An edge's middle lands between pixels: still convex.
        QVERIFY(is("(function () { var a = P([[1,2],[100,7],[97,60],[3,59]]);"
                   " for (var i = 0; i < 4; ++i) { var b = withMidpoint(a, i, 200, 200);"
                   " if (!b || b.length !== 5 || !isConvex(b)) return false; } return true; })()"));
        // Another size keeps every area convex and inside.
        QVERIFY(is("(function () { var a = withMidpoint(P([[1,2],[100,7],[97,60],[3,59]]), 0, 200, 200);"
                   " var b = scaled([a], 200, 200, 97, 61)[0];"
                   " return b.length === 5 && isConvex(b) && b.every(function (p) { return p.x >= 0 && p.x <= 97 && p.y >= 0 && p.y <= 61; }); })()"));
        QVERIFY(is("moved(P([[0,0],[10,0],[10,10],[0,10]]), -50, 500, 100, 100)[2].y === 100"));
        QVERIFY(is("moved(P([[0,0],[10,0],[10,10],[0,10]]), -50, 500, 100, 100)[0].x === 0"));
        QVERIFY(is("contains(defaultArea(100, 100), 50, 50) && !contains(defaultArea(100, 100), 10, 50)"));
        QVERIFY(is("pointCount(5, 8, [4, 8, 6]) === 6 && pointCount(9, 8, [16]) === 0 && pointCount(3, 8, [4]) === 0"));
    }

    void shapes_data()
    {
        QTest::addColumn<int>("n");
        QTest::addColumn<int>("w");
        QTest::addColumn<int>("h");
        QTest::addColumn<QString>("expected");

        // 5120x1440 ultrawide, windowed (grid area about 4800x1340).
        QTest::newRow("uw 1") << 1 << 4800 << 1340 << "1x1";
        QTest::newRow("uw 2") << 2 << 4800 << 1340 << "2x1";
        QTest::newRow("uw 4") << 4 << 4800 << 1340 << "2x2";
        QTest::newRow("uw 6") << 6 << 4800 << 1340 << "3x2";
        QTest::newRow("uw 8") << 8 << 4800 << 1340 << "4x2";
        QTest::newRow("uw 9") << 9 << 4800 << 1340 << "5x2";
        QTest::newRow("uw 12") << 12 << 4800 << 1340 << "6x2";
        QTest::newRow("uw 16") << 16 << 4800 << 1340 << "6x3";
        // A 1280x720 window (grid area about 1264x620): only 12 and 8 change.
        QTest::newRow("hd 4") << 4 << 1264 << 620 << "2x2";
        QTest::newRow("hd 6") << 6 << 1264 << 620 << "3x2";
        QTest::newRow("hd 8") << 8 << 1264 << 620 << "3x3";
        QTest::newRow("hd 9") << 9 << 1264 << 620 << "3x3";
        QTest::newRow("hd 12") << 12 << 1264 << 620 << "4x3";
        QTest::newRow("hd 16") << 16 << 1264 << 620 << "4x4";
        // Narrower than 16:9: the classic 12 stays.
        QTest::newRow("narrow 9") << 9 << 1000 << 620 << "3x3";
        QTest::newRow("narrow 12") << 12 << 1000 << 620 << "3x4";
        // 2 stays side by side even in a tall window (issue #51).
        QTest::newRow("tall 2") << 2 << 600 << 1200 << "2x1";
        // Not laid out yet: the classic shape.
        QTest::newRow("unsized 12") << 12 << 0 << 0 << "3x4";
    }

    void shapes()
    {
        QFETCH(int, n);
        QFETCH(int, w);
        QFETCH(int, h);
        QFETCH(QString, expected);
        QCOMPARE(shape(n, w, h), expected);
    }

    // Near the 3x4 / 4x3 crossover for 12 the shape on screen stays; it
    // changes only once the other is clearly (7 %) better.
    void hysteresis()
    {
        QCOMPARE(shape(12, 1100, 620), QStringLiteral("3x4"));
        QCOMPARE(shape(12, 1100, 620, 4, 3), QStringLiteral("4x3"));
        QCOMPARE(shape(12, 1100, 620, 3, 4), QStringLiteral("3x4"));
        QCOMPARE(shape(12, 1200, 620, 3, 4), QStringLiteral("4x3"));
        QCOMPARE(shape(12, 960, 620, 4, 3), QStringLiteral("3x4"));
        // A shape that can't hold the preset is ignored.
        QCOMPARE(shape(12, 4800, 1340, 2, 2), QStringLiteral("6x2"));
    }

    // Every shape holds all n cameras and never leaves a whole row empty.
    void noEmptyRows()
    {
        const QList<QSize> areas{{4800, 1340}, {1264, 620}, {1000, 620}, {700, 1300}, {3000, 400}};
        for (const QSize &a : areas) {
            for (int n : {1, 2, 4, 6, 8, 9, 12, 16}) {
                const QJSValue r = m_js.globalObject().property(QStringLiteral("shapeFor"))
                                       .call({n, a.width(), a.height(), kGap});
                const int c = r.property(0).toInt();
                const int rows = r.property(1).toInt();
                QVERIFY2(c * rows >= n, qPrintable(QStringLiteral("%1 in %2x%3").arg(n).arg(c).arg(rows)));
                QVERIFY2((rows - 1) * c < n, qPrintable(QStringLiteral("%1 in %2x%3").arg(n).arg(c).arg(rows)));
            }
        }
    }

    // "Save layout": what is on screen, pane by pane. 1000 + row is a
    // split-out second lens.
    void rowsOnScreen()
    {
        const auto rows = [this](const QList<int> &slots_, int n, int maximized) {
            QJSValue s = m_js.newArray(slots_.size());
            for (int i = 0; i < slots_.size(); ++i)
                s.setProperty(i, slots_[i]);
            const QJSValue r = m_js.globalObject().property(QStringLiteral("rowsOnScreen"))
                                   .call({s, n, maximized, 1000});
            return r.toString(); // "2,0,-1", or the error
        };
        QCOMPARE(rows({2, 0, -1, 1, 3}, 4, -1), QStringLiteral("2,0,-1,1")); // 3 is off the grid
        QCOMPARE(rows({2, 0, -1, 1, 3}, 4, 3), QStringLiteral("3"));         // shown alone
        QCOMPARE(rows({1, 1001, 0, 1002}, 4, -1), QStringLiteral("1,-1,0,2"));
        QCOMPARE(rows({1, 1001}, 2, 1001), QStringLiteral("1"));
    }
};

QTEST_GUILESS_MAIN(TestLiveGrid)
#include "test_live_grid.moc"
