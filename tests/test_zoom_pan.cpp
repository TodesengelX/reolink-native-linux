#include <QFile>
#include <QJSEngine>
#include <QtTest>

// Digital zoom on the video views (src/ui/qml/components/ZoomPan.js): the
// wheel zooms around the cursor and a pinch around the fingers, the wheel's
// step follows the scroll amount, and the zoomed picture never leaves more
// black space than it had at 1x.

namespace {

// A 16:9 picture letterboxed in a taller pane, as logged from a live pane:
// the pane is 1097x759, the picture 1097x617 with bars above and below.
constexpr double kPaneW = 1097, kPaneH = 759;
constexpr double kPicW = 1097, kPicH = 617;

struct View {
    double zoom = 1, panX = 0, panY = 0;
};

} // namespace

class TestZoomPan : public QObject
{
    Q_OBJECT

    QJSEngine m_js;

    // Zoom by `factor` around (x, y) in pane coordinates.
    void zoomBy(View &v, double factor, double x, double y)
    {
        const QJSValue r = m_js.globalObject().property(QStringLiteral("zoomBy")).call(
            {v.zoom, v.panX, v.panY, factor, x - kPaneW / 2, y - kPaneH / 2, kPicW, kPicH});
        QVERIFY2(!r.isError(), qPrintable(r.toString()));
        v.zoom = r.property(QStringLiteral("zoom")).toNumber();
        v.panX = r.property(QStringLiteral("panX")).toNumber();
        v.panY = r.property(QStringLiteral("panY")).toNumber();
    }

    // A wheel event at (x, y).
    void wheel(View &v, int delta, double x, double y)
    {
        const QJSValue f = m_js.globalObject().property(QStringLiteral("wheelFactor")).call({delta});
        QVERIFY2(!f.isError(), qPrintable(f.toString()));
        zoomBy(v, f.toNumber(), x, y);
    }

    // Where the picture point shown at (x, y) at 1x is now (scale about the
    // pane's centre, then the pan, as the views' transforms do).
    static QPointF shownAt(const View &v, double x, double y)
    {
        return {kPaneW / 2 + v.zoom * (x - kPaneW / 2) + v.panX,
                kPaneH / 2 + v.zoom * (y - kPaneH / 2) + v.panY};
    }

private slots:
    void initTestCase()
    {
        QFile f(QStringLiteral(RL_QML_DIR "/components/ZoomPan.js"));
        QVERIFY(f.open(QIODevice::ReadOnly));
        QString src = QString::fromUtf8(f.readAll());
        src.remove(QStringLiteral(".pragma library"));
        const QJSValue r = m_js.evaluate(src, f.fileName());
        QVERIFY2(!r.isError(), qPrintable(r.toString()));
    }

    // The spot under the cursor stays put while zooming in and back out, also
    // next to the letterbox bars (the clock in a corner of the picture).
    void zoomsAroundTheCursor_data()
    {
        QTest::addColumn<double>("x");
        QTest::addColumn<double>("y");
        QTest::newRow("bottom right, above the bar") << 1024.0 << 675.0;
        QTest::newRow("top left, under the bar") << 31.0 << 89.0;
        QTest::newRow("centre") << 548.5 << 379.5;
    }
    void zoomsAroundTheCursor()
    {
        QFETCH(double, x);
        QFETCH(double, y);
        View v;
        for (int i = 0; i < 12; ++i) {
            wheel(v, 120, x, y);
            const QPointF p = shownAt(v, x, y);
            QVERIFY2(qAbs(p.x() - x) < 1e-6 && qAbs(p.y() - y) < 1e-6,
                     qPrintable(QStringLiteral("step %1: at %2,%3").arg(i).arg(p.x()).arg(p.y())));
        }
        QCOMPARE(v.zoom, 8.0);
        for (int i = 0; i < 12; ++i) {
            wheel(v, -120, x, y);
            const QPointF p = shownAt(v, x, y);
            QVERIFY(qAbs(p.x() - x) < 1e-6 && qAbs(p.y() - y) < 1e-6);
        }
        QCOMPARE(v.zoom, 1.0);
        QCOMPARE(v.panX, 0.0);
        QCOMPARE(v.panY, 0.0);
    }

    // Smooth-scrolling devices send a notch as several small deltas: together
    // they zoom as much as one 120 delta, not one full step each.
    void stepFollowsTheScrollAmount()
    {
        View one, many;
        wheel(one, 120, 548.5, 379.5);
        for (int i = 0; i < 8; ++i)
            wheel(many, 15, 548.5, 379.5);
        QVERIFY(one.zoom > 1.2 && one.zoom < 1.3);
        QVERIFY(qAbs(many.zoom - one.zoom) < 1e-9);
    }

    // A touchpad pinch comes as many small scale changes around the fingers'
    // centre: the spot there stays put too, and the zoom stops at 1x and 8x.
    void pinchZoomsAroundTheFingers()
    {
        View v;
        const double x = 1024, y = 675;
        for (int i = 0; i < 200; ++i) {
            zoomBy(v, 1.02, x, y);
            const QPointF p = shownAt(v, x, y);
            QVERIFY(qAbs(p.x() - x) < 1e-6 && qAbs(p.y() - y) < 1e-6);
        }
        QCOMPARE(v.zoom, 8.0);
        for (int i = 0; i < 200; ++i)
            zoomBy(v, 0.98, x, y);
        QCOMPARE(v.zoom, 1.0);
        QCOMPARE(v.panX, 0.0);
        QCOMPARE(v.panY, 0.0);
    }

    // With the cursor in a black bar the picture can't follow it: it stays
    // over its unzoomed area, so the bar doesn't grow.
    void barsNeverGrow()
    {
        View v;
        const double picTop = (kPaneH - kPicH) / 2;
        for (int i = 0; i < 6; ++i) {
            wheel(v, 120, 548.5, 5); // in the top bar
            QVERIFY(shownAt(v, 0, picTop).y() <= picTop + 1e-9);
            QVERIFY(shownAt(v, 0, picTop + kPicH).y() >= picTop + kPicH - 1e-9);
            QVERIFY(shownAt(v, 0, 0).x() <= 1e-9);
            QVERIFY(shownAt(v, kPicW, 0).x() >= kPicW - 1e-9);
        }
    }

    // Dragging is limited the same way (clampPan).
    void clampPan()
    {
        const auto clamp = [this](double pan, double size, double zoom) {
            return m_js.globalObject().property(QStringLiteral("clampPan"))
                .call({pan, size, zoom}).toNumber();
        };
        QCOMPARE(clamp(500, 600, 2), 300.0);
        QCOMPARE(clamp(-500, 600, 2), -300.0);
        QCOMPARE(clamp(100, 600, 2), 100.0);
        QCOMPARE(clamp(100, 600, 1), 0.0);
    }
};

QTEST_GUILESS_MAIN(TestZoomPan)
#include "test_zoom_pan.moc"
