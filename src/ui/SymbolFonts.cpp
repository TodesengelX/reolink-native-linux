#include "ui/SymbolFonts.h"

#include "core/Log.h"

#include <QFontDatabase>
#include <QGlyphRun>
#include <QGuiApplication>
#include <QTextLayout>

namespace rl {

// Whether `c` really draws: laid out as text, with the fallback fonts Qt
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
    int missing = 0;
    for (const char32_t c : kSymbols)
        missing += draws(c) ? 0 : 1;
    if (missing == 0)
        return false;
    for (const char *name : {"symbols2", "symbols", "math", "blocks", "emoji"}) {
        if (QFontDatabase::addApplicationFont(QStringLiteral(":/fonts/%1.ttf").arg(QLatin1String(name))) < 0)
            qCWarning(lcUi) << "symbol font" << name << "could not be loaded";
    }
    qCInfo(lcUi) << "bundled symbol fonts loaded:" << missing << "symbols missing from the system's fonts";
    return true;
}

} // namespace rl
