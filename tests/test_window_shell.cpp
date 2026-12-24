// The window shell's C++ pieces: the start-on-login desktop entry and the
// main window's toast queue.
#include "ui/Autostart.h"
#include "ui/ToastQueue.h"

#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

using namespace rl;

class TestWindowShell : public QObject
{
    Q_OBJECT

private slots:
    void execPlainPathStaysBare()
    {
        QCOMPARE(autostart::quoteExecArg(QStringLiteral("/usr/bin/reolink-client")),
                 QStringLiteral("/usr/bin/reolink-client"));
    }

    void execPathWithSpaceAndDollarIsQuoted()
    {
        // An AppImage in "My Apps" with a $ in its name.
        QCOMPARE(autostart::quoteExecArg(QStringLiteral("/home/a/My Apps/Reolink$1.AppImage")),
                 QStringLiteral("\"/home/a/My Apps/Reolink\\$1.AppImage\""));
    }

    void execEscapesQuoteBacktickBackslashPercent()
    {
        QCOMPARE(autostart::quoteExecArg(QStringLiteral("/a\"b`c")),
                 QStringLiteral("\"/a\\\"b\\`c\""));
        // One backslash becomes four inside quotes (string unescape first).
        QCOMPARE(autostart::quoteExecArg(QStringLiteral("/a\\b")),
                 QStringLiteral("\"/a\\\\\\\\b\""));
        // % is doubled whether quoted or not.
        QCOMPARE(autostart::quoteExecArg(QStringLiteral("/opt/100%")), QStringLiteral("/opt/100%%"));
    }

    void desktopEntryUsesQuotedProgram()
    {
        const QString entry = autostart::desktopEntry(QStringLiteral("/home/a/My Apps/R.AppImage"));
        QVERIFY(entry.startsWith(QStringLiteral("[Desktop Entry]\n")));
        QVERIFY(entry.contains(QStringLiteral("\nExec=\"/home/a/My Apps/R.AppImage\" --start-hidden\n")));
        QVERIFY(entry.contains(QStringLiteral("\nType=Application\n")));
    }

    void flatpakCommandLineStartsHidden()
    {
        QCOMPARE(autostart::flatpakCommandLine(),
                 QStringList({QStringLiteral("reolink-client"), QStringLiteral("--start-hidden")}));
    }

    void toastShowsAtOnceThenHides()
    {
        ToastQueue q;
        q.setDuration(40);
        q.setGap(10);
        q.show(QStringLiteral("Snapshot saved"));
        QVERIFY(q.showing());
        QCOMPARE(q.text(), QStringLiteral("Snapshot saved"));
        QTRY_VERIFY_WITH_TIMEOUT(!q.showing(), 500);
        // The text stays for the fade-out.
        QCOMPARE(q.text(), QStringLiteral("Snapshot saved"));
    }

    void toastsQueueInsteadOfReplacing()
    {
        ToastQueue q;
        q.setDuration(40);
        q.setGap(10);
        QStringList seen;
        connect(&q, &ToastQueue::showingChanged, &q, [&] {
            if (q.showing())
                seen << q.text();
        });
        q.show(QStringLiteral("A"));
        q.show(QStringLiteral("B"), true);
        q.show(QStringLiteral("C"));
        QCOMPARE(q.text(), QStringLiteral("A"));
        QCOMPARE(q.waiting(), 2);
        QTRY_COMPARE_WITH_TIMEOUT(seen.size(), 3, 1000);
        QCOMPARE(seen, QStringList({QStringLiteral("A"), QStringLiteral("B"), QStringLiteral("C")}));
    }

    void toastRepeatIsShownOnce()
    {
        ToastQueue q;
        q.setDuration(1000);
        q.show(QStringLiteral("Operation failed."), true);
        q.show(QStringLiteral("Operation failed."), true);
        QCOMPARE(q.waiting(), 0);
        q.show(QStringLiteral("B"));
        q.show(QStringLiteral("C"));
        q.show(QStringLiteral("B")); // not the last one waiting, still a repeat
        QCOMPARE(q.waitingTexts(), QStringList({QStringLiteral("B"), QStringLiteral("C")}));
    }

    void toastOverCapDropsOldestNonError()
    {
        ToastQueue q;
        q.setDuration(1000);
        q.setMaxWaiting(3);
        q.show(QStringLiteral("now"));
        q.show(QStringLiteral("err1"), true);
        q.show(QStringLiteral("ok1"));
        q.show(QStringLiteral("err2"), true);
        q.show(QStringLiteral("ok2"));
        QCOMPARE(q.waitingTexts(),
                 QStringList({QStringLiteral("err1"), QStringLiteral("err2"), QStringLiteral("ok2")}));
        q.show(QStringLiteral("err3"), true);
        QCOMPARE(q.waitingTexts(),
                 QStringList({QStringLiteral("err1"), QStringLiteral("err2"), QStringLiteral("err3")}));
        q.show(QStringLiteral("err4"), true); // all errors: the oldest goes
        QCOMPARE(q.waitingTexts(),
                 QStringList({QStringLiteral("err2"), QStringLiteral("err3"), QStringLiteral("err4")}));
        QCOMPARE(q.text(), QStringLiteral("now"));
    }

    void fallbackDroppedForSameWriteAfter()
    {
        ToastQueue q;
        q.setFallbackDelay(30);
        q.showFallback(QStringLiteral("Operation failed."), true, 3, QStringLiteral("SetIsp"));
        q.show(QStringLiteral("Couldn't save the image settings"), false, 3, QStringLiteral("SetIsp"));
        QTest::qWait(80);
        QCOMPARE(q.text(), QStringLiteral("Couldn't save the image settings"));
        QCOMPARE(q.waiting(), 0);
    }

    void fallbackDroppedForSameWriteBefore()
    {
        ToastQueue q;
        q.setFallbackDelay(200);
        q.setDuration(1000);
        q.show(QStringLiteral("Couldn't save"), false, 3, QStringLiteral("SetIsp"));
        q.showFallback(QStringLiteral("Operation failed."), true, 3, QStringLiteral("SetIsp"));
        QTest::qWait(300);
        QCOMPARE(q.waiting(), 0);
    }

    void fallbackDroppedForAnyError()
    {
        ToastQueue q;
        q.setFallbackDelay(30);
        q.showFallback(QStringLiteral("Operation failed."), true, 3, QStringLiteral("SetIsp"));
        q.show(QStringLiteral("Failed to set Privacy Mode"), true);
        QTest::qWait(80);
        QCOMPARE(q.text(), QStringLiteral("Failed to set Privacy Mode"));
        QCOMPARE(q.waiting(), 0);
    }

    void fallbackKeptForUnrelatedPlainMessage()
    {
        ToastQueue q;
        q.setFallbackDelay(30);
        q.setDuration(1000);
        q.showFallback(QStringLiteral("Operation failed."), true, 3, QStringLiteral("SetIsp"));
        q.show(QStringLiteral("Snapshot saved")); // no row/command, not an error
        q.show(QStringLiteral("Saved"), false, 4, QStringLiteral("SetIsp")); // another row
        QTRY_COMPARE_WITH_TIMEOUT(q.waiting(), 2, 500);
        QCOMPARE(q.waitingTexts().last(), QStringLiteral("Operation failed."));
    }

    void fallbackClaimedBeforeOrAfter()
    {
        ToastQueue q;
        q.setFallbackDelay(30);
        q.showFallback(QStringLiteral("Operation failed."), true, 5, QStringLiteral("feature:x"));
        q.claim(5, QStringLiteral("feature:x"));
        q.claim(6, QStringLiteral("feature:y"));
        q.showFallback(QStringLiteral("Operation failed: device busy"), true, 6, QStringLiteral("feature:y"));
        QTest::qWait(80);
        QVERIFY(!q.showing());
        QCOMPARE(q.waiting(), 0);
    }

    void fallbackShownWhenAlone()
    {
        ToastQueue q;
        q.setFallbackDelay(30);
        q.showFallback(QStringLiteral("Operation failed."), true, 1, QStringLiteral("SetOsd"));
        QVERIFY(!q.showing());
        QTRY_VERIFY_WITH_TIMEOUT(q.showing(), 500);
        QCOMPARE(q.text(), QStringLiteral("Operation failed."));
        QVERIFY(q.isError());
    }

    void reasonForKnownErrors()
    {
        QCOMPARE(ToastQueue::reasonFor(QStringLiteral("device not ready")), QStringLiteral("device not ready"));
        QCOMPARE(ToastQueue::reasonFor(QStringLiteral("requires an administrator account")),
                 QStringLiteral("requires an administrator account"));
        QCOMPARE(ToastQueue::reasonFor(QStringLiteral("device refused (status 405)")),
                 QStringLiteral("the device refused the change"));
        QCOMPARE(ToastQueue::reasonFor(QStringLiteral("rspCode -12: device is busy")),
                 QStringLiteral("device busy"));
        QCOMPARE(ToastQueue::reasonFor(QStringLiteral("Operation timed out")),
                 QStringLiteral("no answer from the device"));
        QCOMPARE(ToastQueue::reasonFor(QStringLiteral("cmd 26 rsp 400 <body>")), QString());
        QCOMPARE(ToastQueue::reasonFor(QString()), QString());
    }

    void parseEntryRoundTrips()
    {
        for (const QString &prog : {QStringLiteral("/usr/bin/reolink-client"),
                                    QStringLiteral("/home/a/My Apps/Reolink$1.AppImage"),
                                    QStringLiteral("/opt/a\"b`c\\d/100%")}) {
            const autostart::Entry e = autostart::parseDesktopEntry(autostart::desktopEntry(prog));
            QCOMPARE(e.program, prog);
            QVERIFY(!e.hidden);
        }
    }

    void parseEntryOldUnquotedAndHidden()
    {
        // What older builds wrote for a path with a space: the first word only.
        const autostart::Entry old = autostart::parseDesktopEntry(QStringLiteral(
            "[Desktop Entry]\nType=Application\nExec=/home/a/My Apps/R.AppImage --start-hidden\n"));
        QCOMPARE(old.program, QStringLiteral("/home/a/My"));
        const autostart::Entry off = autostart::parseDesktopEntry(QStringLiteral(
            "[Desktop Entry]\nExec=/usr/bin/reolink-client --start-hidden\nHidden=true\n"
            "[Desktop Action x]\nExec=/other\n"));
        QCOMPARE(off.program, QStringLiteral("/usr/bin/reolink-client"));
        QVERIFY(off.hidden);
    }

    void desktopEntryStartsAfterThePanel()
    {
        const QString entry = autostart::desktopEntry(QStringLiteral("/usr/bin/reolink-client"));
        QVERIFY(entry.contains(QStringLiteral("\nX-KDE-autostart-phase=2\n")));
        QVERIFY(!entry.contains(QStringLiteral("autostart-after")));
    }

    void parseEntrySkipsEnvPrefix()
    {
        const autostart::Entry e = autostart::parseDesktopEntry(QStringLiteral(
            "[Desktop Entry]\nExec=env QT_SCALE_FACTOR=1.5 -u FOO \"/x/My App\" --start-hidden\n"));
        QCOMPARE(e.program, QStringLiteral("/x/My App"));
        QCOMPARE(autostart::execProgram(QStringLiteral("/usr/bin/env A=1 reolink-client")),
                 QStringLiteral("reolink-client"));
    }

    void parseEntryGnomeDisabledIsOff()
    {
        const autostart::Entry e = autostart::parseDesktopEntry(QStringLiteral(
            "[Desktop Entry]\nExec=/usr/bin/reolink-client\nX-GNOME-Autostart-enabled=false\n"));
        QVERIFY(e.hidden);
        QVERIFY(!autostart::needsRewrite(e));
        const autostart::Entry on = autostart::parseDesktopEntry(QStringLiteral(
            "[Desktop Entry]\nExec=/usr/bin/reolink-client\nX-GNOME-Autostart-enabled=true\n"));
        QVERIFY(!on.hidden);
    }

    void rewriteOnlyWhenProgramIsGone()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString app = dir.filePath(QStringLiteral("My App.AppImage"));
        QFile f(app);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("#!/bin/sh\n");
        f.close();
        QVERIFY(f.setPermissions(f.permissions() | QFileDevice::ExeUser));

        // Another working copy, or the user's own edit with extra env: left alone.
        autostart::Entry e = autostart::parseDesktopEntry(
            QStringLiteral("[Desktop Entry]\nExec=env QT_SCALE_FACTOR=2 ") + autostart::quoteExecArg(app)
            + QStringLiteral(" --start-hidden\nX-Custom=1\n"));
        QVERIFY(!autostart::needsRewrite(e));
        // A program in PATH by name: left alone.
        e.program = QStringLiteral("sh");
        QVERIFY(!autostart::needsRewrite(e));
        // The old unquoted Exec= cut at the space, or a moved AppImage: rewritten.
        e = autostart::parseDesktopEntry(QStringLiteral("[Desktop Entry]\nExec=") + app
                                         + QStringLiteral(" --start-hidden\n"));
        QVERIFY(autostart::needsRewrite(e));
        e.program = dir.filePath(QStringLiteral("gone.AppImage"));
        QVERIFY(autostart::needsRewrite(e));
        // ...unless the desktop turned it off.
        e.hidden = true;
        QVERIFY(!autostart::needsRewrite(e));
    }

    void reasonForQObjectContext()
    {
        QCOMPARE(ToastQueue::reasonFor(QStringLiteral("no reply")), QStringLiteral("no reply"));
        QCOMPARE(ToastQueue::reasonFor(QStringLiteral("no answer over the native protocol")),
                 QStringLiteral("no answer over the native protocol"));
    }
};

QTEST_GUILESS_MAIN(TestWindowShell)
#include "test_window_shell.moc"
