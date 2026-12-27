#include "AppControl.h"

#include "core/Language.h"

#include <QGuiApplication>
#include <QScreen>
#include <QSettings>
#include <QWindow>

namespace rl {

AppControl::AppControl(QObject *parent)
    : QObject(parent), m_language(languageChoice()), m_startLanguage(m_language),
      // Same key and default as the Video card's Settings and StreamPlayer.
      m_startHardwareDecode(QSettings().value(QStringLiteral("video/hardwareDecode"), true).toBool()),
      m_hdFewPanes(QSettings().value(QStringLiteral("video/hdFewPanes"), true).toBool())
{
    if (qGuiApp)
        connect(qGuiApp, &QGuiApplication::focusWindowChanged, this, &AppControl::focusWindowChanged);
}

QObject *AppControl::focusWindow() const
{
    return QGuiApplication::focusWindow();
}

void AppControl::setHdFewPanes(bool on)
{
    if (on == m_hdFewPanes)
        return;
    m_hdFewPanes = on;
    QSettings().setValue(QStringLiteral("video/hdFewPanes"), on);
    emit hdFewPanesChanged();
}

void AppControl::setLanguage(const QString &code)
{
    if (code == m_language)
        return;
    m_language = code;
    setLanguageChoice(code);
    emit languageChanged();
}

QSize AppControl::screenAvailableSize(QWindow *window) const
{
    QScreen *screen = window ? window->screen() : nullptr;
    return screen ? screen->availableSize() : QSize();
}

} // namespace rl
