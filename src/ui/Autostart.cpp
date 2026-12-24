#include "Autostart.h"

#include <QFileInfo>
#include <QStandardPaths>

namespace rl::autostart {

QString quoteExecArg(const QString &arg)
{
    // The spec's reserved characters: any of these means the argument must
    // be quoted.
    static const QString reserved = QStringLiteral(" \t\n\"'\\><~|&;$*?#()`");
    bool needsQuotes = arg.isEmpty();
    for (const QChar c : arg) {
        if (reserved.contains(c)) {
            needsQuotes = true;
            break;
        }
    }

    QString out;
    out.reserve(arg.size() + 8);
    for (const QChar c : arg) {
        if (c == u'%') {
            out += QStringLiteral("%%");
        } else if (c == u'\\') {
            // The string-value unescape runs before the quoting rule, so one
            // literal backslash takes four in the file.
            out += QStringLiteral("\\\\\\\\");
        } else if (needsQuotes && (c == u'"' || c == u'`' || c == u'$')) {
            out += u'\\';
            out += c;
        } else {
            out += c;
        }
    }
    return needsQuotes ? u'"' + out + u'"' : out;
}

QString desktopEntry(const QString &program)
{
    return QStringLiteral("[Desktop Entry]\n"
                          "Type=Application\n"
                          "Name=Reolink Linux Client\n"
                          "Exec=%1 --start-hidden\n"
                          "Icon=io.github.todesengelx.ReolinkLinux\n"
                          "Comment=Camera monitoring starts with your session\n"
                          "X-KDE-autostart-phase=2\n")
        .arg(quoteExecArg(program));
}

QStringList execArgs(const QString &exec)
{
    // Undo the string-value escapes first (\\ -> \, \s -> space ...), then
    // split on the Exec= quoting, as a desktop reads it.
    QString v;
    for (qsizetype i = 0; i < exec.size(); ++i) {
        const QChar c = exec.at(i);
        if (c == u'\\' && i + 1 < exec.size()) {
            const QChar n = exec.at(++i);
            switch (n.unicode()) {
            case u's': v += u' '; break;
            case u'n': v += u'\n'; break;
            case u't': v += u'\t'; break;
            case u'r': v += u'\r'; break;
            case u'\\': v += u'\\'; break;
            default: v += u'\\'; v += n; break; // not a string escape: kept for the quoting rule
            }
        } else {
            v += c;
        }
    }
    QStringList args;
    qsizetype i = 0;
    while (i < v.size()) {
        while (i < v.size() && v.at(i).isSpace())
            ++i;
        if (i >= v.size())
            break;
        QString arg;
        if (v.at(i) == u'"') {
            for (++i; i < v.size() && v.at(i) != u'"'; ++i) {
                if (v.at(i) == u'\\' && i + 1 < v.size())
                    ++i;
                arg += v.at(i);
            }
            ++i; // the closing quote
        } else {
            for (; i < v.size() && !v.at(i).isSpace(); ++i)
                arg += v.at(i);
        }
        arg.replace(QStringLiteral("%%"), QStringLiteral("%"));
        args << arg;
    }
    return args;
}

QString execProgram(const QString &exec)
{
    const QStringList args = execArgs(exec);
    qsizetype i = 0;
    // "env QT_SCALE_FACTOR=1.5 /path/app": the program is after env's
    // variables (and its options).
    if (!args.isEmpty() && (args.first() == QStringLiteral("env")
                            || args.first().endsWith(QStringLiteral("/env")))) {
        i = 1;
        while (i < args.size() && (args.at(i).contains(u'=') || args.at(i).startsWith(u'-'))) {
            // These options take the next argument (a name, a directory).
            const QString &a = args.at(i);
            const bool takesValue = a == QStringLiteral("-u") || a == QStringLiteral("--unset")
                                    || a == QStringLiteral("-C") || a == QStringLiteral("--chdir");
            i += takesValue ? 2 : 1;
        }
    }
    return i < args.size() ? args.at(i) : QString();
}

bool programExists(const QString &program)
{
    if (program.isEmpty())
        return false;
    if (program.contains(u'/'))
        return QFileInfo(program).isExecutable();
    return !QStandardPaths::findExecutable(program).isEmpty();
}

bool needsRewrite(const Entry &e)
{
    // Only a broken entry is ours to fix: the program it starts is gone
    // (the AppImage moved or was renamed). An entry the user edited, or one
    // that starts another working copy, is left exactly as it is.
    return !e.hidden && !programExists(e.program);
}

Entry parseDesktopEntry(const QString &content)
{
    Entry e;
    bool inMain = false;
    for (const QString &raw : content.split(u'\n')) {
        const QString line = raw.trimmed();
        if (line.startsWith(u'[')) {
            inMain = line == QStringLiteral("[Desktop Entry]");
            continue;
        }
        if (!inMain)
            continue;
        const qsizetype eq = line.indexOf(u'=');
        if (eq < 0)
            continue;
        const QString key = line.left(eq).trimmed();
        const QString value = line.mid(eq + 1).trimmed();
        if (key == QStringLiteral("Exec"))
            e.program = execProgram(value);
        else if (key == QStringLiteral("Hidden"))
            e.hidden = e.hidden || value == QStringLiteral("true");
        else if (key == QStringLiteral("X-GNOME-Autostart-enabled"))
            e.hidden = e.hidden || value == QStringLiteral("false");
    }
    return e;
}

QStringList flatpakCommandLine()
{
    return {QStringLiteral("reolink-client"), QStringLiteral("--start-hidden")};
}

} // namespace rl::autostart
