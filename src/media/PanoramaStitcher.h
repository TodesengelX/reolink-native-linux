#pragma once

#include "media/PanoramaMetadata.h"

#include <QHash>
#include <QMap>
#include <QString>

#include <atomic>
#include <memory>
#include <optional>

namespace rl {

// Our own PTZ panorama stitcher. Begin with the camera's
// stitchParam file, submit each downloaded picture with its sequence number,
// finalize to a JPEG, then write the metadata JSON that setLocation uploads
// to the camera.
// Qt only, no OpenCV library: each picture is undistorted with camera{},
// placed by yaw / pitch / roll on the projection (cylindrical for
// projectionMode 0, spherical for 1), feather-blended, auto-cropped and
// scaled to panoramaMaxWidth. The metadata describes our panorama (see
// PanoramaMetadata.h).
// No QObject and no GUI: run it on a worker thread. One instance is one
// session; it is not thread-safe.
class PanoramaStitcher
{
public:
    explicit PanoramaStitcher(const PanoramaConfig &config = {});

    const PanoramaConfig &config() const { return m_config; }
    QString lastError() const { return m_error; }

    // Reads and parses the stitchParam file (stat first: "cannot get unified
    // config file info"). Starts a new session.
    bool begin(const QString &stitchParamPath);
    bool beginFromJson(const QByteArray &stitchParamJson);
    const PanoramaStitchParam &stitchParam() const { return m_param; }

    // Sequence mode (every entry has a unique sequence >= 1) with `sequence`
    // >= 1 picks that entry; else name mode (every entry has a file name)
    // matches the path (full path, then base name; '\\' = '/', ASCII
    // case-insensitive; ambiguous names never match); else the next entry of
    // the queue (sequence order in sequence mode, else stitchParam order).
    // Each entry takes one picture, and the picture must decode.
    bool submitImage(const QString &imagePath, int sequence);
    int expected() const { return m_param.images.size(); }
    int submitted() const { return m_submitted.size(); }
    // The picture submitted for images[entryIndex]; empty if none.
    QString submittedPath(int entryIndex) const { return m_paths.value(entryIndex); }

    struct Result {
        bool success = false;
        int width = 0;
        int height = 0;
        QString error;
    };
    // Stitches the submitted pictures into a JPEG at outputJpgPath; fails
    // unless every entry has its picture. `cancel` is polled between strips.
    Result finalize(const QString &outputJpgPath, const std::atomic_bool *cancel = nullptr);

    // The metadata of the submitted pictures; fails unless there is one
    // picture per stitchParam entry.
    std::optional<PanoramaMetadata> metadata();
    // Writes PanoramaMetadata::toUploadJson(). Without valid metadata it
    // stores the stitchParam bytes instead, and sets *usedFallback.
    bool writeMetadata(const QString &path, bool *usedFallback = nullptr);

    void reset();

private:
    struct Layout; // projection state of the submitted pictures (.cpp)
    bool buildLayout();
    void buildSubmitIndex();

    PanoramaConfig m_config;
    PanoramaStitchParam m_param;
    bool m_active = false;
    QMap<int, int> m_submitted; // images[] index -> submit order
    QMap<int, QString> m_paths; // images[] index -> picture path
    int m_cursor = 0;           // next position in m_order
    std::vector<int> m_order; // Queue order
    bool m_nameMode = false;
    bool m_seqMode = false;
    QHash<QString, int> m_fullNames; // normalised path -> index (unique)
    QHash<QString, int> m_baseNames; // normalised base name -> index
    QByteArray m_paramJson;     // for the metadata fallback
    std::shared_ptr<Layout> m_layout;
    std::optional<PanoramaMetadata> m_meta;
    QString m_error;
};

} // namespace rl
