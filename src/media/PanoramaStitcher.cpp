/*
The size of a picture after warping (Layout::warpRoi) follows OpenCV (opencv.org), changed for this
project: written with plain arrays and without the OpenCV library.

Copyright (C) 2000-2008, Intel Corporation, all rights reserved.
Copyright (C) 2009, Willow Garage Inc., all rights reserved.
Copyright (C) OpenCV contributors.
Licensed under the Apache License, Version 2.0; its text is in
LICENSES/Apache-2.0.txt.
*/
#include "media/PanoramaStitcher.h"

#include "media/PanoramaCrop.h"

#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImage>
#include <QImageReader>
#include <QSaveFile>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <functional>
#include <thread>
#include <vector>

namespace rl {

namespace {

constexpr double kPi = 3.14159265358979323846;

struct Mat3 {
    double m[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    Mat3 operator*(const Mat3 &o) const
    {
        Mat3 r;
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                r.m[i][j] = m[i][0] * o.m[0][j] + m[i][1] * o.m[1][j] + m[i][2] * o.m[2][j];
        return r;
    }
    Mat3 transposed() const
    {
        Mat3 r;
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                r.m[i][j] = m[j][i];
        return r;
    }
    void apply(double x, double y, double z, double *o) const
    {
        o[0] = m[0][0] * x + m[0][1] * y + m[0][2] * z;
        o[1] = m[1][0] * x + m[1][1] * y + m[1][2] * z;
        o[2] = m[2][0] * x + m[2][1] * y + m[2][2] * z;
    }
};

// Rodrigues of a single-axis rotation vector, as builds them.
Mat3 rotX(double a)
{
    Mat3 r;
    const double c = std::cos(a), s = std::sin(a);
    r.m[1][1] = c; r.m[1][2] = -s; r.m[2][1] = s; r.m[2][2] = c;
    return r;
}
Mat3 rotY(double a)
{
    Mat3 r;
    const double c = std::cos(a), s = std::sin(a);
    r.m[0][0] = c; r.m[0][2] = s; r.m[2][0] = -s; r.m[2][2] = c;
    return r;
}
Mat3 rotZ(double a)
{
    Mat3 r;
    const double c = std::cos(a), s = std::sin(a);
    r.m[0][0] = c; r.m[0][1] = -s; r.m[1][0] = s; r.m[1][1] = c;
    return r;
}

// Rx from pitch, Ry from yaw, Rz from roll (degrees); order 0 = Rz*Ry*Rx, 2 =
// Rx*Ry*Rz, else Ry*Rx*Rz.
Mat3 rotation(double yawDeg, double pitchDeg, double rollDeg, int order)
{
    const Mat3 rx = rotX(pitchDeg * kPi / 180.0);
    const Mat3 ry = rotY(yawDeg * kPi / 180.0);
    const Mat3 rz = rotZ(rollDeg * kPi / 180.0);
    if (order == 0)
        return rz * ry * rx;
    if (order == 2)
        return rx * ry * rz;
    return ry * rx * rz;
}

// Focal from the horizontal FOV, f = (w / 2) / tan(hfov / 2).
double focalFromHfov(int width, double hfovDeg)
{
    return (double(width) * 0.5) / std::tan(hfovDeg * kPi / 360.0);
}

void parallelFor(int n, const std::function<void(int, int)> &body)
{
    const int threads = std::clamp(int(std::thread::hardware_concurrency()), 1, 16);
    if (n < 64 || threads == 1) {
        body(0, n);
        return;
    }
    std::vector<std::thread> pool;
    const int chunk = (n + threads - 1) / threads;
    for (int t = 0; t < threads; ++t) {
        const int a = t * chunk, b = std::min(n, a + chunk);
        if (a >= b)
            break;
        pool.emplace_back(body, a, b);
    }
    for (std::thread &th : pool)
        th.join();
}

} // namespace

struct PanoramaStitcher::Layout {
    struct Pic {
        int paramIndex = 0;
        QString path;
        int w = 0, h = 0;
        Mat3 rKinv;            // ray = R * K^-1 * (u, v, 1)
        Mat3 kRt;              // (u, v, 1) ~ K * R^T * ray
        Mat3 rt;               // R^T (the warper's rinv)
        double f = 1, cx = 0, cy = 0; // K
        double thetaCenter = 0; // unwrapped azimuth of the optical axis
        double thetaRaw = 0;
        PanoramaRect roi;       // warped ROI, warper coordinates
        PanoramaSides margins;  // under-half-filled rows / columns
    };
    bool spherical = false;
    double scale = 1;
    PanoramaCamera camera;
    bool mirror = false, flip = false;
    std::vector<Pic> pics;  // in image-list order
    int minX = 0, minY = 0, width = 0, height = 0; // canvas before crop
    PanoramaSides crop;      // metadata auto crop (uncapped), canvas pixels

    // Forward map of an (undistorted) picture pixel to warper coordinates.
    void forward(const Pic &p, double u, double v, double *x, double *y) const
    {
        double r[3];
        p.rKinv.apply(u, v, 1.0, r);
        double t = std::atan2(r[0], r[2]);
        t = p.thetaCenter + std::remainder(t - p.thetaRaw, 2 * kPi);
        *x = scale * t;
        if (spherical) {
            const double n = std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
            *y = scale * (kPi - std::acos(std::clamp(r[1] / n, -1.0, 1.0)));
        } else {
            *y = scale * r[1] / std::hypot(r[0], r[2]);
        }
    }
    // Spherical adds the poles: when the world's +y / -y axis projects
    // strictly inside the picture, u takes in 0 and v takes in pi * scale /
    // 0.
    PanoramaRect warpRoi(const Pic &p, int w, int h) const
    {
        float rk[9];
        for (int i = 0; i < 9; ++i)
            rk[i] = float(p.rKinv.m[i / 3][i % 3]);
        const float s = float(scale);
        const float shift = float(p.thetaCenter - p.thetaRaw);
        const float raw = float(p.thetaRaw), pi = float(kPi);
        float tlu = 3.4e38f, tlv = 3.4e38f, bru = -3.4e38f, brv = -3.4e38f;
        auto add = [&](float x, float y) {
            const float x_ = rk[0] * x + rk[1] * y + rk[2];
            const float y_ = rk[3] * x + rk[4] * y + rk[5];
            const float z_ = rk[6] * x + rk[7] * y + rk[8];
            float t = std::atan2(x_, z_);
            if (shift != 0.f) { // Our seam unwrap
                if (t - raw > pi)
                    t -= 2 * pi;
                else if (t - raw < -pi)
                    t += 2 * pi;
                t += shift;
            }
            const float u = s * t;
            float v;
            if (spherical) {
                float wv = y_ / std::sqrt(x_ * x_ + y_ * y_ + z_ * z_);
                if (wv != wv)
                    wv = 0;
                v = s * (pi - std::acos(wv));
            } else {
                v = s * y_ / std::sqrt(x_ * x_ + z_ * z_);
            }
            tlu = std::min(tlu, u); bru = std::max(bru, u);
            tlv = std::min(tlv, v); brv = std::max(brv, v);
        };
        for (int x = 0; x < w; ++x) {
            add(float(x), 0.f);
            add(float(x), float(h - 1));
        }
        for (int y = 0; y < h; ++y) {
            add(0.f, float(y));
            add(float(w - 1), float(y));
        }
        if (spherical) {
            for (int sign : {1, -1}) {
                const float x = sign * float(p.rt.m[0][1]);
                const float y = sign * float(p.rt.m[1][1]);
                const float z = sign * float(p.rt.m[2][1]);
                if (y > 0.f) {
                    const float xi = float(p.f) * x / z + float(p.cx);
                    const float yi = float(p.f) * y / z + float(p.cy);
                    if (xi > 0.f && xi < float(w) && yi > 0.f && yi < float(h)) {
                        const float pole = sign > 0 ? pi * s : 0.f;
                        tlu = std::min(tlu, 0.f);
                        bru = std::max(bru, 0.f);
                        tlv = std::min(tlv, pole);
                        brv = std::max(brv, pole);
                    }
                }
            }
        }
        PanoramaRect r;
        r.x = int(tlu);
        r.y = int(tlv);
        r.width = int(bru) - r.x + 1;
        r.height = int(brv) - r.y + 1;
        return r;
    }
    // Ray of a warper point; the azimuth's sin / cos are per column.
    void ray(double sinT, double cosT, double y, double *r) const
    {
        if (spherical) {
            const double v = kPi - y / scale;
            const double sv = std::sin(v);
            r[0] = sv * sinT;
            r[1] = std::cos(v);
            r[2] = sv * cosT;
        } else {
            r[0] = sinT;
            r[1] = y / scale;
            r[2] = cosT;
        }
    }
    // Undistorted picture coordinates of a ray; false when behind.
    static bool back(const Pic &p, const double *r, double *u, double *v)
    {
        double q[3];
        p.kRt.apply(r[0], r[1], r[2], q);
        if (q[2] <= 1e-9)
            return false;
        *u = q[0] / q[2];
        *v = q[1] / q[2];
        return true;
    }
    static bool inside(const Pic &p, double u, double v)
    {
        return u >= 0 && v >= 0 && u <= p.w - 1 && v <= p.h - 1;
    }
    // Undistorted -> raw picture pixel through camera{} (OpenCV rational
    // model; the undistorted picture keeps the camera matrix). Then mirror
    // and flip of the stitchParam.
    void distort(const Pic &p, double u, double v, double *ru, double *rv) const
    {
        if (camera.valid) {
            const PanoramaCamera &c = camera;
            const double x = (u - c.cx) / c.fx, y = (v - c.cy) / c.fy;
            const double r2 = x * x + y * y, r4 = r2 * r2, r6 = r4 * r2;
            const double num = 1 + c.k1 * r2 + c.k2 * r4 + c.k3 * r6;
            const double den = 1 + c.k4 * r2 + c.k5 * r4 + c.k6 * r6;
            const double rad = den != 0 ? num / den : 1;
            const double xd = x * rad + 2 * c.p1 * x * y + c.p2 * (r2 + 2 * x * x);
            const double yd = y * rad + c.p1 * (r2 + 2 * y * y) + 2 * c.p2 * x * y;
            u = c.fx * xd + c.cx;
            v = c.fy * yd + c.cy;
        }
        if (mirror)
            u = p.w - 1 - u;
        if (flip)
            v = p.h - 1 - v;
        *ru = u;
        *rv = v;
    }
};

PanoramaStitcher::PanoramaStitcher(const PanoramaConfig &config) : m_config(config) {}

bool PanoramaStitcher::begin(const QString &stitchParamPath)
{
    QFile f(stitchParamPath);
    if (!QFileInfo::exists(stitchParamPath) || !f.open(QIODevice::ReadOnly)) {
        m_error = QStringLiteral("cannot get stitchParam file info: %1").arg(stitchParamPath);
        reset();
        return false;
    }
    return beginFromJson(f.readAll());
}

bool PanoramaStitcher::beginFromJson(const QByteArray &json)
{
    reset();
    QString err;
    auto p = PanoramaStitchParam::parse(json, &err);
    if (!p) {
        m_error = err;
        return false;
    }
    m_param = *p;
    m_paramJson = json;
    buildSubmitIndex();
    m_active = true;
    m_error.clear();
    return true;
}

namespace {

QString normalisedPath(QString s)
{
    s.replace(QLatin1Char('\\'), QLatin1Char('/'));
    for (QChar &c : s)
        if (c.unicode() < 0x80)
            c = c.toLower();
    return s;
}

QString baseName(const QString &s)
{
    return s.mid(s.lastIndexOf(QLatin1Char('/')) + 1);
}

// A key seen twice is dropped and stays out; empty keys are skipped.
void insertUnique(QHash<QString, int> &map, QSet<QString> &dups, const QString &key, int index)
{
    if (key.isEmpty() || dups.contains(key))
        return;
    if (map.contains(key)) {
        map.remove(key);
        dups.insert(key);
        return;
    }
    map.insert(key, index);
}

} // namespace

void PanoramaStitcher::buildSubmitIndex()
{
    const int n = int(m_param.images.size());
    // Name mode only when every entry has a file name; sequence mode only
    // when every sequence is >= 1 and unique; an empty list clears both.
    m_nameMode = n > 0;
    m_seqMode = n > 0;
    QSet<int> seqs;
    for (const PanoramaParamImage &im : m_param.images) {
        if (im.filename.isEmpty())
            m_nameMode = false;
        if (im.sequence < 1 || seqs.contains(im.sequence))
            m_seqMode = false;
        seqs.insert(im.sequence);
    }
    // The full-path and base-name maps.
    QSet<QString> dupFull, dupBase;
    for (int i = 0; i < n; ++i) {
        const QString full = normalisedPath(m_param.images.at(i).filename);
        insertUnique(m_fullNames, dupFull, full, i);
        insertUnique(m_baseNames, dupBase, baseName(full), i);
    }
    // The queue is (sequence, index) sorted in sequence mode, else
    // stitchParam order.
    m_order.resize(size_t(n));
    for (int i = 0; i < n; ++i)
        m_order[size_t(i)] = i;
    if (m_seqMode) {
        std::sort(m_order.begin(), m_order.end(), [&](int a, int b) {
            const int sa = m_param.images.at(a).sequence, sb = m_param.images.at(b).sequence;
            return sa != sb ? sa < sb : a < b;
        });
    }
}

bool PanoramaStitcher::submitImage(const QString &imagePath, int sequence)
{
    if (!m_active) {
        m_error = QStringLiteral("no active streaming session");
        return false;
    }
    int index = -1;
    if (sequence >= 1 && m_seqMode) {
        // Sequence map; Once only.
        for (int i = 0; i < m_param.images.size(); ++i) {
            if (m_param.images.at(i).sequence == sequence) {
                index = i;
                break;
            }
        }
        if (index < 0) {
            m_error = QStringLiteral("sequence=%1 not found in unified config").arg(sequence);
            return false;
        }
        if (m_submitted.contains(index)) {
            m_error = QStringLiteral("sequence=%1 image already submitted").arg(sequence);
            return false;
        }
    } else if (m_nameMode) {
        // The full path first, then the base name.
        const QString full = normalisedPath(imagePath);
        index = m_fullNames.value(full, -1);
        if (index < 0)
            index = m_baseNames.value(baseName(full), -1);
        if (index < 0) {
            m_error = QStringLiteral("input image not found in unified config: %1").arg(imagePath);
            return false;
        }
        if (m_submitted.contains(index)) {
            m_error = QStringLiteral("input image submitted twice: %1").arg(imagePath);
            return false;
        }
    } else {
        // The next queue entry not yet submitted.
        while (m_cursor < int(m_order.size()) && m_submitted.contains(m_order[size_t(m_cursor)]))
            ++m_cursor;
        if (m_cursor >= int(m_order.size())) {
            m_error = QStringLiteral("streaming session already received all images: %1").arg(imagePath);
            return false;
        }
        index = m_order[size_t(m_cursor++)];
    }
    // The picture has to load ("streaming submit image failed").
    if (QImage(imagePath).isNull()) {
        m_error = QStringLiteral("streaming submit image failed: %1").arg(imagePath);
        return false;
    }
    m_submitted.insert(index, m_submitted.size());
    m_paths.insert(index, imagePath);
    m_layout.reset();
    m_meta.reset();
    return true;
}

void PanoramaStitcher::reset()
{
    m_param = {};
    m_active = false;
    m_submitted.clear();
    m_paths.clear();
    m_cursor = 0;
    m_order.clear();
    m_nameMode = m_seqMode = false;
    m_fullNames.clear();
    m_baseNames.clear();
    m_paramJson.clear();
    m_layout.reset();
    m_meta.reset();
}

bool PanoramaStitcher::buildLayout()
{
    if (m_layout && m_meta)
        return true;
    if (m_submitted.isEmpty()) {
        m_error = QStringLiteral("no images submitted");
        return false;
    }
    auto L = std::make_shared<Layout>();
    L->spherical = m_config.projectionMode == 1;
    L->camera = m_param.camera;
    L->mirror = m_param.mirror != 0;
    L->flip = m_param.flip != 0;

    // The submitted paths sorted by their sequence.
    QList<int> list = m_submitted.keys();
    std::stable_sort(list.begin(), list.end(), [&](int a, int b) {
        return m_param.images.at(a).sequence < m_param.images.at(b).sequence;
    });

    // The warper scale is the median focal of the pictures with an hfov; a
    // zero hfov takes the first positive one.
    std::vector<double> focals;
    double firstHfov = 0;
    for (int idx : list) {
        const PanoramaParamImage &im = m_param.images.at(idx);
        if (im.hfov > 0) {
            focals.push_back(focalFromHfov(im.width, im.hfov));
            if (firstHfov == 0)
                firstHfov = im.hfov;
        }
    }
    if (focals.empty()) {
        m_error = QStringLiteral("every image has hfov 0");
        return false;
    }
    std::nth_element(focals.begin(), focals.begin() + focals.size() / 2, focals.end());
    L->scale = focals[focals.size() / 2];

    for (int idx : list) {
        const PanoramaParamImage &im = m_param.images.at(idx);
        Layout::Pic p;
        p.paramIndex = idx;
        p.path = m_paths.value(idx);
        // Loads each picture overwrite the entry's width / height with the
        // decoded size before K.
        QImageReader reader(p.path);
        const QSize sz = reader.size();
        if (!sz.isValid() || sz.isEmpty()) {
            m_error = QStringLiteral("cannot read image %1").arg(p.path);
            return false;
        }
        p.w = sz.width();
        p.h = sz.height();
        // K: f from hfov, principal point at the centre; We use camera cx /
        // cy.
        const double f = focalFromHfov(p.w, im.hfov > 0 ? im.hfov : firstHfov);
        double cx = p.w / 2.0, cy = p.h / 2.0;
        if (m_config.useCalibratedPP && L->camera.valid) {
            cx = L->camera.cx;
            cy = L->camera.cy;
        }
        Mat3 K, Kinv;
        K.m[0][0] = f; K.m[0][2] = cx; K.m[1][1] = f; K.m[1][2] = cy;
        Kinv.m[0][0] = 1 / f; Kinv.m[0][2] = -cx / f; Kinv.m[1][1] = 1 / f; Kinv.m[1][2] = -cy / f;
        const Mat3 R = rotation(im.yaw, im.pitch, im.roll, m_config.rotationOrder);
        p.rKinv = R * Kinv;
        p.kRt = K * R.transposed();
        p.rt = R.transposed();
        p.f = f;
        p.cx = cx;
        p.cy = cy;
        double r[3];
        p.rKinv.apply(cx, cy, 1.0, r);
        p.thetaRaw = std::atan2(r[0], r[2]);
        p.thetaCenter = p.thetaRaw;
        L->pics.push_back(p);
    }

    // Our own seam choice: unwrap the azimuths so the panorama starts after
    // the widest empty gap (identity when that gap already holds +-pi).
    if (L->pics.size() > 1) {
        std::vector<int> byT(L->pics.size());
        for (size_t i = 0; i < byT.size(); ++i)
            byT[i] = int(i);
        std::sort(byT.begin(), byT.end(),
                  [&](int a, int b) { return L->pics[a].thetaRaw < L->pics[b].thetaRaw; });
        double bestGap = -1;
        size_t start = 0;
        for (size_t i = 0; i < byT.size(); ++i) {
            const double a = L->pics[byT[i]].thetaRaw;
            const double b = i + 1 < byT.size() ? L->pics[byT[i + 1]].thetaRaw
                                                : L->pics[byT[0]].thetaRaw + 2 * kPi;
            if (b - a > bestGap) {
                bestGap = b - a;
                start = (i + 1) % byT.size();
            }
        }
        if (start != 0) {
            for (size_t i = 0; i < start; ++i)
                L->pics[byT[i]].thetaCenter += 2 * kPi;
        }
    }

    // Warped ROI per picture.
    for (Layout::Pic &p : L->pics)
        p.roi = L->warpRoi(p, p.w, p.h);

    // Per-picture margins: over the warped mask, the first / last row holding
    // at least half the ROI width and the first / last column holding at
    // least half its height.
    parallelFor(int(L->pics.size()), [&](int a, int b) {
        for (int i = a; i < b; ++i) {
            Layout::Pic &p = L->pics[i];
            const int W = p.roi.width, H = p.roi.height;
            std::vector<int> rows(H, 0), cols(W, 0);
            std::vector<double> sinT(W), cosT(W);
            for (int x = 0; x < W; ++x) {
                const double t = (p.roi.x + x) / L->scale;
                sinT[x] = std::sin(t);
                cosT[x] = std::cos(t);
            }
            for (int y = 0; y < H; ++y) {
                for (int x = 0; x < W; ++x) {
                    double r[3], u, v;
                    L->ray(sinT[x], cosT[x], p.roi.y + y, r);
                    if (Layout::back(p, r, &u, &v) && Layout::inside(p, u, v)) {
                        ++rows[y];
                        ++cols[x];
                    }
                }
            }
            const int halfW = W / 2, halfH = H / 2;
            int top = 0, last = H - 1, left = 0, lastCol = W - 1;
            for (int y = 0; y < H; ++y)
                if (rows[y] >= halfW) { top = y; break; }
            for (int y = H - 1; y >= 0; --y)
                if (rows[y] >= halfW) { last = y; break; }
            for (int x = 0; x < W; ++x)
                if (cols[x] >= halfH) { left = x; break; }
            for (int x = W - 1; x >= 0; --x)
                if (cols[x] >= halfH) { lastCol = x; break; }
            p.margins = {left, W - 1 - lastCol, top, H - 1 - last};
        }
    });

    // Canvas: min corner to max(corner + size).
    int minX = INT32_MAX, minY = INT32_MAX, maxX = INT32_MIN, maxY = INT32_MIN;
    for (const Layout::Pic &p : L->pics) {
        minX = std::min(minX, p.roi.x);
        minY = std::min(minY, p.roi.y);
        maxX = std::max(maxX, p.roi.x + p.roi.width);
        maxY = std::max(maxY, p.roi.y + p.roi.height);
    }
    L->minX = minX;
    L->minY = minY;
    L->width = maxX - minX;
    L->height = maxY - minY;

    // Metadata auto crop (ratio 1.0): over the OR of the warped masks. The
    // JPEG has its own crop (finalize).
    if (m_config.autoCrop && L->width > 0 && L->height > 0) {
        const int W = L->width, H = L->height;
        std::vector<uint8_t> mask(size_t(W) * size_t(H), 0);
        std::vector<double> sinT(W), cosT(W);
        for (int x = 0; x < W; ++x) {
            const double t = (minX + x) / L->scale;
            sinT[x] = std::sin(t);
            cosT[x] = std::cos(t);
        }
        parallelFor(H, [&](int ya, int yb) {
            for (int y = ya; y < yb; ++y) {
                const double Y = minY + y;
                uint8_t *row = mask.data() + size_t(y) * size_t(W);
                for (int x = 0; x < W; ++x) {
                    const double X = minX + x;
                    double r[3];
                    L->ray(sinT[x], cosT[x], Y, r);
                    for (const Layout::Pic &p : L->pics) {
                        if (X < p.roi.x || X >= p.roi.x + p.roi.width || Y < p.roi.y
                            || Y >= p.roi.y + p.roi.height)
                            continue;
                        double u, v;
                        if (Layout::back(p, r, &u, &v) && Layout::inside(p, u, v)) {
                            row[x] = 255;
                            break;
                        }
                    }
                }
            }
        });
        auto sides = [W, H](const PanoramaRect &r) {
            return PanoramaSides{r.x, W - r.x - r.width, r.y, H - r.y - r.height};
        };
        L->crop = sides(panoramaAutoCropRect(mask, W, H, 1.0));
    }

    PanoramaMetadata m;
    m.config = m_config;
    m.camera = m_param.camera;
    m.mirror = m_param.mirror;
    m.flip = m_param.flip;
    m.totalImages = int(L->pics.size());
    m.widthBeforeCrop = L->width;
    m.heightBeforeCrop = L->height;
    m.autoCrop = L->crop;
    m.width = L->width - L->crop.left - L->crop.right;
    m.height = L->height - L->crop.top - L->crop.bottom;

    // Left-to-right order. Per picture a 100 x 100 all-255 image is warped
    // with K from the stitchParam size (useCalibratedPP as for placement) and
    // R in rotation order 1 whatever rotationOrder says; the key is the
    // warped corner x + cols / 2.0, sorted ascending. This works in raw atan2
    // coordinates, so no seam unwrap here.
    std::vector<double> key(L->pics.size());
    for (size_t i = 0; i < L->pics.size(); ++i) {
        const PanoramaParamImage &im = m_param.images.at(L->pics[i].paramIndex);
        const double f = focalFromHfov(im.width, im.hfov > 0 ? im.hfov : firstHfov);
        double cx = im.width / 2.0, cy = im.height / 2.0;
        if (m_config.useCalibratedPP && L->camera.valid) {
            cx = L->camera.cx;
            cy = L->camera.cy;
        }
        Mat3 Kinv;
        Kinv.m[0][0] = 1 / f; Kinv.m[0][2] = -cx / f; Kinv.m[1][1] = 1 / f; Kinv.m[1][2] = -cy / f;
        const Mat3 R1 = rotation(im.yaw, im.pitch, im.roll, 1);
        Layout::Pic t;
        t.rKinv = R1 * Kinv;
        t.rt = R1.transposed();
        t.f = f;
        t.cx = cx;
        t.cy = cy;
        const PanoramaRect roi = L->warpRoi(t, 100, 100);
        key[i] = roi.x + roi.width / 2.0;
    }
    std::vector<int> order(L->pics.size());
    for (size_t i = 0; i < order.size(); ++i)
        order[i] = int(i);
    std::stable_sort(order.begin(), order.end(),
                     [&](int a, int b) { return key[a] < key[b]; });
    for (int rank = 0; rank < int(order.size()); ++rank) {
        const Layout::Pic &p = L->pics[order[rank]];
        const PanoramaParamImage &im = m_param.images.at(p.paramIndex);
        PanoramaImageMeta e;
        e.imageIndex = order[rank];
        e.positionInPanorama = rank + 1;
        e.filepath = QString(p.path).replace(QLatin1Char('\\'), QLatin1Char('/'));
        e.filename = e.filepath.mid(e.filepath.lastIndexOf(QLatin1Char('/')) + 1);
        panoramaStepsFromFileName(e.filename, &e.pPos, &e.tPos);
        e.yaw = im.yaw;
        e.pitch = im.pitch;
        e.roll = im.roll;
        e.warped = p.roi;
        e.final = {p.roi.x - minX - L->crop.left, p.roi.y - minY - L->crop.top, p.roi.width,
                   p.roi.height};
        e.crop = p.margins;
        // Branch B keeps every placed picture valid; the "wider than 0.8 x
        // the canvas = crosses the seam" mark cannot happen here, since we
        // unwrap.
        e.isValid = true;
        m.images.append(e);
    }

    // Every integer scaled by maxW / canvas width as float, rounded half to
    // even (panoramaScaleInt).
    const int maxW = m_config.panoramaMaxWidth;
    if (maxW > 0 && maxW < m.widthBeforeCrop) {
        const float f = float(maxW) / float(m.widthBeforeCrop);
        auto sc = [f](int &v) { v = panoramaScaleInt(f, v); };
        for (PanoramaImageMeta &e : m.images) {
            for (int *v : {&e.warped.x, &e.warped.y, &e.warped.width, &e.warped.height,
                           &e.final.x, &e.final.y, &e.final.width, &e.final.height,
                           &e.crop.left, &e.crop.right, &e.crop.top, &e.crop.bottom})
                sc(*v);
        }
        for (int *v : {&m.width, &m.height, &m.widthBeforeCrop, &m.heightBeforeCrop,
                       &m.autoCrop.left, &m.autoCrop.right, &m.autoCrop.top, &m.autoCrop.bottom})
            sc(*v);
    }
    panoramaFinishMetadata(m);

    m_layout = L;
    m_meta = m;
    return true;
}

std::optional<PanoramaMetadata> PanoramaStitcher::metadata()
{
    // The image list must hold one picture per stitchParam entry.
    if (m_submitted.size() != m_param.images.size()) {
        m_error = QStringLiteral("image count %1 does not match the stitchParam (%2)")
                      .arg(m_submitted.size())
                      .arg(m_param.images.size());
        return std::nullopt;
    }
    if (!buildLayout())
        return std::nullopt;
    return m_meta;
}

bool PanoramaStitcher::writeMetadata(const QString &path, bool *usedFallback)
{
    if (usedFallback)
        *usedFallback = false;
    // No submitted picture -> no file, no fallback.
    if (m_submitted.isEmpty()) {
        m_error = QStringLiteral("no images submitted");
        return false;
    }
    QByteArray bytes;
    if (const auto m = metadata()) {
        bytes = m->toUploadJson();
    } else if (!m_paramJson.isEmpty()) {
        // Without valid metadata the stitchParam itself is stored as the
        // metadata.
        bytes = m_paramJson;
        if (usedFallback)
            *usedFallback = true;
    } else {
        return false;
    }
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(bytes) < 0 || !f.commit()) {
        m_error = QStringLiteral("cannot write %1").arg(path);
        return false;
    }
    return true;
}

PanoramaStitcher::Result PanoramaStitcher::finalize(const QString &outputJpgPath,
                                                    const std::atomic_bool *cancel)
{
    Result res;
    if (!m_active) {
        res.error = m_error = QStringLiteral("no active streaming session");
        return res;
    }
    // Every entry needs its picture.
    if (m_submitted.size() < m_param.images.size()) {
        res.error = m_error = QStringLiteral("streaming session images incomplete (%1/%2)")
                                  .arg(m_submitted.size())
                                  .arg(m_param.images.size());
        return res;
    }
    if (!buildLayout()) {
        res.error = m_error;
        return res;
    }
    const Layout &L = *m_layout;
    // With panoramaMaxWidth >= 1 and the result ROI wider than it, f =
    // float(maxW) / width; every warped picture and mask is resized by f and
    // every corner becomes frintx(f * corner) before blending. The scaled
    // canvas is the union of those rects.
    double f = 1;
    int cMinX = L.minX, cMinY = L.minY, outW = L.width, outH = L.height;
    const int maxW = m_config.panoramaMaxWidth;
    if (maxW >= 1 && L.width > maxW) {
        const float ff = float(maxW) / float(L.width);
        f = double(ff);
        int x0 = INT32_MAX, y0 = INT32_MAX, x1 = INT32_MIN, y1 = INT32_MIN;
        for (const Layout::Pic &p : L.pics) {
            const int cx = int(std::nearbyint(ff * float(p.roi.x)));
            const int cy = int(std::nearbyint(ff * float(p.roi.y)));
            const int w = int(std::lrint(double(p.roi.width) * f));
            const int h = int(std::lrint(double(p.roi.height) * f));
            x0 = std::min(x0, cx);
            y0 = std::min(y0, cy);
            x1 = std::max(x1, cx + w);
            y1 = std::max(y1, cy + h);
        }
        cMinX = x0;
        cMinY = y0;
        outW = x1 - x0;
        outH = y1 - y0;
    }
    if (outW <= 0 || outH <= 0) {
        res.error = m_error = QStringLiteral("empty panorama");
        return res;
    }
    // Output pixel -> canvas.
    const double sx = 1.0 / f, sy = 1.0 / f;
    const double x0 = cMinX / f, y0 = cMinY / f;

    QImage out(outW, outH, QImage::Format_RGB888);
    if (out.isNull()) {
        res.error = m_error = QStringLiteral("out of memory for %1x%2").arg(outW).arg(outH);
        return res;
    }
    out.fill(Qt::black);

    // Sweep strips left to right, keeping only the pictures under the strip.
    QHash<int, QImage> cache;
    constexpr int kStrip = 256;
    for (int sx0 = 0; sx0 < outW; sx0 += kStrip) {
        if (cancel && cancel->load()) {
            res.error = m_error = QStringLiteral("cancelled");
            return res;
        }
        const int sx1 = std::min(outW, sx0 + kStrip);
        const double X0 = x0 + sx0 * sx, X1 = x0 + sx1 * sx;
        std::vector<int> active;
        for (int i = 0; i < int(L.pics.size()); ++i) {
            const PanoramaRect &r = L.pics[i].roi;
            if (r.x <= X1 && r.x + r.width >= X0)
                active.push_back(i);
        }
        for (auto it = cache.begin(); it != cache.end();) {
            if (L.pics[it.key()].roi.x + L.pics[it.key()].roi.width < X0)
                it = cache.erase(it);
            else
                ++it;
        }
        for (int i : active) {
            if (cache.contains(i))
                continue;
            QImage img(L.pics[i].path);
            if (img.isNull()) {
                res.error = m_error = QStringLiteral("cannot read image %1").arg(L.pics[i].path);
                return res;
            }
            cache.insert(i, img.convertToFormat(QImage::Format_RGB32));
        }
        const int n = sx1 - sx0;
        std::vector<double> sinT(n), cosT(n), colX(n);
        for (int k = 0; k < n; ++k) {
            colX[k] = x0 + (sx0 + k + 0.5) * sx - 0.5;
            const double t = colX[k] / L.scale;
            sinT[k] = std::sin(t);
            cosT[k] = std::cos(t);
        }
        std::vector<const QImage *> imgs;
        for (int i : active)
            imgs.push_back(&cache[i]);
        parallelFor(outH, [&](int ya, int yb) {
            for (int oy = ya; oy < yb; ++oy) {
                const double Y = y0 + (oy + 0.5) * sy - 0.5;
                uchar *line = out.scanLine(oy);
                for (int k = 0; k < n; ++k) {
                    double r[3];
                    L.ray(sinT[k], cosT[k], Y, r);
                    double acc[3] = {0, 0, 0}, wsum = 0;
                    for (size_t a = 0; a < active.size(); ++a) {
                        const Layout::Pic &p = L.pics[active[a]];
                        if (colX[k] < p.roi.x - 1 || colX[k] > p.roi.x + p.roi.width
                            || Y < p.roi.y - 1 || Y > p.roi.y + p.roi.height)
                            continue;
                        double u, v;
                        if (!Layout::back(p, r, &u, &v) || !Layout::inside(p, u, v))
                            continue;
                        // Feather: the distance to the picture's border.
                        const double w = std::min(std::min(u + 1, p.w - u), std::min(v + 1, p.h - v));
                        double ru, rv;
                        L.distort(p, u, v, &ru, &rv);
                        const QImage &img = *imgs[a];
                        ru = std::clamp(ru, 0.0, double(img.width() - 1));
                        rv = std::clamp(rv, 0.0, double(img.height() - 1));
                        const int ix = std::min(int(ru), img.width() - 2 < 0 ? 0 : img.width() - 2);
                        const int iy = std::min(int(rv), img.height() - 2 < 0 ? 0 : img.height() - 2);
                        const double fx = img.width() > 1 ? ru - ix : 0;
                        const double fy = img.height() > 1 ? rv - iy : 0;
                        const QRgb *l0 = reinterpret_cast<const QRgb *>(img.constScanLine(iy));
                        const QRgb *l1 = reinterpret_cast<const QRgb *>(
                            img.constScanLine(std::min(iy + 1, img.height() - 1)));
                        const int ix1 = std::min(ix + 1, img.width() - 1);
                        const QRgb c00 = l0[ix], c01 = l0[ix1], c10 = l1[ix], c11 = l1[ix1];
                        auto mix = [&](int (*ch)(QRgb)) {
                            return (ch(c00) * (1 - fx) + ch(c01) * fx) * (1 - fy)
                                   + (ch(c10) * (1 - fx) + ch(c11) * fx) * fy;
                        };
                        acc[0] += w * mix(qRed);
                        acc[1] += w * mix(qGreen);
                        acc[2] += w * mix(qBlue);
                        wsum += w;
                    }
                    if (wsum > 0) {
                        uchar *px = line + (sx0 + k) * 3;
                        for (int c = 0; c < 3; ++c)
                            px[c] = uchar(std::clamp(int(std::lround(acc[c] / wsum)), 0, 255));
                    }
                }
            }
        });
    }
    // The auto crop of the picture runs on the blended, already scaled
    // panorama, BGR -> gray, capped at maxCropRatio per side.
    if (m_config.autoCrop) {
        std::vector<uint8_t> gray(size_t(outW) * size_t(outH));
        for (int y = 0; y < outH; ++y) {
            const uchar *l = out.constScanLine(y);
            uint8_t *g = gray.data() + size_t(y) * size_t(outW);
            for (int x = 0; x < outW; ++x)
                g[x] = panoramaGray(l[3 * x], l[3 * x + 1], l[3 * x + 2]);
        }
        const PanoramaRect c = panoramaAutoCropRect(gray, outW, outH, m_config.maxCropRatio);
        if (c.x != 0 || c.y != 0 || c.width != outW || c.height != outH)
            out = out.copy(c.x, c.y, c.width, c.height);
        outW = out.width();
        outH = out.height();
    }
    if (!out.save(outputJpgPath, "JPG", 90)) {
        res.error = m_error = QStringLiteral("cannot write %1").arg(outputJpgPath);
        return res;
    }
    res.success = true;
    res.width = outW;
    res.height = outH;
    return res;
}

} // namespace rl
