// Video streams: the encoder settings (cmd 56 read / 57 write), their
// defaults (cmd 112) and the channel's encode table (cmd 730).
// Helpers and.
// A probe of an RLN8-410 channel and an X16 (12-09) shows per stream: audio,
// resolutionName, width, height, encoderType, frame, bitRate, encoderProfile,
// videoEncType (0/1), gop{cur,max,min}, ability{gopRange},
// smartH265{support,enable,level}.
// <Compression version="1.1"> with channelId, then per stream (skipped when
// width or height is below 1): audio, width, height, encoderType (cbr when 1,
// else vbr), frame, bitRate, videoEncType, encoderProfile only when not
// default (high, main), <gop><cur> only when gop >= 1, and
// <smartH265><enable><level> always. isNoTranslateFrame is never written.
#include "BaichuanFeaturesInternal.h"

#include <QVariantList>

namespace rl::bcfeatures {
namespace detail {

const char *const kEncStreams[] = {"mainStream", "subStream", "thirdStream"};

QVariantList intList(const QString &csv)
{
    QVariantList out;
    for (const QString &p : csv.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        bool ok = false;
        const qint64 v = p.trimmed().toLongLong(&ok);
        if (ok)
            out.append(v);
    }
    return out;
}

} // namespace detail

QVariantMap parseEncodeCfg(const QByteArray &xml)
{
    Node body;
    if (!parseTree(xml, u"body", &body))
        return {};
    const Node *c = body.child(u"Compression");
    if (!c)
        return {};
    QVariantMap m;
    m.insert(QStringLiteral("isNoTranslateFrame"), c->num(u"isNoTranslateFrame"));
    m.insert(QStringLiteral("restartWhenResChanged"),
             c->num(u"restartWhenResolutionChanged") != 0);
    if (const Node *s = c->child(u"separateCfg"))
        m.insert(QStringLiteral("separateCfg"), s->num(u"encodeCfg"));
    for (const char *name : kEncStreams) {
        const Node *s = c->child(QString::fromLatin1(name));
        if (!s)
            continue;
        const QString p = QString::fromLatin1(name) + QLatin1Char('/');
        auto put = [&](const char *k, const QVariant &v) { m.insert(p + QLatin1String(k), v); };
        put("present", true);
        put("audio", s->num(u"audio"));
        put("width", s->num(u"width"));
        put("height", s->num(u"height"));
        put("encoderType", s->str(u"encoderType", QStringLiteral("vbr")));
        put("frameRate", s->num(u"frame"));
        put("bitRate", s->num(u"bitRate"));
        put("encoderProfile", s->str(u"encoderProfile", QStringLiteral("default")));
        put("videoEncType", s->num(u"videoEncType"));
        if (const Node *g = s->child(u"gop")) {
            // Older firmware may send <gop> as a bare number.
            if (g->children.isEmpty()) {
                put("gop", g->text.trimmed().toLongLong());
            } else {
                put("gop", g->num(u"cur"));
                put("gopMin", g->num(u"min"));
                put("gopMax", g->num(u"max"));
            }
        }
        if (const Node *h = s->child(u"smartH265")) {
            put("smartH265Support", h->num(u"support") != 0);
            put("smartH265Enable", h->num(u"enable") != 0);
            put("smartH265Level", h->num(u"level"));
        }
    }
    return m;
}

bool encodeCfgHasMain(const QByteArray &xml, int channel)
{
    Node body;
    if (!parseTree(xml, u"body", &body))
        return false;
    const Node *c = body.child(u"Compression");
    const Node *s = c ? c->child(u"mainStream") : nullptr;
    return s && c->num(u"channelId", -1) == channel && s->num(u"width") > 0 && s->num(u"height") > 0;
}

QByteArray buildEncodeCfg(int channel, const QVariantMap &v)
{
    QByteArray x = "<Compression version=\"1.1\">";
    x += el("channelId", qint64(channel));
    for (const char *name : kEncStreams) {
        const QString p = QString::fromLatin1(name) + QLatin1Char('/');
        auto n = [&](const char *k) { return v.value(p + QLatin1String(k)).toLongLong(); };
        if (!v.value(p + QLatin1String("present")).toBool() || n("width") < 1 || n("height") < 1)
            continue;
        x += '<' + QByteArray(name) + '>';
        x += el("audio", n("audio")) + el("width", n("width")) + el("height", n("height"));
        x += el("encoderType", v.value(p + QLatin1String("encoderType")).toString()
                                       == QLatin1String("cbr")
                                   ? QStringLiteral("cbr") : QStringLiteral("vbr"));
        x += el("frame", n("frameRate")) + el("bitRate", n("bitRate"));
        x += el("videoEncType", n("videoEncType"));
        const QString prof = v.value(p + QLatin1String("encoderProfile")).toString();
        if (prof == QLatin1String("baseLine") || prof == QLatin1String("high")
            || prof == QLatin1String("main"))
            x += el("encoderProfile", prof);
        if (n("gop") >= 1)
            x += "<gop>" + el("cur", n("gop")) + "</gop>";
        x += "<smartH265>"
             + el("enable", qint64(v.value(p + QLatin1String("smartH265Enable")).toBool() ? 1 : 0))
             + el("level", n("smartH265Level")) + "</smartH265>";
        x += "</" + QByteArray(name) + '>';
    }
    x += "</Compression>";
    return wrap(x);
}

QVariantMap encodeCfgRange(const QHash<QString, int> *a)
{
    const int enc = a ? leaf(a, QStringLiteral("encCtrl")) : 0;
    bool listed = false;
    const int preview = a ? leaf(a, QStringLiteral("previewVersion"), &listed) : 0;
    QVariantMap r;
    r.insert(QStringLiteral("gopCfg"), (enc & 0x1) != 0);
    r.insert(QStringLiteral("mainEncTypeCfg"), (enc & 0x2) != 0);
    r.insert(QStringLiteral("subEncTypeCfg"), (enc & 0x4) != 0);
    // Bit 4 clear.
    r.insert(QStringLiteral("previewSubStream"), (preview & 0x10) == 0);
    return r;
}

QVariantMap parseEncodeTable(const QByteArray &xml)
{
    Node body;
    if (!parseTree(xml, u"body", &body))
        return {};
    const Node *list = body.child(u"StreamInfoList");
    if (!list)
        return {};
    QVariantList groups;
    for (const Node &info : list->children) {
        if (info.name.compare(QLatin1String("StreamInfo"), Qt::CaseInsensitive) != 0)
            continue;
        QVariantMap g;
        for (const Node &t : info.children) {
            if (t.name.compare(QLatin1String("encodeTable"), Qt::CaseInsensitive) != 0)
                continue;
            const QString type = t.str(u"type");
            // The JSON table names the third stream extendStream; the wire
            // calls it externStream.
            const QString key = type == QLatin1String("externStream") ? QStringLiteral("extendStream")
                                                                       : type;
            if (key != QLatin1String("mainStream") && key != QLatin1String("subStream")
                && key != QLatin1String("extendStream"))
                continue;
            QVariantMap e;
            const Node *res = t.child(u"resolution");
            e.insert(QStringLiteral("width"), res ? res->num(u"width") : t.num(u"width"));
            e.insert(QStringLiteral("height"), res ? res->num(u"height") : t.num(u"height"));
            e.insert(QStringLiteral("frameRate"), intList(t.str(u"framerateTable")));
            e.insert(QStringLiteral("bitRate"), intList(t.str(u"bitrateTable")));
            e.insert(QStringLiteral("defFrameRate"), t.num(u"defaultFramerate"));
            e.insert(QStringLiteral("defBitRate"), t.num(u"defaultBitrate"));
            e.insert(QStringLiteral("defGop"), t.num(u"defaultGop"));
            if (!g.contains(key))
                g.insert(key, e);
        }
        if (g.contains(QStringLiteral("mainStream")))
            groups.append(g);
    }
    QVariantMap m;
    m.insert(QStringLiteral("groups"), groups);
    return m;
}

} // namespace rl::bcfeatures
