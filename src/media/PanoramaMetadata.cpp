#include "media/PanoramaMetadata.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>

#include <charconv>
#include <cmath>
#include <cstdio>
#include <cctype>

namespace rl {

namespace {

// A missing key or JSON null is "none"; anything else is read as a real (0
// when not a number).
bool present(const QJsonObject &o, const char *key)
{
    const QJsonValue v = o.value(QLatin1String(key));
    return !v.isUndefined() && !v.isNull();
}

double real(const QJsonObject &o, const char *key, double def)
{
    return present(o, key) ? o.value(QLatin1String(key)).toDouble(0) : def;
}

// fcvtas: round to nearest, ties away from zero.
int roundedInt(const QJsonObject &o, const char *key, int def)
{
    return present(o, key) ? int(std::lround(o.value(QLatin1String(key)).toDouble(0))) : def;
}

QString slashes(QString s)
{
    s.replace(QLatin1Char('\\'), QLatin1Char('/'));
    return s;
}

// Doubles are written as "%.6g".
// std::to_chars is locale independent.
QByteArray num(double v)
{
    if (!std::isfinite(v)) // "%g" would print nan / inf, which is no JSON
        v = 0;
    char buf[64];
    const auto r = std::to_chars(buf, buf + sizeof buf, v, std::chars_format::general, 6);
    return QByteArray(buf, int(r.ptr - buf));
}

QByteArray num(int v) { return QByteArray::number(v); }

// \" \\ \b \f \n \r \t escaped, any other byte < 0x20 as \u%04x, every other
// byte as is.
QByteArray nativeEscape(const QString &s)
{
    QByteArray out;
    const QByteArray u = s.toUtf8();
    for (char c : u) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (uchar(c) < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof buf, "\\u%04x", unsigned(uchar(c)));
                out += buf;
            } else {
                out += c;
            }
        }
    }
    return out;
}

// Control characters as \u00xx except \t \b \n \r \f, plus < > & = ' and
// U+2028 / U+2029 as \u escapes.
QByteArray gsonEscape(const QString &s)
{
    QByteArray out;
    for (QChar qc : s) {
        const char16_t c = qc.unicode();
        switch (c) {
        case u'"': out += "\\\""; continue;
        case u'\\': out += "\\\\"; continue;
        case u'\t': out += "\\t"; continue;
        case u'\b': out += "\\b"; continue;
        case u'\n': out += "\\n"; continue;
        case u'\r': out += "\\r"; continue;
        case u'\f': out += "\\f"; continue;
        case u'<': out += "\\u003c"; continue;
        case u'>': out += "\\u003e"; continue;
        case u'&': out += "\\u0026"; continue;
        case u'=': out += "\\u003d"; continue;
        case u'\'': out += "\\u0027"; continue;
        case 0x2028: out += "\\u2028"; continue;
        case 0x2029: out += "\\u2029"; continue;
        default: break;
        }
        if (c < 0x20)
            out += QByteArray("\\u00") + QByteArray::number(int(c), 16).rightJustified(2, '0');
        else
            out += QString(qc).toUtf8();
    }
    return out;
}

// One writer for both forms: `pretty` with line breaks, otherwise the compact
// form of the same tree.
class Writer
{
public:
    explicit Writer(bool pretty) : m_pretty(pretty) {}
    QByteArray out;

    // "<indent>"key": "
    void key(int indent, const char *k)
    {
        if (m_pretty)
            out += QByteArray(indent, ' ');
        out += '"';
        out += k;
        out += m_pretty ? "\": " : "\":";
    }
    // Separator after a value: ",\n" / "\n" when pretty.
    void sep(bool more) { out += m_pretty ? (more ? ",\n" : "\n") : (more ? "," : ""); }
    void open(int indent, const char *k)
    {
        key(indent, k);
        out += m_pretty ? "{\n" : "{";
    }
    void close(int indent, bool more)
    {
        if (m_pretty)
            out += QByteArray(indent, ' ');
        out += '}';
        sep(more);
    }
    void str(const QString &s)
    {
        out += '"';
        out += m_pretty ? nativeEscape(s) : gsonEscape(s);
        out += '"';
    }
    // The geometry rows are on one line: "{ "x": 1, "y": 2 }".
    void inlineRect(int indent, const char *k, const char *const names[4], const int v[4],
                    bool more)
    {
        key(indent, k);
        out += m_pretty ? "{ " : "{";
        for (int i = 0; i < 4; ++i) {
            if (i)
                out += m_pretty ? ", " : ",";
            out += '"';
            out += names[i];
            out += m_pretty ? "\": " : "\":";
            out += num(v[i]);
        }
        out += m_pretty ? " }" : "}";
        sep(more);
    }
    bool pretty() const { return m_pretty; }

private:
    bool m_pretty;
};

QByteArray write(const PanoramaMetadata &m, bool pretty)
{
    Writer w(pretty);
    w.out += pretty ? "{\n" : "{";

    w.open(2, "panorama");
    w.key(4, "width"); w.out += num(m.width); w.sep(true);
    w.key(4, "height"); w.out += num(m.height); w.sep(true);
    w.key(4, "total_images"); w.out += num(m.totalImages); w.sep(true);
    w.key(4, "width_before_crop"); w.out += num(m.widthBeforeCrop); w.sep(true);
    w.key(4, "height_before_crop"); w.out += num(m.heightBeforeCrop); w.sep(false);
    w.close(2, true);

    w.open(2, "default_roi");
    w.key(4, "width"); w.out += num(m.roiWidth); w.sep(true);
    w.key(4, "height"); w.out += num(m.roiHeight); w.sep(false);
    w.close(2, true);

    w.open(2, "auto_crop");
    w.key(4, "left"); w.out += num(m.autoCrop.left); w.sep(true);
    w.key(4, "right"); w.out += num(m.autoCrop.right); w.sep(true);
    w.key(4, "top"); w.out += num(m.autoCrop.top); w.sep(true);
    w.key(4, "bottom"); w.out += num(m.autoCrop.bottom); w.sep(false);
    w.close(2, true);

    w.open(2, "config");
    w.key(4, "num_bands"); w.out += num(m.config.numBands); w.sep(true);
    w.key(4, "auto_crop"); w.out += m.config.autoCrop ? "true" : "false"; w.sep(true);
    w.key(4, "max_crop_ratio"); w.out += num(m.config.maxCropRatio); w.sep(true);
    w.key(4, "rotation_order"); w.out += num(m.config.rotationOrder); w.sep(true);
    w.key(4, "seam_finder"); w.out += num(m.config.seamFinder); w.sep(true);
    w.key(4, "panorama_max_width"); w.out += num(m.config.panoramaMaxWidth); w.sep(false);
    w.close(2, true);

    w.open(2, "orientation");
    w.key(4, "mirror"); w.out += num(m.mirror); w.sep(true);
    w.key(4, "flip"); w.out += num(m.flip); w.sep(false);
    w.close(2, true);

    if (m.camera.valid) { // Only with a valid camera{}
        const PanoramaCamera &c = m.camera;
        const std::pair<const char *, double> rows[] = {
            {"fx", c.fx}, {"fy", c.fy}, {"cx", c.cx}, {"cy", c.cy},
            {"k1", c.k1}, {"k2", c.k2}, {"k3", c.k3}, {"k4", c.k4},
            {"k5", c.k5}, {"k6", c.k6}, {"p1", c.p1}, {"p2", c.p2}};
        w.open(2, "camera");
        for (size_t i = 0; i < std::size(rows); ++i) {
            w.key(4, rows[i].first);
            w.out += num(rows[i].second);
            w.sep(i + 1 < std::size(rows));
        }
        w.close(2, true);
    }

    w.open(2, "statistics");
    w.key(4, "average_overlap"); w.out += num(m.averageOverlap); w.sep(true);
    w.key(4, "min_overlap"); w.out += num(m.minOverlap); w.sep(true);
    w.key(4, "max_overlap"); w.out += num(m.maxOverlap); w.sep(false);
    w.close(2, true);

    w.key(2, "images");
    w.out += pretty ? "[\n" : "[";
    static const char *const xywh[4] = {"x", "y", "width", "height"};
    static const char *const lrtb[4] = {"left", "right", "top", "bottom"};
    for (int i = 0; i < m.images.size(); ++i) {
        const PanoramaImageMeta &im = m.images.at(i);
        w.out += pretty ? "    {\n" : "{";
        w.key(6, "image_index"); w.out += num(im.imageIndex); w.sep(true);
        w.key(6, "position_in_panorama"); w.out += num(im.positionInPanorama); w.sep(true);
        w.key(6, "is_valid"); w.out += im.isValid ? "true" : "false"; w.sep(true);
        w.key(6, "filename"); w.str(im.filename); w.sep(true);
        w.key(6, "filepath"); w.str(im.filepath); w.sep(true);
        if (im.pPos >= 0 && im.tPos >= 0) {
            w.key(6, "p_pos"); w.out += num(im.pPos); w.sep(true);
            w.key(6, "t_pos"); w.out += num(im.tPos); w.sep(true);
        }
        w.open(6, "euler_angles");
        w.key(8, "yaw"); w.out += num(im.yaw); w.sep(true);
        w.key(8, "pitch"); w.out += num(im.pitch); w.sep(true);
        w.key(8, "roll"); w.out += num(im.roll); w.sep(false);
        w.close(6, true);
        w.open(6, "geometry");
        const int wr[4] = {im.warped.x, im.warped.y, im.warped.width, im.warped.height};
        const int fr[4] = {im.final.x, im.final.y, im.final.width, im.final.height};
        const int cr[4] = {im.crop.left, im.crop.right, im.crop.top, im.crop.bottom};
        w.inlineRect(8, "warped", xywh, wr, true);
        w.inlineRect(8, "final", xywh, fr, true);
        w.inlineRect(8, "crop", lrtb, cr, false);
        w.close(6, true);
        w.open(6, "overlap");
        w.key(8, "with_prev"); w.out += num(im.withPrev); w.sep(true);
        w.key(8, "with_next"); w.out += num(im.withNext); w.sep(false);
        w.close(6, true);
        w.key(6, "visible_ratio"); w.out += num(im.visibleRatio); w.sep(false);
        // " }" then "," between entries, then "\n".
        if (pretty)
            w.out += "    }";
        else
            w.out += '}';
        w.sep(i + 1 < m.images.size());
    }
    w.out += pretty ? "  ]\n" : "]";
    w.out += pretty ? "}\n" : "}";
    return w.out;
}

} // namespace

std::optional<PanoramaStitchParam> PanoramaStitchParam::parse(const QByteArray &json,
                                                              QString *error)
{
    auto fail = [&](const QString &why) -> std::optional<PanoramaStitchParam> {
        if (error)
            *error = why;
        return std::nullopt;
    };
    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(json, &pe);
    if (!doc.isObject())
        return fail(QStringLiteral("stitchParam is not a JSON object: %1").arg(pe.errorString()));
    const QJsonObject root = doc.object();

    PanoramaStitchParam p;
    if (present(root, "camera")) {
        const QJsonObject c = root.value(QLatin1String("camera")).toObject();
        PanoramaCamera &cam = p.camera;
        cam.fx = real(c, "fx", 0);
        cam.fy = real(c, "fy", 0);
        cam.cx = real(c, "cx", 0);
        cam.cy = real(c, "cy", 0);
        cam.k1 = real(c, "k1", 0);
        cam.k2 = real(c, "k2", 0);
        cam.k3 = real(c, "k3", 0);
        cam.k4 = real(c, "k4", 0);
        cam.k5 = real(c, "k5", 0);
        cam.k6 = real(c, "k6", 0);
        cam.p1 = real(c, "p1", 0);
        cam.p2 = real(c, "p2", 0);
        cam.valid = cam.fx > 0 && cam.fy > 0;
    }

    // Images has to be a sequence (else "unified config has no images" and
    // the begin fails).
    const QJsonValue imgs = root.value(QLatin1String("images"));
    if (!imgs.isArray())
        return fail(QStringLiteral("stitchParam has no images array"));
    const QJsonArray arr = imgs.toArray();
    for (int i = 0; i < arr.size(); ++i) {
        const QJsonObject o = arr.at(i).toObject();
        const QString where = QStringLiteral("images[%1]").arg(i);
        // "unified config is missing required field".
        if (!present(o, "width"))
            return fail(QStringLiteral("stitchParam is missing required field %1: width").arg(where));
        if (!present(o, "height"))
            return fail(QStringLiteral("stitchParam is missing required field %1: height").arg(where));
        PanoramaParamImage im;
        im.width = roundedInt(o, "width", 0);
        im.height = roundedInt(o, "height", 0);
        if (present(o, "filename"))
            im.filename = slashes(o.value(QLatin1String("filename")).toString());
        im.sequence = roundedInt(o, "sequence", -1);
        im.pSteps = roundedInt(o, "p_steps", -1);
        im.tSteps = roundedInt(o, "t_steps", -1);
        im.hfov = real(o, "hfov", 0);
        im.yaw = real(o, "yaw", 0);
        im.pitch = real(o, "pitch", 0);
        im.roll = real(o, "roll", 0);
        // "invalid image size in unified config".
        if (im.width < 1 || im.height < 1)
            return fail(QStringLiteral("stitchParam has an invalid image size: %1").arg(where));
        p.images.append(im);
    }
    // Mirror / flip at the top level, default 0, copied into every image.
    p.mirror = roundedInt(root, "mirror", 0);
    p.flip = roundedInt(root, "flip", 0);
    // An empty images array is not a usable config.
    if (p.images.isEmpty())
        return fail(QStringLiteral("stitchParam has no images"));
    return p;
}

void panoramaStepsFromFileName(const QString &fileName, int *pPos, int *tPos)
{
    *pPos = -1;
    *tPos = -1;
    const int dot = fileName.lastIndexOf(QLatin1Char('.'));
    if (dot < 0)
        return;
    // Split on '_' keeping empty middle parts, but no trailing empty part
    // ("a_1_2_" = a, 1, 2) and none for an empty stem.
    const QString stem = fileName.left(dot);
    QStringList parts;
    for (qsizetype pos = 0; pos < stem.size();) {
        const qsizetype us = stem.indexOf(QLatin1Char('_'), pos);
        if (us < 0) {
            parts.append(stem.mid(pos));
            break;
        }
        parts.append(stem.mid(pos, us - pos));
        pos = us + 1;
    }
    if (parts.size() <= 2)
        return;
    // std::stoi(s, nullptr, 10): leading blanks, a sign, then digits. When
    // either can't be read (no digits, out of range) both stay -1.
    auto stoi = [](const QString &s, int *out) {
        const QByteArray b = s.toLatin1();
        const char *first = b.constData();
        const char *last = first + b.size();
        while (first != last && std::isspace(uchar(*first)))
            ++first;
        if (first != last && *first == '+' && last - first > 1 && first[1] != '-')
            ++first;
        int v = 0;
        const auto r = std::from_chars(first, last, v, 10);
        if (r.ec != std::errc())
            return false;
        *out = v;
        return true;
    };
    int p = -1, t = -1;
    if (!stoi(parts.at(parts.size() - 2), &p) || !stoi(parts.at(parts.size() - 1), &t))
        return;
    *pPos = p;
    *tPos = t;
}

int panoramaScaleInt(float factor, int value)
{
    // Float multiply, then the default (round-half-even) mode.
    return int(std::nearbyint(factor * float(value)));
}

void panoramaFinishMetadata(PanoramaMetadata &m)
{
    // visible_ratio: the part of the warped image left after its own crop
    // margins; 0 for an empty rect.
    for (PanoramaImageMeta &im : m.images) {
        const int w = im.warped.width, h = im.warped.height;
        if (w * h < 1) {
            im.visibleRatio = 0;
        } else {
            const int lr = im.crop.left + im.crop.right;
            const int tb = im.crop.top + im.crop.bottom;
            im.visibleRatio = double(tb * (lr - w) + h * (w - lr)) / double(w * h);
        }
    }

    // Overlap of neighbours: on the final rects' x spans, divided by the mean
    // width (integer division).
    m.averageOverlap = 0;
    m.maxOverlap = 0;
    m.minOverlap = 1.0;
    const int n = m.images.size();
    if (n < 2) {
        m.minOverlap = 0;
    } else {
        double sum = 0;
        for (int i = 1; i < n; ++i) {
            PanoramaImageMeta &a = m.images[i - 1];
            PanoramaImageMeta &b = m.images[i];
            const int x1 = std::max(a.final.x, b.final.x);
            const int x2 = std::min(a.final.x + a.final.width, b.final.x + b.final.width);
            double ov = 0;
            const int mean = (a.final.width + b.final.width) / 2;
            if (x2 - x1 != 0 && x1 <= x2 && mean != 0)
                ov = double(x2 - x1) / double(mean);
            a.withNext = ov;
            b.withPrev = ov;
            sum += ov;
            if (ov < m.minOverlap)
                m.minOverlap = ov;
            if (m.maxOverlap < ov)
                m.maxOverlap = ov;
        }
        m.averageOverlap = sum / double(n - 1);
    }

    // default_roi: from the first valid image with widths, 90 % of its final
    // width when it lost under 5 % to cropping, else 98 %; the height is the
    // panorama's.
    m.roiWidth = 0;
    m.roiHeight = 0;
    for (const PanoramaImageMeta &im : m.images) {
        if (!im.isValid || im.final.width <= 0 || im.warped.width <= 0)
            continue;
        const double fw = im.final.width;
        m.roiWidth = fw / double(im.warped.width) >= 0.95 ? int(fw * 0.9) : int(fw * 0.98);
        m.roiHeight = m.height;
        break;
    }
    // None found -> 1.2 x the mean image width.
    if (m.roiWidth == 0 && m.totalImages > 0) {
        m.roiWidth = int(double(m.width / m.totalImages) * 1.2);
        m.roiHeight = m.height;
    }
}

QByteArray PanoramaMetadata::toNativeJson() const { return write(*this, true); }

QByteArray PanoramaMetadata::toUploadJson() const { return write(*this, false); }

} // namespace rl
