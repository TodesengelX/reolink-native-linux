#include "BaichuanFeaturesInternal.h"

// Sports Mode: the camera records a match to its own storage at the chosen
// resolution /
// frame rate / bitrate, with an optional match name, logo watermark and
// timestamp burnt in, until it is stopped.
// An OSD block is sent only when range.osdAbility lists it, merged over the
// current one; enable, recordDuration, countdown and current resolution /
// framerate / bitrate always go out unless the call overrides them.
// Countdown isn't in the reply: the page keeps it itself and resets it to 0
// when left.
// - OSD positions: x LEFT 1, CENTER 65537, RIGHT 65536; y TOP 1, CENTER
//   65537, BOTTOM 65536.
// Reads status (0 stopped, 1 recording, 2 countdown), remainTime (countdown
// seconds left) and startTime (int64, epoch seconds). The last one is kept
// per device (with a valid flag)

namespace rl::bcfeatures {
using namespace detail;

namespace {
QVariantMap parseOsdBlock(const Node *b, bool withName)
{
    QVariantMap m{{QStringLiteral("present"), b != nullptr}};
    if (!b)
        return m;
    m.insert(QStringLiteral("enable"), b->num(u"enable") != 0);
    if (withName)
        m.insert(QStringLiteral("name"), b->str(u"name"));
    m.insert(QStringLiteral("topLeftX"), b->num(u"topLeftX"));
    m.insert(QStringLiteral("topLeftY"), b->num(u"topLeftY"));
    return m;
}

// One current / default / options item.
QVariantMap parseStreamItem(const Node *n)
{
    if (!n)
        return {};
    const Node *res = n->child(u"resolution");
    return {{QStringLiteral("width"), res ? res->num(u"width") : 0},
            {QStringLiteral("height"), res ? res->num(u"height") : 0},
            {QStringLiteral("framerate"), n->num(u"framerate")},
            {QStringLiteral("bitrate"), n->num(u"bitrate")},
            {QStringLiteral("batteryDuration"), n->num(u"batteryDuration")},
            {QStringLiteral("sdCardDuration"), n->num(u"sdCardDuration")},
            {QStringLiteral("needReboot"), n->num(u"needReboot")}};
}

QByteArray osdBlock(const char *tag, const QVariantMap &b, bool withName)
{
    QByteArray x = QByteArray("<") + tag + ">"
                   + el("enable", qint64(b.value(QStringLiteral("enable")).toBool() ? 1 : 0));
    if (withName)
        x += el("name", b.value(QStringLiteral("name")).toString());
    x += el("topLeftX", b.value(QStringLiteral("topLeftX")).toLongLong())
         + el("topLeftY", b.value(QStringLiteral("topLeftY")).toLongLong());
    return x + "</" + tag + ">";
}
} // namespace

QVariantMap parseSportRecordCfg(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"sportRecordCfg", &n))
        return {};
    const Node *osd = n.child(u"osdCfg");
    QVariantList options;
    if (const Node *o = n.child(u"options")) {
        for (const Node &c : o->children)
            if (c.name.compare(QLatin1String("item"), Qt::CaseInsensitive) == 0 && options.size() < 8)
                options << parseStreamItem(&c);
    }
    return {{QStringLiteral("enable"), n.num(u"enable") != 0},
            {QStringLiteral("recordDuration"), n.num(u"recordDuration")},
            {QStringLiteral("osdAbility"), n.num(u"osdAbility")},
            {QStringLiteral("recordName"), parseOsdBlock(osd ? osd->child(u"recordName") : nullptr, true)},
            {QStringLiteral("logoCfg"), parseOsdBlock(osd ? osd->child(u"logoCfg") : nullptr, false)},
            {QStringLiteral("timestampCfg"), parseOsdBlock(osd ? osd->child(u"timestampCfg") : nullptr, false)},
            {QStringLiteral("current"), parseStreamItem(n.child(u"current"))},
            {QStringLiteral("default"), parseStreamItem(n.child(u"default"))},
            {QStringLiteral("options"), options},
            {QStringLiteral("countdown"), 0}};
}

// value: the parser's map with the caller's changes merged in (writeFeature
// merges top-level keys: pass a whole OSD block). "resolution"
// {width,height}, "framerate", "bitrate" override "current"; "countdown" is 0
// or 10.
QByteArray buildSportRecordCfg(int, const QVariantMap &v)
{
    const int ability = v.value(QStringLiteral("osdAbility")).toInt();
    QByteArray osd;
    if (ability & 1)
        osd += osdBlock("recordName", v.value(QStringLiteral("recordName")).toMap(), true);
    if (ability & 2)
        osd += osdBlock("logoCfg", v.value(QStringLiteral("logoCfg")).toMap(), false);
    if (ability & 4)
        osd += osdBlock("timestampCfg", v.value(QStringLiteral("timestampCfg")).toMap(), false);
    const QVariantMap cur = v.value(QStringLiteral("current")).toMap();
    const QVariantMap res = v.contains(QStringLiteral("resolution")) ? v.value(QStringLiteral("resolution")).toMap()
                                                                     : cur;
    auto pick = [&](const QString &k) {
        return v.contains(k) ? v.value(k).toLongLong() : cur.value(k).toLongLong();
    };
    QByteArray x = "<sportRecordCfg version=\"1.1\">"
                   + el("enable", qint64(v.value(QStringLiteral("enable")).toBool() ? 1 : 0))
                   + el("recordDuration", v.value(QStringLiteral("recordDuration")).toLongLong())
                   + el("countdown", v.value(QStringLiteral("countdown")).toLongLong());
    if (!osd.isEmpty())
        x += "<osdCfg>" + osd + "</osdCfg>";
    x += "<resolution>" + el("width", res.value(QStringLiteral("width")).toLongLong())
         + el("height", res.value(QStringLiteral("height")).toLongLong()) + "</resolution>"
         + el("framerate", pick(QStringLiteral("framerate"))) + el("bitrate", pick(QStringLiteral("bitrate")))
         + "</sportRecordCfg>";
    return wrap(x);
}

// enable, the OSD blocks asked for and the stream asked for must read back.
// countdown isn't in the reply, and recordDuration is sent back as read.
bool sportRecordReadBackMatches(const QVariantMap &wanted, const QVariantMap &after)
{
    if (wanted.contains(QStringLiteral("enable"))
        && wanted.value(QStringLiteral("enable")).toBool() != after.value(QStringLiteral("enable")).toBool())
        return false;
    const int ability = after.value(QStringLiteral("osdAbility")).toInt();
    const char *blocks[] = {"recordName", "logoCfg", "timestampCfg"};
    for (int i = 0; i < 3; ++i) {
        const QString k = QString::fromLatin1(blocks[i]);
        if (!(ability & (1 << i)) || !wanted.contains(k))
            continue;
        const QVariantMap w = wanted.value(k).toMap(), a = after.value(k).toMap();
        if (w.contains(QStringLiteral("enable"))
            && w.value(QStringLiteral("enable")).toBool() != a.value(QStringLiteral("enable")).toBool())
            return false;
        for (const char *f : {"topLeftX", "topLeftY"})
            if (w.contains(QString::fromLatin1(f))
                && w.value(QString::fromLatin1(f)).toLongLong() != a.value(QString::fromLatin1(f)).toLongLong())
                return false;
        if (w.contains(QStringLiteral("name")) && w.value(QStringLiteral("name")) != a.value(QStringLiteral("name")))
            return false;
    }
    const QVariantMap cur = after.value(QStringLiteral("current")).toMap();
    if (wanted.contains(QStringLiteral("resolution"))) {
        const QVariantMap r = wanted.value(QStringLiteral("resolution")).toMap();
        if (r.value(QStringLiteral("width")).toLongLong() != cur.value(QStringLiteral("width")).toLongLong()
            || r.value(QStringLiteral("height")).toLongLong() != cur.value(QStringLiteral("height")).toLongLong())
            return false;
    }
    for (const char *f : {"framerate", "bitrate"})
        if (wanted.contains(QString::fromLatin1(f))
            && wanted.value(QString::fromLatin1(f)).toLongLong() != cur.value(QString::fromLatin1(f)).toLongLong())
            return false;
    return true;
}

// Sports Mode support: the record gate (types 1, 3, 5, 8, 13 pass, 126 never,
// else login <sdCard> or <diskNum> >= 1), then the host <recordCfg> listed
// with bit 10.
bool sportRecordAbilityBit(const QHash<QString, int> &host, const QString &deviceType, bool sdCard, int diskNum)
{
    const QHash<QString, int> gate{{kDeviceTypeKey, deviceTypeCode(deviceType)},
                                   {kSdCardKey, sdCard ? 1 : 0},
                                   {kDiskNumKey, diskNum}};
    return recordBlockGate(&gate) && host.contains(QStringLiteral("recordCfg"))
        && (host.value(QStringLiteral("recordCfg")) & 0x400);
}

bool sportRecordSupported(const QHash<QString, int> *a)
{
    if (!a || !recordBlockGate(a))
        return false;
    // A channel row carries the host leaves as "host.<tag>"; a host-scope
    // hash has them unprefixed.
    bool channelRow = false;
    for (auto it = a->constBegin(); it != a->constEnd() && !channelRow; ++it)
        channelRow = it.key().startsWith(QLatin1String("host."));
    bool listed = false;
    const int v = leaf(a, (channelRow ? QStringLiteral("host.") : QString()) + QStringLiteral("recordCfg"), &listed);
    return listed && (v & 0x400);
}

SportStatus parseSportStatus(const QByteArray &xml)
{
    SportStatus s;
    auto value = [&](QLatin1String tag, bool *found) -> qint64 {
        const QString v = firstLeaf(xml, tag);
        *found = !v.isEmpty();
        return v.trimmed().toLongLong();
    };
    bool fs = false, fr = false, ft = false;
    s.status = int(value(QLatin1String("status"), &fs));
    s.remainTime = int(value(QLatin1String("remainTime"), &fr));
    s.startTime = value(QLatin1String("startTime"), &ft);
    s.valid = fs;
    Q_UNUSED(fr)
    Q_UNUSED(ft)
    return s;
}

} // namespace rl::bcfeatures
