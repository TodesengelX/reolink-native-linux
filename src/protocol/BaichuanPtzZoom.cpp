// Zoom multiples: the "Quick Zoom" buttons and zoom scale ruler. Sources
// cited in BaichuanPtz.h.
#include "BaichuanPtz.h"

#include <QXmlStreamReader>

#include <algorithm>
#include <cmath>

namespace rl::bcptz {

namespace {
constexpr double kEpsilon = 1e-4;

bool same(double a, double b)
{
    return std::abs(a - b) < kEpsilon;
}

bool whole(double v)
{
    return std::abs(v - std::round(v)) < kEpsilon;
}
} // namespace

ZoomMultipleInfo parseZoomMultipleInfo(const QByteArray &xml)
{
    ZoomMultipleInfo out;
    QXmlStreamReader r(xml);
    bool inList = false;
    bool any = false;
    while (!r.atEnd()) {
        r.readNext();
        if (r.isEndElement() && r.name().compare(QLatin1String("zoomMultiples"), Qt::CaseInsensitive) == 0) {
            inList = false;
            continue;
        }
        if (!r.isStartElement())
            continue;
        const auto name = r.name();
        if (name.compare(QLatin1String("zoomMultiples"), Qt::CaseInsensitive) == 0) {
            inList = true;
            any = true;
        } else if (inList && name.compare(QLatin1String("multiple"), Qt::CaseInsensitive) == 0) {
            const double v = r.readElementText().trimmed().toDouble();
            if (out.multiples.size() < 128) // the struct holds 128
                out.multiples.append(double(float(v)));
        } else if (name.compare(QLatin1String("currentZoomMultiple"), Qt::CaseInsensitive) == 0) {
            out.current = double(r.readElementText().trimmed().toFloat());
            any = true;
        } else if (name.compare(QLatin1String("maxZoomMultiple"), Qt::CaseInsensitive) == 0) {
            out.max = double(r.readElementText().trimmed().toFloat());
            any = true;
        }
    }
    out.ok = any && !r.hasError();
    return out;
}

QVector<double> availableZoomMultiples(const QVector<double> &multiples)
{
    static const double upTo4[] = {1.0, 1.2, 1.4, 1.6, 1.8, 2.0, 2.3, 2.6, 3.0, 3.5, 4.0};
    QVector<double> out;
    for (double v : multiples) {
        if (!std::isfinite(v) || v <= 0)
            continue;
        bool allowed = false;
        if (v <= 4.0) {
            for (double a : upTo4)
                allowed = allowed || same(double(float(a)), v);
        } else {
            allowed = whole(v);
        }
        if (allowed && !out.contains(v))
            out.append(v);
    }
    std::sort(out.begin(), out.end());
    return out;
}

QVector<double> quickZoomValues(const QVector<double> &values)
{
    if (values.isEmpty())
        return {};
    const double first = values.first();
    const double last = values.last();
    const double mid = (first + last) / 2;
    double nearest = values.first();
    for (double v : values) {
        const double d = std::abs(v - mid), best = std::abs(nearest - mid);
        if (d < best || (d == best && v < nearest))
            nearest = v;
    }
    return {first, nearest, last};
}

double validZoomMultiple(double value, const QVector<double> &values)
{
    if (std::isfinite(value) && value > 0)
        return value;
    return values.isEmpty() ? 1.0 : values.first();
}

QString formatZoomMultiple(double value)
{
    if (same(value, std::round(value)))
        return QString::number(qRound(value));
    const double one = std::rint(value * 10) / 10;
    if (same(value, one))
        return QString::asprintf("%.1f", one);
    QString s = QString::asprintf("%.2f", std::rint(value * 100) / 100);
    while (s.endsWith(QLatin1Char('0')))
        s.chop(1);
    if (s.endsWith(QLatin1Char('.')))
        s.chop(1);
    return s;
}

bool zoomRulerShowsLabel(double value, double maxValue)
{
    if (same(value, maxValue))
        return true;
    if (!whole(value))
        return false;
    const int n = qRound(value);
    return (n >= 1 && n < 5) || (n >= 10 && n % 5 == 0);
}

QByteArray zoomMultipleXml(double value)
{
    return QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n"
                             "<zoomInfo version=\"1.1\">\n<zoomMultiple>")
           + QString::asprintf("%e", double(float(value))).toLatin1()
           + QByteArrayLiteral("</zoomMultiple>\n</zoomInfo>\n</body>\n");
}

} // namespace rl::bcptz
