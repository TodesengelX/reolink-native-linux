// Smart AI rules: line crossing, zone intrusion, zone loitering, forgotten
// object and object removal (cmds 527-532, 549-552).
// - Requests: the stripped builders (crossline), (intrusion), (loitering),
//   (legacy), (loss). Each sends ONE rule with an <op> (add / delete /
//   modify), never <location>.
// Read and written per channel, with no <subChannel>.

#include "BaichuanFeaturesInternal.h"

namespace rl::bcfeatures {
namespace detail {

struct SmartAiKind {
    const char *feature; // registry name
    const char *root;    // reply/request root element
    const char *item;    // per-rule element
    const char *separate; // <separateCfg> leaf
    int bit;             // <smartAI> bit
};

const SmartAiKind kSmartAiKinds[] = {
    {"smartAiCrossline", "CrosslineDetect", "crosslineDetectItem", "crossline", 1},
    {"smartAiIntrusion", "IntrusionDetect", "intrusionDetectItem", "intrusion", 2},
    {"smartAiLoitering", "LoiteringDetect", "loiteringDetectItem", "loitering", 3},
    {"smartAiLegacy", "LegacyDetect", "legacyDetectItem", "legacy", 4},
    {"smartAiLoss", "LossDetect", "lossDetectItem", "loss", 5},
};

QVariantList parsePoints(const Node *list)
{
    QVariantList pts;
    if (!list)
        return pts;
    for (const Node &p : list->children) {
        if (p.name.compare(QLatin1String("point"), Qt::CaseInsensitive) != 0)
            continue;
        pts << QVariantMap{{QStringLiteral("x"), p.str(u"x").toDouble()},
                           {QStringLiteral("y"), p.str(u"y").toDouble()}};
    }
    return pts;
}

QVariantMap parseSmartAi(const QByteArray &xml, const SmartAiKind &k)
{
    Node root;
    if (!parseTree(xml, QString::fromLatin1(k.root), &root))
        return {};
    QVariantMap v;
    v.insert(QStringLiteral("channelId"), root.num(u"channelId"));
    v.insert(QStringLiteral("maxNum"), root.num(u"maxNum"));
    v.insert(QStringLiteral("pointMinNum"), root.num(u"pointMinNum"));
    v.insert(QStringLiteral("pointMaxNum"), root.num(u"pointMaxNUm"));
    if (const Node *s = root.child(u"separateCfg"))
        v.insert(QStringLiteral("separateCfg"), s->num(QString::fromLatin1(k.separate)));
    if (root.child(u"supportTargetSize"))
        v.insert(QStringLiteral("supportTargetSize"), root.num(u"supportTargetSize") != 0);
    QVariantList items;
    for (const Node &n : root.children) {
        if (n.name.compare(QLatin1String(k.item), Qt::CaseInsensitive) != 0)
            continue;
        QVariantMap it;
        it.insert(QStringLiteral("index"), n.num(u"index"));
        it.insert(QStringLiteral("location"), n.num(u"location"));
        it.insert(QStringLiteral("name"), n.str(u"name"));
        it.insert(QStringLiteral("sensitivity"), n.num(u"sesensitivity"));
        if (n.child(u"imageName"))
            it.insert(QStringLiteral("imageName"), n.str(u"imageName"));
        if (const Node *p = n.child(u"ptzPos"))
            it.insert(QStringLiteral("ptzPos"), QVariantMap{{QStringLiteral("pan"), p->num(u"pan")},
                                                            {QStringLiteral("tilt"), p->num(u"tilt")},
                                                            {QStringLiteral("zoom"), p->num(u"zoom")}});
        if (n.child(u"aiType")) {
            QStringList types;
            const QStringList parts = n.str(u"aiType").split(QLatin1Char(','), Qt::SkipEmptyParts);
            for (const char *t : kSmartAiTypes)
                for (const QString &p : parts)
                    if (p.trimmed().compare(QLatin1String(t), Qt::CaseInsensitive) == 0)
                        types << QString::fromLatin1(t);
            it.insert(QStringLiteral("aiType"), types);
        }
        if (n.child(u"stayTime"))
            it.insert(QStringLiteral("stayTime"), n.num(u"stayTime"));
        if (n.child(u"timeThresh"))
            it.insert(QStringLiteral("timeThresh"), n.num(u"timeThresh"));
        if (n.child(u"direction"))
            it.insert(QStringLiteral("direction"), n.str(u"direction"));
        for (const char *f : {"minTargetHeight", "maxTargetHeight", "minTargetWidth", "maxTargetWidth"})
            if (n.child(QString::fromLatin1(f)))
                it.insert(QString::fromLatin1(f), n.str(QString::fromLatin1(f)).toDouble());
        it.insert(QStringLiteral("points"), parsePoints(n.child(u"pointList")));
        items << it;
    }
    v.insert(QStringLiteral("items"), items);
    return v;
}

QByteArray floatEl(const char *name, double d)
{
    return QByteArray("<") + name + ">" + QByteArray(QString::asprintf("%e", d).toLatin1()) + "</" + name + ">";
}

QByteArray pointsXml(const QVariantList &pts)
{
    QByteArray x = "<pointList>";
    for (int i = 0; i < pts.size() && i < 8; ++i) {
        const QVariantMap p = pts.at(i).toMap();
        x += "<point>" + floatEl("x", p.value(QStringLiteral("x")).toDouble())
             + floatEl("y", p.value(QStringLiteral("y")).toDouble()) + "</point>";
    }
    return x + "</pointList>";
}

QString aiTypeString(const QVariantList &types)
{
    QStringList out;
    for (const char *t : kSmartAiTypes)
        for (const QVariant &v : types)
            if (v.toString() == QLatin1String(t)) {
                out << QString::fromLatin1(t);
                break;
            }
    return out.isEmpty() ? QStringLiteral("none") : out.join(QLatin1Char(','));
}

QByteArray buildSmartAi(int channel, const QVariantMap &v, const SmartAiKind &k)
{
    const QString op = v.value(QStringLiteral("op")).toString();
    if (op != QLatin1String("add") && op != QLatin1String("modify") && op != QLatin1String("delete"))
        return {};
    const QVariantMap it = v.value(QStringLiteral("item")).toMap();
    const bool legacyLike = k.bit >= 4; // legacy, loss
    QByteArray x = QByteArray("<") + k.root + " version=\"1.1\">";
    x += el("channelId", channel);
    x += el("op", op);
    x += QByteArray("<") + k.item + ">";
    x += el("index", it.value(QStringLiteral("index")).toLongLong());
    x += el("name", it.value(QStringLiteral("name")).toString());
    if (legacyLike) {
        x += el("timeThresh", it.value(QStringLiteral("timeThresh")).toLongLong());
        x += el("sesensitivity", it.value(QStringLiteral("sensitivity")).toLongLong());
        for (const char *f : {"minTargetHeight", "maxTargetHeight", "minTargetWidth", "maxTargetWidth"})
            x += floatEl(f, it.value(QString::fromLatin1(f), 0.0).toDouble());
    } else {
        // imageName / ptzPos only when the rule carried them; they are never
        // changed here, only passed back.
        if (it.contains(QStringLiteral("imageName")))
            x += el("imageName", it.value(QStringLiteral("imageName")).toString());
        if (it.contains(QStringLiteral("ptzPos"))) {
            const QVariantMap p = it.value(QStringLiteral("ptzPos")).toMap();
            x += "<ptzPos>" + el("pan", p.value(QStringLiteral("pan")).toLongLong())
                 + el("tilt", p.value(QStringLiteral("tilt")).toLongLong())
                 + el("zoom", p.value(QStringLiteral("zoom")).toLongLong()) + "</ptzPos>";
        }
        x += el("aiType", aiTypeString(it.value(QStringLiteral("aiType")).toList()));
        x += el("sesensitivity", it.value(QStringLiteral("sensitivity")).toLongLong());
        if (k.bit != 1)
            x += el("stayTime", it.value(QStringLiteral("stayTime")).toLongLong());
    }
    x += pointsXml(it.value(QStringLiteral("points")).toList());
    if (k.bit == 1) {
        const QString d = it.value(QStringLiteral("direction")).toString();
        x += el("direction", d == QLatin1String("clockwise") || d == QLatin1String("antiClockwise")
                                     ? d : QStringLiteral("both"));
    }
    x += QByteArray("</") + k.item + "></" + k.root + ">";
    return wrap(x);
}

bool smartAiBit(const QHash<QString, int> *a, int bit)
{
    return a && a->contains(QStringLiteral("smartAI"))
           && (quint32(a->value(QStringLiteral("smartAI"))) >> bit) & 1u;
}

QVariantMap smartAiRange(int bit)
{
    auto r = [](int lo, int hi) { return QVariantMap{{QStringLiteral("min"), lo}, {QStringLiteral("max"), hi}}; };
    QVariantMap m{{QStringLiteral("sensitivity"), r(0, 100)}};
    if (bit == 2)
        m.insert(QStringLiteral("stayTime"), r(0, 10));
    else if (bit == 3)
        m.insert(QStringLiteral("stayTime"), r(1, 10));
    else if (bit >= 4)
        m.insert(QStringLiteral("timeThresh"), r(5, 30));
    return m;
}

} // namespace detail

#define RL_SMART_AI(N, n, I)                                                                      \
    QVariantMap parse##N(const QByteArray &xml) { return parseSmartAi(xml, kSmartAiKinds[I]); }    \
    QByteArray build##N(int ch, const QVariantMap &v) { return buildSmartAi(ch, v, kSmartAiKinds[I]); } \
    bool n##Supported(const QHash<QString, int> *a) { return smartAiBit(a, kSmartAiKinds[I].bit); } \
    QVariantMap n##Range(const QHash<QString, int> *) { return smartAiRange(kSmartAiKinds[I].bit); }
RL_SMART_AI(SmartAiCrossline, smartAiCrossline, 0)
RL_SMART_AI(SmartAiIntrusion, smartAiIntrusion, 1)
RL_SMART_AI(SmartAiLoitering, smartAiLoitering, 2)
RL_SMART_AI(SmartAiLegacy, smartAiLegacy, 3)
RL_SMART_AI(SmartAiLoss, smartAiLoss, 4)
#undef RL_SMART_AI

} // namespace rl::bcfeatures
