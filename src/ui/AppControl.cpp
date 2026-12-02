#include "AppControl.h"

#include "core/Language.h"

namespace rl {

AppControl::AppControl(QObject *parent)
    : QObject(parent), m_language(languageChoice()), m_startLanguage(m_language)
{
}

void AppControl::setLanguage(const QString &code)
{
    if (code == m_language)
        return;
    m_language = code;
    setLanguageChoice(code);
    emit languageChanged();
}

} // namespace rl
