#pragma once

#include "protocol/ReolinkApi.h"

#include <QHash>
#include <QPair>
#include <QStringList>

namespace rl {

// The detection types that just started (off -> on) between two readings of
// one camera, in the order they are raised. An AI type (person, vehicle, pet,
// face, package) wins over motion: cameras report motion with every AI
// detection, so motion is raised only while no AI type is on, and not when
// AI was on in the reading before. A doorbell press (visitor) stands alone.
QStringList detectionEdges(const api::DetectionState &prev, const api::DetectionState &now);

// Whether a host's alarm reports can stand in for the HTTP detection poll:
// its native session is logged in, answered the start-alarm-report request
// (wire 192) with 200, and at least one wire-33 report has been read on it.
// A 200 alone isn't enough: until a report has actually parsed, the poll
// keeps going.
inline bool pushSessionHealthy(bool open, int subscribeStatus, bool reportSeen)
{
    return open && subscribeStatus == 200 && reportSeen;
}

// What the HTTP detection poll still asks a host. While the host's push
// session is healthy (pushSessionHealthy), its alarm reports replace
// GetMdState / GetAiState; its camera state reports replace
// GetChannelstatus once one has come. Otherwise (no session, an error or
// no answer to the request, no report parsed yet) the poll asks all.
struct DetectionPollPlan {
    bool detections = true;    // GetMdState / GetAiState
    bool channelStatus = true; // GetChannelstatus
};
inline DetectionPollPlan detectionPollPlan(bool pushHealthy, bool cameraStateSeen)
{
    return {!pushHealthy, !(pushHealthy && cameraStateSeen)};
}

// An HTTP poll reading with the types only the Baichuan alarm report has
// (face, package, visitor) taken from the camera's last reading: the poll
// can't see them, so it neither raises nor clears them. Without this, a
// host whose reports arrive while its start-alarm-report wasn't answered
// with 200 (so the poll keeps running) would have them cleared by every
// poll and raised again by the next report.
inline api::DetectionState withPushOnlyTypes(api::DetectionState poll, const api::DetectionState &last)
{
    poll.face = last.face;
    poll.package = last.package;
    poll.visitor = last.visitor;
    return poll;
}

// The last reading of every camera, shared by the HTTP poll and the
// Baichuan alarm report so one detection seen by both raises one event.
// When a host's source changes (its alarm reports start or stop), its rows
// start over (resetHost) and its generation moves on, so a reading taken
// before the change (a poll in flight) is dropped instead of written back.
class DetectionTable
{
public:
    // Store `now` as the camera's reading; returns what just started.
    QStringList apply(qint64 hostId, int channel, const api::DetectionState &now);
    // The same for a reading taken at generation `gen`: an older one is
    // dropped (nothing stored, nothing returned).
    QStringList applyAt(qint64 hostId, int channel, const api::DetectionState &now, quint64 gen);
    api::DetectionState value(qint64 hostId, int channel) const
    {
        return m_last.value({hostId, channel});
    }
    quint64 generation(qint64 hostId) const { return m_gen.value(hostId, 0); }
    // Forget the host's readings and move its generation on.
    void resetHost(qint64 hostId);

private:
    QHash<QPair<qint64, int>, api::DetectionState> m_last;
    QHash<qint64, quint64> m_gen;
};

} // namespace rl
