#include "BaichuanRecording.h"

#include <algorithm>
#include <iterator>

#include <QList>
#include <QRegularExpression>
#include <QXmlStreamReader>

#include <lz4.h>
#include <lz4frame.h>

namespace rl::bcrecording {
namespace {

// A type list is kept to 127 characters (a long one ends "loss, ").
constexpr int kTypeListMax = 127;

QString leafText(const QHash<QString, QString> &fields, const QStringList &names)
{
    for (const QString &name : names)
        if (fields.contains(name))
            return fields.value(name);
    return {};
}

QDateTime filenameTimestamp(const QString &filename)
{
    // Reolink recording names begin with a two-character stream/type prefix,
    // followed. This is the playback clock boundary.
    const QRegularExpression match(QStringLiteral("(?:^|/)..(\\d{8})_(\\d{6})"));
    const auto result = match.match(filename);
    if (!result.hasMatch())
        return {};
    return parseTimestamp(result.captured(1) + result.captured(2));
}

QDateTime componentTimestamp(const QHash<QString, QString> &fields, const QString &prefix)
{
    bool ok = false;
    const int year = fields.value(prefix + "/year").toInt(&ok);
    if (!ok)
        return {};
    const int month = fields.value(prefix + "/month").toInt(&ok);
    const int day = fields.value(prefix + "/day").toInt(&ok);
    const int hour = fields.value(prefix + "/hour").toInt(&ok);
    const int minute = fields.value(prefix + "/minute").toInt(&ok);
    const int second = fields.value(prefix + "/second").toInt(&ok);
    if (!ok)
        return {};
    const QDateTime result(QDate(year, month, day), QTime(hour, minute, second));
    return result.isValid() ? result : QDateTime();
}

QDateTime fieldTimestamp(const QHash<QString, QString> &fields,
                         const QStringList &scalarNames, const QString &componentPrefix)
{
    const QDateTime component = componentTimestamp(fields, componentPrefix);
    return component.isValid() ? component : parseTimestamp(leafText(fields, scalarNames));
}

} // namespace

QDateTime parseTimestamp(const QString &value)
{
    const QString text = value.trimmed();
    const QStringList formats = {QStringLiteral("yyyy-MM-dd hh:mm:ss"),
                                 QStringLiteral("yyyyMMddhhmmss"),
                                 QStringLiteral("yyyy-MM-ddThh:mm:ss")};
    for (const QString &format : formats) {
        const QDateTime result = QDateTime::fromString(text, format);
        if (result.isValid())
            return result;
    }
    return {};
}

qint64 wallClockToEpoch(const QDateTime &cameraTime, qint64 cameraOffsetSecs)
{
    if (!cameraTime.isValid())
        return 0;
    return cameraTime.toSecsSinceEpoch() - cameraOffsetSecs;
}

QDateTime epochToCameraTime(qint64 epoch, qint64 cameraOffsetSecs)
{
    return QDateTime::fromSecsSinceEpoch(epoch + cameraOffsetSecs);
}

SearchResult parseSearch(const QByteArray &xml)
{
    SearchResult result;
    if (xml.isEmpty()) {
        result.error = QStringLiteral("empty Baichuan recording reply");
        return result;
    }

    QXmlStreamReader reader(xml);
    QStringList stack;
    QHash<QString, QString> fields;
    bool inFile = false;
    int fileDepth = 0;
    while (!reader.atEnd()) {
        const auto token = reader.readNext();
        if (token == QXmlStreamReader::StartElement) {
            const QString tag = reader.name().toString();
            stack.append(tag);
            if (tag == QLatin1String("FileInfo") || tag == QLatin1String("fileInfo")
                || tag == QLatin1String("record") || tag == QLatin1String("Record")
                || tag == QLatin1String("alarmVideo")) {
                if (!inFile)
                    fields.clear();
                inFile = true;
                ++fileDepth;
            } else if (inFile) {
                ++fileDepth;
            }
        } else if (token == QXmlStreamReader::Characters && !reader.isWhitespace()
                   && inFile && !stack.isEmpty()) {
            const QString tag = stack.last();
            if (!fields.contains(tag))
                fields.insert(tag, reader.text().toString().trimmed());
            if (stack.size() >= 2) {
                const QString path = stack.at(stack.size() - 2) + QLatin1Char('/') + tag;
                if (!fields.contains(path))
                    fields.insert(path, reader.text().toString().trimmed());
            }
        } else if (token == QXmlStreamReader::EndElement) {
            const QString tag = reader.name().toString();
            if (inFile) {
                --fileDepth;
                const bool endFile = (tag == QLatin1String("FileInfo")
                                      || tag == QLatin1String("fileInfo")
                                      || tag == QLatin1String("record")
                                      || tag == QLatin1String("Record")
                                      || tag == QLatin1String("alarmVideo"))
                                     && fileDepth == 0;
                if (endFile) {
                    const QDateTime start = fieldTimestamp(
                        fields, {QStringLiteral("startTime"), QStringLiteral("start")},
                        QStringLiteral("startTime"));
                    const QDateTime end = fieldTimestamp(
                        fields, {QStringLiteral("endTime"), QStringLiteral("end")},
                        QStringLiteral("endTime"));
                    if (start.isValid() && end.isValid() && end > start) {
                        // Skip search summaries: they have a <handle> but no filename.
                        const QString name = leafText(fields, {QStringLiteral("name"),
                                                              QStringLiteral("fileName")});
                        if (fields.contains(QLatin1String("handle")) && name.isEmpty()) {
                            fields.clear();
                            inFile = false;
                            continue;
                        }

                        Segment segment;
                        segment.start = start;
                        segment.end = end;
                        segment.playbackStart = fieldTimestamp(
                            fields, {QStringLiteral("playbackTime"), QStringLiteral("playbackStart")},
                            QStringLiteral("playbackTime"));
                        segment.type = leafText(fields, {QStringLiteral("recordType"),
                                                          QStringLiteral("type"),
                                                          QStringLiteral("fileType")});
                        segment.name = leafText(fields, {QStringLiteral("cameraName"),
                                                         QStringLiteral("name"),
                                                         QStringLiteral("fileName")});
                        segment.encrypted = leafText(fields, {QStringLiteral("encrypt"), QStringLiteral("bEncrypted")}).toInt() != 0;
                        segment.animalTypes = animalTypeBits(leafText(fields, {QStringLiteral("detectedAnimalTypes")}));
                        if (!segment.playbackStart.isValid())
                            segment.playbackStart = filenameTimestamp(
                                leafText(fields, {QStringLiteral("fileName")}));
                        // DeviceManager logs the segments (debug level).
                        result.segments.append(segment);
                    }
                    fields.clear();
                    inFile = false;
                }
            }
            if (!stack.isEmpty())
                stack.removeLast();
        }
    }
    if (reader.hasError()) {
        result.error = reader.errorString();
        return result;
    }
    result.ok = true;
    return result;
}

namespace {

QByteArray timeXml(const char *tag, const QDate &day, int h, int m, int sec)
{
    return QByteArray("<") + tag + ">\n<year>" + QByteArray::number(day.year()) + "</year>\n<month>"
        + QByteArray::number(day.month()) + "</month>\n<day>" + QByteArray::number(day.day())
        + "</day>\n<hour>" + QByteArray::number(h) + "</hour>\n<minute>" + QByteArray::number(m)
        + "</minute>\n<second>" + QByteArray::number(sec) + "</second>\n</" + tag + ">\n";
}

} // namespace

QByteArray alarmSearchOpenXml(int channel, const QByteArray &uid, const QDate &day, int destination,
                              int streamType)
{
    // Asks for every type, so the writer emits the comma list <alarmType>
    // (package only here; "intrude", not "intrusion") and then
    // <eventAlarmType> with one <i> per type (nonmotorveh, tamper and lmsg
    // only here). streamType 0 = main stream.
    static const char *const listTypes[] = {"md", "pir", "other", "package", "io", "people", "face",
                                            "vehicle", "dog_cat", "visitor", "cry", "sound", "crossline",
                                            "intrude", "loitering", "legacy", "loss", "answer", "unlock"};
    static const char *const eventTypes[] = {"md", "pir", "other", "io", "people", "face", "vehicle",
                                             "dog_cat", "visitor", "cry", "sound", "crossline", "intrude",
                                             "loitering", "legacy", "loss", "answer", "unlock",
                                             "nonmotorveh", "tamper", "lmsg"};
    // Kept to kTypeListMax characters.
    QByteArray list;
    for (const char *t : listTypes)
        list += (list.isEmpty() ? "" : ", ") + QByteArray(t);
    list = list.left(kTypeListMax);
    QByteArray items;
    for (const char *t : eventTypes)
        items += QByteArray("<i>") + t + "</i>\n";
    return "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<findAlarmVideo version=\"1.1\">\n"
           "<channelId>" + QByteArray::number(channel) + "</channelId>\n"
           // The camera's SD card behind a hub: s2x writes <destination>
           // after <channelId> when it is >= 0.
           + (destination >= 0 ? "<destination>" + QByteArray::number(destination) + "</destination>\n"
                               : QByteArray())
           + (uid.isEmpty() ? QByteArray() : "<uid>" + uid + "</uid>\n")
           // No <logicChnBitmap>: it is 0, which is left out.
           + "<streamType>" + QByteArray::number(streamType) + "</streamType>\n"
           "<notSearchVideo>0</notSearchVideo>\n"
           + timeXml("startTime", day, 0, 0, 0) + timeXml("endTime", day, 23, 59, 59)
           + "<alarmType>" + list + "</alarmType>\n"
           "<eventAlarmType>\n" + items + "</eventAlarmType>\n"
           "</findAlarmVideo>\n</body>\n";
}

QByteArray alarmSearchFetchXml(int channel, const QByteArray &openReply)
{
    // Pages (273) and close (274) send back what the open reply (272) said,
    // so a <destination> the device returned comes back before <fileHandle>.
    QByteArray dest;
    const int ds = openReply.indexOf("<destination>");
    const int de = ds >= 0 ? openReply.indexOf("</destination>", ds) : -1;
    if (de > ds) {
        bool ok = false;
        const int d = openReply.mid(ds + 13, de - ds - 13).trimmed().toInt(&ok);
        if (ok && d >= 0)
            dest = "<destination>" + QByteArray::number(d) + "</destination>\n";
    }
    // <channelId> is the reply's too (0 when it has none).
    Q_UNUSED(channel);
    int replyChannel = 0;
    const int cs = openReply.indexOf("<channelId>");
    const int ce = cs >= 0 ? openReply.indexOf("</channelId>", cs) : -1;
    if (ce > cs)
        replyChannel = openReply.mid(cs + 11, ce - cs - 11).trimmed().toInt();
    return "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<findAlarmVideo version=\"1.1\">\n"
           "<channelId>" + QByteArray::number(replyChannel) + "</channelId>\n"
           + dest + "<fileHandle>" + alarmSearchHandle(openReply) + "</fileHandle>\n"
           "</findAlarmVideo>\n</body>\n";
}

QByteArray alarmSearchHandle(const QByteArray &openReply)
{
    const int start = openReply.indexOf("<fileHandle>");
    const int end = openReply.indexOf("</fileHandle>", start);
    if (start < 0 || end < 0)
        return {};
    return openReply.mid(start + 12, end - start - 12).trimmed();
}

QString alarmKind(const QString &deviceType)
{
    // The playback filter's types. The record-file reply spells intrusion
    // out; accept both.
    const QString t = deviceType.trimmed().toLower();
    if (t == QLatin1String("md") || t == QLatin1String("people") || t == QLatin1String("vehicle")
        || t == QLatin1String("other") || t == QLatin1String("visitor") || t == QLatin1String("package")
        || t == QLatin1String("cry") || t == QLatin1String("crossline") || t == QLatin1String("loitering")
        || t == QLatin1String("legacy") || t == QLatin1String("loss") || t == QLatin1String("tamper")
        || t == QLatin1String("lmsg") || t == QLatin1String("unlock"))
        return t;
    if (t == QLatin1String("dog_cat"))
        return QStringLiteral("animal");
    if (t == QLatin1String("intrude") || t == QLatin1String("intrusion"))
        return QStringLiteral("intrusion");
    if (t == QLatin1String("nonmotorveh"))
        return QStringLiteral("nonmotor");
    return QStringLiteral("extra");
}

int animalTypeBits(const QString &names)
{
    // Comma names to the animal bitmap the filter's animal rows test.
    static const struct { const char *name; int bit; } table[] = {
        {"other", 0x1},   {"buck", 0x2},     {"bear", 0x4},     {"boar", 0x8},  {"fox", 0x10},
        {"female_deer", 0x20}, {"raccoon", 0x40}, {"turkey", 0x80}, {"wolf", 0x100}};
    int bits = 0;
    for (const QString &word : names.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        const QString w = word.trimmed().toLower();
        for (const auto &e : table)
            if (w == QLatin1String(e.name))
                bits |= e.bit;
    }
    return bits;
}

AlarmPage parseAlarmPage(const QByteArray &xml)
{
    AlarmPage page;
    if (xml.isEmpty()) {
        page.error = QStringLiteral("empty reply");
        return page;
    }
    QXmlStreamReader reader(xml);
    AlarmClip clip;
    bool inClip = false;
    QString timeTag; // "startTime" / "endTime" while inside one
    int parts[6] = {0, 0, 0, 0, 0, 0};
    bool sawInfo = false;
    const auto finishTime = [&]() {
        const QDateTime t(QDate(parts[0], parts[1], parts[2]), QTime(parts[3], parts[4], parts[5]));
        if (timeTag == QLatin1String("startTime"))
            clip.start = t;
        else
            clip.end = t;
    };
    while (!reader.atEnd()) {
        reader.readNext();
        if (reader.isStartElement()) {
            const auto name = reader.name();
            if (name == QLatin1String("alarmVideoInfo")) {
                sawInfo = true;
            } else if (name == QLatin1String("alarmVideo")) {
                clip = AlarmClip();
                inClip = true;
            } else if (inClip && (name == QLatin1String("startTime") || name == QLatin1String("endTime"))) {
                timeTag = name.toString();
                std::fill(std::begin(parts), std::end(parts), 0);
            } else if (!timeTag.isEmpty()) {
                static const char *const keys[6] = {"year", "month", "day", "hour", "minute", "second"};
                for (int i = 0; i < 6; ++i) {
                    if (name == QLatin1String(keys[i])) {
                        // readElementText() moves the reader; `name` is a view
                        // into its buffer, so stop comparing after this.
                        parts[i] = reader.readElementText().trimmed().toInt();
                        break;
                    }
                }
            } else if (inClip && name == QLatin1String("alarmType")) {
                for (const QString &word : reader.readElementText().split(QLatin1Char(','), Qt::SkipEmptyParts)) {
                    const QString kind = alarmKind(word);
                    if (!clip.kinds.contains(kind))
                        clip.kinds.append(kind);
                }
            } else if (inClip && name == QLatin1String("fileName")) {
                clip.fileName = reader.readElementText().trimmed();
            } else if (inClip && name == QLatin1String("typeExtension")) {
                clip.typeExtension = reader.readElementText().trimmed().toInt();
            } else if (inClip && name == QLatin1String("bEncrypted")) {
                clip.encrypted = reader.readElementText().trimmed().toInt() != 0;
            } else if (name == QLatin1String("bFinished")) {
                page.finished = reader.readElementText().trimmed() == QLatin1String("1");
            }
        } else if (reader.isEndElement()) {
            const auto name = reader.name();
            if (!timeTag.isEmpty() && name == timeTag) {
                finishTime();
                timeTag.clear();
            } else if (inClip && name == QLatin1String("alarmVideo")) {
                inClip = false;
                // A visitor clip whose typeExtension is 1 / 2 is only
                // "unanswered" / "answered".
                if (clip.kinds.contains(QLatin1String("visitor")) && (clip.typeExtension == 1 || clip.typeExtension == 2))
                    clip.kinds = {clip.typeExtension == 1 ? QStringLiteral("visitorNotAnswered")
                                                          : QStringLiteral("visitorAnswered")};
                if (clip.start.isValid() && !clip.kinds.isEmpty()) {
                    if (!clip.end.isValid() || clip.end < clip.start)
                        clip.end = clip.start;
                    page.clips.append(clip);
                }
            }
        }
    }
    if (reader.hasError()) {
        page.error = reader.errorString();
        return page;
    }
    // A reply without the info element is the device saying there is nothing
    // (more) to page through.
    if (!sawInfo)
        page.finished = true;
    page.ok = true;
    return page;
}

namespace {
QByteArray extField(const QByteArray &xml, const char *tag)
{
    const QRegularExpression re(QStringLiteral("<%1>([^<]*)</%1>").arg(QLatin1String(tag)),
                                QRegularExpression::CaseInsensitiveOption);
    const auto m = re.match(QString::fromUtf8(xml));
    return m.hasMatch() ? m.captured(1).trimmed().toUtf8() : QByteArray();
}
} // namespace

ZipPayload decodeZipPayload(const QByteArray &extension, const QByteArray &payload)
{
    ZipPayload out;
    if (extField(extension, "compressType").compare("lz4", Qt::CaseInsensitive) != 0) {
        out.ok = !payload.isEmpty();
        out.xml = payload;
        if (!out.ok)
            out.error = QStringLiteral("empty search report");
        return out;
    }
    const int raw = extField(extension, "rawSize").toInt();
    if (payload.isEmpty() || raw < 1 || raw > 0x80000) {
        out.error = QStringLiteral("bad lz4 search report (rawSize %1)").arg(raw);
        return out;
    }
    QByteArray dst(raw, Qt::Uninitialized);
    const auto *src = reinterpret_cast<const unsigned char *>(payload.constData());
    if (payload.size() >= 4 && src[0] == 0x04 && src[1] == 0x22 && src[2] == 0x4d && src[3] == 0x18) {
        // LZ4 frame: decode until the frame ends; the size must be rawSize.
        LZ4F_dctx *ctx = nullptr;
        if (LZ4F_isError(LZ4F_createDecompressionContext(&ctx, LZ4F_VERSION))) {
            out.error = QStringLiteral("lz4 context failed");
            return out;
        }
        size_t srcOff = 0, dstOff = 0;
        bool done = false;
        while (srcOff < size_t(payload.size()) && dstOff < size_t(raw)) {
            size_t dstLen = size_t(raw) - dstOff, srcLen = size_t(payload.size()) - srcOff;
            const size_t r = LZ4F_decompress(ctx, dst.data() + dstOff, &dstLen,
                                             payload.constData() + srcOff, &srcLen, nullptr);
            if (LZ4F_isError(r))
                break;
            srcOff += srcLen;
            dstOff += dstLen;
            if (r == 0) {
                done = true;
                break;
            }
            if (srcLen == 0 && dstLen == 0)
                break;   // stalled
        }
        LZ4F_freeDecompressionContext(ctx);
        if (done && dstOff == size_t(raw)) {
            out.ok = true;
            out.xml = dst;
            return out;
        }
        // Falls through to the block decoder when the frame fails.
    }
    const int n = LZ4_decompress_safe(payload.constData(), dst.data(), payload.size(), raw);
    if (n != raw) {
        out.error = QStringLiteral("lz4 decode failed (%1 of %2 bytes)").arg(n).arg(raw);
        return out;
    }
    out.ok = true;
    out.xml = dst;
    return out;
}

bool recordPageFinished(const QByteArray &xml)
{
    return extField(xml, "bFinished").toInt() != 0;
}

QByteArray recordSearchXml(int channel, const QByteArray &uid, const QByteArray &streamName,
                           const QByteArray &timeXml)
{
    // The body for both the paged search (14) and the faster one (808),
    // printed one element per line: <uid> only when set (a Home Hub's
    // camera), <searchAITrack> 0, no <logicChnBitmap>, the ", "-joined
    // <recordType> kept to 127 characters, then every type again as
    // <fileRecordType><i>. timeXml is two lines: <startTime>...</startTime>
    // and <endTime>...
    static const char *const types[] = {"manual", "sched", "io", "md", "people", "face",
                                        "vehicle", "dog_cat", "visitor", "other", "package",
                                        "crossline", "intrusion", "loitering", "legacy", "loss",
                                        "answer", "nonmotorveh"};
    QByteArray joined, items;
    for (const char *t : types) {
        joined += (joined.isEmpty() ? "" : ", ") + QByteArray(t);
        items += QByteArray("<i>") + t + "</i>\n";
    }
    return "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<FileInfoList version=\"1.1\">\n<FileInfo>\n"
           + (uid.isEmpty() ? QByteArray() : "<uid>" + uid + "</uid>\n")
           + "<searchAITrack>0</searchAITrack>\n<channelId>" + QByteArray::number(channel) + "</channelId>\n"
           "<streamType>" + streamName + "</streamType>\n"
           "<recordType>" + joined.left(kTypeListMax) + "</recordType>\n"
           "<fileRecordType>\n" + items + "</fileRecordType>\n"
           + timeXml + "</FileInfo>\n</FileInfoList>\n</body>\n";
}

QByteArray recordSearchHandleXml(int channel, const QByteArray &uid, const QByteArray &handle)
{
    return "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<FileInfoList version=\"1.1\">\n<FileInfo>\n"
           "<channelId>" + QByteArray::number(channel) + "</channelId>\n"
           + (uid.isEmpty() ? QByteArray() : "<uid>" + uid + "</uid>\n")
           + "<searchAITrack>0</searchAITrack>\n<handle>" + handle + "</handle>\n"
           "</FileInfo>\n</FileInfoList>\n</body>\n";
}

QByteArray recordDaysXml(int channel, const QByteArray &uid, int year, int month)
{
    // The writer: TinyXML, one element per line; the DayRecord has index,
    // channelId and uid (when set), no dayTypeList.
    const QDate first(year, month, 1);
    auto n = [](const char *tag, int v) {
        return QByteArray("<") + tag + ">" + QByteArray::number(v) + "</" + tag + ">\n";
    };
    auto t = [&](const char *tag, int d, int h, int mi, int sec) {
        return QByteArray("<") + tag + ">\n" + n("year", year) + n("month", month) + n("day", d) + n("hour", h)
            + n("minute", mi) + n("second", sec) + "</" + tag + ">\n";
    };
    QByteArray rec = "<DayRecord>\n" + n("index", 0) + n("channelId", channel);
    if (!uid.isEmpty())
        rec += "<uid>" + uid + "</uid>\n";
    rec += "</DayRecord>\n";
    return "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<DayRecords version=\"1.1\">\n"
        + t("startTime", 1, 0, 0, 0) + t("endTime", first.daysInMonth(), 23, 59, 59)
        + "<DayRecordList>\n" + rec + "</DayRecordList>\n</DayRecords>\n</body>\n";
}

// At most 16 DayRecords, each needing <index> 0..15 and <channelId> 0..63; a
// dayTypeList holds only dayType entries, read up to 31 (then the list is
// done), each needing <index> 0..30 and a type of none/normal/alarm
// (case-insensitive), stored table[index] (the last one wins). Any violation
// fails the whole reply. Only normal/alarm mark a day.
QList<int> parseRecordDays(const QByteArray &xml, int channel, bool *ok)
{
    auto fail = [ok]() {
        if (ok)
            *ok = false;
        return QList<int>();
    };
    auto is = [](QStringView a, const char *b) { return a.compare(QLatin1String(b), Qt::CaseInsensitive) == 0; };
    QList<int> days;
    bool any = false;
    int records = 0;
    QXmlStreamReader r(xml);
    while (!r.atEnd()) {
        r.readNext();
        if (!r.isStartElement())
            continue;
        if (is(r.name(), "DayRecords")) {
            any = true;
            continue;
        }
        if (!is(r.name(), "DayRecord"))
            continue;
        if (records++ >= 16) {
            r.skipCurrentElement();
            continue;
        }
        int recIndex = -1, recChannel = -1;
        int table[31] = {};   // 0 none, 1 normal, 2 alarm
        bool hasTable = false;
        while (r.readNextStartElement()) {
            if (is(r.name(), "index")) {
                bool num = false;
                recIndex = r.readElementText().trimmed().toInt(&num);
                if (!num) recIndex = -1;
            } else if (is(r.name(), "channelId")) {
                bool num = false;
                recChannel = r.readElementText().trimmed().toInt(&num);
                if (!num) recChannel = -1;
            } else if (is(r.name(), "dayTypeList")) {
                hasTable = true;
                int count = 0;
                while (r.readNextStartElement()) {
                    if (count >= 31) {   // the list is done
                        r.skipCurrentElement();
                        continue;
                    }
                    if (!is(r.name(), "dayType"))
                        return fail();
                    ++count;
                    int idx = -1;
                    QString type;
                    bool haveType = false;
                    while (r.readNextStartElement()) {
                        if (is(r.name(), "index")) {
                            bool num = false;
                            idx = r.readElementText().trimmed().toInt(&num);
                            if (!num) idx = -1;
                        } else if (is(r.name(), "type")) {
                            type = r.readElementText().trimmed();
                            haveType = true;
                        } else {
                            r.skipCurrentElement();
                        }
                    }
                    if (idx < 0 || idx > 30 || !haveType)
                        return fail();
                    if (is(type, "none")) table[idx] = 0;
                    else if (is(type, "normal")) table[idx] = 1;
                    else if (is(type, "alarm")) table[idx] = 2;
                    else return fail();
                }
            } else {
                r.skipCurrentElement();
            }
        }
        if (recIndex < 0 || recIndex > 15 || recChannel < 0 || recChannel > 63)
            return fail();
        if (hasTable && recChannel == channel)
            for (int i = 0; i < 31; ++i)
                if (table[i] != 0 && !days.contains(i + 1))
                    days.append(i + 1);
    }
    if (r.hasError() && !any)
        return fail();
    std::sort(days.begin(), days.end());
    if (ok)
        *ok = any;
    return days;
}

} // namespace rl::bcrecording
