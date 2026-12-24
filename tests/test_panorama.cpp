#include "media/PanoramaCrop.h"
#include "media/PanoramaMetadata.h"
#include "media/PanoramaStitcher.h"

#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QTemporaryDir>
#include <QtTest>

using namespace rl;

namespace {

// A synthetic PTZ sweep: `n` pictures 320x240, hfov 60, yaw step 30.
QByteArray sweepParam(int n, bool camera = true)
{
    QJsonArray imgs;
    for (int i = 0; i < n; ++i) {
        QJsonObject o;
        o[QStringLiteral("width")] = 320;
        o[QStringLiteral("height")] = 240;
        o[QStringLiteral("filename")] = QStringLiteral("pano_%1_%2.jpg").arg(100 * i).arg(7);
        o[QStringLiteral("sequence")] = i + 1;
        o[QStringLiteral("p_steps")] = 100 * i;
        o[QStringLiteral("t_steps")] = 7;
        o[QStringLiteral("hfov")] = 60.0;
        o[QStringLiteral("yaw")] = -15.0 * (n - 1) + 30.0 * i;
        o[QStringLiteral("pitch")] = 0.0;
        o[QStringLiteral("roll")] = 0.0;
        imgs.append(o);
    }
    QJsonObject root;
    if (camera) {
        root[QStringLiteral("camera")] = QJsonObject{
            {QStringLiteral("fx"), 277.0}, {QStringLiteral("fy"), 277.0},
            {QStringLiteral("cx"), 160.0}, {QStringLiteral("cy"), 120.0},
            {QStringLiteral("k1"), -0.01}, {QStringLiteral("k2"), 0.0}};
    }
    root[QStringLiteral("images")] = imgs;
    root[QStringLiteral("mirror")] = 0;
    root[QStringLiteral("flip")] = 0;
    return QJsonDocument(root).toJson();
}

QString writePicture(const QString &dir, int i)
{
    QImage img(320, 240, QImage::Format_RGB32);
    img.fill(QColor::fromHsv((i * 70) % 360, 200, 220));
    QPainter p(&img);
    p.setPen(Qt::black);
    for (int x = 0; x < 320; x += 40)
        p.drawLine(x, 0, x, 239);
    p.end();
    const QString path = dir + QStringLiteral("/pano_%1_%2.jpg").arg(100 * i).arg(7);
    img.save(path, "JPG", 90);
    return path;
}

int indexOf(const QByteArray &text, const char *needle, int from = 0)
{
    return text.indexOf(needle, from);
}

} // namespace

class TestPanorama : public QObject
{
    Q_OBJECT

private slots:
    // Required width / height, rounding, defaults, camera validity, top-level
    // mirror / flip.
    void parseStitchParam()
    {
        QString err;
        auto p = PanoramaStitchParam::parse(R"({"camera":{"fx":1000.4,"fy":999,"cx":960,"cy":540,
            "k1":-0.3,"p2":0.001},"images":[{"width":1919.6,"height":1080,"filename":"a\\b_1_2.jpg",
            "sequence":3,"hfov":58.5,"yaw":-10.25,"pitch":5,"roll":0.5}],"mirror":1,"flip":0})",
                                            &err);
        QVERIFY2(p, qPrintable(err));
        QVERIFY(p->camera.valid);
        QCOMPARE(p->camera.fx, 1000.4);
        QCOMPARE(p->camera.k1, -0.3);
        QCOMPARE(p->camera.p2, 0.001);
        QCOMPARE(p->camera.k6, 0.0);
        QCOMPARE(p->images.size(), 1);
        const PanoramaParamImage &im = p->images.first();
        QCOMPARE(im.width, 1920); // fcvtas
        QCOMPARE(im.height, 1080);
        QCOMPARE(im.filename, QStringLiteral("a/b_1_2.jpg"));
        QCOMPARE(im.sequence, 3);
        QCOMPARE(im.pSteps, -1);
        QCOMPARE(im.tSteps, -1);
        QCOMPARE(im.hfov, 58.5);
        QCOMPARE(im.yaw, -10.25);
        QCOMPARE(p->mirror, 1);
        QCOMPARE(p->flip, 0);

        // fx > 0 and fy > 0 make the camera valid.
        p = PanoramaStitchParam::parse(R"({"camera":{"fx":0,"fy":5},"images":[{"width":2,"height":2}]})");
        QVERIFY(p);
        QVERIFY(!p->camera.valid);
        QCOMPARE(p->images.first().sequence, -1);

        QVERIFY(!PanoramaStitchParam::parse(R"({"images":[{"height":2}]})", &err));
        QVERIFY(err.contains(QStringLiteral("width")));
        QVERIFY(!PanoramaStitchParam::parse(R"({"images":[{"width":2}]})", &err));
        QVERIFY(err.contains(QStringLiteral("height")));
        QVERIFY(!PanoramaStitchParam::parse(R"({"images":[{"width":0,"height":2}]})", &err));
        QVERIFY(!PanoramaStitchParam::parse(R"({"camera":{}})", &err));
        QVERIFY(!PanoramaStitchParam::parse("not json", &err));
    }

    void stepsFromFileName()
    {
        int p = 0, t = 0;
        panoramaStepsFromFileName(QStringLiteral("pano_1200_-35.jpg"), &p, &t);
        QCOMPARE(p, 1200);
        QCOMPARE(t, -35);
        panoramaStepsFromFileName(QStringLiteral("a_b_10_20.x.jpg"), &p, &t);
        QCOMPARE(p, 10); // "a_b_10_20.x": stoi("10"), stoi("20.x")
        QCOMPARE(t, 20);
        panoramaStepsFromFileName(QStringLiteral("pano_5.jpg"), &p, &t);
        QCOMPARE(p, -1);
        QCOMPARE(t, -1);
        panoramaStepsFromFileName(QStringLiteral("x_1_2"), &p, &t); // no '.'
        QCOMPARE(p, -1);
        QCOMPARE(t, -1);
        // No trailing empty part.
        panoramaStepsFromFileName(QStringLiteral("pano_1_2_.jpg"), &p, &t);
        QCOMPARE(p, 1);
        QCOMPARE(t, 2);
        // An empty middle part counts ("a__3" = a, "", 3).
        panoramaStepsFromFileName(QStringLiteral("a__3.jpg"), &p, &t);
        QCOMPARE(p, -1); // stoi("") throws -> both -1
        QCOMPARE(t, -1);
        panoramaStepsFromFileName(QStringLiteral(".jpg"), &p, &t);
        QCOMPARE(p, -1);
        // One bad part -> both -1.
        panoramaStepsFromFileName(QStringLiteral("a_b_10_x.jpg"), &p, &t);
        QCOMPARE(p, -1);
        QCOMPARE(t, -1);
        panoramaStepsFromFileName(QStringLiteral("a_b_ 12_99999999999.jpg"), &p, &t);
        QCOMPARE(p, -1); // out of range
        QCOMPARE(t, -1);
        panoramaStepsFromFileName(QStringLiteral("a_b_ 12_+3.jpg"), &p, &t);
        QCOMPARE(p, 12);
        QCOMPARE(t, 3);
    }

    // Float factor, round half to even.
    void scaleInt()
    {
        QCOMPARE(panoramaScaleInt(16000.0f / 20000.0f, 7), 6);
        QCOMPARE(panoramaScaleInt(0.5f, 5), 2);
        QCOMPARE(panoramaScaleInt(0.5f, 7), 4);
    }

    // Other control bytes as \u%04x in the native text.
    void nativeControlEscape()
    {
        PanoramaMetadata m;
        PanoramaImageMeta e;
        e.filepath = QStringLiteral("a") + QChar(1) + QStringLiteral("b\tc");
        e.filename = e.filepath;
        m.images.append(e);
        m.totalImages = 1;
        QVERIFY(m.toNativeJson().contains("a\\u0001b\\tc")); // TAB stays \t
    }

    // Uncapped (metadata) and capped (stitched picture).
    void autoCropRect()
    {
        const int w = 200, h = 100;
        std::vector<uint8_t> mask(size_t(w) * h, 0);
        for (int y = 10; y < 90; ++y)
            std::fill_n(mask.begin() + y * w, w, uint8_t(255));
        std::vector<uint8_t> copy = mask;
        const PanoramaRect a = panoramaAutoCropRect(mask, w, h, 1.0);
        QCOMPARE(a.x, 0);
        QCOMPARE(a.y, 10);
        QCOMPARE(a.width, 200);
        QCOMPARE(a.height, 80);
        const PanoramaRect b = panoramaAutoCropRect(copy, w, h, 0.05);
        QCOMPARE(b.y, 5);
        QCOMPARE(b.height, 90);
        // The picture path crops on brightness.
        QCOMPARE(int(panoramaGray(255, 255, 255)), 255);
        QCOMPARE(int(panoramaGray(0, 0, 0)), 0);
        QCOMPARE(int(panoramaGray(255, 0, 0)), 76);
        // Under 1 % removed -> the whole mask.
        std::vector<uint8_t> full(size_t(w) * h, 255);
        const PanoramaRect c = panoramaAutoCropRect(full, w, h, 1.0);
        QCOMPARE(c.width, w);
        QCOMPARE(c.height, h);
    }

    // The writer, byte for byte, and the compact form.
    void metadataText()
    {
        PanoramaMetadata m;
        m.width = 1000; m.height = 200; m.totalImages = 2;
        m.widthBeforeCrop = 1010; m.heightBeforeCrop = 210;
        m.roiWidth = 288; m.roiHeight = 200;
        m.autoCrop = {4, 6, 5, 5};
        m.mirror = 0; m.flip = 1;
        m.averageOverlap = 0.25; m.minOverlap = 0.25; m.maxOverlap = 0.25;
        PanoramaImageMeta a;
        a.imageIndex = 1; a.positionInPanorama = 1; a.filename = QStringLiteral("p_1_2.jpg");
        a.filepath = QStringLiteral("/d/p_1_2.jpg"); a.pPos = 1; a.tPos = 2;
        a.yaw = -12.5; a.pitch = 1e-7; a.roll = 0;
        a.warped = {-500, -100, 320, 210}; a.final = {-4, -5, 320, 210};
        a.crop = {1, 2, 3, 4}; a.withNext = 0.25; a.visibleRatio = 0.123456789;
        PanoramaImageMeta b = a;
        b.imageIndex = 0; b.positionInPanorama = 2; b.pPos = -1; b.isValid = false;
        b.filename = QStringLiteral("q\"<=.jpg"); b.withPrev = 0.25; b.withNext = 0;
        m.images = {a, b};

        const QByteArray expected =
            "{\n"
            "  \"panorama\": {\n"
            "    \"width\": 1000,\n"
            "    \"height\": 200,\n"
            "    \"total_images\": 2,\n"
            "    \"width_before_crop\": 1010,\n"
            "    \"height_before_crop\": 210\n"
            "  },\n"
            "  \"default_roi\": {\n"
            "    \"width\": 288,\n"
            "    \"height\": 200\n"
            "  },\n"
            "  \"auto_crop\": {\n"
            "    \"left\": 4,\n"
            "    \"right\": 6,\n"
            "    \"top\": 5,\n"
            "    \"bottom\": 5\n"
            "  },\n"
            "  \"config\": {\n"
            "    \"num_bands\": 5,\n"
            "    \"auto_crop\": true,\n"
            "    \"max_crop_ratio\": 0.05,\n"
            "    \"rotation_order\": 1,\n"
            "    \"seam_finder\": 1,\n"
            "    \"panorama_max_width\": 16000\n"
            "  },\n"
            "  \"orientation\": {\n"
            "    \"mirror\": 0,\n"
            "    \"flip\": 1\n"
            "  },\n"
            "  \"statistics\": {\n"
            "    \"average_overlap\": 0.25,\n"
            "    \"min_overlap\": 0.25,\n"
            "    \"max_overlap\": 0.25\n"
            "  },\n"
            "  \"images\": [\n"
            "    {\n"
            "      \"image_index\": 1,\n"
            "      \"position_in_panorama\": 1,\n"
            "      \"is_valid\": true,\n"
            "      \"filename\": \"p_1_2.jpg\",\n"
            "      \"filepath\": \"/d/p_1_2.jpg\",\n"
            "      \"p_pos\": 1,\n"
            "      \"t_pos\": 2,\n"
            "      \"euler_angles\": {\n"
            "        \"yaw\": -12.5,\n"
            "        \"pitch\": 1e-07,\n"
            "        \"roll\": 0\n"
            "      },\n"
            "      \"geometry\": {\n"
            "        \"warped\": { \"x\": -500, \"y\": -100, \"width\": 320, \"height\": 210 },\n"
            "        \"final\": { \"x\": -4, \"y\": -5, \"width\": 320, \"height\": 210 },\n"
            "        \"crop\": { \"left\": 1, \"right\": 2, \"top\": 3, \"bottom\": 4 }\n"
            "      },\n"
            "      \"overlap\": {\n"
            "        \"with_prev\": 0,\n"
            "        \"with_next\": 0.25\n"
            "      },\n"
            "      \"visible_ratio\": 0.123457\n"
            "    },\n"
            "    {\n"
            "      \"image_index\": 0,\n"
            "      \"position_in_panorama\": 2,\n"
            "      \"is_valid\": false,\n"
            "      \"filename\": \"q\\\"<=.jpg\",\n"
            "      \"filepath\": \"/d/p_1_2.jpg\",\n"
            "      \"euler_angles\": {\n"
            "        \"yaw\": -12.5,\n"
            "        \"pitch\": 1e-07,\n"
            "        \"roll\": 0\n"
            "      },\n"
            "      \"geometry\": {\n"
            "        \"warped\": { \"x\": -500, \"y\": -100, \"width\": 320, \"height\": 210 },\n"
            "        \"final\": { \"x\": -4, \"y\": -5, \"width\": 320, \"height\": 210 },\n"
            "        \"crop\": { \"left\": 1, \"right\": 2, \"top\": 3, \"bottom\": 4 }\n"
            "      },\n"
            "      \"overlap\": {\n"
            "        \"with_prev\": 0.25,\n"
            "        \"with_next\": 0\n"
            "      },\n"
            "      \"visible_ratio\": 0.123457\n"
            "    }\n"
            "  ]\n"
            "}\n";
        QCOMPARE(m.toNativeJson(), expected);

        // Compact, same order, numbers verbatim, HTML-safe escapes.
        const QByteArray up = m.toUploadJson();
        QVERIFY(up.startsWith("{\"panorama\":{\"width\":1000,\"height\":200,\"total_images\":2,"));
        QVERIFY(up.contains("\"config\":{\"num_bands\":5,\"auto_crop\":true,\"max_crop_ratio\":0.05,"));
        QVERIFY(up.contains("\"pitch\":1e-07"));
        QVERIFY(up.contains("\"filename\":\"q\\\"\\u003c\\u003d.jpg\""));
        QVERIFY(up.contains("\"warped\":{\"x\":-500,\"y\":-100,\"width\":320,\"height\":210}"));
        QVERIFY(up.endsWith("\"visible_ratio\":0.123457}]}"));
        QVERIFY(!up.contains(' '));
        QJsonParseError pe;
        const QJsonDocument d = QJsonDocument::fromJson(up, &pe);
        QVERIFY2(d.isObject(), qPrintable(pe.errorString()));
        QCOMPARE(d.object().value(QStringLiteral("images")).toArray().size(), 2);
        // Same tree both ways.
        QCOMPARE(QJsonDocument::fromJson(m.toNativeJson()).object(), d.object());

        // A valid camera adds camera{} between orientation and statistics.
        m.camera.valid = true;
        m.camera.fx = 1234.5678901;
        const QByteArray t = m.toNativeJson();
        const int o = indexOf(t, "\"orientation\""), c = indexOf(t, "\"camera\": {\n    \"fx\": 1234.57,\n");
        QVERIFY(o > 0 && c > o && indexOf(t, "\"statistics\"") > c);
        QVERIFY(t.contains("    \"p2\": 0\n  },\n"));
    }

    // Overlaps, statistics, visible_ratio, default_roi.
    void finishMetadata()
    {
        PanoramaMetadata m;
        m.width = 600; m.height = 200; m.totalImages = 3;
        auto img = [](int x, int w) {
            PanoramaImageMeta e;
            e.final = {x, 0, w, 200};
            e.warped = {x + 1000, 7, w, 200};
            return e;
        };
        m.images = {img(0, 200), img(150, 200), img(300, 300)};
        m.images[0].crop = {10, 10, 0, 20};
        panoramaFinishMetadata(m);
        QCOMPARE(m.images[0].withPrev, 0.0);
        QCOMPARE(m.images[0].withNext, 50.0 / 200);
        QCOMPARE(m.images[1].withPrev, 50.0 / 200);
        QCOMPARE(m.images[1].withNext, 50.0 / 250);
        QCOMPARE(m.images[2].withPrev, 50.0 / 250);
        QCOMPARE(m.minOverlap, 0.2);
        QCOMPARE(m.maxOverlap, 0.25);
        QCOMPARE(m.averageOverlap, (0.25 + 0.2) / 2);
        QCOMPARE(m.images[0].visibleRatio, (180.0 * 180.0) / (200.0 * 200.0));
        QCOMPARE(m.images[1].visibleRatio, 1.0);
        QCOMPARE(m.roiWidth, 180); // 0.9 x the first valid final width
        QCOMPARE(m.roiHeight, 200);

        PanoramaMetadata one;
        one.width = 500; one.height = 100; one.totalImages = 2;
        panoramaFinishMetadata(one);
        QCOMPARE(one.minOverlap, 0.0);
        QCOMPARE(one.roiWidth, int(250 * 1.2));
    }

    void streamingFlow()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString cfg = dir.filePath(QStringLiteral("stitchParam.json"));
        QFile f(cfg);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(sweepParam(4));
        f.close();
        QStringList paths;
        for (int i = 0; i < 4; ++i)
            paths << writePicture(dir.path(), i);

        PanoramaStitcher st;
        QVERIFY(!st.submitImage(paths[0], 1)); // no session
        QVERIFY(!st.begin(dir.filePath(QStringLiteral("missing.json"))));
        QVERIFY2(st.begin(cfg), qPrintable(st.lastError()));
        QCOMPARE(st.expected(), 4);
        QVERIFY(!st.submitImage(paths[0], 9));
        QVERIFY(st.lastError().contains(QStringLiteral("sequence=9")));
        // The picture has to decode.
        const QString junk = dir.filePath(QStringLiteral("junk.jpg"));
        QFile jf(junk);
        QVERIFY(jf.open(QIODevice::WriteOnly));
        jf.write("not a picture");
        jf.close();
        QVERIFY(!st.submitImage(junk, 1));
        QVERIFY(st.lastError().startsWith(QStringLiteral("streaming submit image failed")));
        // Out of order on purpose; the list is sorted by sequence.
        for (int i : {2, 0, 3})
            QVERIFY2(st.submitImage(paths[i], i + 1), qPrintable(st.lastError()));
        QVERIFY(!st.submitImage(paths[0], 1)); // Once per sequence
        QVERIFY(st.lastError().contains(QStringLiteral("already submitted")));
        // Incomplete: finalize and metadata fail, the metadata file falls
        // back to the stitchParam (copyFallbackMetadata).
        QVERIFY(!st.finalize(dir.filePath(QStringLiteral("early.jpg"))).success);
        QVERIFY(st.lastError().contains(QStringLiteral("incomplete (3/4)")));
        QVERIFY(!st.metadata());
        bool fallback = false;
        const QString early = dir.filePath(QStringLiteral("early.metadata.json"));
        QVERIFY(st.writeMetadata(early, &fallback));
        QVERIFY(fallback);
        {
            QFile ef(early);
            QVERIFY(ef.open(QIODevice::ReadOnly));
            QCOMPARE(ef.readAll(), sweepParam(4));
        }
        QVERIFY2(st.submitImage(paths[1], 2), qPrintable(st.lastError()));
        QCOMPARE(st.submitted(), 4);

        const QString out = dir.filePath(QStringLiteral("panorama.jpg"));
        const auto r = st.finalize(out);
        QVERIFY2(r.success, qPrintable(r.error));
        const QImage pano(out);
        QCOMPARE(pano.width(), r.width);
        QCOMPARE(pano.height(), r.height);

        const auto meta = st.metadata();
        QVERIFY(meta);
        const PanoramaMetadata &m = *meta;
        // The picture is capped at maxCropRatio per side, the metadata not.
        QVERIFY(r.width >= m.width && r.height >= m.height);
        QVERIFY(r.height >= m.heightBeforeCrop - 2 * int(0.05 * m.heightBeforeCrop));
        QVERIFY(r.width >= m.widthBeforeCrop - 2 * int(0.05 * m.widthBeforeCrop));
        QCOMPARE(m.totalImages, 4);
        QCOMPARE(m.images.size(), 4);
        QCOMPARE(m.width, m.widthBeforeCrop - m.autoCrop.left - m.autoCrop.right);
        QCOMPARE(m.height, m.heightBeforeCrop - m.autoCrop.top - m.autoCrop.bottom);
        QVERIFY(m.autoCrop.top + m.autoCrop.bottom > 0); // tilted edges trimmed
        QVERIFY(m.camera.valid);
        // About 4 x 30 deg + 30 deg at f = 277: roughly 150 deg of 277 px/rad.
        QVERIFY(m.widthBeforeCrop > 600 && m.widthBeforeCrop < 800);
        int prevX = INT32_MIN;
        for (int i = 0; i < 4; ++i) {
            const PanoramaImageMeta &e = m.images.at(i);
            QCOMPARE(e.positionInPanorama, i + 1);
            QCOMPARE(e.imageIndex, i); // yaw grows with the sequence
            QVERIFY(e.isValid);
            QCOMPARE(e.pPos, 100 * i);
            QCOMPARE(e.tPos, 7);
            QCOMPARE(e.filename, QFileInfo(paths[i]).fileName());
            QCOMPARE(e.filepath, paths[i]);
            QCOMPARE(e.yaw, -45.0 + 30 * i);
            QCOMPARE(e.final.width, e.warped.width);
            QCOMPARE(e.final.height, e.warped.height);
            // final = warped - canvas min - crop.
            QCOMPARE(e.warped.x - e.final.x, m.images.first().warped.x - m.images.first().final.x);
            QVERIFY(e.final.x > prevX);
            prevX = e.final.x;
            QVERIFY(e.final.x + e.final.width <= m.width + m.autoCrop.right + 1);
            QVERIFY(e.visibleRatio > 0.5 && e.visibleRatio <= 1.0);
            if (i > 0)
                QVERIFY(e.withPrev > 0.3 && e.withPrev < 0.7); // 30 of 60 deg
        }
        QCOMPARE(m.images.first().final.x, -m.autoCrop.left);
        QCOMPARE(m.roiWidth, int(m.images.first().final.width * 0.9));
        QCOMPARE(m.roiHeight, m.height);

        // The file uploaded with setLocation.
        const QString metaPath = dir.filePath(QStringLiteral("panorama.metadata.json"));
        bool fb = true;
        QVERIFY(st.writeMetadata(metaPath, &fb));
        QVERIFY(!fb);
        QFile mf(metaPath);
        QVERIFY(mf.open(QIODevice::ReadOnly));
        const QByteArray up = mf.readAll();
        QCOMPARE(up, m.toUploadJson());
        const QJsonObject root = QJsonDocument::fromJson(up).object();
        QCOMPARE(root.value(QStringLiteral("panorama")).toObject().value(QStringLiteral("width")).toInt(),
                 m.width);
        QCOMPARE(root.value(QStringLiteral("default_roi")).toObject().value(QStringLiteral("width")).toInt(),
                 m.roiWidth);
        // Top-level key order as written by.
        const char *order[] = {"\"panorama\"", "\"default_roi\"", "\"auto_crop\"", "\"config\"",
                               "\"orientation\"", "\"camera\"", "\"statistics\"", "\"images\""};
        int at = -1;
        for (const char *k : order) {
            const int i = up.indexOf(k);
            QVERIFY2(i > at, k);
            at = i;
        }
    }

    // panoramaMaxWidth scales every integer and the picture.
    void maxWidthScaling()
    {
        QTemporaryDir dir;
        PanoramaConfig cfg;
        cfg.panoramaMaxWidth = 300;
        cfg.autoCrop = false;
        PanoramaStitcher st(cfg);
        QVERIFY(st.beginFromJson(sweepParam(3, false)));
        for (int i = 0; i < 3; ++i)
            QVERIFY(st.submitImage(writePicture(dir.path(), i), i + 1));
        const auto r = st.finalize(dir.filePath(QStringLiteral("p.jpg")));
        QVERIFY2(r.success, qPrintable(r.error));
        const auto m = st.metadata();
        QVERIFY(m);
        QVERIFY(m->widthBeforeCrop <= 300);
        QCOMPARE(m->width, m->widthBeforeCrop); // no crop
        QCOMPARE(r.width, m->width);
        QCOMPARE(m->autoCrop.left, 0);
        QVERIFY(!m->camera.valid);
        QVERIFY(!m->toNativeJson().contains("\"camera\""));
        QVERIFY(m->images.first().warped.width < 320);
    }

    // Submits without a sequence: by file name, else in stitchParam order.
    void submitByNameAndOrder()
    {
        QTemporaryDir dir;
        const QString p0 = writePicture(dir.path(), 0), p1 = writePicture(dir.path(), 1);
        PanoramaStitcher st;
        QVERIFY(st.beginFromJson(R"({"images":[)"
                                 R"({"width":320,"height":240,"hfov":60,"yaw":0,"filename":"C:\\X\\PANO_100_7.JPG"},)"
                                 R"({"width":320,"height":240,"hfov":60,"yaw":30,"filename":"pano_0_7.jpg"}]})"));
        QVERIFY2(st.submitImage(p1, 0), qPrintable(st.lastError())); // base name, any case
        QVERIFY(!st.submitImage(p1, -1));
        QCOMPARE(st.lastError(), QStringLiteral("input image submitted twice: ") + p1);
        QVERIFY(st.submitImage(p0, 0));
        QVERIFY(!st.submitImage(dir.filePath(QStringLiteral("other.jpg")), 0));

        PanoramaStitcher q;
        QVERIFY(q.beginFromJson(R"({"images":[{"width":320,"height":240,"hfov":60},)"
                                R"({"width":320,"height":240,"hfov":60,"yaw":30}]})"));
        QVERIFY(q.submitImage(p0, 0));
        QVERIFY(q.submitImage(p1, 0));
        QVERIFY(!q.submitImage(p1, 0));
        QVERIFY(q.lastError().startsWith(QStringLiteral("streaming session already received all images")));
        QVERIFY(q.metadata());
    }

    // The submit modes need EVERY entry.
    void submitModes()
    {
        QTemporaryDir dir;
        const QString b = dir.filePath(QStringLiteral("b.jpg"));
        const QString a = dir.filePath(QStringLiteral("a.jpg"));
        QVERIFY(QFile::copy(writePicture(dir.path(), 0), b));
        QVERIFY(QFile::copy(b, a));
        const QByteArray im = R"("width":320,"height":240,"hfov":60)";

        // A sequence 0 -> no sequence mode; every name set -> name mode.
        PanoramaStitcher s1;
        QVERIFY(s1.beginFromJson(R"({"images":[{)" + im + R"(,"sequence":1,"filename":"a.jpg"},{)" + im
                                 + R"(,"sequence":0,"filename":"b.jpg"}]})"));
        QVERIFY2(s1.submitImage(b, 1), qPrintable(s1.lastError()));
        QCOMPARE(s1.submittedPath(1), b);

        // A missing name -> no name mode; the queue in stitchParam order.
        PanoramaStitcher s2;
        QVERIFY(s2.beginFromJson(R"({"images":[{)" + im + R"(},{)" + im + R"(,"filename":"a.jpg"}]})"));
        QVERIFY(s2.submitImage(a, 0));
        QCOMPARE(s2.submittedPath(0), a);

        // In sequence mode the queue is sequence order.
        PanoramaStitcher s3;
        QVERIFY(s3.beginFromJson(R"({"images":[{)" + im + R"(,"sequence":2},{)" + im
                                 + R"(,"sequence":1}]})"));
        QVERIFY(s3.submitImage(a, 0));
        QCOMPARE(s3.submittedPath(1), a);

        // An ambiguous base name never matches.
        PanoramaStitcher s4;
        QVERIFY(s4.beginFromJson(R"({"images":[{)" + im + R"(,"filename":"a.jpg"},{)" + im
                                 + R"(,"filename":"x/A.jpg"}]})"));
        QVERIFY(!s4.submitImage(a, 0));
        QVERIFY(s4.lastError().startsWith(QStringLiteral("input image not found in unified config")));
        // Nothing submitted -> no file, no fallback.
        PanoramaStitcher s5;
        QVERIFY(s5.beginFromJson(R"({"images":[{)" + im + R"(}]})"));
        bool fb = true;
        const QString none = dir.filePath(QStringLiteral("none.json"));
        QVERIFY(!s5.writeMetadata(none, &fb));
        QVERIFY(!fb);
        QVERIFY(!QFile::exists(none));
    }

    void fovRequired()
    {
        QTemporaryDir dir;
        PanoramaStitcher st;
        QVERIFY(st.beginFromJson(R"({"images":[{"width":320,"height":240,"sequence":1}]})"));
        QVERIFY(st.submitImage(writePicture(dir.path(), 0), 1));
        QVERIFY(!st.metadata());
        QVERIFY(st.lastError().contains(QStringLiteral("hfov")));
    }
};

QTEST_MAIN(TestPanorama)
#include "test_panorama.moc"
