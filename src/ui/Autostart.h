#pragma once

#include <QString>
#include <QStringList>

namespace rl::autostart {

// One argument of a desktop-file Exec= line, quoted as the Desktop Entry
// spec asks: left bare when it has nothing special in it, otherwise wrapped
// in double quotes with ", `, $ and \ escaped by a backslash. A literal %
// is doubled, since Exec= gives % its own meaning (%f, %u, ...).
QString quoteExecArg(const QString &arg);

// The XDG autostart entry that starts `program` hidden in the tray at login.
QString desktopEntry(const QString &program);

// What an existing autostart entry says: the program its Exec= starts
// (unquoted, after any "env VAR=..." prefix) and whether the desktop has
// turned it off (Hidden=true or X-GNOME-Autostart-enabled=false).
struct Entry {
    QString program;
    bool hidden = false;
};
Entry parseDesktopEntry(const QString &content);

// The arguments of an Exec= value, with the spec's escaping undone.
QStringList execArgs(const QString &exec);
// The program an Exec= value starts, skipping an "env VAR=..." prefix.
QString execProgram(const QString &exec);
// Whether `program` (a path, or a name looked up in PATH) can be run.
bool programExists(const QString &program);
// Whether an existing entry should be rewritten to start this copy: only
// when it is on and the program it starts no longer exists.
bool needsRewrite(const Entry &e);

// The command line the Flatpak Background portal is given (so no path).
QStringList flatpakCommandLine();

} // namespace rl::autostart
