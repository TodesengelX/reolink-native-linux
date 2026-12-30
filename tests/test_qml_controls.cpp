#include <QDirIterator>
#include <QFile>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QtTest>

// The themed controls and the AppDialog base (quality audit P6):
//  - no stock Basic-style control creeps back into the UI, and
//  - AppDialog's keyboard and close rules work: Return presses the default
//    button (committing a spin box being typed in first), a form dialog
//    survives a click outside, a locked one survives Escape.

namespace {

const QString qmlDir = QStringLiteral(RL_QML_DIR);

// Index just past the '}' that closes the block opened before `i`. Skips
// strings, comments and regular-expression literals.
qsizetype blockEnd(const QString &s, qsizetype i)
{
    int depth = 1;
    while (depth > 0 && i < s.size()) {
        const QChar c = s.at(i);
        if (c == u'"' || c == u'\'') {
            for (++i; i < s.size() && s.at(i) != c; ++i)
                if (s.at(i) == u'\\') ++i;
        } else if (s.mid(i, 2) == QLatin1String("//")) {
            i = s.indexOf(u'\n', i);
            if (i < 0) return s.size();
            continue;
        } else if (s.mid(i, 2) == QLatin1String("/*")) {
            i = s.indexOf(QLatin1String("*/"), i) + 2;
            continue;
        } else if (c == u'/') {
            qsizetype j = i - 1;
            while (j > 0 && (s.at(j) == u' ' || s.at(j) == u'\t')) --j;
            if (QStringLiteral("=(,[:!&|?{;").contains(s.at(j))) {
                bool inClass = false;
                for (++i; i < s.size(); ++i) {
                    if (s.at(i) == u'\\') { ++i; continue; }
                    if (s.at(i) == u'[') inClass = true;
                    else if (s.at(i) == u']') inClass = false;
                    else if (s.at(i) == u'/' && !inClass) break;
                }
            }
        } else if (c == u'{') {
            ++depth;
        } else if (c == u'}') {
            --depth;
        }
        ++i;
    }
    return i;
}

// The property names set at the top level of a block body.
QStringList topLevelProps(const QString &body)
{
    QString flat;
    int depth = 0;
    for (const QChar c : body) {
        if (c == u'{' || c == u'(' || c == u'[') { ++depth; flat += u' '; }
        else if (c == u'}' || c == u')' || c == u']') { --depth; flat += u' '; }
        else flat += depth == 0 ? c : u' ';
    }
    QStringList out;
    static const QRegularExpression prop(QStringLiteral("(?:^|[;\\n])\\s*([A-Za-z][\\w.]*)\\s*:"));
    for (auto it = prop.globalMatch(flat); it.hasNext();)
        out << it.next().captured(1);
    return out;
}

QString readFile(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    return QString::fromUtf8(f.readAll());
}

// The real components (paths under the QML directory) and Theme, in a
// ReolinkApp module of their own; its Core has only a placeholder, as an
// empty module counts as missing.
bool makeModule(const QTemporaryDir &tmp, const QStringList &parts)
{
    const QString mod = tmp.filePath(QStringLiteral("ReolinkApp"));
    if (!tmp.isValid() || !QDir().mkpath(mod + QStringLiteral("/Core"))
        || !QFile::copy(qmlDir + QStringLiteral("/Theme.qml"), mod + QStringLiteral("/Theme.qml")))
        return false;
    QString qmldir = QStringLiteral("module ReolinkApp\nsingleton Theme 1.0 Theme.qml\n");
    for (const QString &p : parts) {
        const QFileInfo part(p);
        if (!QFile::copy(qmlDir + u'/' + p, mod + u'/' + part.fileName()))
            return false;
        qmldir += QStringLiteral("%1 1.0 %2\n").arg(part.baseName(), part.fileName());
    }
    QFile core(mod + QStringLiteral("/Core/qmldir"));
    QFile stub(mod + QStringLiteral("/Core/Stub.qml"));
    QFile qd(mod + QStringLiteral("/qmldir"));
    return core.open(QIODevice::WriteOnly) && core.write("module ReolinkApp.Core\nStub 1.0 Stub.qml\n") > 0
        && stub.open(QIODevice::WriteOnly) && stub.write("import QtQml\nQtObject {}\n") > 0
        && qd.open(QIODevice::WriteOnly) && qd.write(qmldir.toUtf8()) > 0;
}

} // namespace

class TestQmlControls : public QObject
{
    Q_OBJECT

private slots:
    void noStockControls()
    {
        // Stock control -> the parts that, overridden, make it themed by
        // hand. An empty list: never allowed outside its themed wrapper.
        const QList<QPair<QString, QStringList>> rules = {
            { QStringLiteral("Button"), {} },
            { QStringLiteral("SpinBox"), {} },
            { QStringLiteral("Dialog"), {} },
            { QStringLiteral("RadioButton"), { QStringLiteral("contentItem"), QStringLiteral("indicator") } },
            { QStringLiteral("CheckBox"), { QStringLiteral("contentItem"), QStringLiteral("indicator") } },
            { QStringLiteral("ComboBox"), { QStringLiteral("contentItem"), QStringLiteral("background"),
                                            QStringLiteral("delegate"), QStringLiteral("popup") } },
            { QStringLiteral("TextField"), { QStringLiteral("background") } },
        };
        QStringList offenders;
        QDirIterator it(qmlDir, { QStringLiteral("*.qml") }, QDir::Files, QDirIterator::Subdirectories);
        int files = 0;
        while (it.hasNext()) {
            const QString path = it.next();
            const QString name = QFileInfo(path).fileName();
            if (path.contains(QLatin1String("/components/App")) || name == QLatin1String("ActionButton.qml"))
                continue;
            ++files;
            const QString s = readFile(path);
            for (const auto &[control, themedBy] : rules) {
                const QRegularExpression re(QStringLiteral("(?<![\\w.])%1\\s*\\{").arg(control));
                for (auto m = re.globalMatch(s); m.hasNext();) {
                    const auto hit = m.next();
                    const qsizetype end = blockEnd(s, hit.capturedEnd());
                    const QStringList props = topLevelProps(s.mid(hit.capturedEnd(), end - hit.capturedEnd() - 1));
                    bool themed = false;
                    for (const QString &p : themedBy)
                        themed = themed || props.contains(p);
                    if (!themed)
                        offenders << QStringLiteral("%1:%2 %3")
                                         .arg(QDir(qmlDir).relativeFilePath(path))
                                         .arg(s.left(hit.capturedStart()).count(u'\n') + 1)
                                         .arg(control);
                }
            }
        }
        QVERIFY2(files > 50, "QML sources not found");
        QVERIFY2(offenders.isEmpty(),
                 qPrintable(QStringLiteral("use ActionButton / AppSpinBox / AppDialog / AppRadio / "
                                           "AppCheckBox / AppComboBox / AppTextField instead:\n")
                            + offenders.join(u'\n')));
    }

    void appDialogKeyboard()
    {
        QTemporaryDir tmp;
        QVERIFY(makeModule(tmp, { QStringLiteral("components/ActionButton.qml"),
                                  QStringLiteral("components/AppDialog.qml"),
                                  QStringLiteral("components/AppTextField.qml"),
                                  QStringLiteral("components/AppSpinBox.qml") }));

        QQmlApplicationEngine engine;
        engine.addImportPath(tmp.path());
        engine.loadData(R"(
            import QtQuick
            import QtQuick.Controls
            import ReolinkApp
            ApplicationWindow {
                width: 640; height: 480; visible: true
                property int saves: 0
                property int savedValue: -1
                AppDialog {
                    id: dlg
                    objectName: "dlg"
                    title: "Test"
                    width: 300
                    form: true
                    initialFocus: field
                    defaultButton: save
                    Column {
                        spacing: 8
                        AppTextField { id: field; objectName: "field"; width: 200 }
                        AppSpinBox { id: spin; objectName: "spin"; from: 0; to: 100; value: 5; editable: true }
                        ActionButton { id: save; text: "Save"
                                       onClicked: { saves++; savedValue = spin.value; dlg.close(); } }
                    }
                }
                property int tries: 0
                // Its Save refuses an empty name and stays open; its
                // initialFocus is hidden, so focus stays put.
                AppDialog {
                    id: dlg2
                    objectName: "dlg2"
                    width: 300
                    initialFocus: hidden
                    defaultButton: save2
                    Column {
                        AppTextField { id: hidden; objectName: "hidden"; visible: false }
                        AppTextField { id: name; objectName: "name"; width: 200 }
                        ActionButton { id: save2; text: "Save"
                                       onClicked: { tries++; if (name.text.length > 0) dlg2.close(); } }
                    }
                }
            }
        )");
        QCOMPARE(engine.rootObjects().size(), 1);
        auto *win = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(win);
        win->requestActivate();
        QVERIFY(QTest::qWaitForWindowExposed(win));
        QObject *dlg = win->findChild<QObject *>(QStringLiteral("dlg"));
        auto *field = win->findChild<QQuickItem *>(QStringLiteral("field"));
        auto *spin = win->findChild<QQuickItem *>(QStringLiteral("spin"));
        QVERIFY(dlg && field && spin);

        auto openDialog = [&] {
            QMetaObject::invokeMethod(dlg, "open");
            QTRY_VERIFY(dlg->property("opened").toBool());
        };

        // Focus lands on initialFocus; Return in the field presses Save.
        openDialog();
        QTRY_VERIFY(field->hasActiveFocus());
        QTest::keyClick(win, Qt::Key_Return);
        QTRY_COMPARE(win->property("saves").toInt(), 1);
        QTRY_VERIFY(!dlg->property("visible").toBool());

        // A value typed into the spin box is committed before Save acts.
        openDialog();
        spin->forceActiveFocus();
        QTest::keyClick(win, Qt::Key_A, Qt::ControlModifier);
        QTest::keyClick(win, Qt::Key_4);
        QTest::keyClick(win, Qt::Key_2);
        QTest::keyClick(win, Qt::Key_Return);
        QTRY_COMPARE(win->property("saves").toInt(), 2);
        QCOMPARE(win->property("savedValue").toInt(), 42);

        // A form dialog stays open after a click outside it; Escape closes it.
        openDialog();
        QTest::mouseClick(win, Qt::LeftButton, {}, QPoint(5, 5));
        QTest::qWait(50);
        QVERIFY(dlg->property("visible").toBool());
        QTest::keyClick(win, Qt::Key_Escape);
        QTRY_VERIFY(!dlg->property("visible").toBool());

        // A locked dialog ignores Escape and Return.
        openDialog();
        dlg->setProperty("locked", true);
        QTest::keyClick(win, Qt::Key_Escape);
        QTest::keyClick(win, Qt::Key_Return);
        QTest::qWait(50);
        QVERIFY(dlg->property("visible").toBool());
        QCOMPARE(win->property("saves").toInt(), 2);
        dlg->setProperty("locked", false);
        QTest::keyClick(win, Qt::Key_Escape);
        QTRY_VERIFY(!dlg->property("visible").toBool());

        // A hidden initialFocus is skipped; after a Return that leaves the
        // dialog open, focus is back in the field so typing goes on.
        QObject *dlg2 = win->findChild<QObject *>(QStringLiteral("dlg2"));
        auto *hidden = win->findChild<QQuickItem *>(QStringLiteral("hidden"));
        auto *name = win->findChild<QQuickItem *>(QStringLiteral("name"));
        QVERIFY(dlg2 && hidden && name);
        QMetaObject::invokeMethod(dlg2, "open");
        QTRY_VERIFY(dlg2->property("opened").toBool());
        QVERIFY(!hidden->hasActiveFocus());
        name->forceActiveFocus();
        QTest::keyClick(win, Qt::Key_Return);
        QTRY_COMPARE(win->property("tries").toInt(), 1);
        QVERIFY(dlg2->property("visible").toBool());
        QVERIFY(name->hasActiveFocus());
        QTest::keyClick(win, Qt::Key_X);
        QCOMPARE(name->property("text").toString(), QStringLiteral("x"));
        QTest::keyClick(win, Qt::Key_Return);
        QTRY_VERIFY(!dlg2->property("visible").toBool());
        QCOMPARE(win->property("tries").toInt(), 2);
    }

    // Ctrl+W closes the dialog on top and never the window behind it; one
    // that is locked or ignores Escape stays, unless it says what to do.
    void appDialogCtrlW()
    {
        QTemporaryDir tmp;
        QVERIFY(makeModule(tmp, { QStringLiteral("components/ActionButton.qml"),
                                  QStringLiteral("components/AppDialog.qml"),
                                  QStringLiteral("components/AppTextField.qml") }));
        QQmlApplicationEngine engine;
        engine.addImportPath(tmp.path());
        engine.loadData(R"(
            import QtQuick
            import QtQuick.Controls
            import ReolinkApp
            ApplicationWindow {
                id: win
                width: 640; height: 480; visible: true
                property int windowCloses: 0
                property int rejects: 0
                property int actions: 0
                Shortcut { sequences: [StandardKey.Close]; onActivated: win.windowCloses++ }
                AppDialog {
                    objectName: "plain"
                    initialFocus: field
                    onRejected: win.rejects++
                    AppTextField { id: field; width: 200 }
                }
                AppDialog { objectName: "above"; width: 200 }
                AppDialog { objectName: "stays"; closePolicy: Popup.NoAutoClose }
                AppDialog {
                    id: own
                    objectName: "own"
                    closePolicy: Popup.NoAutoClose
                    keyCloses: true
                    closeAction: () => { win.actions++; own.close(); }
                }
            }
        )");
        QCOMPARE(engine.rootObjects().size(), 1);
        auto *win = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(win);
        win->requestActivate();
        QVERIFY(QTest::qWaitForWindowExposed(win));
        const auto open = [&](const char *name) {
            QObject *d = win->findChild<QObject *>(QLatin1String(name));
            if (d)
                QMetaObject::invokeMethod(d, "open");
            return d && QTest::qWaitFor([&] { return d->property("opened").toBool(); }) ? d : nullptr;
        };
        const auto ctrlW = [&] { QTest::keyClick(win, Qt::Key_W, Qt::ControlModifier); };
        const auto shown = [](QObject *d) { return d->property("visible").toBool(); };

        // The topmost dialog only, then the one under it (with a field in use).
        QObject *plain = open("plain");
        QObject *above = open("above");
        QVERIFY(plain && above);
        ctrlW();
        QTRY_VERIFY(!shown(above));
        QVERIFY(shown(plain));
        ctrlW();
        QTRY_VERIFY(!shown(plain));
        QCOMPARE(win->property("rejects").toInt(), 1);

        plain = open("plain");
        QVERIFY(plain);
        plain->setProperty("locked", true);
        ctrlW();
        QTest::qWait(50);
        QVERIFY(shown(plain));
        plain->setProperty("locked", false);
        ctrlW();
        QTRY_VERIFY(!shown(plain));

        QObject *stays = open("stays");
        QVERIFY(stays);
        ctrlW();
        QTest::qWait(50);
        QVERIFY(shown(stays));
        QMetaObject::invokeMethod(stays, "close");
        QTRY_VERIFY(!shown(stays));

        QObject *own = open("own");
        QVERIFY(own);
        ctrlW();
        QTRY_VERIFY(!shown(own));
        QCOMPARE(win->property("actions").toInt(), 1);

        // Nothing open: the window's own Ctrl+W again.
        QCOMPARE(win->property("windowCloses").toInt(), 0);
        ctrlW();
        QCOMPARE(win->property("windowCloses").toInt(), 1);
    }

    // A pick that asks first: Cancel or Escape puts the dropdown back, and it
    // still follows the saved value afterwards; OK doesn't count as canceled.
    void canceledPickGoesBack()
    {
        QTemporaryDir tmp;
        QVERIFY(makeModule(tmp, { QStringLiteral("components/ActionButton.qml"),
                                  QStringLiteral("components/AppComboBox.qml"),
                                  QStringLiteral("components/AppDialog.qml"),
                                  QStringLiteral("components/SettingsItem.qml"),
                                  QStringLiteral("dialogs/ConfirmDialog.qml"),
                                  QStringLiteral("pages/settings/EnumRow.qml") }));
        QQmlApplicationEngine engine;
        engine.addImportPath(tmp.path());
        engine.loadData(R"(
            import QtQuick
            import QtQuick.Controls
            import ReolinkApp
            ApplicationWindow {
                width: 640; height: 480; visible: true
                property string saved: "a"
                property int cancels: 0
                property int confirms: 0
                EnumRow {
                    id: row
                    objectName: "row"
                    width: 600
                    options: ["a", "b", "c"]
                    value: saved
                    onCommit: (v) => { dlg.payload = v; dlg.open(); }
                }
                // Lists rebuilt from what the device sent, as on a real page.
                property int reads: 0
                property bool plus: false
                EnumRow {
                    objectName: "rebuilt"
                    y: 100
                    width: 600
                    options: { reads; return ["a", "b", "c"]; }
                    labels: options.map((o) => o === "b" && plus ? "b+" : o)
                    value: "b"
                }
                ConfirmDialog {
                    id: dlg
                    objectName: "dlg"
                    onConfirmed: (v) => { confirms++; saved = v; }
                    onCanceled: { cancels++; row.revert(); }
                }
            }
        )");
        QCOMPARE(engine.rootObjects().size(), 1);
        auto *win = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(win);
        win->requestActivate();
        QVERIFY(QTest::qWaitForWindowExposed(win));
        QObject *dlg = win->findChild<QObject *>(QStringLiteral("dlg"));
        auto *row = win->findChild<QQuickItem *>(QStringLiteral("row"));
        QVERIFY(dlg && row);
        const auto comboIn = [](QQuickItem *from) -> QQuickItem * {
            QList<QQuickItem *> todo{ from };
            while (!todo.isEmpty()) {
                QQuickItem *i = todo.takeFirst();
                if (i->inherits("QQuickComboBox"))
                    return i;
                todo += i->childItems();
            }
            return nullptr;
        };
        QQuickItem *combo = comboIn(row);
        QVERIFY(combo);
        const auto shown = [&] { return combo->property("currentText").toString(); };
        const auto pickNext = [&] {
            combo->forceActiveFocus();
            QTest::keyClick(win, Qt::Key_Down);
            QTRY_VERIFY(dlg->property("opened").toBool());
        };

        QCOMPARE(shown(), QStringLiteral("a"));
        pickNext();
        QCOMPARE(shown(), QStringLiteral("b"));
        QTest::keyClick(win, Qt::Key_Escape);
        QTRY_COMPARE(win->property("cancels").toInt(), 1);
        QCOMPARE(shown(), QStringLiteral("a"));
        QTRY_VERIFY(!dlg->property("visible").toBool());

        pickNext();
        QTest::keyClick(win, Qt::Key_Return); // Cancel has the focus
        QTRY_COMPARE(win->property("cancels").toInt(), 2);
        QCOMPARE(shown(), QStringLiteral("a"));
        QTRY_VERIFY(!dlg->property("visible").toBool());

        pickNext();
        QTest::keyClick(win, Qt::Key_Right);
        QTest::keyClick(win, Qt::Key_Return);
        QTRY_VERIFY(!dlg->property("visible").toBool());
        QCOMPARE(win->property("confirms").toInt(), 1);
        QCOMPARE(win->property("cancels").toInt(), 2);
        QCOMPARE(shown(), QStringLiteral("b"));

        win->setProperty("saved", QStringLiteral("c"));
        QCOMPARE(shown(), QStringLiteral("c"));

        // New texts for the same options keep the choice.
        auto *rebuilt = win->findChild<QQuickItem *>(QStringLiteral("rebuilt"));
        QVERIFY(rebuilt);
        combo = comboIn(rebuilt);
        QVERIFY(combo);
        QCOMPARE(shown(), QStringLiteral("b"));
        win->setProperty("plus", true);
        QCOMPARE(shown(), QStringLiteral("b+"));
        win->setProperty("plus", false);
        QCOMPARE(shown(), QStringLiteral("b"));
        // A pick the device refused: the next read shows what it kept.
        combo->forceActiveFocus();
        QTest::keyClick(win, Qt::Key_Down);
        QCOMPARE(shown(), QStringLiteral("c"));
        win->setProperty("reads", 1);
        QCOMPARE(shown(), QStringLiteral("b"));
    }
};

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    TestQmlControls t;
    return QTest::qExec(&t, argc, argv);
}

#include "test_qml_controls.moc"
