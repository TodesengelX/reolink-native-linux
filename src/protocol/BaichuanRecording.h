#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QString>
#include <QStringList>

#include <optional>

namespace rl::bcrecording {

struct Segment {
    QDateTime start;
    QDateTime end;
    QDateTime playbackStart;
    QString type;
    QString name;
    // The file is encrypted (RecEncCfg).
    bool encrypted = false;
    // <detectedAnimalTypes>, animalTypeBits.
    int animalTypes = 0;
};

struct SearchResult {
    bool ok = false;
    QString error;
    QList<Segment> segments;
};

// Baichuan timestamps are camera wall-clock components. Keep the conversion in
// this helper so camera/host clock offsets are applied consistently.
QDateTime parseTimestamp(const QString &value);
qint64 wallClockToEpoch(const QDateTime &cameraTime, qint64 cameraOffsetSecs = 0);
QDateTime epochToCameraTime(qint64 epoch, qint64 cameraOffsetSecs = 0);
SearchResult parseSearch(const QByteArray &xml);

// Detection clips from the device's own index (Baichuan cmd 272 opens a
// search, 273 fetches a page of up to ~60 clips, 274 closes it). Each clip is
// one detection with its own start/end and the device's type words (md,
// people, vehicle, dog_cat…). The timeline is marked from this; the reply
// shape was checked against an RLN8-410.
struct AlarmClip {
    QDateTime start; // device wall-clock
    QDateTime end;
    // The playback filter types (alarmKind), deduplicated; "extra" for words
    // with no filter row (pir, io, face, sound), which pass every filter.
    QStringList kinds;
    bool encrypted = false;
    int typeExtension = 0;  // <typeExtension>: visitor 1 unanswered, 2 answered
    QString fileName; // <fileName>: the file the clip lies in
};

struct AlarmPage {
    bool ok = false;
    bool finished = false;
    QString error;
    QList<AlarmClip> clips;
};

// destination >= 0: the camera SD card search (see DeviceManager).
// streamType: the stream group's selected stream (a dual-lens channel's
// second lens searches its own: 2 mobileStream, 4 externStream, 6
// featureTrack).
QByteArray alarmSearchOpenXml(int channel, const QByteArray &uid, const QDate &day,
                              int destination = -1, int streamType = 0);
// The 273/274 body from the 272 reply (its handle and <destination>).
QByteArray alarmSearchFetchXml(int channel, const QByteArray &openReply);
// The open reply's <fileHandle>; empty when the device refused the search.
QByteArray alarmSearchHandle(const QByteArray &openReply);
AlarmPage parseAlarmPage(const QByteArray &xml);
// One request, the open's body (809: the 272 body, 808: the 14 body with a
// <fileRecordType> list), then the device's reports on that message: binary
// payloads whose Extension's <compressType> "lz4" (case-insensitive) means an
// LZ4 frame (magic 04 22 4D 18) or else a raw LZ4 block of <rawSize> bytes;
// otherwise the payload is the XML itself. Each decodes to a page of the
// plain search's reply (809: up to 130 clips; 808: up to 200 files), the last
// flagged finished.
struct ZipPayload {
    bool ok = false;
    QByteArray xml;
    QString error;
};
ZipPayload decodeZipPayload(const QByteArray &extension, const QByteArray &payload);
// A recording search page's finished flag (<bFinished>).
bool recordPageFinished(const QByteArray &xml);
// Record search bodies: open (wire 14 and 808, same body) and page/close
// (15/16). timeXml = <startTime>...</startTime><endTime>...</endTime>.
QByteArray recordSearchXml(int channel, const QByteArray &uid, const QByteArray &streamName,
                           const QByteArray &timeXml);
QByteArray recordSearchHandleXml(int channel, const QByteArray &uid, const QByteArray &handle);

struct FileInfoRecord {
    int channelId = 0;
    int handle = 0;
    bool hasHandle = false; // a <handle> element was read
    int finished = 0; // The list's <bFinished>, last record only
};
// A wire 14 / 15 reply's <body><FileInfoList>. No <body> root, no
// FileInfoList, or a list or record that fails to decode.
struct FileInfoListReply {
    bool ok = false;
    QList<FileInfoRecord> records;
};
FileInfoListReply readFileInfoList(const QByteArray &xml);

// <DayRecords version="1.1"> start/end time (the month's first and last
// second), and a <DayRecordList> with one <DayRecord> per channel (index,
// channelId, uid, an empty <dayTypeList>). Each DayRecord's
// <dayTypeList><dayType><index>/<type> (normal or alarm), index 0..30.
QByteArray recordDaysXml(int channel, const QByteArray &uid, int year, int month);
// The days of `month` (1-based) with recordings on `channel`; ok false when
// the reply has no DayRecords.
QList<int> parseRecordDays(const QByteArray &xml, int channel, bool *ok = nullptr);

// One device type word to its playback filter type ("extra" when it has none).
QString alarmKind(const QString &deviceType);
// <detectedAnimalTypes> names to the animal bitmap (other 1, buck 2, bear 4,
// boar 8, fox 0x10, female_deer 0x20, raccoon 0x40, turkey 0x80, wolf 0x100).
int animalTypeBits(const QString &names);

} // namespace rl::bcrecording