#include "BaichuanFeaturesInternal.h"

// Photo record.
// ---- photoRecord: <photoRecord> (wire 479 / 480) --------------------------
// Tags match case-insensitively.
// numberOfPhoto = <number>; Enable plus md / rf / timer tables, each only
// when some hour holds it (legacyTimeTable).
// The writer (struct size 0x550): <photoRecord
// version="1.1"><channelId/><enable/><number/> then the typed list, all
// unconditional. The whole value is sent merged with the change.
// Writes photoRecord.ver = Enable || Number || Schedule; shows the navigator
// when ver > 0.

namespace rl::bcfeatures {
using namespace detail;

QVariantMap parsePhotoRecord(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"photoRecord", &n))
        return {};
    const Node *list = nullptr;
    for (const Node &c : n.children)
        if (c.name.compare(u"typeScheduleList", Qt::CaseInsensitive) == 0)
            list = &c;
    qint64 enable = 0, number = 0;
    for (const Node &c : n.children) {
        if (c.name.compare(u"enable", Qt::CaseInsensitive) == 0)
            enable = c.text.trimmed().toLongLong();
        else if (c.name.compare(u"number", Qt::CaseInsensitive) == 0)
            number = c.text.trimmed().toLongLong();
    }
    return {{QStringLiteral("enable"), enable != 0},
            {QStringLiteral("numberOfPhoto"), number},
            {QStringLiteral("timeTable"), legacyTimeTable(typedScheduleCells(list))},
            {QStringLiteral("numberOfPhotoRange"), QVariantList{1, 2}}};
}

QByteArray buildPhotoRecord(int channel, const QVariantMap &v)
{
    return wrap("<photoRecord version=\"1.1\">" + el("channelId", channel)
                + el("enable", v.value(QStringLiteral("enable")).toBool() ? 1 : 0)
                + el("number", v.value(QStringLiteral("numberOfPhoto")).toLongLong())
                + typeScheduleListXml(v.value(QStringLiteral("timeTable")).toList()) + "</photoRecord>");
}

bool photoRecordSupported(const QHash<QString, int> *a)
{
    return a && (leaf(a, QStringLiteral("photoRecord")) & 1);
}

// The schedule reads back as md / rf / timer tables with an hour set, so
// compare hours, not entries.
bool photoRecordReadBackMatches(const QVariantMap &wanted, const QVariantMap &after)
{
    for (const char *k : {"enable", "numberOfPhoto"})
        if (wanted.contains(QString::fromLatin1(k))
            && wanted.value(QString::fromLatin1(k)).toString() != after.value(QString::fromLatin1(k)).toString())
            return false;
    if (wanted.contains(QStringLiteral("timeTable"))) {
        const quint64 kept = 0x1 | 0x100 | 0x10000;
        QVector<quint64> w = cellsFromTimeTable(wanted.value(QStringLiteral("timeTable")).toList());
        const QVector<quint64> a = cellsFromTimeTable(after.value(QStringLiteral("timeTable")).toList());
        for (quint64 &c : w)
            c &= kept;
        if (w != a)
            return false;
    }
    return true;
}

} // namespace rl::bcfeatures
