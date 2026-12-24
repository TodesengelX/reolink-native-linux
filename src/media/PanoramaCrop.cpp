/*
The clean-up of the mask (morph) follows OpenCV (opencv.org), changed for this
project: written with plain arrays and without the OpenCV library.

Copyright (C) 2000-2008, Intel Corporation, all rights reserved.
Copyright (C) 2009, Willow Garage Inc., all rights reserved.
Copyright (C) OpenCV contributors.
Licensed under the Apache License, Version 2.0; its text is in
LICENSES/Apache-2.0.txt.
*/
#include "media/PanoramaCrop.h"

#include <algorithm>

namespace rl {

namespace {

// 5x5 rectangle, separable; pixels outside the mask are ignored (OpenCV's
// default morphology border value).
void morph(std::vector<uint8_t> &m, int w, int h, bool dilate)
{
    std::vector<uint8_t> tmp(m.size());
    auto pick = [dilate](uint8_t a, uint8_t b) { return dilate ? std::max(a, b) : std::min(a, b); };
    for (int y = 0; y < h; ++y) {
        const uint8_t *src = &m[size_t(y) * w];
        uint8_t *dst = &tmp[size_t(y) * w];
        for (int x = 0; x < w; ++x) {
            uint8_t v = src[x];
            for (int k = std::max(0, x - 2); k <= std::min(w - 1, x + 2); ++k)
                v = pick(v, src[k]);
            dst[x] = v;
        }
    }
    for (int y = 0; y < h; ++y) {
        uint8_t *dst = &m[size_t(y) * w];
        for (int x = 0; x < w; ++x) {
            uint8_t v = tmp[size_t(y) * w + x];
            for (int k = std::max(0, y - 2); k <= std::min(h - 1, y + 2); ++k)
                v = pick(v, tmp[size_t(k) * w + x]);
            dst[x] = v;
        }
    }
}

struct Bounds {
    int top = -1, bottom = -1, left = -1, right = -1;
};

Bounds bounds(const std::vector<int> &rows, const std::vector<int> &cols, int rowThr, int colThr)
{
    Bounds b;
    for (int y = 0; y < int(rows.size()); ++y)
        if (rows[y] >= rowThr) { b.top = y; break; }
    for (int y = int(rows.size()) - 1; y >= 0; --y)
        if (rows[y] >= rowThr) { b.bottom = y; break; }
    for (int x = 0; x < int(cols.size()); ++x)
        if (cols[x] >= colThr) { b.left = x; break; }
    for (int x = int(cols.size()) - 1; x >= 0; --x)
        if (cols[x] >= colThr) { b.right = x; break; }
    return b;
}

} // namespace

PanoramaRect panoramaAutoCropRect(std::vector<uint8_t> &mask, int w, int h, double ratio)
{
    const PanoramaRect whole{0, 0, w, h};
    if (w <= 0 || h <= 0 || mask.size() < size_t(w) * h)
        return whole;

    for (uint8_t &v : mask)
        v = v > 30 ? 255 : 0;
    morph(mask, w, h, true);
    morph(mask, w, h, false);
    morph(mask, w, h, false);
    morph(mask, w, h, true);

    std::vector<int> rows(h, 0), cols(w, 0);
    for (int y = 0; y < h; ++y) {
        const uint8_t *l = &mask[size_t(y) * w];
        for (int x = 0; x < w; ++x)
            if (l[x]) {
                ++rows[y];
                ++cols[x];
            }
    }

    // Coverage threshold by canvas height: >= 1500 rows 0.75, >= 800 rows
    // 0.7, else 0.65 (cmp #0x5dc / #0x320).
    const double t = h >= 1500 ? 0.75 : (h >= 800 ? 0.7 : 0.65);
    Bounds b = bounds(rows, cols, int(t * w), int(t * h));
    const bool ok = b.right >= 0 && b.left >= 0 && b.right > b.left && b.top >= 0
                    && b.bottom > b.top && (b.bottom - b.top + 1) >= h * 0.3
                    && (b.right - b.left + 1) >= w * 0.3;
    if (!ok) // Retry at 50 %
        b = bounds(rows, cols, int(w / 2.0), int(h / 2.0));

    int top, bottom, left, right;
    if (b.left < b.right && b.top < b.bottom && b.left >= 0 && b.top >= 0) {
        top = b.top; bottom = b.bottom; left = b.left; right = b.right;
    } else { // a 5 px margin
        top = 5; left = 5; bottom = h - 5; right = w - 5;
    }
    if (ratio < 1.0) { // Each side at most ratio x the dimension
        const int capR = int(h * ratio), capC = int(w * ratio);
        top = std::min(top, capR);
        if (h - 1 - bottom > capR)
            bottom = h - 1 - capR;
        left = std::min(left, capC);
        if (w - 1 - right > capC)
            right = w - 1 - capC;
    }
    const PanoramaRect r{left, top, right - left + 1, bottom - top + 1};
    // Under 1 % removed: keep the whole mask.
    if (double((long long)(w) * h - (long long)(r.width) * r.height) / double((long long)(w) * h) < 0.01)
        return whole;
    return r;
}

} // namespace rl
