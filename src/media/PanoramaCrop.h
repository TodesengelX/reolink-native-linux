/*
The gray conversion (panoramaGray) follows OpenCV (opencv.org), changed for this
project: written with plain arrays and without the OpenCV library.

Copyright (C) 2000-2008, Intel Corporation, all rights reserved.
Copyright (C) 2009, Willow Garage Inc., all rights reserved.
Copyright (C) OpenCV contributors.
Licensed under the Apache License, Version 2.0; its text is in
LICENSES/Apache-2.0.txt.
*/
#pragma once

#include "media/PanoramaMetadata.h"

#include <cstdint>
#include <vector>

namespace rl {

// The auto-crop rectangle of a panorama coverage mask (row-major, width x
// height, non-zero = covered). `ratio` < 1 caps each side at ratio x the
// dimension; the metadata path passes 1.0 (no cap), the stitch path passes
// maxCropRatio. Returns the rect in mask pixels; the whole mask when the crop
// would remove under 1 %. The mask is modified (threshold + morphology).
// OpenCV's fixed-point 0.299 / 0.587 / 0.114 with a 14-bit shift.
inline uint8_t panoramaGray(uint8_t r, uint8_t g, uint8_t b)
{
    return uint8_t((r * 4899 + g * 9617 + b * 1868 + (1 << 13)) >> 14);
}

PanoramaRect panoramaAutoCropRect(std::vector<uint8_t> &mask, int width, int height,
                                  double ratio);

} // namespace rl
