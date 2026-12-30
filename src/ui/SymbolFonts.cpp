#include "ui/SymbolFonts.h"

#include "core/Log.h"

#include <QFontDatabase>
#include <QGlyphRun>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QRawFont>
#include <QTextLayout>

#include <algorithm>

namespace rl {

// Whether `c` has a glyph: laid out as text, with the fallback fonts Qt
// would use.
static bool draws(char32_t c)
{
    QTextLayout layout(QString::fromUcs4(&c, 1), QGuiApplication::font());
    layout.beginLayout();
    layout.createLine();
    layout.endLayout();
    const QList<QGlyphRun> runs = layout.glyphRuns();
    for (const QGlyphRun &run : runs)
        if (run.glyphIndexes().contains(0))
            return false;
    return !runs.isEmpty();
}

// Whether a system emoji font has glyphs that come out as nothing. Newer
// distributions (Fedora) ship the colour emoji as a vector (COLR) font, which
// Qt draws only with a FreeType built for it (#100). Asks the fonts
// themselves: no text may be laid out before the answer is known.
static bool emojiFontIsBlank()
{
    const char32_t bell = 0x1F514;
    const QStringList families = QFontDatabase::families();
    for (const QString &family : families) {
        if (!family.contains(QLatin1String("emoji"), Qt::CaseInsensitive))
            continue;
        QFont font(family);
        font.setPixelSize(24);
        font.setStyleStrategy(QFont::NoFontMerging);
        const QRawFont raw = QRawFont::fromFont(font);
        const QList<quint32> glyphs = raw.glyphIndexesForString(QString::fromUcs4(&bell, 1));
        if (glyphs.isEmpty() || glyphs.constFirst() == 0)
            continue;
        QGlyphRun run;
        run.setRawFont(raw);
        run.setGlyphIndexes({glyphs.constFirst()});
        run.setPositions({QPointF(0, 0)});
        QImage image(64, 64, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        painter.drawGlyphRun(QPointF(8, 40), run);
        painter.end();
        bool ink = false;
        for (int y = 0; y < image.height() && !ink; ++y) {
            const auto *line = reinterpret_cast<const QRgb *>(image.constScanLine(y));
            ink = std::any_of(line, line + image.width(), [](QRgb p) { return qAlpha(p) != 0; });
        }
        if (!ink)
            return true;
    }
    return false;
}

bool installSymbolFonts()
{
    // What the bundled fonts hold; see src/ui/fonts/README.md.
    static constexpr char32_t kSymbols[] = {
        0x2190, 0x2191, 0x2192, 0x2193, 0x2194, 0x21BB, 0x21EA, 0x21F2, 0x2212, 0x2302, 0x2316,
        0x23F3, 0x23F8, 0x23F9, 0x2582, 0x2584, 0x2586, 0x2588, 0x25A0, 0x25B4, 0x25B6, 0x25BE,
        0x25C9, 0x25CE, 0x25EB, 0x26A0, 0x26A1, 0x26D4, 0x26F6, 0x270B, 0x2713, 0x2714, 0x2715,
        0x271B, 0x2754, 0x27F3, 0x283F, 0x29C9, 0x1F392, 0x1F43E, 0x1F441, 0x1F476, 0x1F4AC,
        0x1F4E6, 0x1F507, 0x1F508, 0x1F50A, 0x1F512, 0x1F513, 0x1F514, 0x1F5BC, 0x1F642, 0x1F697,
        0x1F6B2, 0x1F6B6,
    };
    const bool blank = emojiFontIsBlank();
    // Qt otherwise takes emoji from a colour font only, never from the bundled
    // one. It reads this once, at the first text laid out: draws() below.
    static constexpr char kNoEmojiRuns[] = "QT_DISABLE_EMOJI_SEGMENTER";
    const bool setHere = blank && !qEnvironmentVariableIsSet(kNoEmojiRuns);
    if (setHere)
        qputenv(kNoEmojiRuns, "1");
    int missing = 0;
    for (const char32_t c : kSymbols)
        missing += draws(c) ? 0 : 1;
    if (setHere)
        qunsetenv(kNoEmojiRuns); // not for the programs this one starts
    if (missing == 0 && !blank)
        return false;
    for (const char *name : {"symbols2", "symbols", "math", "blocks", "emoji"}) {
        if (QFontDatabase::addApplicationFont(QStringLiteral(":/fonts/%1.ttf").arg(QLatin1String(name))) < 0)
            qCWarning(lcUi) << "symbol font" << name << "could not be loaded";
    }
    qCInfo(lcUi) << "bundled symbol fonts loaded:" << missing << "symbols missing from the system's fonts";
    if (blank) {
        // It still comes first as a fallback: put the bundled fonts before it.
        for (const char *name : {"Noto Emoji", "Noto Sans Symbols 2"})
            QFontDatabase::addApplicationFallbackFontFamily(QChar::Script_Common, QLatin1String(name));
        qCInfo(lcUi) << "the system's emoji font can't be drawn here; using the bundled symbols";
    }
    return true;
}

} // namespace rl
