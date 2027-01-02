#include "device/SavedLayouts.h"

#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QtTest>

using namespace rl;

class TestSavedLayouts : public QObject
{
    Q_OBJECT

    const QString left = "HDMI-2", right = "HDMI-3";
    const LayoutDisplay leftOne{"DEL", "DELL U2419H", "", "HDMI-2", {1920, 1080}};
    const LayoutDisplay rightOne{"DEL", "DELL 1907FP", "", "HDMI-3", {1280, 1024}};

    static QVariantMap on(QVariantMap layout, int display)
    {
        layout["displayChosen"] = true;
        layout["displayIndex"] = display;
        return layout;
    }
    static QVariantMap automatic(QVariantMap layout)
    {
        layout["autostart"] = true;
        return layout;
    }

    static QVariantMap make(const QString &name, int preset, const QStringList &cameras)
    {
        return {{"name", name}, {"preset", preset}, {"cameras", cameras}};
    }
    // The display a layout is on, "" when it isn't showing.
    static QString displayOf(const SavedLayouts &m, qint64 id)
    {
        for (const QVariant &w : m.windows())
            if (w.toMap().value("layoutId").toLongLong() == id)
                return w.toMap().value("displayName").toString();
        return {};
    }

    static QString playedBy(const SavedLayouts &m, const QString &camera)
    {
        return m.shownCameras().value(camera).toMap().value("name").toString();
    }

private slots:
    void initTestCase()
    {
        // QSettings must not touch the real profile.
        QVERIFY(m_dir.isValid());
        qputenv("XDG_CONFIG_HOME", m_dir.path().toUtf8());
        QCoreApplication::setOrganizationName(QStringLiteral("reolink-linux-test"));
    }

    void layoutsSurviveReopening()
    {
        const QString path = m_dir.filePath("reopen.db");
        {
            Database db(path, "layouts_1");
            QVERIFY(db.open());
            SavedLayouts m(&db);
            m.setDisplays({leftOne});
            QVariantMap s = make("  Drive  way ", 6, {"3:0", "2:0", "6:0", "5:0", "4:0", "8:0"});
            s["fullScreen"] = false;
            const qint64 id = m.save(s);
            QVERIFY(id > 0);
            m.start(id, left);
            QCOMPARE(displayOf(m, id), left);
        }
        Database db(path, "layouts_2");
        QVERIFY(db.open());
        SavedLayouts m(&db);
        m.setDisplays({leftOne});
        QVERIFY(m.windows().isEmpty()); // showing one is never remembered
        QCOMPARE(m.layouts().size(), 1);
        const QVariantMap s = m.layouts().first().toMap();
        QCOMPARE(s["name"].toString(), "Drive way");
        QCOMPARE(s["preset"].toInt(), 6);
        QCOMPARE(s["cameras"].toStringList(),
                 QStringList({"3:0", "2:0", "6:0", "5:0", "4:0", "8:0"}));
        QCOMPARE(s["fullScreen"].toBool(), false);
        // Full screen unless told otherwise; a save that doesn't say keeps it.
        const qint64 other = m.save(make("B", 1, {"1:0"}));
        QCOMPARE(m.layout(other)["fullScreen"].toBool(), true);
        QVariantMap again = s;
        again.remove("fullScreen");
        QVERIFY(m.save(again) > 0);
        QCOMPARE(m.layout(s["id"].toLongLong())["fullScreen"].toBool(), false);
    }

    void rejectsWhatCannotBeShown()
    {
        Database db(m_dir.filePath("reject.db"), "layouts_reject");
        QVERIFY(db.open());
        SavedLayouts m(&db);
        QCOMPARE(m.save(make(" ", 1, {})), -1);
        QCOMPARE(m.save(make("a", 5, {})), -1);
        QVERIFY(m.layouts().isEmpty());
        // One entry per pane, a camera only once.
        const qint64 id = m.save(make("a", 4, {"1:0", "1:0", "2:0"}));
        QCOMPARE(m.layout(id)["cameras"].toStringList(), QStringList({"1:0", "", "2:0", ""}));
    }

    // Windows open next to whatever is on the display.
    void onlyFullScreenReplaces()
    {
        Database db(m_dir.filePath("windows.db"), "layouts_windows");
        QVERIFY(db.open());
        SavedLayouts m(&db);
        m.setDisplays({leftOne});
        const auto add = [&](const QString &name, bool full) {
            QVariantMap s = make(name, 1, {"1:0"});
            s["fullScreen"] = full;
            return m.save(s);
        };
        const qint64 full = add("Full", true), full2 = add("Full 2", true);
        const qint64 win = add("Window", false), win2 = add("Window 2", false);
        m.start(full, left);
        m.start(win, left);
        m.start(win2, left);
        QCOMPARE(m.windows().size(), 3);
        m.start(full2, left); // only the full-screen one goes
        QCOMPARE(m.windows().size(), 3);
        QCOMPARE(displayOf(m, full), QString());

        // F11 counts: what is in a window now stays, what is full screen goes.
        m.placed(full2, left, false);
        m.placed(win, left, true);
        m.start(full, left);
        QCOMPARE(displayOf(m, full2), left);
        QCOMPARE(displayOf(m, win), QString());
        QCOMPARE(displayOf(m, win2), left);
    }

    void oneFullScreenPerDisplay()
    {
        Database db(m_dir.filePath("one.db"), "layouts_one");
        QVERIFY(db.open());
        SavedLayouts m(&db);
        m.setDisplays({leftOne, rightOne});
        const qint64 a = m.save(make("A", 1, {"1:0"}));
        const qint64 b = m.save(make("B", 6, {"3:0"}));
        const qint64 c = m.save(make("C", 1, {"2:0"}));

        m.start(a, left);
        m.start(b, right); // the app was moved to the other display
        QCOMPARE(displayOf(m, a), left);
        QCOMPARE(displayOf(m, b), right);
        QCOMPARE(playedBy(m, "1:0"), "A");

        m.start(c, left); // replaces A, leaves B
        QCOMPARE(m.windows().size(), 2);
        QCOMPARE(displayOf(m, c), left);
        QVERIFY(!m.layout(a)["showing"].toBool());
        QVERIFY(!m.shownCameras().contains("1:0"));

        // Editing one that is on leaves it on.
        QVariantMap edited = m.layout(c);
        edited["cameras"] = QStringList{"7:0"};
        QCOMPARE(m.save(edited), c);
        QCOMPARE(displayOf(m, c), left);
        QVERIFY(m.shownCameras().contains("7:0"));

        m.remove(c);
        QCOMPARE(m.windows().size(), 1);
        m.stopAll();
        QVERIFY(m.windows().isEmpty());
    }

    void followsItsWindow()
    {
        Database db(m_dir.filePath("move.db"), "layouts_move");
        QVERIFY(db.open());
        SavedLayouts m(&db);
        m.setDisplays({leftOne, rightOne});
        const qint64 a = m.save(make("A", 1, {"1:0"}));
        const qint64 b = m.save(make("B", 1, {"2:0"}));
        m.start(a, left);
        m.placed(a, right, false);
        QCOMPARE(displayOf(m, a), right);
        m.start(b, left); // free now: A stays
        QCOMPARE(m.windows().size(), 2);
    }

    void disconnectedDisplay()
    {
        Database db(m_dir.filePath("unplug.db"), "layouts_unplug");
        QVERIFY(db.open());
        SavedLayouts m(&db);
        m.setDisplays({leftOne, rightOne});
        const qint64 a = m.save(make("A", 1, {"1:0"}));
        const qint64 b = m.save(make("B", 1, {"2:0"}));
        m.start(a, left);
        m.start(b, right);
        m.setDisplays({leftOne});
        m.placed(b, left, true); // Qt pushes the window over: not the user's move
        QCOMPARE(displayOf(m, a), left);
        QVERIFY(!m.layout(b)["showing"].toBool());
        m.setDisplays({leftOne, rightOne});
        QCOMPARE(displayOf(m, b), right);
        // Shown again while its display is away: it opens where the app is.
        m.setDisplays({leftOne});
        m.start(b, left);
        QCOMPARE(displayOf(m, b), left);
        m.setDisplays({leftOne, rightOne});
        QCOMPARE(m.windows().size(), 1);
    }

    void opensOnItsOwnDisplay()
    {
        const QString path = m_dir.filePath("own.db");
        qint64 a = 0;
        {
            Database db(path, "layouts_own_1");
            QVERIFY(db.open());
            SavedLayouts m(&db);
            m.setDisplays({leftOne, rightOne});
            a = m.save(on(make("A", 1, {"1:0"}), 1));
        }
        Database db(path, "layouts_own_2");
        QVERIFY(db.open());
        SavedLayouts m(&db);
        m.setDisplays({leftOne, rightOne});
        QCOMPARE(m.layout(a)["displayLabel"].toString(), "DELL 1907FP: 1280x1024 (HDMI-3)");
        m.start(a, left); // wherever the app is
        QCOMPARE(displayOf(m, a), right);

        // Given another display while it is on, it opens there.
        const int opening = m.windows().first().toMap()["opening"].toInt();
        QCOMPARE(m.save(on(m.layout(a), 0)), a);
        QCOMPARE(displayOf(m, a), left);
        QVERIFY(m.windows().first().toMap()["opening"].toInt() != opening);

        // No display of its own any more: stays put, and next time follows the app.
        QVariantMap any = m.layout(a);
        any["displayChosen"] = false;
        m.save(any);
        QCOMPARE(displayOf(m, a), left);
        m.stop(a);
        m.start(a, right);
        QCOMPARE(displayOf(m, a), right);
    }

    void cameraPlaysInOneLayoutOnly()
    {
        Database db(m_dir.filePath("shared.db"), "layouts_shared");
        QVERIFY(db.open());
        SavedLayouts m(&db);
        m.setDisplays({leftOne, rightOne});
        const auto add = [&](const QString &name, int preset, const QStringList &cameras) {
            QVariantMap l = make(name, preset, cameras);
            l["fullScreen"] = false;
            return m.save(l);
        };
        const qint64 alone = add("Alone", 1, {"1:0"});
        const qint64 a = add("A", 2, {"1:0", "2:0"});
        const qint64 b = add("B", 2, {"2:0", "3:0"});
        m.start(b, left);
        m.start(a, right);
        QCOMPARE(playedBy(m, "2:0"), "A"); // opened last
        QCOMPARE(playedBy(m, "3:0"), "B");
        m.stop(a);
        QCOMPARE(playedBy(m, "2:0"), "B"); // back to the one still open
        // A layout of just that camera keeps it, whichever came first.
        m.start(alone, left);
        m.start(a, left);
        QCOMPARE(playedBy(m, "1:0"), "Alone");
        QCOMPARE(playedBy(m, "2:0"), "A");
        m.stop(alone);
        QCOMPARE(playedBy(m, "1:0"), "A");
        // Not one that is waiting for its display.
        m.stopAll();
        m.start(b, right);
        m.start(a, left);
        m.setDisplays({rightOne});
        QCOMPARE(playedBy(m, "2:0"), "B");
    }

    void streamLimit()
    {
        const QString path = m_dir.filePath("limit.db");
        Database db(path, "layouts_limit");
        QVERIFY(db.open());
        SavedLayouts m(&db);
        QCOMPARE(m.streamLimit(), 1);
        m.setDisplays({leftOne, rightOne});
        QVector<qint64> ids;
        for (const QString name : {"A", "B", "C"}) {
            QVariantMap l = make(name, 2, {"1:0"});
            l["fullScreen"] = false;
            ids << m.save(l);
        }
        const auto playing = [&] {
            QStringList out;
            for (const QVariant &id : m.shownCameras().value("1:0").toMap().value("ids").toList())
                out << m.layout(id.toLongLong())["name"].toString();
            return out.join(',');
        };
        const auto full = [&] { return m.shownCameras().value("1:0").toMap().value("full").toBool(); };
        m.start(ids[0], left);
        QVERIFY(full()); // Live View's copy rests
        m.setStreamLimit(2);
        QVERIFY(!full()); // room for it
        m.start(ids[1], left);
        QVERIFY(full());
        m.start(ids[2], left);
        QCOMPARE(playing(), "C,B"); // opened last
        m.setStreamLimit(0);
        QCOMPARE(playing(), "C,B,A");
        QVERIFY(!full());
        m.setStreamLimit(2);
        QCOMPARE(SavedLayouts(&db).streamLimit(), 2); // remembered
        m.setStreamLimit(1);
        QCOMPARE(playing(), "C");
    }

    void duplicates()
    {
        Database db(m_dir.filePath("copy.db"), "layouts_copy");
        QVERIFY(db.open());
        SavedLayouts m(&db);
        m.setDisplays({leftOne, rightOne});
        QVariantMap l = automatic(on(make("Front", 4, {"1:0", "", "2:0"}), 1));
        l["fullScreen"] = false;
        const qint64 a = m.save(l);
        const qint64 b = m.duplicate(a);
        QVERIFY(b > 0 && b != a);
        const QVariantMap copy = m.layout(b);
        QCOMPARE(copy["name"].toString(), "Front 2");
        QCOMPARE(copy["cameras"], m.layout(a)["cameras"]);
        QCOMPARE(copy["preset"].toInt(), 4);
        QCOMPARE(copy["fullScreen"].toBool(), false);
        QCOMPARE(copy["displayIndex"].toInt(), 1);
        QCOMPARE(copy["autostart"].toBool(), false);
        QCOMPARE(m.layout(m.duplicate(a))["name"].toString(), "Front 3");
        QCOMPARE(m.layout(m.duplicate(b))["name"].toString(), "Front 4");
        // As long as the editor allows, and still a name of its own.
        const qint64 big = m.save(make(QString(60, 'x'), 1, {"1:0"}));
        const QString name = m.layout(m.duplicate(big))["name"].toString();
        QCOMPARE(name.size(), 60);
        QVERIFY(name.endsWith("x 2"));
        QCOMPARE(m.duplicate(999), -1);
        QCOMPARE(db.layouts().size(), 6);
    }

    void waitsForItsDisplay()
    {
        Database db(m_dir.filePath("wait.db"), "layouts_wait");
        QVERIFY(db.open());
        SavedLayouts m(&db);
        m.setDisplays({leftOne, rightOne});
        const qint64 a = m.save(on(make("A", 1, {"1:0"}), 1));
        m.setDisplays({leftOne});
        m.start(a, left);
        QVERIFY(m.windows().isEmpty());
        QVERIFY(m.layout(a)["waiting"].toBool());
        QVERIFY(!m.shownCameras().contains("1:0")); // Live View goes on playing it
        // Saving it meanwhile keeps the display.
        m.save(m.layout(a));
        QVERIFY(m.layout(a)["displayChosen"].toBool());
        // Back, on another port: still the same model.
        LayoutDisplay moved = rightOne;
        moved.connector = "DP-1";
        m.setDisplays({leftOne, moved});
        QCOMPARE(displayOf(m, a), "DP-1");
        QVERIFY(!m.layout(a)["waiting"].toBool());
    }

    void twoDisplaysOfOneModel()
    {
        Database db(m_dir.filePath("twins.db"), "layouts_twins");
        QVERIFY(db.open());
        SavedLayouts m(&db);
        LayoutDisplay twin = leftOne;
        twin.connector = "DP-1";
        m.setDisplays({leftOne, twin});
        const qint64 a = m.save(on(make("A", 1, {"1:0"}), 0));
        const qint64 b = m.save(on(make("B", 1, {"2:0"}), 1));
        m.start(a, left);
        m.start(b, left);
        QCOMPARE(displayOf(m, a), left);
        QCOMPARE(displayOf(m, b), "DP-1");
        // The twin is gone: B doesn't push A out.
        m.setDisplays({leftOne});
        QCOMPARE(displayOf(m, a), left);
        QVERIFY(m.layout(b)["waiting"].toBool());

        using S = SavedLayouts;
        LayoutDisplay s1 = leftOne, s2 = twin; // serial numbers settle it
        s1.serial = "S1";
        s2.serial = "S2";
        QCOMPARE(S::matchDisplay(s1, s2), S::NoMatch);
        s2.serial = "S1";
        QCOMPARE(S::matchDisplay(s1, s2), S::Exact);
        // X11: connector only.
        QCOMPARE(S::matchDisplay(leftOne, {"", "", "", "HDMI-2", {}}), S::Exact);
        QCOMPARE(S::matchDisplay(leftOne, {"", "", "", "HDMI-3", {}}), S::NoMatch);
    }

    // One display, on another port now. A layout saved there anew must not
    // make the older ones take it for a second display.
    void displayMovedPorts()
    {
        Database db(m_dir.filePath("ports.db"), "layouts_ports");
        QVERIFY(db.open());
        SavedLayouts m(&db);
        m.setDisplays({leftOne});
        const qint64 a = m.save(on(make("A", 1, {"1:0"}), 0));
        LayoutDisplay moved = leftOne;
        moved.connector = "DP-1";
        m.setDisplays({moved});
        const qint64 b = m.save(on(make("B", 1, {"2:0"}), 0));
        m.start(a, "DP-1");
        QCOMPARE(displayOf(m, a), "DP-1");
        m.start(b, "DP-1"); // full screen too: replaces A
        QCOMPARE(displayOf(m, b), "DP-1");
        QCOMPARE(m.windows().size(), 1);
    }

    void startsAutomatically()
    {
        Database db(m_dir.filePath("auto.db"), "layouts_auto");
        QVERIFY(db.open());
        SavedLayouts m(&db);
        m.setDisplays({leftOne, rightOne});
        m.save(make("Not asked for", 1, {"9:0"}));
        const qint64 here = m.save(automatic(make("Here", 1, {"1:0"})));
        const qint64 here2 = m.save(automatic(make("Here too", 1, {"2:0"})));
        const qint64 own = m.save(automatic(on(make("Own", 1, {"3:0"}), 1)));
        const qint64 own2 = m.save(automatic(on(make("Own 2", 1, {"4:0"}), 1)));
        m.startAutomatic();
        // Before the window exists: Live View already leaves their cameras alone.
        QCOMPARE(displayOf(m, own), right);
        QCOMPARE(m.windows().size(), 1);
        QVERIFY(m.shownCameras().contains("1:0"));
        QVERIFY(!m.shownCameras().contains("9:0"));
        m.setAppDisplay(left);
        QCOMPARE(displayOf(m, here), left);
        QCOMPARE(displayOf(m, here2), QString()); // both full screen: the first stays
        QCOMPARE(displayOf(m, own2), QString());
        QCOMPARE(m.windows().size(), 2);
        QVERIFY(!m.shownCameras().contains("2:0"));

        // The app turns out to be on a display that has one of its own.
        m.stopAll();
        m.startAutomatic();
        m.setAppDisplay(right);
        QCOMPARE(m.windows().size(), 1);
        QCOMPARE(displayOf(m, own), right);
    }

    // No display is connected when the app starts; one is plugged in later.
    void startsWithoutADisplay()
    {
        Database db(m_dir.filePath("nodisplay.db"), "layouts_nodisplay");
        QVERIFY(db.open());
        SavedLayouts m(&db);
        const qint64 first = m.save(automatic(make("First", 1, {"1:0"})));
        const qint64 second = m.save(automatic(make("Second", 1, {"2:0"})));
        m.startAutomatic();
        QVERIFY(m.shownCameras().contains("1:0")); // about to open
        m.setAppDisplay(QString());
        QVERIFY(m.windows().isEmpty());
        QVERIFY(m.shownCameras().isEmpty()); // Live View plays them meanwhile
        m.setDisplays({leftOne});
        m.setAppDisplay(left);
        QCOMPARE(displayOf(m, first), left);
        QCOMPARE(displayOf(m, second), QString()); // both full screen: the first stays
        QCOMPARE(m.windows().size(), 1);
        QVERIFY(m.shownCameras().contains("1:0"));
        QVERIFY(!m.shownCameras().contains("2:0"));
    }

    // The previous version's database, which only knew about full screen.
    void upgradesFromFullScreenOnly()
    {
        const QString path = m_dir.filePath("v4.db");
        {
            Database db(path, "layouts_v4_1");
            QVERIFY(db.open());
        }
        {
            QSqlDatabase old = QSqlDatabase::addDatabase("QSQLITE", "layouts_v4_2");
            old.setDatabaseName(path);
            QVERIFY(old.open());
            QSqlQuery q(old);
            for (const char *sql : {"ALTER TABLE layouts DROP COLUMN display_json",
                                    "ALTER TABLE layouts DROP COLUMN autostart",
                                    "UPDATE schema_version SET version = 4",
                                    "INSERT INTO layouts (name, preset, panes_json, full_screen)"
                                    " VALUES ('Mine', 1, '[\"1:0\"]', 0)"})
                QVERIFY2(q.exec(sql), sql);
        }
        QSqlDatabase::removeDatabase("layouts_v4_2");
        Database db(path, "layouts_v4_3");
        QVERIFY(db.open());
        QCOMPARE(db.layouts().size(), 1);
        QCOMPARE(db.layouts().first().cameras, QStringList({"1:0"}));
        QCOMPARE(db.layouts().first().fullScreen, false);
    }

    // A database from before saved layouts gets the new columns and keeps its rows.
    void upgradesAnOldDatabase()
    {
        const QString path = m_dir.filePath("old.db");
        {
            QSqlDatabase old = QSqlDatabase::addDatabase("QSQLITE", "layouts_old");
            old.setDatabaseName(path);
            QVERIFY(old.open());
            QSqlQuery q(old);
            for (const char *sql : {"CREATE TABLE schema_version (version INTEGER NOT NULL)",
                                    "INSERT INTO schema_version VALUES (3)",
                                    "CREATE TABLE layouts (id INTEGER PRIMARY KEY AUTOINCREMENT,"
                                    " name TEXT NOT NULL, preset INTEGER NOT NULL DEFAULT 4,"
                                    " panes_json TEXT NOT NULL DEFAULT '[]')",
                                    "INSERT INTO layouts (name) VALUES ('Old')"})
                QVERIFY(q.exec(sql));
        }
        QSqlDatabase::removeDatabase("layouts_old");
        Database db(path, "layouts_upgraded");
        QVERIFY(db.open());
        QCOMPARE(db.layouts().size(), 1);
        const LayoutRecord l = db.layouts().first();
        QCOMPARE(l.fullScreen, true);
        QCOMPARE(l.autostart, false);
        QVERIFY(l.display.connector.isEmpty());
    }

private:
    QTemporaryDir m_dir;
};

QTEST_GUILESS_MAIN(TestSavedLayouts)
#include "test_saved_layouts.moc"
