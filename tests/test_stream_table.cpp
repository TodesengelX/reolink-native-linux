#include <QFile>
#include <QJSEngine>
#include <QJsonArray>
#include <QJsonDocument>
#include <QtTest>

// The stream settings' choices (src/ui/qml/pages/settings/StreamTable.js):
// the web interface's GetEnc range stands in for the native encode table, and
// the value in use is always listed.
class TestStreamTable : public QObject
{
    Q_OBJECT

    QJSEngine m_js;

    QVariant call(const char *name, const QVariantList &args)
    {
        QJSValueList js;
        for (const QVariant &a : args)
            js << m_js.toScriptValue(a);
        const QJSValue r = m_js.globalObject().property(QString::fromLatin1(name)).call(js);
        if (r.isError())
            qWarning() << r.toString();
        return r.toVariant();
    }

private slots:
    void initTestCase()
    {
        QFile f(QStringLiteral(RL_QML_DIR "/pages/settings/StreamTable.js"));
        QVERIFY(f.open(QIODevice::ReadOnly));
        QString src = QString::fromUtf8(f.readAll());
        src.remove(QStringLiteral(".pragma library"));
        const QJSValue r = m_js.evaluate(src);
        QVERIFY2(!r.isError(), qPrintable(r.toString()));
    }

    void rangeBecomesTheTable()
    {
        // As C++ hands it to the page: nested QVariantLists and maps.
        const QVariantList range = QJsonDocument::fromJson(R"([
            {"chnBit":1,
             "mainStream":{"size":"7680*2160","frameRate":[20,18,16],"bitRate":[6144,8192,10240,12288],
                           "default":{"frameRate":20,"bitRate":10240}},
             "subStream":{"size":"1536*432","frameRate":[20,15],"bitRate":[512,1024],
                          "default":{"frameRate":20,"bitRate":1024}}},
            {"mainStream":{"size":"4096*1152","frameRate":[20],"bitRate":[4096]}},
            {"mainStream":{"size":"broken","frameRate":[20],"bitRate":[4096]}},
            {"subStream":{"size":"640*360","frameRate":[10],"bitRate":[256]}}
        ])").array().toVariantList();

        const QVariantList groups = call("groupsFromRange", {QVariant(range)}).toList();
        QCOMPARE(groups.size(), 2); // no main stream, or an unreadable one: left out
        const QVariantMap main = groups[0].toMap().value("mainStream").toMap();
        QCOMPARE(main.value("width").toInt(), 7680);
        QCOMPARE(main.value("height").toInt(), 2160);
        QCOMPARE(main.value("frameRate").toList().size(), 3);
        QCOMPARE(main.value("bitRate").toList().last().toInt(), 12288);
        QCOMPARE(main.value("defBitRate").toInt(), 10240);
        const QVariantMap sub = groups[0].toMap().value("subStream").toMap();
        QCOMPARE(sub.value("width").toInt(), 1536);
        QCOMPARE(sub.value("defFrameRate").toInt(), 20);
        QVERIFY(!groups[1].toMap().contains("subStream"));
        QCOMPARE(groups[1].toMap().value("mainStream").toMap().value("defFrameRate").toInt(), 0);
    }

    void noRangeIsAnEmptyTable()
    {
        QVERIFY(call("groupsFromRange", {QVariant()}).toList().isEmpty());
        QVERIFY(call("groupsFromRange", {QVariantList()}).toList().isEmpty());
    }

    void valueInUseIsAlwaysListed()
    {
        const QVariant rates = QVariantList{20, 15};
        QCOMPARE(call("withCurrent", {rates, 15}).toList().size(), 2);
        const QVariantList added = call("withCurrent", {rates, 25}).toList();
        QCOMPARE(added.size(), 3);
        QCOMPARE(added.first().toInt(), 25);
        QCOMPARE(call("withCurrent", {QVariantList(), 25}).toList().size(), 1);
        QCOMPARE(call("withCurrent", {rates, QVariant()}).toList().size(), 2);
    }
};

QTEST_GUILESS_MAIN(TestStreamTable)
#include "test_stream_table.moc"
