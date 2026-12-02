#include "Language.h"

#include <QSettings>

namespace rl {

static const QString kKey = QStringLiteral("ui/language");

QString languageChoice()
{
    return QSettings().value(kKey).toString();
}

void setLanguageChoice(const QString &code)
{
    QSettings settings;
    if (code.isEmpty())
        settings.remove(kKey);
    else
        settings.setValue(kKey, code);
}

QLocale uiLocale(const QString &choice, const QLocale &system)
{
    if (choice.isEmpty())
        return system;
    const QLocale::Language language = QLocale(choice).language();
    if (language == QLocale::C || language == QLocale::AnyLanguage)
        return system; // an unknown code in the settings file
    return QLocale(language, system.territory());
}

} // namespace rl
