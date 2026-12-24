#pragma once

// The camera streams the panorama's pictures and its stitch parameters back
// under the start request's message number; they are written under saveDir
// and each file is reported.

#include <QByteArray>
#include <QFile>
#include <QString>
#include <QVariantMap>
#include <QVector>

#include <memory>
#include <optional>

namespace rl::api {
struct ChannelCaps;
}

namespace rl::bcpano {

// Else the lens's (<ptzControl> bit 18 of that record).
bool stitchSupported(const api::ChannelCaps &caps, int lens);
bool kotlinIsBlank(const QString &text);
// The images a panorama has (the stitch parameters' "images" count).
int expectedImageCount(const QString &stitchParamPath);
// An element's raw inner text read as TinyXML does.
QString tinyXmlText(const QString &raw);

constexpr quint32 kCmdPanoramaStitchControl = 811;
// The session seed's timeout (else 20 s).
constexpr int kStartTimeoutMs = 120000;
constexpr int kControlTimeoutMs = 20000;

enum class Action { Start = 0, Stop = 1, SetLocation = 2 };
const char *actionName(Action action); // "start" / "stop" / "setLocation"

QByteArray extensionXml(int channel, int inputId, bool binaryData);
// Bytes of the file each upload step carries (extLen being the printed
// Extension's length, at most 11975).
int uploadPieceBytes(int extLen);

// Request bodies. start and stop carry only the action; the start's saveDir
// isn't sent.
QByteArray controlXml(Action action);
// setLocation: <location> xpos, ypos, height, width in that order; then
// <stitchParam><fileName> the path's base name (after the last '/' or '\')
// and <fileSize>. Empty when the base name is empty.
struct Location {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
};
QByteArray setLocationXml(const Location &location, const QString &filePath, int fileSize);

// A file report: <body><panoramaStitchControl> (or that element at the top)
// with <fileType> image | stitchParam, <fileSize>, <seqNo>, <fileName>,
// <status> success | failed. Tags and words match without case, over as many
// characters as the keyword has.
enum FileType { FileNone = -1, FileImage = 0, FileStitchParam = 1 };
enum Status { StatusNone = 0, StatusSuccess = 1, StatusFailed = 2 };
struct FileReport {
    int fileType = FileNone;
    int fileSize = -1;
    QString fileName;
    int seqNo = -1;
    int status = StatusNone;
    bool finished = false; // a <status> was there
};
// Nullopt when the parser fails: a malformed value, fileType without fileSize
// (or the other way round), a negative fileType or fileSize, or none of the
// two and neither a status nor a seqNo >= 0.
std::optional<FileReport> parseFileReport(const QByteArray &xml);

// { status: success | failed | unknown, finished, seqNo, fileType (image |
// stitchParam, when known), fileSize (when >= 0), savedFilePath (when set) }.
QVariantMap reportJson(int fileType, int fileSize, int seqNo, int status, bool finished,
                       const QString &savedFilePath);

// The start request's stream, fed reply by reply. Files go under saveDir.
class Receiver
{
public:
    struct Event {
        enum Kind {
            Started,     // the device took the start request (its empty 200)
            StartFailed, // it refused it before that; code = the reply status
            Report,      // a file report or the finished report (report)
        };
        Kind kind = Report;
        int code = 0;
        QVariantMap report;
    };

    explicit Receiver(QString saveDir);
    ~Receiver();

    // One reply under the start's message number: an XML reply (xml may be
    // empty) or a binary one (binary set, or an Extension came with it).
    void feedXml(quint16 status, const QByteArray &xml);
    void feedBinary(quint16 status, const QByteArray &data);

    QVector<Event> takeEvents();
    bool acked() const { return m_acked; }
    // The session is over (finished report sent, or the start refused).
    bool done() const { return m_done; }
    QString lastError() const { return m_error; }

private:
    void finish(int status, const QString &error = {});
    void startFailed(int code, const QString &error);
    void openFile(const FileReport &report, quint16 status);
    void closeFile();

    QString m_saveDir;
    bool m_acked = false;
    bool m_done = false;
    int m_counter = 0; // Numbers files the device left unnamed
    std::unique_ptr<QFile> m_file;
    FileReport m_current;
    QString m_currentPath;
    qint64 m_written = 0;
    QString m_error;
    QVector<Event> m_events;
};

} // namespace rl::bcpano
