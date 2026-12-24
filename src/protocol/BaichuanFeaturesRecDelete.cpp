#include "BaichuanFeaturesInternal.h"

#include <QDateTime>

// Delete recordings.
// ---- recordDelete: <DeleteRecordFile> (wire 650, write-only) --------------
// - Writer (struct size 0x40): <body><DeleteRecordFile
//   version="1.1"><chnbits> (u64 +0) <streamType> (+8) <bmerge> <startTime>
//   and <endTime> (month, day, hour, minute, second, month 1-12).
// Value: {chnbits, streamType, merge, start, end}, start/end the file's own
// bounds as camera wall clock "yyyy-MM-ddTHH:mm:ss". chnbits defaults to 1 <<
// channel.

namespace rl::bcfeatures {
namespace {

QByteArray timeEl(const char *tag, const QDateTime &t)
{
    const QDate d = t.date();
    const QTime h = t.time();
    return QByteArray("<") + tag + ">" + detail::el("year", d.year()) + detail::el("month", d.month())
        + detail::el("day", d.day()) + detail::el("hour", h.hour()) + detail::el("minute", h.minute())
        + detail::el("second", h.second()) + "</" + tag + ">";
}

} // namespace

QByteArray buildRecordDelete(int channel, const QVariantMap &v)
{
    const QString fmt = QStringLiteral("yyyy-MM-ddTHH:mm:ss");
    const QDateTime start = QDateTime::fromString(v.value(QStringLiteral("start")).toString(), fmt);
    const QDateTime end = QDateTime::fromString(v.value(QStringLiteral("end")).toString(), fmt);
    if (!start.isValid() || !end.isValid() || channel < 0)
        return {};
    const qint64 bits = v.contains(QStringLiteral("chnbits"))
        ? v.value(QStringLiteral("chnbits")).toLongLong()
        : (qint64(1) << channel);
    return detail::wrap("<DeleteRecordFile version=\"1.1\">" + detail::el("chnbits", bits)
                        + detail::el("streamType", v.value(QStringLiteral("streamType")).toInt())
                        + detail::el("bmerge", v.value(QStringLiteral("merge")).toBool() ? 1 : 0)
                        + timeEl("startTime", start) + timeEl("endTime", end) + "</DeleteRecordFile>");
}

} // namespace rl::bcfeatures
