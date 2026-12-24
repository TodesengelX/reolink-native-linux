#pragma once

#include "media/AiTlv.h"
#include "protocol/BaichuanClient.h"

#include <QImage>
#include <QString>
#include <QVector>

#include <atomic>
#include <functional>

namespace rl {

// One still of the detected targets' path through an AI alarm recording.
class MotionTrackComposer
{
public:
    struct Target {
        qint64 ms = 0; // Since the clip start
        int x = 0, y = 0, w = 0, h = 0; // in frame pixels
    };

    // The first frame with any box becomes the background and keeps all its
    // boxes; on later frames of the same size, each box that overlaps none
    // kept so far is kept and its pixels pasted onto the background. A size
    // change starts over. At most 256 targets.
    void feed(const QImage &frame, const AiTlvParser::Frame &ai, qint64 ms);

    bool hasPicture() const { return !m_bg.isNull(); }
    // Turned -90 degrees when the encoder is rotated, then each target's
    // HH:mm:ss (clipStartMs + its time) drawn at its box's top centre when
    // `timestamps`.
    QImage picture(bool timestamps, qint64 clipStartMs) const;
    const QVector<Target> &targets() const { return m_targets; }

private:
    QImage m_bg;
    bool m_rotated = false;
    QVector<Target> m_targets;
};

class MotionTrack
{
public:
    struct Request {
        BaichuanClient::Params params; // params.startEpoch = where playback starts
        qint64 startEpoch = 0;         // the recording file, wall-clock seconds
        qint64 endEpoch = 0;
        bool timestamps = true;
        QString path;                  // output .jpg
    };
    struct Result {
        bool ok = false;
        bool cancelled = false;
        bool noTrack = false; // no AI boxes in the file
        QString error;
    };

    // Blocking; run it on a worker thread. `progress` gets 0..1.
    static Result run(const Request &req, const std::atomic<bool> &cancel,
                      const std::function<void(double)> &progress);
};

} // namespace rl
