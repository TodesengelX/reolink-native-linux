#include "BaichuanFeaturesInternal.h"

// The light-mode schedule of an IoT light (device type 11), one entry per
// write.
// dayMap bit 0 sunday ... bit 6 saturday. JSON: value.scheduleList [{index,
// valid, action, dayMap [names], time {year month day hour min second},
// timeStamp}], range.scheduleList.maxNumber.
// Op, index, valid, action, dayMap, time, timeStamp (missing fields stay 0).

namespace rl::bcfeatures {
using namespace detail;

namespace {
const char *const kDayNames[] = {"sunday", "monday", "tuesday", "wednesday", "thursday", "friday", "saturday"};
const char *const kOps[] = {"add", "modify", "delete"};
constexpr int kMaxItems = 64; // the reader stops after index 63

QVariantList dayNames(int bits)
{
    QVariantList out;
    for (int d = 0; d < 7; ++d)
        if (bits & (1 << d))
            out << QString::fromLatin1(kDayNames[d]);
    return out;
}

int dayBits(const QVariantMap &it)
{
    if (!it.contains(QStringLiteral("dayMap")))
        return it.value(QStringLiteral("days")).toInt();
    int bits = 0;
    for (const QVariant &d : it.value(QStringLiteral("dayMap")).toList())
        for (int k = 0; k < 7; ++k)
            if (d.toString() == QLatin1String(kDayNames[k]))
                bits |= 1 << k;
    return bits;
}
} // namespace

bool floodlightTaskV2Supported(const QHash<QString, int> *a)
{
    return a && (quint32(leaf(a, QStringLiteral("ledCtrl"))) >> 16) & 1u;
}

QVariantMap parseFloodlightTaskV2(const QByteArray &xml)
{
    Node body;
    if (!parseTree(xml, u"body", &body) || body.children.isEmpty())
        return {};
    const Node &n = body.children.first();
    QVariantMap v;
    QVariantList list;
    int maxNum = 0;
    for (const Node &c : n.children) {
        if (c.name.compare(QLatin1String("maxNum"), Qt::CaseInsensitive) == 0) {
            maxNum = c.text.trimmed().toInt();
            continue;
        }
        if (c.name.compare(QLatin1String("item"), Qt::CaseInsensitive) != 0 || list.size() >= kMaxItems)
            continue;
        // sscanf: the fields it can't read stay 0 (the struct is zeroed).
        const QStringList f = c.text.trimmed().split(QLatin1Char('-'));
        int x[11] = {};
        for (int i = 0; i < 11 && i < f.size(); ++i) {
            bool ok = false;
            const int val = f.at(i).toInt(&ok);
            if (!ok)
                break;
            x[i] = val;
        }
        list << QVariantMap{{QStringLiteral("index"), x[0]},
                            {QStringLiteral("time"), QVariantMap{{QStringLiteral("year"), x[1]},
                                                                 {QStringLiteral("month"), x[2]},
                                                                 {QStringLiteral("day"), x[3]},
                                                                 {QStringLiteral("hour"), x[4]},
                                                                 {QStringLiteral("min"), x[5]},
                                                                 {QStringLiteral("second"), x[6]}}},
                            {QStringLiteral("valid"), x[7] != 0},
                            {QStringLiteral("action"), x[8] != 0},
                            {QStringLiteral("days"), x[9]},
                            {QStringLiteral("dayMap"), dayNames(x[9])},
                            {QStringLiteral("timeStamp"), x[10]}};
    }
    v.insert(QStringLiteral("scheduleList"), list);
    v.insert(QStringLiteral("maxNumber"), maxNum);
    return v;
}

// {op add|modify|delete, index, valid, action, dayMap [names] (or days bits),
// time {...}, timeStamp}.
QByteArray buildFloodlightTaskV2(int, const QVariantMap &v)
{
    const QVariantMap t = v.value(QStringLiteral("time")).toMap();
    const auto ti = [&t](const char *k) { return t.value(QLatin1String(k)).toInt(); };
    const QByteArray item = QByteArray::number(v.value(QStringLiteral("index")).toInt()) + '-'
                            + QByteArray::number(ti("year")) + '-' + QByteArray::number(ti("month")) + '-'
                            + QByteArray::number(ti("day")) + '-' + QByteArray::number(ti("hour")) + '-'
                            + QByteArray::number(ti("min")) + '-' + QByteArray::number(ti("second")) + '-'
                            + QByteArray::number(v.value(QStringLiteral("valid")).toBool() ? 1 : 0) + '-'
                            + QByteArray::number(v.value(QStringLiteral("action")).toBool() ? 1 : 0) + '-'
                            + QByteArray::number(dayBits(v)) + '-'
                            + QByteArray::number(v.value(QStringLiteral("timeStamp")).toLongLong());
    QByteArray b = "<FloodlightScheduleListV2 version=\"1.1\">";
    const QString op = v.value(QStringLiteral("op")).toString();
    int opIndex = 0;
    for (int i = 0; i < 3; ++i)
        if (op == QLatin1String(kOps[i]))
            opIndex = i;
    b += el("option", QString::fromLatin1(kOps[opIndex]));
    b += "<item>" + item + "</item></FloodlightScheduleListV2>";
    return b;
}

} // namespace rl::bcfeatures
