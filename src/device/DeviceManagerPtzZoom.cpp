// DeviceManager: zoom multiples. The set's success makes the requested value
// current (Channel's 2647 handler); a failure is only logged.
#include "DeviceManager.h"
#include "core/Log.h"
#include "device/NativePtzLink.h"
#include "protocol/BaichuanPtz.h"

namespace rl {

namespace {
constexpr int kNoLens = -1;

QVariantMap zoomState(const bcptz::ZoomMultipleInfo &info)
{
    const QVector<double> values = bcptz::availableZoomMultiples(info.multiples);
    QVariantList list;
    for (double v : values)
        list.append(QVariantMap{{QStringLiteral("value"), v},
                                {QStringLiteral("label"), bcptz::formatZoomMultiple(v)},
                                {QStringLiteral("showLabel"),
                                 bcptz::zoomRulerShowsLabel(v, values.last())}});
    QVariantList quick;
    for (double v : bcptz::quickZoomValues(values))
        quick.append(QVariantMap{{QStringLiteral("value"), v},
                                 {QStringLiteral("label"), bcptz::formatZoomMultiple(v)}});
    return {{QStringLiteral("ok"), true},
            {QStringLiteral("current"), bcptz::validZoomMultiple(info.current, values)},
            {QStringLiteral("max"), info.max},
            {QStringLiteral("values"), list},
            {QStringLiteral("quick"), quick}};
}
} // namespace

void DeviceManager::ptzZoomMultipleLoad(int row, int lens)
{
    if (row < 0 || row >= m_entries.size())
        return;
    if (!ptzLinkFor(row)) {
        emit ptzZoomMultipleLoaded(row, {{QStringLiteral("ok"), false}});
        return;
    }
    const api::ChannelCaps &caps = m_entries.at(row).caps;
    const bool dual = caps.lensCount > 1 && lens >= 0 && lens < caps.lensPtz.size();
    const int ch = m_entries.at(row).channel;
    const int sub = dual ? lens : kNoLens;
    runPtzJob(row, [this, ref = rowRef(row), ch, sub](NativePtzLink *link) {
        QVariantMap out{{QStringLiteral("ok"), false}};
        if (link) {
            const auto r = link->call(bcptz::kCmdZoomMultipleGet, ch, {}, sub);
            const bcptz::ZoomMultipleInfo info =
                r.ok() ? bcptz::parseZoomMultipleInfo(r.body) : bcptz::ZoomMultipleInfo{};
            if (info.ok)
                out = zoomState(info);
            qCInfo(lcProto) << "zoom multiple ch" << ch << "lens" << sub << "status" << r.status
                            << "current" << info.current << "count" << info.multiples.size();
        }
        postToRow(ref, [this, out](int row) { emit ptzZoomMultipleLoaded(row, out); });
    });
}

void DeviceManager::ptzZoomMultipleSet(int row, int lens, double value)
{
    if (row < 0 || row >= m_entries.size())
        return;
    if (!ptzLinkFor(row)) {
        emit ptzZoomMultipleDone(row, false, value);
        return;
    }
    const api::ChannelCaps &caps = m_entries.at(row).caps;
    const bool dual = caps.lensCount > 1 && lens >= 0 && lens < caps.lensPtz.size();
    const int ch = m_entries.at(row).channel;
    const int sub = dual ? lens : kNoLens;
    runPtzJob(row, [this, ref = rowRef(row), ch, sub, value](NativePtzLink *link) {
        bool ok = false;
        if (link) {
            const auto r = link->call(bcptz::kCmdZoomMultipleSet, ch, bcptz::zoomMultipleXml(value), sub);
            ok = r.ok();
            qCInfo(lcProto) << "zoom multiple set ch" << ch << "lens" << sub << value << "status" << r.status;
        }
        postToRow(ref, [this, ok, value](int row) { emit ptzZoomMultipleDone(row, ok, value); });
    });
}

} // namespace rl
