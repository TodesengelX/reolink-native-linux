#pragma once

#include <QLocale>
#include <QString>

namespace rl {

// The interface language chosen in Settings → This PC → General (issue #63):
// "" follows the system, otherwise a language code ("en", "de", "es", "ru").
// Read once at start, before the translators load; a change applies on the
// next start.
QString languageChoice();
void setLanguageChoice(const QString &code);

// The locale the UI runs in for `choice`. The language is the chosen one and
// the country stays the system's where Qt has that pairing; where it hasn't
// (Russian with the US, say), Qt uses the language's own country instead.
QLocale uiLocale(const QString &choice, const QLocale &system);

} // namespace rl
