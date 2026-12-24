// DeviceManager: the PTZ settings' "Focus Settings" group.
// - Default Focus Mode: read cmd 707, write it back with only <mode> changed
//   (cmd 708); saved -> "Setting succeeded.".
// - Auto Focus: cmd 224 / 225 <disable> (the switch is on when it's 0).
// - Night Mode Focus enhancement: cmd 453 / 454 <algorithm>, on = 1
//   ("standard"), off = 0 ("quick").
#include "DeviceManager.h"
#include "core/Log.h"
#include "device/NativePtzLink.h"
#include "protocol/BaichuanPtz.h"

namespace rl {

namespace {
constexpr int kNoLens = -1;
} // namespace

void DeviceManager::loadPtzFocus(int row)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    const bool wantMode = e.caps.focusDefaultMode;
    const bool wantAuto = e.caps.autoFocus;
    const bool wantAlgo = e.caps.focusAlgorithm;
    if ((!wantMode && !wantAuto && !wantAlgo) || !ptzLinkFor(row)) {
        emit ptzFocusLoaded(row, {{QStringLiteral("ok"), false}});
        return;
    }
    const int ch = e.channel;
    runPtzJob(row, [this, ref = rowRef(row), ch, wantMode, wantAuto, wantAlgo](NativePtzLink *link) {
        QVariantMap out{{QStringLiteral("ok"), link != nullptr}};
        if (link) {
            // Each row shows once its read succeeded.
            if (wantMode) {
                const auto r = link->call(bcptz::kCmdAfModeGet, ch, {}, kNoLens);
                const bcptz::AfMode m = r.ok() ? bcptz::parseAfMode(r.body) : bcptz::AfMode{};
                if (m.ok)
                    out[QStringLiteral("mode")] = m.mode;
                qCInfo(lcProto) << "focus mode ch" << ch << "status" << r.status << "mode"
                                << (m.ok ? m.mode : -1);
            }
            if (wantAuto) {
                const auto r = link->call(bcptz::kCmdAutoFocusGet, ch, {}, kNoLens);
                const auto on = r.ok() ? bcptz::parseAutoFocusEnabled(r.body) : std::nullopt;
                if (on)
                    out[QStringLiteral("autoFocus")] = *on;
                qCInfo(lcProto) << "auto focus ch" << ch << "status" << r.status;
            }
            if (wantAlgo) {
                const auto r = link->call(bcptz::kCmdAfAlgorithmGet, ch, {}, kNoLens);
                const auto a = r.ok() ? bcptz::parseAfAlgorithm(r.body) : std::nullopt;
                if (a)
                    out[QStringLiteral("algorithm")] = *a;
                qCInfo(lcProto) << "focus algorithm ch" << ch << "status" << r.status;
            }
        }
        postToRow(ref, [this, out](int row) { emit ptzFocusLoaded(row, out); });
    });
}

void DeviceManager::setPtzFocus(int row, const QString &key, int value)
{
    if (row < 0 || row >= m_entries.size())
        return;
    if (!ptzLinkFor(row)) {
        emit ptzFocusDone(row, key, false);
        return;
    }
    const int ch = m_entries.at(row).channel;
    runPtzJob(row, [this, ref = rowRef(row), ch, key, value](NativePtzLink *link) {
        bool ok = false;
        if (link) {
            NativePtzLink::Reply r;
            if (key == QLatin1String("mode")) {
                // The read config goes back with only mode changed.
                const auto cur = link->call(bcptz::kCmdAfModeGet, ch, {}, kNoLens);
                bcptz::AfMode m = cur.ok() ? bcptz::parseAfMode(cur.body) : bcptz::AfMode{};
                if (m.ok) {
                    m.mode = value ? 1 : 0;
                    r = link->call(bcptz::kCmdAfModeSet, ch, bcptz::afModeXml(m), kNoLens);
                }
            } else if (key == QLatin1String("autoFocus")) {
                r = link->call(bcptz::kCmdAutoFocusSet, ch, bcptz::autoFocusXml(ch, value != 0), kNoLens);
            } else if (key == QLatin1String("algorithm")) {
                r = link->call(bcptz::kCmdAfAlgorithmSet, ch, bcptz::afAlgorithmXml(ch, value ? 1 : 0),
                               kNoLens);
            }
            ok = r.ok();
            qCInfo(lcProto) << "focus set" << key << value << "ch" << ch << "status" << r.status;
        }
        postToRow(ref, [this, key, ok](int row) { emit ptzFocusDone(row, key, ok); });
    });
}

void DeviceManager::ptzManualFocus(int row, int lens, double x, double y)
{
    if (row < 0 || row >= m_entries.size())
        return;
    // The sub-channel only on a dual-lens channel, else -1.
    const api::ChannelCaps &caps = m_entries.at(row).caps;
    const bool dual = caps.lensCount > 1 && lens >= 0 && lens < caps.lensPtz.size();
    runBaichuanPtzCommand(row, QStringLiteral("ManualFocus"), bcptz::kCmdManualFocus,
                          bcptz::manualFocusXml(qBound(0.0, x, 1.0), qBound(0.0, y, 1.0)),
                          dual ? lens : kNoLens);
}

} // namespace rl
