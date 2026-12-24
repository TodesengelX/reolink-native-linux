#pragma once

#include "media/BcMediaParser.h"

#include <QImage>
#include <QString>
#include <QStringList>

namespace rl::timelapse {

// Local processing for time lapse files.

// A download marked needMuxMp4 arrives as Baichuan media frames ("00dc" I /
// "01dc" P). stream-copies the video into an MP4, the first frame at its own
// clock and each next one 1000 / frameRate ms later (integer ms). Removes
// `out` on failure.
bool muxBcMediaToMp4(const QString &in, const QString &out, int frameRate, QString *error);

// The task's MP4 files as one MP4, stream-copied end to end.
bool concatMp4(const QStringList &in, const QString &out, QString *error);

// Decode one key frame (with its parameter sets) to an image: the MP4 cover.
QImage decodeKeyFrame(const BcMediaParser::VideoFrame &frame);

} // namespace rl::timelapse
