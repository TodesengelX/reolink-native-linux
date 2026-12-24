/*
The text encoding below (encoded) follows TinyXML 2.6,
changed for this project to use Qt types. This is an ALTERED version, not the
original software. The original's notice:

www.sourceforge.net/projects/tinyxml
Original code by Lee Thomason (www.grinninglizard.com)

This software is provided 'as-is', without any express or implied
warranty. In no event will the authors be held liable for any
damages arising from the use of this software.

Permission is granted to anyone to use this software for any
purpose, including commercial applications, and to alter it and
redistribute it freely, subject to the following restrictions:

1. The origin of this software must not be misrepresented; you must
not claim that you wrote the original software. If you use this
software in a product, an acknowledgment in the product documentation
would be appreciated but is not required.

2. Altered source versions must be plainly marked as such, and
must not be misrepresented as being the original software.

3. This notice may not be removed or altered from any source
distribution.
*/
#include "BaichuanPanorama.h"
#include "ReolinkApi.h"

#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QXmlStreamReader>

namespace rl::bcpano {

namespace {

// TinyXML's text encoding. "&#x..." goes out as it is (an entity already), up
// to its ';'.
QByteArray encoded(const QString &text)
{
    QByteArray out;
    const QByteArray in = text.toUtf8();
    for (int i = 0; i < in.size(); ++i) {
        const char c = in.at(i);
        if (c == '&' && i < in.size() - 2 && in.at(i + 1) == '#' && in.at(i + 2) == 'x') {
            while (i < in.size() - 1) {
                out += in.at(i);
                ++i;
                if (in.at(i) == ';')
                    break;
            }
            --i; // the ';' (or the last character) is next, encoded as usual
            continue;
        }
        switch (c) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        case '\'': out += "&apos;"; break;
        default:
            if (uchar(c) < 32)
                out += "&#x" + QByteArray::number(uchar(c), 16).toUpper().rightJustified(2, '0') + ';';
            else
                out += c;
        }
    }
    return out;
}

QByteArray leaf(const char *tag, const QByteArray &value)
{
    return '<' + QByteArray(tag) + '>' + value + "</" + QByteArray(tag) + ">\n";
}

QByteArray head()
{
    return QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n"
                             "<panoramaStitchControl version=\"1.1\">\n");
}

QByteArray tail()
{
    return QByteArrayLiteral("</panoramaStitchControl>\n</body>\n");
}

// strncasecmp(name, keyword, strlen(keyword)) == 0.
bool sdkMatch(QStringView name, QLatin1String keyword)
{
    return name.startsWith(keyword, Qt::CaseInsensitive);
}

// The base name after the last '/' or '\'.
QString baseName(const QString &path)
{
    const int cut = qMax(path.lastIndexOf(QLatin1Char('/')), path.lastIndexOf(QLatin1Char('\\')));
    return cut >= 0 ? path.mid(cut + 1) : path;
}

// 1 to 12 characters, an optional leading '-', the rest digits; then atoi.
std::optional<int> sdkInt(const QString &text)
{
    if (text.isEmpty() || text.size() > 12)
        return std::nullopt;
    for (int i = text.startsWith(QLatin1Char('-')) ? 1 : 0; i < text.size(); ++i) {
        if (!text.at(i).isDigit() || text.at(i).unicode() > '9')
            return std::nullopt;
    }
    return int(text.toLongLong()); // "-" alone: atoi gives 0
}

// TinyXML's entity reading: the five named ones and &#x...; / &#...; numbers;
// anything else is a plain '&'.
QString decodeEntity(const QString &raw, int &i)
{
    static const std::pair<const char *, QChar> kNamed[] = {
        { "&amp;", QLatin1Char('&') }, { "&lt;", QLatin1Char('<') }, { "&gt;", QLatin1Char('>') },
        { "&quot;", QLatin1Char('"') }, { "&apos;", QLatin1Char('\'') },
    };
    if (raw.mid(i, 2) == QLatin1String("&#")) {
        const int semi = raw.indexOf(QLatin1Char(';'), i);
        if (semi > i + 2) {
            const bool hex = raw.at(i + 2) == QLatin1Char('x');
            bool ok = false;
            const uint code = raw.mid(i + (hex ? 3 : 2), semi - i - (hex ? 3 : 2)).toUInt(&ok, hex ? 16 : 10);
            if (ok) {
                i = semi + 1;
                const char32_t c = char32_t(code);
                return QString::fromUcs4(&c, 1);
            }
        }
    }
    for (const auto &[name, ch] : kNamed) {
        if (raw.mid(i).startsWith(QLatin1String(name))) {
            i += int(qstrlen(name));
            return QString(ch);
        }
    }
    ++i;
    return QStringLiteral("&");
}

// Only raw 0x20 and 0x09..0x0d, tested before entities are decoded.
bool tinyXmlSpace(QChar c)
{
    return c == QLatin1Char(' ') || (c.unicode() >= 0x09 && c.unicode() <= 0x0d);
}

} // namespace

// Leading whitespace skipped; a CDATA section verbatim; else up to the next
// '<', each whitespace run before more text one space, trailing whitespace
// dropped, entities decoded after the condensing. Text that starts with a
// child element is none, read here as empty.
QString tinyXmlText(const QString &raw)
{
    int i = 0;
    while (i < raw.size() && tinyXmlSpace(raw.at(i)))
        ++i;
    if (raw.mid(i).startsWith(QLatin1String("<![CDATA["))) {
        const int from = i + 9;
        const int end = raw.indexOf(QLatin1String("]]>"), from);
        return raw.mid(from, end < 0 ? -1 : end - from);
    }
    QString out;
    bool space = false;
    while (i < raw.size() && raw.at(i) != QLatin1Char('<')) {
        if (tinyXmlSpace(raw.at(i))) {
            space = true;
            ++i;
            continue;
        }
        if (space) {
            out += QLatin1Char(' ');
            space = false;
        }
        if (raw.at(i) == QLatin1Char('&'))
            out += decodeEntity(raw, i);
        else
            out += raw.at(i++);
    }
    return out;
}

bool kotlinIsBlank(const QString &text)
{
    for (const QChar c : text) {
        const ushort u = c.unicode();
        const auto cat = c.category();
        if (!((u >= 0x09 && u <= 0x0d) || (u >= 0x1c && u <= 0x1f) || cat == QChar::Separator_Space
              || cat == QChar::Separator_Line || cat == QChar::Separator_Paragraph))
            return false;
    }
    return true;
}

int expectedImageCount(const QString &stitchParamPath)
{
    // The size of the top-level "images" array; 0 when the file can't be
    // read.
    QFile f(stitchParamPath);
    if (!f.open(QIODevice::ReadOnly))
        return 0;
    const QJsonDocument d = QJsonDocument::fromJson(f.readAll());
    return d.isObject() ? int(d.object().value(QStringLiteral("images")).toArray().size()) : 0;
}

bool stitchSupported(const api::ChannelCaps &caps, int lens)
{
    // The lens record only for subChannel 0 / 1.
    if (lens == -1 || caps.hostIsIpc || lens < 0 || lens >= 2 || lens >= caps.lensPtz.size())
        return caps.ptzPanoramaStitch;
    return caps.lensPtz.at(lens).panoramaStitch;
}

const char *actionName(Action action)
{
    switch (action) {
    case Action::Start: return "start";
    case Action::Stop: return "stop";
    case Action::SetLocation: return "setLocation";
    }
    return "";
}

QByteArray extensionXml(int channel, int inputId, bool binaryData)
{
    QByteArray x = QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n"
                                     "<Extension version=\"1.1\">\n");
    if (binaryData)
        x += "    <binaryData>1</binaryData>\n";
    if (channel >= 0)
        x += "    <channelId>" + QByteArray::number(channel) + "</channelId>\n";
    if (inputId >= 0)
        x += "    <inputId>" + QByteArray::number(inputId) + "</inputId>\n";
    return x + "</Extension>\n";
}

int uploadPieceBytes(int extLen)
{
    // An Extension over 11975 bytes fails the step (-105).
    return extLen > 11975 ? 0 : 11976 - extLen;
}

QByteArray controlXml(Action action)
{
    if (action == Action::SetLocation)
        return {};
    return head() + leaf("action", actionName(action)) + tail();
}

QByteArray setLocationXml(const Location &location, const QString &filePath, int fileSize)
{
    const QString name = baseName(filePath);
    if (name.isEmpty())
        return {}; // No base name, the builder fails
    return head() + leaf("action", "setLocation") + "<location>\n"
           + leaf("xpos", QByteArray::number(location.x)) + leaf("ypos", QByteArray::number(location.y))
           + leaf("height", QByteArray::number(location.height))
           + leaf("width", QByteArray::number(location.width)) + "</location>\n<stitchParam>\n"
           + leaf("fileName", encoded(name)) + leaf("fileSize", QByteArray::number(fileSize))
           + "</stitchParam>\n" + tail();
}

std::optional<FileReport> parseFileReport(const QByteArray &xml)
{
    // The reader runs over the decoded text so its offsets index `doc`,
    // where each leaf's raw text is read as TinyXML reads it.
    const QString doc = QString::fromUtf8(xml);
    QXmlStreamReader r(doc);
    if (!r.readNextStartElement())
        return std::nullopt;
    const QLatin1String kElement("panoramaStitchControl");
    if (!sdkMatch(r.name(), kElement)) {
        if (!sdkMatch(r.name(), QLatin1String("body")))
            return std::nullopt;
        bool found = false;
        while (r.readNextStartElement()) {
            if (sdkMatch(r.name(), kElement)) {
                found = true;
                break;
            }
            r.skipCurrentElement();
        }
        if (!found)
            return std::nullopt;
    }
    FileReport out;
    bool hasType = false, hasSize = false;
    while (r.readNextStartElement()) {
        const QString name = r.name().toString();
        const qint64 start = r.characterOffset();
        const bool selfClosed = start >= 2 && doc.mid(int(start) - 2, 2) == QLatin1String("/>");
        r.readElementText(QXmlStreamReader::SkipChildElements);
        const int endTag = int(doc.lastIndexOf(QLatin1String("</"), int(r.characterOffset()) - 1));
        const QString text = selfClosed || endTag < start ? QString()
                                                          : tinyXmlText(doc.mid(int(start), endTag - int(start)));
        if (sdkMatch(name, QLatin1String("fileType"))) {
            // With a 32-byte buffer, then the words.
            if (text.toUtf8().size() >= 32)
                return std::nullopt;
            if (sdkMatch(text, QLatin1String("image")))
                out.fileType = FileImage;
            else if (sdkMatch(text, QLatin1String("stitchParam")))
                out.fileType = FileStitchParam;
            else
                return std::nullopt;
            hasType = true;
        } else if (sdkMatch(name, QLatin1String("fileSize"))) {
            const auto v = sdkInt(text);
            if (!v)
                return std::nullopt;
            out.fileSize = *v;
            hasSize = true;
        } else if (sdkMatch(name, QLatin1String("seqNo"))) {
            const auto v = sdkInt(text);
            if (!v)
                return std::nullopt;
            out.seqNo = *v;
        } else if (sdkMatch(name, QLatin1String("fileName"))) {
            if (text.toUtf8().size() >= 1024)
                return std::nullopt;
            out.fileName = text;
        } else if (sdkMatch(name, QLatin1String("status"))) {
            if (text.toUtf8().size() >= 32)
                return std::nullopt;
            if (sdkMatch(text, QLatin1String("success")))
                out.status = StatusSuccess;
            else if (sdkMatch(text, QLatin1String("failed")))
                out.status = StatusFailed;
            else
                return std::nullopt;
            out.finished = true;
        }
    }
    if (r.hasError() && r.error() != QXmlStreamReader::PrematureEndOfDocumentError)
        return std::nullopt;
    // fileType and fileSize come together, both >= 0; without them the report
    // needs a status or a seqNo >= 0.
    if (hasType || hasSize) {
        if (hasType != hasSize || out.fileType < 0 || out.fileSize < 0)
            return std::nullopt;
        return out;
    }
    if (out.status != StatusNone || out.seqNo >= 0)
        return out;
    return std::nullopt;
}

QVariantMap reportJson(int fileType, int fileSize, int seqNo, int status, bool finished,
                       const QString &savedFilePath)
{
    QVariantMap m;
    m.insert(QStringLiteral("status"), status == StatusSuccess  ? QStringLiteral("success")
                                       : status == StatusFailed ? QStringLiteral("failed")
                                                                : QStringLiteral("unknown"));
    m.insert(QStringLiteral("finished"), finished);
    m.insert(QStringLiteral("seqNo"), seqNo);
    if (fileType == FileImage || fileType == FileStitchParam)
        m.insert(QStringLiteral("fileType"),
                 fileType == FileImage ? QStringLiteral("image") : QStringLiteral("stitchParam"));
    if (fileSize >= 0)
        m.insert(QStringLiteral("fileSize"), fileSize);
    if (!savedFilePath.isEmpty())
        m.insert(QStringLiteral("savedFilePath"), savedFilePath);
    return m;
}

// ---- Receiver -----------------------------------------------------------------

Receiver::Receiver(QString saveDir) : m_saveDir(std::move(saveDir)) {}

Receiver::~Receiver()
{
    closeFile();
}

QVector<Receiver::Event> Receiver::takeEvents()
{
    QVector<Event> out;
    out.swap(m_events);
    return out;
}

void Receiver::closeFile()
{
    if (m_file) {
        m_file->close();
        m_file.reset();
    }
}

// The finished report: seqNo -1, no file, finished; then the session is over
// (its state reset).
void Receiver::finish(int status, const QString &error)
{
    if (m_done)
        return;
    if (!error.isEmpty())
        m_error = error;
    closeFile();
    m_done = true;
    m_events.append({ Event::Report, 0, reportJson(FileNone, -1, -1, status, true, {}) });
}

void Receiver::startFailed(int code, const QString &error)
{
    if (m_done)
        return;
    m_error = error;
    closeFile();
    m_done = true;
    m_events.append({ Event::StartFailed, code, {} });
}

void Receiver::feedXml(quint16 status, const QByteArray &xml)
{
    if (m_done)
        return; // "skip forwarding stale panorama stitch response."
    // Only 200, 300 and 301 belong to the stream.
    if (status != 200 && status != 300 && status != 301) {
        const QString e = QStringLiteral("unsupported panorama stitch rspCode(%1), expect(200/300/301).")
                              .arg(status);
        if (m_acked)
            finish(StatusFailed, e);
        else
            startFailed(status, e);
        return;
    }
    if (xml.trimmed().isEmpty()) {
        if (status == 301) { // the terminal marker: done
            finish(StatusSuccess);
        } else if (status == 200) { // the start's acknowledgement (once)
            if (!m_acked) {
                m_acked = true;
                m_events.append({ Event::Started, 200, {} });
            }
        } else if (m_acked) {
            finish(StatusFailed, QStringLiteral("empty panorama stitch XML payload."));
        } else {
            startFailed(400, QStringLiteral("empty panorama stitch XML payload."));
        }
        return;
    }
    const auto report = parseFileReport(xml);
    if (!report) {
        if (status == 301)
            finish(StatusSuccess);
        else if (m_acked)
            finish(StatusFailed, QStringLiteral("parse panorama stitch XML report failed."));
        else
            startFailed(400, QStringLiteral("parse panorama stitch XML report failed."));
        return;
    }
    if (report->status != StatusNone) { // a status report ends the session with it
        finish(report->status);
        return;
    }
    if (report->fileType < 0 || report->fileSize < 0) { // a seqNo alone
        if (status == 301)
            finish(StatusSuccess);
        return;
    }
    openFile(*report, status);
}

// Name the file, open it under saveDir and expect fileSize bytes; an empty
// file is reported at once.
void Receiver::openFile(const FileReport &report, quint16 status)
{
    if (m_saveDir.isEmpty()) {
        finish(StatusFailed, QStringLiteral("save directory is empty."));
        return;
    }
    const bool param = report.fileType == FileStitchParam;
    // For safety the device's fileName is never used as a path: it could
    // write anywhere (path traversal); we keep every file inside saveDir by
    // its base name.
    QString name = baseName(report.fileName);
    if (name.isEmpty()) {
        // "fileName missing, generate(%s)": panorama_<image|stitchParam>_
        // <seqNo, else the next count>.<jpg|json>, snprintf into 32 bytes.
        const int seq = report.seqNo >= 0 ? report.seqNo : ++m_counter;
        name = QStringLiteral("panorama_%1_%2.%3")
                   .arg(param ? QStringLiteral("stitchParam") : QStringLiteral("image"))
                   .arg(seq)
                   .arg(param ? QStringLiteral("json") : QStringLiteral("jpg"))
                   .left(31);
    }
    if (param) {
        // The stitch parameters always end in ".json" ("%.*s.json" up to the
        // base name's last '.', else "%s.json").
        const int dot = name.lastIndexOf(QLatin1Char('.'));
        name = (dot >= 0 ? name.left(dot) : name) + QStringLiteral(".json");
        if (name.toUtf8().size() >= 1024) {
            finish(StatusFailed, QStringLiteral("stitchParam json file path is too long."));
            return;
        }
    }
    // "%s%s" when saveDir ends in a separator, else "%s/%s".
    const QChar last = m_saveDir.back();
    const QString path = m_saveDir + (last == QLatin1Char('/') || last == QLatin1Char('\\')
                                          ? QString() : QStringLiteral("/")) + name;
    if (!QDir().mkpath(m_saveDir)) {
        finish(StatusFailed, QStringLiteral("create parent folder failed, path(%1) saveDir(%2).")
                                 .arg(path, m_saveDir));
        return;
    }
    closeFile(); // A file still open is dropped
    auto file = std::make_unique<QFile>(path);
    if (!file->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        finish(StatusFailed, QStringLiteral("open panorama stitch file failed, path(%1) saveDir(%2).")
                                 .arg(path, m_saveDir));
        return;
    }
    m_current = report;
    m_current.status = StatusSuccess; // The copy the report carries
    m_current.finished = false;
    m_currentPath = path;
    m_written = 0;
    if (report.fileSize > 0) {
        m_file = std::move(file);
        return;
    }
    file->close();
    m_events.append({ Event::Report, 0,
                      reportJson(m_current.fileType, m_current.fileSize, m_current.seqNo, StatusSuccess,
                                 false, path) });
    if (status == 301)
        finish(StatusSuccess);
}

void Receiver::feedBinary(quint16 status, const QByteArray &data)
{
    if (m_done)
        return;
    if (status != 200 && status != 300 && status != 301) {
        finish(StatusFailed, QStringLiteral("binary response code is invalid, rspCode(%1), expect(200/300/301).")
                                 .arg(status));
        return;
    }
    if (!m_file) {
        // 300: "receive file-boundary binary without active file, wait
        // terminal XML 301 marker." Nothing to write either way.
        return;
    }
    const qint64 n = qMin<qint64>(m_current.fileSize - m_written, data.size());
    if (n < 1)
        return;
    if (m_file->write(data.constData(), n) != n) {
        finish(StatusFailed, QStringLiteral("write panorama stitch file failed."));
        return;
    }
    m_written += n;
    if (m_written < m_current.fileSize)
        return;
    // The file boundary: close it and report it; the session stays for the
    // next report ("keep session for next panorama report after file
    // boundary"). Bytes past fileSize are dropped.
    m_file->flush();
    closeFile();
    m_events.append({ Event::Report, 0,
                      reportJson(m_current.fileType, m_current.fileSize, m_current.seqNo, StatusSuccess,
                                 false, m_currentPath) });
}

} // namespace rl::bcpano
