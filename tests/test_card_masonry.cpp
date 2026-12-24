#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QtTest>

// CardMasonry (the Settings cards in columns on wide windows):
//  - each card goes under the shortest column, in order;
//  - a card that grows, hides or shows keeps its column; a new one takes
//    the shortest column then;
//  - once ready, one rebalance deals the cards out again;
//  - a masonryGroup's cards are laid out as direct children;
//  - a fullSpan child spans every column and starts a new row below;
//  - Tab goes down each column, then on to the next;
//  - one column stacks like the ColumnLayout it replaces;
//  - tearing it down while children still change leaves no errors.

namespace {

const QString qmlDir = QStringLiteral(RL_QML_DIR);

QQuickItem *child(QObject *root, const char *name)
{
    return root->findChild<QQuickItem *>(QString::fromLatin1(name));
}

} // namespace

class TestCardMasonry : public QObject
{
    Q_OBJECT

    QTemporaryDir m_tmp;

private slots:
    void initTestCase()
    {
        // The real component and Theme, in a module of their own.
        QVERIFY(m_tmp.isValid());
        const QString mod = m_tmp.filePath(QStringLiteral("ReolinkApp"));
        QVERIFY(QDir().mkpath(mod));
        QVERIFY(QFile::copy(qmlDir + QStringLiteral("/Theme.qml"), mod + QStringLiteral("/Theme.qml")));
        QVERIFY(QFile::copy(qmlDir + QStringLiteral("/components/CardMasonry.qml"),
                            mod + QStringLiteral("/CardMasonry.qml")));
        QFile qd(mod + QStringLiteral("/qmldir"));
        QVERIFY(qd.open(QIODevice::WriteOnly));
        qd.write("module ReolinkApp\nsingleton Theme 1.0 Theme.qml\nCardMasonry 1.0 CardMasonry.qml\n");
    }

    void columns()
    {
        QTest::failOnWarning(QRegularExpression(QStringLiteral("CardMasonry|TypeError|ReferenceError|invalid context")));
        QQmlApplicationEngine engine;
        engine.addImportPath(m_tmp.path());
        engine.loadData(R"(
            import QtQuick
            import QtQuick.Layouts
            import ReolinkApp
            Window {
                id: w
                width: 1200; height: 800; visible: true
                property int cols: 3
                property bool ready: false
                property string settleKey: "dev1"
                property alias showMasonry: holder.active
                Loader {
                    id: holder
                    width: 1030
                    sourceComponent: CardMasonry {
                        objectName: "m"
                        width: 1030
                        spacing: 10
                        columns: cols
                        ready: w.ready
                        settleKey: w.settleKey
                        Rectangle { objectName: "a"; activeFocusOnTab: true; Layout.fillWidth: true; implicitHeight: 30 }
                        Rectangle { objectName: "b"; activeFocusOnTab: true; Layout.fillWidth: true; implicitHeight: 100 }
                        Rectangle { objectName: "c"; activeFocusOnTab: true; Layout.fillWidth: true; implicitHeight: 50 }
                        // A group: its cards laid out as direct children.
                        Item {
                            readonly property bool masonryGroup: true
                            Rectangle { objectName: "d"; activeFocusOnTab: true; Layout.fillWidth: true; implicitHeight: 20 }
                            Rectangle { objectName: "g"; activeFocusOnTab: true; visible: false
                                        Layout.fillWidth: true; implicitHeight: 15 }
                        }
                        Rectangle { objectName: "e"; activeFocusOnTab: true; property bool fullSpan: true
                                    Layout.fillWidth: true; implicitHeight: 20 }
                        Rectangle { objectName: "f"; activeFocusOnTab: true; Layout.fillWidth: true; implicitHeight: 10 }
                        Connections { target: null }
                    }
                }
            }
        )");
        QCOMPARE(engine.rootObjects().size(), 1);
        QObject *win = engine.rootObjects().first();
        auto *m = child(win, "m");
        QVERIFY(m);
        auto *a = child(win, "a"), *b = child(win, "b"), *c = child(win, "c"), *d = child(win, "d"),
             *e = child(win, "e"), *f = child(win, "f"), *g = child(win, "g");
        auto pos = [](QQuickItem *i) { return i->mapToItem(i->window()->contentItem(), QPointF(0, 0)); };
        const QPointF origin = pos(m);
        auto at = [&](QQuickItem *i) { return pos(i) - origin; };

        // Column width (1030 - 2 * 10) / 3 = 336. d (in the group) goes under
        // the shortest column, a's.
        QTRY_COMPARE(a->width(), 336.0);
        QCOMPARE(at(a), QPointF(0, 0));
        QCOMPARE(at(b), QPointF(346, 0));
        QCOMPARE(at(c), QPointF(692, 0));
        QCOMPARE(at(d), QPointF(0, 40));
        // e spans all, below the tallest column (b); f starts a new row.
        QCOMPARE(at(e), QPointF(0, 110));
        QCOMPARE(e->width(), 1030.0);
        QCOMPARE(at(f), QPointF(0, 140));
        QCOMPARE(m->implicitHeight(), 150.0);
        // Tab goes down a column, then on: a, d, b, c, e, f.
        QTRY_COMPARE(a->nextItemInFocusChain(true), d);
        QCOMPARE(d->nextItemInFocusChain(true), b);
        QCOMPARE(b->nextItemInFocusChain(true), c);
        QCOMPARE(c->nextItemInFocusChain(true), e);
        QCOMPARE(e->nextItemInFocusChain(true), f);

        // b grows: it keeps its column, d stays where it was.
        b->setProperty("implicitHeight", 200);
        QTRY_COMPARE(at(e).y(), 210.0);
        QCOMPARE(at(b).x(), 346.0);
        QCOMPARE(at(d), QPointF(0, 40));

        // c hides and shows: it keeps its column.
        c->setVisible(false);
        QTRY_COMPARE(at(e).y(), 210.0);
        c->setVisible(true);
        QTRY_COMPARE(at(c), QPointF(692, 0));
        QCOMPARE(at(d), QPointF(0, 40));

        // g appears: the shortest column then (c's, 60).
        g->setVisible(true);
        QTRY_COMPARE(at(g), QPointF(692, 60));

        // b shrinks: nothing moves across while loading...
        b->setProperty("implicitHeight", 5);
        QTRY_COMPARE(at(e).y(), 85.0);
        QCOMPARE(at(d), QPointF(0, 40));
        // ...until the data is ready: one rebalance, shortest first
        // (d now under b, g under a).
        win->setProperty("ready", true);
        QTRY_COMPARE(at(d), QPointF(346, 15));
        QCOMPARE(at(g), QPointF(0, 40));

        // A reload after a save (ready false, then true) deals nothing out
        // again; another device (settleKey) does, once.
        b->setProperty("implicitHeight", 300);
        QTRY_COMPARE(at(e).y(), 340.0);
        win->setProperty("ready", false);
        win->setProperty("ready", true);
        QTest::qWait(800);
        QCOMPARE(at(d), QPointF(346, 310));
        win->setProperty("settleKey", "dev2");
        // a 0, b 1, c 2, d under a (40), g under c (60).
        QTRY_COMPARE(at(d), QPointF(0, 40));
        QCOMPARE(at(g), QPointF(692, 60));
        b->setProperty("implicitHeight", 5);
        win->setProperty("settleKey", "dev1");
        QTRY_COMPARE(at(d), QPointF(346, 15));

        // One column: a plain stack at the full width, Tab in written order.
        win->setProperty("cols", 1);
        QTRY_COMPARE(a->width(), 1030.0);
        QCOMPARE(at(a).y(), 0.0);
        QCOMPARE(at(b).y(), 40.0);
        QCOMPARE(at(c).y(), 55.0);
        QCOMPARE(at(d).y(), 115.0);
        QCOMPARE(at(g).y(), 145.0);
        QCOMPARE(at(e).y(), 170.0);
        QCOMPARE(at(f).y(), 200.0);
        QCOMPARE(m->implicitHeight(), 210.0);
        QTRY_COMPARE(a->nextItemInFocusChain(true), b);
        QCOMPARE(c->nextItemInFocusChain(true), d);
        QCOMPARE(g->nextItemInFocusChain(true), e);

        // Torn down (a section switch): no warnings while it goes.
        win->setProperty("showMasonry", false);
        QTest::qWait(50);
    }

    // A group's cards spread over the columns, and Tab follows the columns
    // through them; a hidden group's cards go and come back to their columns.
    void groupAcrossColumns()
    {
        QTest::failOnWarning(QRegularExpression(QStringLiteral("CardMasonry|TypeError|ReferenceError|invalid context")));
        QQmlApplicationEngine engine;
        engine.addImportPath(m_tmp.path());
        engine.loadData(R"(
            import QtQuick
            import QtQuick.Layouts
            import ReolinkApp
            Window {
                width: 1200; height: 800; visible: true
                property bool groupShown: true
                CardMasonry {
                    objectName: "m"
                    width: 1030
                    spacing: 10
                    columns: 3
                    ready: false
                    Rectangle { objectName: "a"; activeFocusOnTab: true; Layout.fillWidth: true; implicitHeight: 100 }
                    Rectangle { objectName: "b"; activeFocusOnTab: true; Layout.fillWidth: true; implicitHeight: 50 }
                    // A group hidden from the start: the cards after it stay
                    // direct children, in order.
                    Item {
                        readonly property bool masonryGroup: true
                        visible: false
                        Rectangle { objectName: "h0"; activeFocusOnTab: true; Layout.fillWidth: true; implicitHeight: 70 }
                    }
                    Item {
                        readonly property bool masonryGroup: true
                        visible: groupShown
                        Rectangle { objectName: "r0"; activeFocusOnTab: true; Layout.fillWidth: true; implicitHeight: 30 }
                        Rectangle { objectName: "r1"; activeFocusOnTab: true; Layout.fillWidth: true; implicitHeight: 30 }
                        Rectangle { objectName: "r2"; activeFocusOnTab: true; Layout.fillWidth: true; implicitHeight: 20 }
                    }
                    Rectangle { objectName: "ld"; activeFocusOnTab: true; Layout.fillWidth: true; implicitHeight: 10 }
                    Rectangle { objectName: "c"; activeFocusOnTab: true; Layout.fillWidth: true; implicitHeight: 10 }
                }
            }
        )");
        QCOMPARE(engine.rootObjects().size(), 1);
        QObject *win = engine.rootObjects().first();
        auto *m = child(win, "m");
        QVERIFY(m);
        auto *a = child(win, "a"), *b = child(win, "b"), *r0 = child(win, "r0"), *r1 = child(win, "r1"),
             *r2 = child(win, "r2"), *ld = child(win, "ld"), *c = child(win, "c");
        auto at = [&](QQuickItem *i) { return i->mapToItem(m, QPointF(0, 0)); };

        // Columns: [a] [b r2 c] [r0 r1 ld].
        QTRY_COMPARE(at(r0), QPointF(692, 0));
        QVERIFY(!child(win, "h0")->isVisible());
        QCOMPARE(at(r1), QPointF(692, 40));
        QCOMPARE(at(r2), QPointF(346, 60));
        QCOMPARE(at(ld), QPointF(692, 80));
        QCOMPARE(at(c), QPointF(346, 90));
        // Tab: a, b, r2, c, r0, r1, ld.
        QTRY_COMPARE(a->nextItemInFocusChain(true), b);
        QCOMPARE(b->nextItemInFocusChain(true), r2);
        QCOMPARE(r2->nextItemInFocusChain(true), c);
        QCOMPARE(c->nextItemInFocusChain(true), r0);
        QCOMPARE(r0->nextItemInFocusChain(true), r1);
        QCOMPARE(r1->nextItemInFocusChain(true), ld);

        // The group hides: its cards go; back, they keep their columns.
        win->setProperty("groupShown", false);
        QTRY_VERIFY(!r0->isVisible());
        QVERIFY(!r2->isVisible());
        QTRY_COMPARE(at(ld), QPointF(692, 0));
        QCOMPARE(at(c), QPointF(346, 60));
        win->setProperty("groupShown", true);
        QTRY_VERIFY(r0->isVisible());
        QTRY_COMPARE(at(r0), QPointF(692, 0));
        QCOMPARE(at(r2), QPointF(346, 60));
        QCOMPARE(at(c), QPointF(346, 90));
        QTRY_COMPARE(c->nextItemInFocusChain(true), r0);
        QCOMPARE(r1->nextItemInFocusChain(true), ld);
    }
};

QTEST_MAIN(TestCardMasonry)
#include "test_card_masonry.moc"
