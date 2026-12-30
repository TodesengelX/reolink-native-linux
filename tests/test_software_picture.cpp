#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QVideoFrame>
#include <QVideoFrameFormat>
#include <QVideoSink>
#include <QtTest>

#include <memory>

#include "ui/SoftwarePicture.h"

// SoftwarePicture inside a VideoOutput. ctest runs this with software drawing,
// where the item paints. Run it with a graphics card (QT_QPA_PLATFORM=wayland,
// no QT_QUICK_BACKEND) and VideoOutput paints alone, against the same
// expectations: both must show the same picture.

namespace {

struct Yuv { int y, u, v; };
// Limited range, BT.709: red, green, blue, white.
constexpr Yuv kRed{63, 102, 240}, kGreen{173, 42, 26}, kBlue{32, 240, 118}, kWhite{235, 128, 128};

// Four corners: red, green / blue, white. Rows are padded as a decoder's are.
QVideoFrame corners(QSize size, QVideoFrameFormat::PixelFormat pixels)
{
    QVideoFrameFormat format(size, pixels);
    format.setColorSpace(QVideoFrameFormat::ColorSpace_BT709);
    QVideoFrame f(format);
    if (!f.map(QVideoFrame::WriteOnly))
        return {};
    auto at = [&](int x, int y, int w, int h) {
        return y < h / 2 ? (x < w / 2 ? kRed : kGreen) : (x < w / 2 ? kBlue : kWhite);
    };
    const int w = size.width(), h = size.height();
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            f.bits(0)[y * f.bytesPerLine(0) + x] = uchar(at(x, y, w, h).y);
    for (int y = 0; y < h / 2; ++y)
        for (int x = 0; x < w / 2; ++x) {
            const Yuv c = at(x, y, w / 2, h / 2);
            if (pixels == QVideoFrameFormat::Format_NV12) {
                f.bits(1)[y * f.bytesPerLine(1) + 2 * x] = uchar(c.u);
                f.bits(1)[y * f.bytesPerLine(1) + 2 * x + 1] = uchar(c.v);
            } else {
                f.bits(1)[y * f.bytesPerLine(1) + x] = uchar(c.u);
                f.bits(2)[y * f.bytesPerLine(2) + x] = uchar(c.v);
            }
        }
    f.unmap();
    return f;
}

QChar colourAt(const QImage &img, double x, double y)
{
    const QColor c = img.pixelColor(int(x * img.width()), int(y * img.height()));
    const bool r = c.red() > 200, g = c.green() > 200, b = c.blue() > 200;
    const bool dark = c.red() < 60 && c.green() < 60 && c.blue() < 60;
    return r && g && b ? u'W' : r && !g && !b ? u'R' : g && !r && !b ? u'G' : b && !r && !g ? u'B'
         : dark ? u'.' : u'?';
}

} // namespace

class TestSoftwarePicture : public QObject
{
    Q_OBJECT

    QQmlEngine m_engine;
    std::unique_ptr<QQuickWindow> m_window;
    QQuickItem *m_output = nullptr;
    rl::SoftwarePicture *m_picture = nullptr;

    bool software() const
    {
        return m_window->rendererInterface()->graphicsApi() == QSGRendererInterface::Software;
    }
    QVideoSink *sink() const
    {
        return qobject_cast<QVideoSink *>(m_output->property("videoSink").value<QObject *>());
    }
    // The colours at the four corners of the middle part of the window.
    QString seen()
    {
        const QImage img = m_window->grabWindow();
        return QString() + colourAt(img, 0.35, 0.35) + colourAt(img, 0.65, 0.35)
               + colourAt(img, 0.35, 0.65) + colourAt(img, 0.65, 0.65);
    }

private slots:
    void initTestCase()
    {
        qmlRegisterType<rl::SoftwarePicture>("ReolinkApp.Core", 1, 0, "SoftwarePicture");
    }

    void init()
    {
        QQmlComponent c(&m_engine);
        c.setData("import QtQuick\nimport QtMultimedia\nimport ReolinkApp.Core\n"
                  "Window { width: 400; height: 400; visible: true; color: \"black\"\n"
                  "  VideoOutput { objectName: \"out\"; anchors.fill: parent\n"
                  "    SoftwarePicture { objectName: \"soft\"; anchors.fill: parent } } }",
                  QUrl());
        m_window.reset(qobject_cast<QQuickWindow *>(c.create()));
        QVERIFY2(m_window, qPrintable(c.errorString()));
        m_output = m_window->findChild<QQuickItem *>(QStringLiteral("out"));
        m_picture = m_window->findChild<rl::SoftwarePicture *>();
        QVERIFY(m_output && m_picture && sink());
        QVERIFY(QTest::qWaitForWindowExposed(m_window.get()));
    }
    void cleanup() { m_window.reset(); }

    // Only without a graphics card.
    void isActiveOnlyInSoftware()
    {
        QCOMPARE(m_picture->active(), software());
        QCOMPARE(m_picture->flags().testFlag(QQuickItem::ItemHasContents), software());
    }

    void showsTheFrame_data()
    {
        QTest::addColumn<int>("pixels");
        QTest::addColumn<int>("frameTurn");
        QTest::addColumn<int>("orientation");
        QTest::addColumn<QString>("expected");
        const int i420 = QVideoFrameFormat::Format_YUV420P, nv12 = QVideoFrameFormat::Format_NV12;
        QTest::newRow("yuv420p") << i420 << 0 << 0 << "RGBW";
        QTest::newRow("nv12") << nv12 << 0 << 0 << "RGBW";
        QTest::newRow("view turned 90") << nv12 << 0 << 90 << "BRWG";
        QTest::newRow("view turned 180") << nv12 << 0 << 180 << "WBGR";
        QTest::newRow("view turned 270") << i420 << 0 << 270 << "GWRB";
        QTest::newRow("frame turned 90") << i420 << 90 << 0 << "BRWG";
        QTest::newRow("frame turned 270") << nv12 << 270 << 0 << "GWRB";
        QTest::newRow("both turned") << nv12 << 270 << 90 << "RGBW";
    }
    void showsTheFrame()
    {
        QFETCH(int, pixels);
        QFETCH(int, frameTurn);
        QFETCH(int, orientation);
        QFETCH(QString, expected);
        m_output->setProperty("orientation", orientation);
        QVideoFrame f = corners({1282, 1080}, QVideoFrameFormat::PixelFormat(pixels));
        QVERIFY(f.isValid());
        f.setRotation(QtVideo::Rotation(frameTurn));
        sink()->setVideoFrame(f);
        QTRY_COMPARE(seen(), expected);
    }

    // Letterboxed as VideoOutput does it, with the window showing around it.
    void keepsTheShape()
    {
        sink()->setVideoFrame(corners({1280, 640}, QVideoFrameFormat::Format_NV12));
        QTRY_COMPARE(seen(), QStringLiteral("RGBW"));
        const QImage img = m_window->grabWindow();
        QCOMPARE(colourAt(img, 0.25, 0.22), QChar(u'.'));
        QCOMPARE(colourAt(img, 0.25, 0.28), QChar(u'R'));
        QCOMPARE(colourAt(img, 0.75, 0.72), QChar(u'W'));
        QCOMPARE(colourAt(img, 0.75, 0.78), QChar(u'.'));
    }

    // Zoomed on a standing picture, and moved: the item follows the output.
    void followsZoom()
    {
        sink()->setVideoFrame(corners({1280, 1280}, QVideoFrameFormat::Format_YUV420P));
        QTRY_COMPARE(seen(), QStringLiteral("RGBW"));
        m_output->setTransformOrigin(QQuickItem::TopLeft);
        m_output->setScale(4);
        QTRY_COMPARE(seen(), QStringLiteral("RRRR"));
    }

    // A frame that came while hidden shows at once, never the one before it.
    void showsTheNewestAfterHiding()
    {
        sink()->setVideoFrame(corners({640, 640}, QVideoFrameFormat::Format_NV12));
        QTRY_COMPARE(seen(), QStringLiteral("RGBW"));
        m_output->setVisible(false);
        QVideoFrame turned = corners({640, 640}, QVideoFrameFormat::Format_NV12);
        turned.setRotation(QtVideo::Rotation::Clockwise180);
        sink()->setVideoFrame(turned);
        QTRY_COMPARE(seen(), QStringLiteral("...."));
        m_output->setVisible(true);
        QVERIFY(seen() != QLatin1String("RGBW"));
        QTRY_COMPARE(seen(), QStringLiteral("WBGR"));
    }

    void clearsWithTheOutput()
    {
        sink()->setVideoFrame(corners({640, 640}, QVideoFrameFormat::Format_NV12));
        QTRY_COMPARE(seen(), QStringLiteral("RGBW"));
        sink()->setVideoFrame({});
        QTRY_COMPARE(seen(), QStringLiteral("...."));
    }

    // Closing in the middle of a conversion.
    void survivesClosing()
    {
        for (int i = 0; i < 20; ++i) {
            sink()->setVideoFrame(corners({1920, 1080}, QVideoFrameFormat::Format_NV12));
            QCoreApplication::processEvents();
            cleanup();
            init();
        }
    }
};

QTEST_MAIN(TestSoftwarePicture)
#include "test_software_picture.moc"
