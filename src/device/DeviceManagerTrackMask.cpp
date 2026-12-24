// DeviceManager: PTZ track privacy masks, the device side of the track-mask
// screen. Drawing a mask stamps it with the camera's current position
// (channel level); tapping a listed mask turns the camera back to it (channel
// level, the mask without its name). The masks themselves are saved through
// the privacyMask feature (cmd 52/53).
#include "DeviceManager.h"
#include "core/Log.h"
#include "device/NativePtzLink.h"
#include "protocol/BaichuanFeatures.h"

namespace rl {

namespace {
constexpr int kNoLens = -1;
constexpr quint32 kCmdPtzCurPos = 433;
constexpr quint32 kCmdToShelter = 545;
} // namespace

void DeviceManager::trackMaskPosition(int row)
{
    if (row < 0 || row >= m_entries.size())
        return;
    if (!ptzLinkFor(row)) {
        emit trackMaskPositionLoaded(row, {});
        return;
    }
    const int ch = m_entries.at(row).channel;
    runPtzJob(row, [this, ref = rowRef(row), ch](NativePtzLink *link) {
        QVariantMap pos;
        if (link) {
            const auto r = link->call(kCmdPtzCurPos, ch, {}, kNoLens);
            if (r.ok())
                pos = bcfeatures::parsePtzPosition(r.body);
            qCInfo(lcProto) << "track mask position ch" << ch << "status" << r.status << pos;
        }
        postToRow(ref, [this, pos](int row) { emit trackMaskPositionLoaded(row, pos); });
    });
}

void DeviceManager::trackMaskMoveTo(int row, const QVariantMap &mask)
{
    if (row < 0 || row >= m_entries.size())
        return;
    if (!ptzLinkFor(row)) {
        emit trackMaskMoved(row, false);
        return;
    }
    const int ch = m_entries.at(row).channel;
    const QByteArray body = bcfeatures::trackAreaBody(mask);
    runPtzJob(row, [this, ref = rowRef(row), ch, body](NativePtzLink *link) {
        bool ok = false;
        if (link) {
            const auto r = link->call(kCmdToShelter, ch, body, kNoLens);
            ok = r.ok();
            qCInfo(lcProto) << "track mask move ch" << ch << "status" << r.status;
        }
        postToRow(ref, [this, ok](int row) { emit trackMaskMoved(row, ok); });
    });
}

} // namespace rl
