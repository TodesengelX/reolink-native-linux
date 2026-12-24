// Privacy masks drawn as polygons (wire 820 read / 821 write). A camera with
// this ability uses it in place of the rectangle masks (cmd 52/53). One list
// per channel, or per lens (request <subChannel>) when the mask config is
// separate.
#include "BaichuanFeaturesInternal.h"

namespace rl::bcfeatures {
namespace {
constexpr int kMaxPolygons = 8;
constexpr int kMaxPoints = 16;
constexpr int kMinPoints = 4;

QVariantList withoutRepeats(const QVariantList &points)
{
    // padding repeats a point; the editor shows each once.
    QVariantList out;
    for (const QVariant &p : points)
        if (!out.contains(p))
            out << p;
    return out;
}
} // namespace

// {width, height, maxRegions, maxPoints, validCounts, polygons: [[{x, y}]]},
// points in the reply's own width x height.
QVariantMap parsePolygonMask(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"PolygonPrivacyMask", &n))
        return {};
    QVariantMap m;
    m.insert(QStringLiteral("enable"), n.num(u"enable") != 0);
    for (const char *k : {"width", "height"})
        m.insert(QString::fromLatin1(k), int(n.num(QString::fromLatin1(k))));
    m.insert(QStringLiteral("maxRegions"), int(qBound(qint64(0), n.num(u"maxRegions"), qint64(kMaxPolygons))));
    m.insert(QStringLiteral("maxPoints"), int(qBound(qint64(0), n.num(u"maxPointsPerRegion"), qint64(kMaxPoints))));
    QVariantList counts;
    if (const Node *l = n.child(u"validPointCountList"))
        for (const Node &c : l->children)
            if (c.name.compare(QLatin1String("count"), Qt::CaseInsensitive) == 0 && counts.size() < kMaxPoints)
                counts << c.text.trimmed().toInt();
    m.insert(QStringLiteral("validCounts"), counts);
    QVariantList polygons;
    if (const Node *l = n.child(u"polygons"))
        for (const Node &p : l->children) {
            const Node *pts = p.child(u"points");
            if (!pts || polygons.size() >= kMaxPolygons)
                continue;
            QVariantList points;
            for (const Node &pt : pts->children)
                if (points.size() < kMaxPoints)
                    points << QVariantMap{{QStringLiteral("x"), int(pt.num(u"xpos"))},
                                          {QStringLiteral("y"), int(pt.num(u"ypos"))}};
            points = withoutRepeats(points);
            if (!points.isEmpty())
                polygons << QVariant(points);
        }
    m.insert(QStringLiteral("polygons"), polygons);
    return m;
}

int polygonMaskPointCount(int points, int maxPoints, const QVariantList &validCounts)
{
    if (points < kMinPoints || points > maxPoints)
        return 0;
    int best = 0;
    for (const QVariant &v : validCounts) {
        const int c = v.toInt();
        if (c >= points && c <= maxPoints && (best == 0 || c < best))
            best = c;
    }
    return best;
}

QByteArray buildPolygonMask(int, const QVariantMap &v)
{
    const int w = v.value(QStringLiteral("width")).toInt(), h = v.value(QStringLiteral("height")).toInt();
    const int maxPoints = v.value(QStringLiteral("maxPoints")).toInt();
    const QVariantList counts = v.value(QStringLiteral("validCounts")).toList();
    const QVariantList polygons = v.value(QStringLiteral("polygons")).toList();
    QByteArray x = "<PolygonPrivacyMask version=\"1.1\">";
    x += el("enable", polygons.isEmpty() ? 0 : 1) + el("width", w) + el("height", h) + "<polygons>";
    for (const QVariant &pv : polygons.mid(0, kMaxPolygons)) {
        QVariantList pts = pv.toList();
        // Padded with its last point up to a count the camera takes.
        const int count = qMin(kMaxPoints, polygonMaskPointCount(int(pts.size()), maxPoints, counts));
        while (!pts.isEmpty() && pts.size() < count)
            pts << pts.last();
        x += "<polygon><points>";
        for (const QVariant &p : std::as_const(pts)) {
            const QVariantMap m = p.toMap();
            x += "<point>" + el("xpos", qBound(0, qRound(m.value(QStringLiteral("x")).toDouble()), w))
                 + el("ypos", qBound(0, qRound(m.value(QStringLiteral("y")).toDouble()), h)) + "</point>";
        }
        x += "</points></polygon>";
    }
    x += "</polygons></PolygonPrivacyMask>";
    return wrap(x);
}

// <newIspCfg> listed, bit 20.
bool polygonMaskSupported(const QHash<QString, int> *a)
{
    bool listed = false;
    const int bits = a ? leaf(a, QStringLiteral("newIspCfg"), &listed) : 0;
    return listed && ((quint32(bits) >> 20) & 1u);
}

// The same areas, whatever size the camera reports them in (1 % slack).
bool polygonMaskReadBackMatches(const QVariantMap &wanted, const QVariantMap &after)
{
    const QVariantList a = wanted.value(QStringLiteral("polygons")).toList(),
                       b = after.value(QStringLiteral("polygons")).toList();
    if (a.size() != b.size())
        return false;
    const auto at = [](const QVariantMap &size, const QVariant &p, const char *axis, const char *dim) {
        const double full = size.value(QString::fromLatin1(dim)).toDouble();
        return full > 0 ? p.toMap().value(QString::fromLatin1(axis)).toDouble() / full : -1.0;
    };
    for (int i = 0; i < a.size(); ++i) {
        const QVariantList p = a.at(i).toList(), q = b.at(i).toList();
        if (p.size() != q.size())
            return false;
        for (int j = 0; j < p.size(); ++j)
            if (qAbs(at(wanted, p.at(j), "x", "width") - at(after, q.at(j), "x", "width")) > 0.01
                || qAbs(at(wanted, p.at(j), "y", "height") - at(after, q.at(j), "y", "height")) > 0.01)
                return false;
    }
    return true;
}

} // namespace rl::bcfeatures
