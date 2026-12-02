#include "AppControl.h"

#include "core/Language.h"

#include <QSettings>

namespace rl {

AppControl::AppControl(QObject *parent)
    : QObject(parent), m_language(languageChoice()), m_startLanguage(m_language),
      // Same key and default as the Video card's Settings and StreamPlayer.
      m_startHardwareDecode(QSettings().value(QStringLiteral("video/hardwareDecode"), true).toBool())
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
