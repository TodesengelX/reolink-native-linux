#pragma once

#include "protocol/ReolinkApi.h"

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QVector>

#include <array>
#include <cstdint>
#include <optional>

// The device's alarm reports over Baichuan (TCP 9000)
// - wire 192 with no body turns them on, once per session.
// - wire 33 carries <AlarmEventList><AlarmEvent>... rows, one per channel and
//   lens.
// - wire 145 is the camera state list
//   (BaichuanControl::parseChannelInfoList).
// - wire 234 is the device's heartbeat; It is answered with an empty 234
//   frame.
namespace rl::bcalarm {

constexpr quint32 kCmdAlarmReport = 33;
constexpr quint32 kCmdCameraState = 145;
constexpr quint32 kCmdStartAlarmReport = 192;
constexpr quint32 kCmdHeartbeat = 234;

// <status> words.
constexpr quint64 kMotion = 0x1;
constexpr quint64 kVideoLoss = 0x2;
constexpr quint64 kIoAlarm = 0x4;
constexpr quint64 kBlind = 0x8;
constexpr quint64 kVisitor = 0x400000;
constexpr quint64 kPackage = 0x800000; // from <status> or <AItype>
constexpr quint64 kAnswer = 1ull << 41;
constexpr quint64 kTamper = 1ull << 45;
constexpr quint64 kLeaveMessage = 1ull << 46;
constexpr quint64 kUnlock = 1ull << 47;
// <AItype> words:
constexpr quint64 kPeople = 0x20000;
constexpr quint64 kFace = 0x40000;
constexpr quint64 kVehicle = 0x80000;
constexpr quint64 kDogCat = 0x100000;
constexpr quint64 kCry = 0x1000000;
constexpr quint64 kSound = 0x2000000;
// <smartAiTypeList><smartAiType><type> words (line / zone rules):
constexpr quint64 kCrossline = 0x4000000;
constexpr quint64 kIntrusion = 0x20000000;
constexpr quint64 kLoitering = 1ull << 32;
constexpr quint64 kLegacy = 1ull << 35;
constexpr quint64 kLoss = 1ull << 38;

// One alarm row: channelId (as sent), subChannel (the lens, -1 when the row
// has none) and what is active on it.
struct ChannelAlarm {
    int channel = -1;
    int subChannel = -1;
    quint64 bits = 0;
};

// The XML is read.6 reads it (every node kind, entities and white space as
// there, and a parse error keeping the tree read so far). The list is the
// first child node of <body> whose TinyXML value names the ChannelInfoList
// decoder, of any node kind: a comment or text so named reads as an empty
// table of type -1. `ok` false: the whole report is dropped (no such node,
// more than 12 lists, past the receive buffer). 0 for <ChannelInfo>
// (cameras), 1 for <IOTInfo>, -1 otherwise. rows[ch]: the channel's row
// (ChannelInfo and IOTInfo rows alike, a later one replacing an earlier one),
// unset when the report has none; state is disconnect 0 / connect 1 / none 2
// (0 when absent or unknown), abilityChanged -1 when absent. A channelId of
// 64 is dropped.
struct ChannelInfoRow {
    int state = 0;
    int abilityChanged = -1;
};
struct ChannelInfoReport {
    bool ok = false;
    int type = -1;
    std::array<std::optional<ChannelInfoRow>, 64> rows;
};
ChannelInfoReport parseChannelInfoReport(const QByteArray &xml);

// The report's type, -1 when it is dropped.
int channelInfoListType(const QByteArray &xml);

// So {ch0, ch2} gives ch0 only.
QVector<ChannelInfoRow> sdkChannelRows(const ChannelInfoReport &report);

// A camera-state report (wire 145) as each camera channel's online state
// (state connect) for the channel list, over sdkChannelRows: empty when the
// report is dropped or isn't the cameras' list (type 0).
QHash<int, bool> cameraStateOnline(const QByteArray &xml);

// Over the login type (deviceTypeCode): ipc, wifi_ipc, nxp_ipc and
// wifi_solo_ipc are cameras; dvr, nvr, wifi_nvr, base and 0x7e aren't; any
// other type is a camera when the device has one channel (here also the only
// count the second operand can be taken from).
bool sdkIsIpc(int deviceType, int channelCount);

struct AlarmReport {
    QVector<ChannelAlarm> rows;
    // <range> carried both <start> and <end>: the rows aren't cut to the
    // device's channel count (rowsToApply).
    bool range = false;
};

// Parse a wire-33 body. The document's first element must be <body>; other
// children are another decoder's and skipped. A body with none, or with two
// or more (the second has no room in the receive buffer), is no report (*ok
// false). Case-insensitively, the element's name against the start of the
// tag. Each <channelId> starts a new row; a field before any <channelId> is
// written into the report's first row, as there. After 128 rows the rest is
// skipped and the report still applies. The whole message fails (empty, *ok
// false).
// - a channelId, subChannel or timeStamp that isn't 1-12 characters of an
//   optional '-' and digits.
// - a subChannel other than 0 or 1, a negative timeStamp.
// - a recording other than 0 or 1 in 1-9 such characters.
// - a status, AItype or smartAiType type of 128 characters or more, "none"
//   next to other status words. An empty list is a valid report. The first
//   child's text only, white space (' ', 0x09-0x0d) condensed before entities
//   are decoded.
AlarmReport parseAlarmReport(const QByteArray &xml, bool *ok = nullptr);

// At most `channelCount` of them unless the report had a range, and none from
// the first row whose channel isn't one of the device's (0 .. channelCount-1)
// on.
QVector<ChannelAlarm> rowsToApply(const AlarmReport &report, int channelCount);

// MD -> motion, people -> person, vehicle -> vehicle, dog_cat -> pet; face,
// package and visitor as their own types. Line / zone rule bits are parsed
// but not raised.
api::DetectionState detectionFromBits(quint64 bits);

// One host's alarm state from its reports. Whether a report lists every
// channel can't be told from the firmware, so a missing row means
// "unchanged". The state is dropped with the session.
class AlarmStore
{
public:
    // Apply a report; returns the channels it listed, each once.
    QList<int> apply(const QVector<ChannelAlarm> &report);
    // A channel's bits: with no lenses
    // (lensCount <= 0) its -1 entry only; with n lenses its entries 0 .. n-1,
    // together.
    quint64 channelBits(int channel, int lensCount = 0) const;
    // Channels with any bit set.
    QList<int> activeChannels() const;
    void clear() { m_rows.clear(); }
    bool isEmpty() const { return m_rows.isEmpty(); }

private:
    QHash<quint64, quint64> m_rows; // (channel << 32 | lens) -> bits
};

} // namespace rl::bcalarm
