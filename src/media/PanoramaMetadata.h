#pragma once

#include <QByteArray>
#include <QList>
#include <QString>

#include <optional>

namespace rl {

// Data model of the PTZ panorama stitch (wire 811). The app uploads the
// stitcher's metadata
// JSON to the camera with setLocation, so the camera maps a tap through it.

struct PanoramaConfig {
    int numBands = 5;
    bool autoCrop = true;
    double maxCropRatio = 0.05;
    // R from yaw / pitch / roll in degrees (Rodrigues of each axis): 0 =
    // Rz*Ry*Rx, 2 = Rx*Ry*Rz, anything else (1) = Ry*Rx*Rz.
    int rotationOrder = 1;
    int seamFinder = 1;
    int projectionMode = 0;
    bool useCalibratedPP = true;
    int panoramaMaxWidth = 16000;
};

// camera{} of the camera's stitchParam file (each optional, default 0, OpenCV
// rational model). Valid only when fx > 0 and fy > 0.
struct PanoramaCamera {
    bool valid = false;
    double fx = 0, fy = 0, cx = 0, cy = 0;
    double k1 = 0, k2 = 0, k3 = 0, k4 = 0, k5 = 0, k6 = 0;
    double p1 = 0, p2 = 0;
};

// images[i] of the stitchParam. width / height are required and must be >= 1;
// the rest are optional. Integers are read as reals and rounded (fcvtas);
// angles are degrees.
struct PanoramaParamImage {
    QString filename;     // '\\' turned into '/'
    int width = 0;
    int height = 0;
    int sequence = -1;
    int pSteps = -1;
    int tSteps = -1;
    double hfov = 0;      // degrees; 0 = take the first positive hfov
    double yaw = 0;
    double pitch = 0;
    double roll = 0;
};

struct PanoramaStitchParam {
    PanoramaCamera camera;
    QList<PanoramaParamImage> images;
    int mirror = 0;       // top level, optional, copied to every image
    int flip = 0;

    // Parses the camera's stitchParam JSON ("unified config"). On failure
    // returns nullopt and sets *error to the reason.
    static std::optional<PanoramaStitchParam> parse(const QByteArray &json,
                                                    QString *error = nullptr);
};

struct PanoramaRect {
    int x = 0, y = 0, width = 0, height = 0;
};
struct PanoramaSides {
    int left = 0, right = 0, top = 0, bottom = 0;
};

// One images[] entry of the metadata.
struct PanoramaImageMeta {
    int imageIndex = 0;          // index in the submitted image list
    int positionInPanorama = 0; // 1-based rank, left to right
    bool isValid = true;
    QString filename;            // after the last '/'
    QString filepath;            // '\\' turned into '/'
    int pPos = -1;               // from the file name; written only when
    int tPos = -1;               // both are >= 0
    double yaw = 0, pitch = 0, roll = 0;
    PanoramaRect warped;         // in warper (projection) coordinates
    PanoramaRect final;          // in the final, cropped panorama
    PanoramaSides crop;          // the image's own under-half-filled margins
    double withPrev = 0;         // horizontal overlap of `final` with the
    double withNext = 0;         // neighbour, / mean width
    double visibleRatio = 1.0;
};

struct PanoramaMetadata {
    int width = 0, height = 0;                    // after the auto crop
    int widthBeforeCrop = 0, heightBeforeCrop = 0;
    int totalImages = 0;
    int roiWidth = 0, roiHeight = 0;              // default_roi
    PanoramaSides autoCrop;
    PanoramaConfig config;
    int mirror = 0, flip = 0;
    PanoramaCamera camera;                        // written when valid
    double averageOverlap = 0, minOverlap = 0, maxOverlap = 0;
    QList<PanoramaImageMeta> images;

    // Written with two space indents, doubles as %.6g, bools true/false.
    QByteArray toNativeJson() const;
    // The same text written compactly: same key order, numbers verbatim,
    // HTML-safe string escapes.
    QByteArray toUploadJson() const;
};

// p_pos / t_pos from a file name: strip everything from the last '.', split
// on '_', and with more than two parts read the last two as base-10 integers
// (std::stoi). No '.', too few parts or a part stoi rejects -> -1 / -1.
void panoramaStepsFromFileName(const QString &fileName, int *pPos, int *tPos);

// One metadata integer under panoramaMaxWidth: float factor x value, rounded
// half to even.
int panoramaScaleInt(float factor, int value);

// Fills the statistics, the overlaps, visible_ratio and default_roi from the
// images' rects, as does.
void panoramaFinishMetadata(PanoramaMetadata &meta);

} // namespace rl
