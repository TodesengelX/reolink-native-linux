#include "BaichuanFeaturesInternal.h"

#include <QCryptographicHash>
#include <QDate>
#include <QDateTime>
#include <QList>
#include <QMap>
#include <QTimeZone>
#include <QVariantList>
#include <QXmlStreamReader>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <QVector>

namespace rl::bcfeatures {

// ---- Storage (cmd 102 read, 103 format; host scope) -----------------------
// Read: <HddInfoList><HddInfo><number/><capacity/><capacityM/><capacityV2/>
// <remainSize/><remainSizeM/><remainSizeV2/><format/><mount/><index/><type/>
// <used/><hasAIModel/></HddInfo>…. capacityV2 when non-zero, else capacity
// GiB + capacityM MiB, or capacity + 1 GiB when there's no capacityM and
// capacity isn't 0; remainSizeV2 when non-zero, else remainSize GiB +
// remainSizeM MiB. <type> 0 is a hard disk, 1 an SD card, anything else (or
// none) unknown.
//   <formatExpandCfg><time>0</time></formatExpandCfg> <HddInitList
//   version="1.1"><HddInit><initId>N</initId><type>T</type>
//   </HddInit></HddInitList> T is 0 for "hardDisk", 1 for "sdCard", left out
//   for "unknown"; no time is passed (storageType}).
// The page is shown when ability.storage.ver > 0. Both read the cmd-199 host
// <storagemode> when listed: bit 0 HDD, bit 1 SD card, bit 2 SD format
// without reboot. HDD for dvr 1, nvr 3, wifi_nvr 5, and base 8 when
// DeviceInfo has no <sdCard>; an SD card for ipc 2, wifi_ipc 4, nxp_ipc 6,
// wifi_solo_ipc 7, smart_bell 10, fisheye_ipc 12 when <sdCard> is set or
// <diskNum> > 0, and for base 8 when <sdCard> is set.
namespace detail {
qint64 hddBytes(const Node &d, const char *gb, const char *mb, const char *v2, bool roundUp)
{
    const qint64 big = d.num(QString::fromLatin1(v2));
    if (big != 0)
        return big;
    const qint64 g = d.num(QString::fromLatin1(gb));
    const qint64 m = d.num(QString::fromLatin1(mb), roundUp ? -1 : 0);
    if (roundUp && g != 0 && m == -1)
        return (g + 1) << 30;
    return (g << 30) + m * (qint64(1) << 20);
}
} // namespace detail

QVariantMap parseStorage(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"HddInfoList", &n))
        return {};
    QVariantList disks;
    for (const Node &d : n.children) {
        if (d.name.compare(u"HddInfo", Qt::CaseInsensitive) != 0)
            continue;
        QVariantMap m;
        m.insert(QStringLiteral("number"), int(d.num(u"number")));
        m.insert(QStringLiteral("index"), int(d.num(u"index")));
        const qint64 type = d.num(u"type", -1);
        m.insert(QStringLiteral("storageType"), type == 0 ? QStringLiteral("hardDisk")
                                                : type == 1 ? QStringLiteral("sdCard")
                                                            : QStringLiteral("unknown"));
        m.insert(QStringLiteral("capacity"), double(hddBytes(d, "capacity", "capacityM", "capacityV2", true)));
        m.insert(QStringLiteral("remainSize"),
                 double(hddBytes(d, "remainSize", "remainSizeM", "remainSizeV2", false)));
        m.insert(QStringLiteral("format"), d.num(u"format") != 0);
        m.insert(QStringLiteral("mount"), d.num(u"mount") != 0);
        m.insert(QStringLiteral("inUse"), d.num(u"used", 1) != 0);
        const qint64 ai = d.num(u"hasAIModel", -1);
        if (ai != -1)
            m.insert(QStringLiteral("hasAIModel"), ai != 0);
        disks.append(m);
    }
    return {{QStringLiteral("hardDisk"), disks}};
}

// On an NVR channel 0 is read and written.
QVariantMap parseRecordOverwrite(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"RecordCfg", &n))
        return {};
    QVariantList options;
    if (const Node *list = n.child(u"cyclelist"))
        for (const Node &item : list->children)
            options.append(int(item.text.trimmed().toLongLong()));
    return {{QStringLiteral("overwrite"), int(n.num(u"cycle"))}, {QStringLiteral("options"), options}};
}

// Unlisted, false on a battery device, else <battery> < 1. The page draws the
// Overwrite switch either way; without the read it would only show a dead
// switch, so the card stays hidden.
bool recordOverwriteSupported(const QHash<QString, int> *a)
{
    if (!a || !recordBlockGate(a))
        return false;
    // A channel row carries the host's leaves as "host.<tag>".
    bool channelRow = false;
    for (auto it = a->constBegin(); it != a->constEnd() && !channelRow; ++it)
        channelRow = it.key().startsWith(QLatin1String("host."));
    const QString prefix = channelRow ? QStringLiteral("host.") : QString();
    bool listed = false;
    const int rec = leaf(a, prefix + QStringLiteral("recordCfg"), &listed);
    if (listed)
        return (rec & 0xff) != 0;
    const bool battery = leaf(a, QStringLiteral("battery")) > 0 || leaf(a, QStringLiteral("host.battery")) > 0;
    return !battery && leaf(a, prefix + QStringLiteral("battery")) < 1;
}

// ---- Record schedule recommendation (cmd 827 read, 828 write; host) -------
// <RecTaskStatus version="1.1"><status/><id/></RecTaskStatus>. Status sends
// status (0/1) and id -1. cmd-199 host <storagemode> bit 4 (false when the
// device doesn't list storagemode). The Storage page's banner shows while
// status is 0 and the id isn't ignored; Apply sets status 1.
QVariantMap parseRecTaskStatus(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"RecTaskStatus", &n))
        return {};
    return {{QStringLiteral("status"), n.num(u"status") != 0}, {QStringLiteral("id"), int(n.num(u"id"))}};
}

QByteArray buildRecTaskStatus(int, const QVariantMap &v)
{
    return wrap("<RecTaskStatus version=\"1.1\">" + el("status", v.value(QStringLiteral("status")).toBool() ? 1 : 0)
                + el("id", -1) + "</RecTaskStatus>");
}

bool recTaskStatusSupported(const QHash<QString, int> *a)
{
    const QString mode = QStringLiteral("storagemode");
    return a && a->contains(mode) && (a->value(mode) & 0x10);
}

// ---- Video Export (record backup to a USB device) -------------------------
// The storage/* calls and their wire commands
//                       <count/> and up to 8 <partInfo><id/><totalSize/>
//                       <usedSize/><label/><bmounted/><bformat/></partInfo>.
//                       <info><devName/><uid/>...
//   Their children are.
namespace detail {
const Node *replyRoot(const QByteArray &xml, Node *body)
{
    if (!parseTree(xml, u"body", body) || body->children.isEmpty())
        return nullptr;
    return &body->children.first();
}

// Index -> name.
QByteArray backupStreamName(const QString &s)
{
    static const char *const names[] = {"mainStream", "subStream", "mobileStream", "", "externStream", "", "featureTrack"};
    for (const char *n : names)
        if (*n && s == QLatin1String(n))
            return n;
    return "mainStream";
}

QByteArray backupTime(const char *name, const QVariantMap &t)
{
    return QByteArray("<") + name + ">" + el("year", t.value(QStringLiteral("year")).toInt())
           + el("month", t.value(QStringLiteral("month")).toInt()) + el("day", t.value(QStringLiteral("day")).toInt())
           + el("hour", t.value(QStringLiteral("hour")).toInt())
           + el("minute", t.value(QStringLiteral("minute")).toInt())
           + el("second", t.value(QStringLiteral("second")).toInt()) + "</" + name + ">";
}

// <devList><deviceInfo><uid/><logicChnBitmap/></deviceInfo>...</devList>: at
// most 64, an entry without a uid or a bitmap left out.
QByteArray backupDevList(const QVariantList &devices)
{
    QByteArray x = "<devList>";
    int n = 0;
    for (const QVariant &d : devices) {
        const QVariantMap m = d.toMap();
        const QString uid = m.value(QStringLiteral("uid")).toString();
        const quint64 bits = m.value(QStringLiteral("logicChnBitmap")).toULongLong();
        if (uid.isEmpty() || bits == 0)
            continue;
        if (++n > 64)
            break;
        x += "<deviceInfo>" + el("uid", uid) + "<logicChnBitmap>" + QByteArray::number(bits)
             + "</logicChnBitmap></deviceInfo>";
    }
    return x + "</devList>";
}
} // namespace detail

QVariantMap parseUsbDeviceInfo(const QByteArray &xml)
{
    Node body;
    const Node *r = replyRoot(xml, &body);
    if (!r)
        return {};
    QVariantList parts;
    for (const Node &c : r->children) {
        if (c.name.compare(QLatin1String("partInfo"), Qt::CaseInsensitive) != 0 || parts.size() >= 8)
            continue;
        parts.append(QVariantMap{{QStringLiteral("partId"), int(c.num(u"id"))},
                                 {QStringLiteral("label"), c.str(u"label")},
                                 {QStringLiteral("usedSize"), double(c.num(u"usedSize"))},
                                 {QStringLiteral("totalSize"), double(c.num(u"totalSize"))},
                                 {QStringLiteral("isFormatted"), c.num(u"bformat") != 0},
                                 {QStringLiteral("mount"), c.num(u"bmounted") != 0}});
    }
    // Count = parts.length.
    return {{QStringLiteral("count"), parts.size()}, {QStringLiteral("parts"), parts}};
}

QVariantMap parseRecordDeviceList(const QByteArray &xml)
{
    Node body;
    const Node *r = replyRoot(xml, &body);
    if (!r)
        return {};
    QVariantList list;
    for (const Node &c : r->children)
        if (c.name.compare(QLatin1String("info"), Qt::CaseInsensitive) == 0)
            list.append(QVariantMap{{QStringLiteral("uid"), c.str(u"uid")},
                                    {QStringLiteral("deviceName"), c.str(u"devName")}});
    return {{QStringLiteral("count"), list.size()}, {QStringLiteral("deviceList"), list}};
}

QVariantMap parseBackupState(const QByteArray &xml)
{
    Node body;
    const Node *r = replyRoot(xml, &body);
    if (!r)
        return {};
    return {{QStringLiteral("isRunning"), r->num(u"isRunning") != 0},
            {QStringLiteral("totalFiles"), int(r->num(u"totalFiles"))},
            {QStringLiteral("backedSuccFiles"), int(r->num(u"backedSuccFiles"))},
            {QStringLiteral("errorCode"), int(r->num(u"err"))},
            {QStringLiteral("currentFile"), r->str(u"curFile")},
            {QStringLiteral("countDown"), int(r->num(u"countDown"))}};
}

QVariantMap parseBackupSearchResult(const QByteArray &xml)
{
    Node body;
    const Node *r = replyRoot(xml, &body);
    if (!r)
        return {};
    return {{QStringLiteral("fileCount"), int(r->num(u"fileCount"))},
            {QStringLiteral("dataSize"), double(r->num(u"dataSize"))},
            {QStringLiteral("encrypted"), r->num(u"bHasEncrypted") != 0 ? 1 : 0}};
}

// {devices:[{uid, logicChnBitmap}], startTime, endTime} (times as {year,
// month, day, hour, minute, second}); streamType mainStream.
QByteArray buildBackupSearch(const QVariantMap &v)
{
    return wrap("<BackupStartInfo version=\"1.1\">" + backupDevList(v.value(QStringLiteral("devices")).toList())
                + "<streamType>" + backupStreamName(v.value(QStringLiteral("streamType")).toString()) + "</streamType>"
                + backupTime("startTime", v.value(QStringLiteral("startTime")).toMap())
                + backupTime("endTime", v.value(QStringLiteral("endTime")).toMap()) + "</BackupStartInfo>");
}

// The search's fields plus partId and force (0/1).
QByteArray buildBackupStart(const QVariantMap &v)
{
    return wrap("<backupStartInfo version=\"1.1\">" + backupDevList(v.value(QStringLiteral("devices")).toList())
                + el("id", v.value(QStringLiteral("partId")).toInt()) + "<streamType>"
                + backupStreamName(v.value(QStringLiteral("streamType")).toString()) + "</streamType>"
                + el("bForce", v.value(QStringLiteral("force")).toBool() ? 1 : 0)
                + backupTime("startTime", v.value(QStringLiteral("startTime")).toMap())
                + backupTime("endTime", v.value(QStringLiteral("endTime")).toMap()) + "</backupStartInfo>");
}

// Strategy "force" -> 1, otherwise ("skip") 2.
QByteArray buildBackupResume(const QVariantMap &v)
{
    const int strategy = v.value(QStringLiteral("strategy")).toString() == QLatin1String("force") ? 1 : 2;
    return wrap("<backupResume version=\"1.1\">" + el("strategy", strategy) + "</backupResume>");
}

QByteArray buildUsbFormat(const QVariantMap &v)
{
    return wrap("<USBDevicePartId version=\"1.1\">" + el("partId", v.value(QStringLiteral("partId")).toInt())
                + "</USBDevicePartId>");
}

// Cmd-199 host <newrecordtype> listed, bit 4; bit 5 is the encrypted backup.
bool recordBackupSupported(const QHash<QString, int> *a)
{
    // Devices send <newRecordType>.
    if (!a)
        return false;
    for (auto it = a->constBegin(); it != a->constEnd(); ++it)
        if (it.key().compare(QLatin1String("newrecordtype"), Qt::CaseInsensitive) == 0)
            return it.value() & 0x10;
    return false;
}

// ---- Time Lapse (wire 319-330) --------------------------------------------
//                        Uid only when not empty; JPG search 323 open / 324
//                        next / 325 close, MP4 search 323. cover 326,
//                        download 327, download stop 328, task delete 329,
//                        file delete 330. The task calls use the camera's
//                        channel and its uid.
namespace detail {
// The time lapse stream table (the s2x accepts 0, 1, 2, 4).
const char *const kTlStreams[] = {"mainStream", "subStream", "mobileStream", "", "externStream"};

int tlStreamIndex(const QString &s)
{
    for (int i = 0; i < 5; ++i)
        if (*kTlStreams[i] && s.compare(QLatin1String(kTlStreams[i]), Qt::CaseInsensitive) == 0)
            return i;
    return -1;
}

QVariantMap tlDateTime(const Node *n)
{
    QVariantMap t;
    for (const char *k : {"year", "month", "day", "hour", "minute", "second"})
        t.insert(QString::fromLatin1(k), int(n ? n->num(QString::fromLatin1(k)) : 0));
    return t;
}

QVariantMap tlHms(const Node *n, const char *prefix)
{
    QVariantMap t;
    const QString p = QString::fromLatin1(prefix);
    t.insert(p + QStringLiteral("Hour"), int(n ? n->num(u"hour") : 0));
    t.insert(p + QStringLiteral("Minute"), int(n ? n->num(u"minute") : 0));
    t.insert(p + QStringLiteral("Second"), int(n ? n->num(u"second") : 0));
    return t;
}

// Case-insensitive ability lookup.
int abilityCI(const QHash<QString, int> *a, QStringView key)
{
    if (!a)
        return 0;
    for (auto it = a->constBegin(); it != a->constEnd(); ++it)
        if (it.key().compare(key, Qt::CaseInsensitive) == 0)
            return it.value();
    return 0;
}
} // namespace detail

// The Get reply as timelapseCfg[0] (flattened). Reads at most one <item> and
// four <duration>s; saveLocation defaults to -1 (the parser's init), the rest
// 0.
QVariantMap parseTimelapseCfg(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"timelapseCfg", &n))
        return {};
    QVariantMap v;
    v.insert(QStringLiteral("channelId"), int(n.num(u"channelId")));
    v.insert(QStringLiteral("overwrite"), n.num(u"overwrite") != 0);
    v.insert(QStringLiteral("maxFileNum"), int(n.num(u"maxFileNum")));
    const Node *item = n.child(u"item");
    v.insert(QStringLiteral("hasTask"), item != nullptr);
    v.insert(QStringLiteral("enable"), item && item->num(u"enable") != 0);
    v.insert(QStringLiteral("id"), item ? item->str(u"id") : QString());
    v.insert(QStringLiteral("properties"), item ? item->str(u"properties") : QString());
    v.insert(QStringLiteral("taskType"),
             item && item->str(u"taskType").compare(QLatin1String("mp4"), Qt::CaseInsensitive) == 0
                 ? QStringLiteral("mp4")
                 : QStringLiteral("jpeg"));
    v.insert(QStringLiteral("thumbnail"), item && item->num(u"buseThumbnail") != 0);
    v.insert(QStringLiteral("neverEnd"), item && item->num(u"neverEnd") != 0);
    const int st = item ? tlStreamIndex(item->str(u"streamType")) : 0;
    v.insert(QStringLiteral("streamType"), QString::fromLatin1(kTlStreams[st < 0 ? 0 : st]));
    v.insert(QStringLiteral("interval"), int(item ? item->num(u"interval") : 0));
    v.insert(QStringLiteral("frameRate"), int(item ? item->num(u"frameRate") : 0));
    const int save = int(item ? item->num(u"saveLocation", -1) : -1);
    v.insert(QStringLiteral("saveLocation"), save);
    // Range saveLocation [ipc, base] only when task 0 carries one.
    v.insert(QStringLiteral("saveLocationOptions"),
             save != -1 ? QStringList{QStringLiteral("ipc"), QStringLiteral("base")} : QStringList{});
    v.insert(QStringLiteral("startTime"), tlDateTime(item ? item->child(u"startTime") : nullptr));
    v.insert(QStringLiteral("endTime"), tlDateTime(item ? item->child(u"endTime") : nullptr));
    QVariantList dur;
    if (item)
        for (const Node &c : item->children) {
            if (c.name.compare(QLatin1String("duration"), Qt::CaseInsensitive) != 0 || dur.size() >= 4)
                continue;
            QVariantMap d = tlHms(c.child(u"startTime"), "start");
            d.insert(tlHms(c.child(u"endTime"), "end"));
            d.insert(QStringLiteral("valid"), c.num(u"valid") != 0);
            dur.append(d);
        }
    v.insert(QStringLiteral("duration"), dur);
    return v;
}

// <timelapseCfg version="1.1"><channelId/><overwrite/> then, with a task, one
// <item>: startTime, endTime, four <duration>s (<valid/> and, when valid,
// start/end h:m:s), enable, neverEnd, frameRate, interval, saveLocation (not
// when -1), buseThumbnail (only for stream 0 or 4), streamType, taskType, id,
// properties.
QByteArray buildTimelapseCfg(int channel, const QVariantMap &v)
{
    const auto i = [&](const char *k, int def = 0) { return v.value(QString::fromLatin1(k), def).toInt(); };
    QByteArray b = "<timelapseCfg version=\"1.1\">";
    b += el("channelId", v.contains(QStringLiteral("channelId")) ? i("channelId") : qMax(0, channel));
    b += el("overwrite", v.value(QStringLiteral("overwrite")).toBool() ? 1 : 0);
    if (v.value(QStringLiteral("hasTask")).toBool()) {
        QByteArray item = backupTime("startTime", v.value(QStringLiteral("startTime")).toMap());
        item += backupTime("endTime", v.value(QStringLiteral("endTime")).toMap());
        const QVariantList dur = v.value(QStringLiteral("duration")).toList();
        for (int k = 0; k < 4; ++k) {
            const QVariantMap d = k < dur.size() ? dur.at(k).toMap() : QVariantMap();
            const bool valid = d.value(QStringLiteral("valid")).toBool();
            item += "<duration>" + el("valid", valid ? 1 : 0);
            if (valid) {
                const auto hms = [&](const char *p) {
                    const QString s = QString::fromLatin1(p);
                    return el("hour", d.value(s + QStringLiteral("Hour")).toInt())
                           + el("minute", d.value(s + QStringLiteral("Minute")).toInt())
                           + el("second", d.value(s + QStringLiteral("Second")).toInt());
                };
                item += "<startTime>" + hms("start") + "</startTime><endTime>" + hms("end") + "</endTime>";
            }
            item += "</duration>";
        }
        item += el("enable", v.value(QStringLiteral("enable")).toBool() ? 1 : 0);
        item += el("neverEnd", v.value(QStringLiteral("neverEnd")).toBool() ? 1 : 0);
        item += el("frameRate", i("frameRate"));
        item += el("interval", i("interval"));
        const int save = i("saveLocation", -1);
        if (save != -1)
            item += el("saveLocation", save);
        int st = tlStreamIndex(v.value(QStringLiteral("streamType")).toString());
        if (st < 0)
            st = 0;
        if (st == 0 || st == 4)
            item += el("buseThumbnail", v.value(QStringLiteral("thumbnail")).toBool() ? 1 : 0);
        item += el("streamType", QString::fromLatin1(kTlStreams[st]));
        item += el("taskType", v.value(QStringLiteral("taskType")).toString() == QLatin1String("mp4")
                                   ? QStringLiteral("mp4")
                                   : QStringLiteral("jpeg"));
        item += el("id", v.value(QStringLiteral("id")).toString());
        item += el("properties", v.value(QStringLiteral("properties")).toString());
        b += "<item>" + item + "</item>";
    }
    return wrap(b + "</timelapseCfg>");
}

// DeviceInfo type 2/4/6/7 yes, 1/3/5/8 no, else a one-channel device (from
// <channelNum>).
bool timelapseIsIpc(const QHash<QString, int> *a)
{
    const int t = a ? a->value(kDeviceTypeKey) : 0;
    if (t >= 0 && t <= 8) {
        if ((1 << t) & 0xd4)
            return true;
        if ((1 << t) & 0x12a)
            return false;
    }
    return a && a->value(kChannelNumKey) == 1;
}

// The camera's channelAbility timelapse.ver != 0, and not a binocular camera
// on its own. The Storage page's overwrite switch also shows on a Home Hub.
// The camera's leaves come as "cam.<tag>" (DeviceManager), the cfg's
// channel-0 item as the rest.
bool timelapseSupported(const QHash<QString, int> *a)
{
    if (!a)
        return false;
    return abilityCI(a, u"cam.timelapse") != 0 || a->value(kDeviceTypeKey) == 13;
}

QVariantMap timelapseRange(const QHash<QString, int> *a)
{
    const int type = a ? a->value(kDeviceTypeKey) : 0;
    const bool hub = type == 13;
    const bool nvrOrHub = type == 3 || type == 5 || type == 8 || type == 13;
    const bool binocular = a && a->value(kChannelNumKey) == 2 && a->value(kBinoTypeKey) == 0;
    const int camTl = abilityCI(a, u"cam.timelapse");
    const int tl = abilityCI(a, u"timelapse");
    const bool thumbnail = (tl & 3) == 3;
    // An IPC's host <noExternStream> == 0, else the channel's cmd-145
    // <streamSupport> (DeviceManager adds it).
    const bool extern_ = timelapseIsIpc(a) ? abilityCI(a, u"host.noExternStream") == 0
                                           : a && a->value(kExternStreamKey) != 0;
    // Channel <snap>: bit 0/1/2 clear = main/sub/extend snapshots, bit 4 the
    // device controls the snap stream.
    const int snap = abilityCI(a, u"snap");
    QStringList mp4{QStringLiteral("mainStream"), QStringLiteral("subStream")};
    if (extern_)
        mp4 << QStringLiteral("externStream");
    QStringList jpeg;
    if (hub) {
        if (snap & 0x10) {
            if (!(snap & 1))
                jpeg << QStringLiteral("mainStream");
            if (!(snap & 2))
                jpeg << QStringLiteral("subStream");
            if (!(snap & 4))
                jpeg << QStringLiteral("externStream");
        } else {
            jpeg << QStringLiteral("mainStream");
        }
    } else {
        if (!(snap & 1))
            jpeg << QStringLiteral("mainStream");
        jpeg << QStringLiteral("subStream");
        if (extern_)
            jpeg << QStringLiteral("externStream");
    }
    return {{QStringLiteral("maxNum"), 1},
            {QStringLiteral("taskTypes"), QStringList{QStringLiteral("jpeg"), QStringLiteral("mp4")}},
            {QStringLiteral("supportThumbnail"), thumbnail},
            {QStringLiteral("mp4Streams"), mp4},
            {QStringLiteral("jpegStreams"), jpeg},
            {QStringLiteral("pageVisible"), camTl != 0 && !(binocular && !nvrOrHub)},
            // channelAbility[0].timelapse.ver > 0 or a Home Hub.
            {QStringLiteral("overwriteVisible"), tl > 0 || hub},
            {QStringLiteral("battery"), abilityCI(a, u"host.battery") > 0},
            {QStringLiteral("homeHub"), hub},
            {QStringLiteral("nvrOrHub"), nvrOrHub}};
}

// <timelapseTasks><channelId/><uid/><item><id/>
// <properties/><taskType/><taskState/></item>... (IDLE/RUNNING/DELETING).
QVariantMap parseTimelapseTasks(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"timelapseTasks", &n))
        return {};
    QVariantList tasks;
    for (const Node &c : n.children) {
        if (c.name.compare(QLatin1String("item"), Qt::CaseInsensitive) != 0)
            continue;
        tasks.append(QVariantMap{
            {QStringLiteral("id"), c.str(u"id")},
            {QStringLiteral("property"), c.str(u"properties")},
            {QStringLiteral("type"), c.str(u"taskType").compare(QLatin1String("mp4"), Qt::CaseInsensitive) == 0
                                         ? QStringLiteral("mp4")
                                         : QStringLiteral("jpeg")},
            {QStringLiteral("state"), c.str(u"taskState").toUpper()}});
    }
    return {{QStringLiteral("channelId"), int(n.num(u"channelId"))},
            {QStringLiteral("uid"), n.str(u"uid")},
            {QStringLiteral("task"), tasks}};
}

QByteArray buildTimelapseTaskSearch(int channel, const QString &uid)
{
    QByteArray b = "<timelapseTasks version=\"1.1\">" + el("channelId", qMax(0, channel));
    if (!uid.isEmpty())
        b += el("uid", uid);
    return wrap(b + "</timelapseTasks>");
}

// ---- Time Lapse gallery ---------------------------------------------------
// The task, date and search calls go on the camera's channel; cover,
// download, the deletes and the decryption key go without one.

// <timelapseDateTbl version="1.1"><channelId/><uid/> <id/> — the uid always,
// even empty.
QByteArray buildTimelapseDateSearch(int channel, const QString &uid, const QString &taskId)
{
    return wrap("<timelapseDateTbl version=\"1.1\">" + el("channelId", qMax(0, channel))
                + el("uid", uid) + el("id", taskId) + "</timelapseDateTbl>");
}

// <timelapseDateTbl><channelId/><uid/><id/><item>
// <year/><dateTable/></item>…; dateTable is one digit per day, 31 per month.:
// month = i / 31, day = i % 31 + 1; a non-zero digit is a day with files.
QVariantMap parseTimelapseDates(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"timelapseDateTbl", &n))
        return {};
    QVariantList dates;
    for (const Node &c : n.children) {
        if (c.name.compare(QLatin1String("item"), Qt::CaseInsensitive) != 0)
            continue;
        const int year = int(c.num(u"year"));
        const QString table = c.str(u"dateTable");
        for (int i = 0; i < table.size() && i < 372; ++i) {
            const int v = table.at(i).unicode() - '0';
            if (v == 0)
                continue;
            const QDate d(year, i / 31 + 1, i % 31 + 1);
            if (d.isValid())
                dates.append(d.toString(Qt::ISODate));
        }
    }
    return {{QStringLiteral("id"), n.str(u"id")}, {QStringLiteral("dates"), dates}};
}

// <timelapseFileSearch version="1.1"> <channelId/>, <uid/> when not empty,
// <id/>, <taskType>jpeg|mp4</taskType>, <fromWhere/>, then <handle/> when the
// handle is >= 0, or (an open) for a JPEG search <startTime> and <endTime>
// (y/m/d h:m:s). A close sends the channel, uid and handle with an empty id,
// jpeg and fromWhere 0.
QByteArray buildTimelapseFileSearch(int channel, const QString &uid, const QString &taskId,
                                    bool mp4, int handle, int fromWhere,
                                    const QDateTime &start, const QDateTime &end)
{
    QByteArray b = "<timelapseFileSearch version=\"1.1\">" + el("channelId", qMax(0, channel));
    if (!uid.isEmpty())
        b += el("uid", uid);
    b += el("id", taskId) + el("taskType", QString::fromLatin1(mp4 ? "mp4" : "jpeg"))
         + el("fromWhere", fromWhere);
    if (handle >= 0) {
        b += el("handle", handle);
    } else if (!mp4) {
        auto t = [](const char *tag, const QDateTime &dt) {
            const bool v = dt.isValid();
            return QByteArray("<") + tag + ">" + el("year", v ? dt.date().year() : 0)
                   + el("month", v ? dt.date().month() : 0) + el("day", v ? dt.date().day() : 0)
                   + el("hour", v ? dt.time().hour() : 0) + el("minute", v ? dt.time().minute() : 0)
                   + el("second", v ? dt.time().second() : 0) + "</" + tag + ">";
        };
        b += t("startTime", start) + t("endTime", end);
    }
    return wrap(b + "</timelapseFileSearch>");
}

namespace detail {
// resoWidth, resoHight, size, duration, encodeType, frameRate, needMuxMp4,
// encrypted, id, fileName, generating.
QVariantMap tlFile(const Node &f)
{
    return {{QStringLiteral("id"), f.str(u"id")},
            {QStringLiteral("file"), f.str(u"fileName")},
            {QStringLiteral("width"), int(f.num(u"resoWidth"))},
            {QStringLiteral("height"), int(f.num(u"resoHight"))},
            {QStringLiteral("fileSize"), f.num(u"size")},
            {QStringLiteral("duration"), int(f.num(u"duration"))},
            {QStringLiteral("encodeType"), f.str(u"encodeType")},
            {QStringLiteral("frameRate"), int(f.num(u"frameRate"))},
            {QStringLiteral("needMux"), f.num(u"needMuxMp4") != 0},
            {QStringLiteral("encrypted"), f.num(u"encrypted") != 0},
            {QStringLiteral("generating"), f.num(u"generating") != 0}};
}
} // namespace detail

// <timelapseFileSearch><channelId/>
// <uid/><id/><handle/><fromWhere/><totalNum/><finished/><startTime/><endTime/>
// <taskType/> and up to 128 <item>s: an mp4 item holds the file itself, a
// jpeg item an <original> and a <thumbnail>. keeps only items whose original
// has an id and a file name; mp4 files are returned as {original: file}.
QVariantMap parseTimelapseFiles(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"timelapseFileSearch", &n))
        return {};
    const bool mp4 = n.str(u"taskType").compare(QLatin1String("mp4"), Qt::CaseInsensitive) == 0;
    QVariantList files;
    for (const Node &c : n.children) {
        if (c.name.compare(QLatin1String("item"), Qt::CaseInsensitive) != 0)
            continue;
        const Node *orig = c.child(u"original");
        QVariantMap item;
        if (orig) {
            item.insert(QStringLiteral("original"), tlFile(*orig));
            if (const Node *th = c.child(u"thumbnail"))
                item.insert(QStringLiteral("thumbnail"), tlFile(*th));
        } else {
            item.insert(QStringLiteral("original"), tlFile(c));
        }
        files.append(item);
    }
    return {{QStringLiteral("id"), n.str(u"id")},
            {QStringLiteral("handle"), int(n.num(u"handle", -1))},
            {QStringLiteral("fromWhere"), int(n.num(u"fromWhere"))},
            {QStringLiteral("totalNum"), int(n.num(u"totalNum"))},
            {QStringLiteral("finished"), n.num(u"finished") != 0},
            {QStringLiteral("type"), QString::fromLatin1(mp4 ? "mp4" : "jpeg")},
            {QStringLiteral("files"), files}};
}

// <timelapseCover version="1.1"><id/> with the MP4 file's id. The reply is a
// media stream (a 32-byte stream info header, then frames); one picture is
// decoded from it.
QByteArray buildTimelapseCover(const QString &fileId)
{
    return wrap("<timelapseCover version=\"1.1\">" + el("id", fileId) + "</timelapseCover>");
}

// <timelapseDownload><id/><position/><taskType/> (no version attribute).
// position = the bytes already in the partial file.
QByteArray buildTimelapseDownload(const QString &fileId, qint64 position, bool mp4)
{
    return wrap("<timelapseDownload>" + el("id", fileId) + el("position", position)
                + el("taskType", QString::fromLatin1(mp4 ? "mp4" : "jpeg")) + "</timelapseDownload>");
}

// Copy time lapse tasks to a USB partition. Uid and taskId are always
// written. Only the reply's status is read.
QByteArray buildBackupTimelapse(int partId, const QVariantList &tasks)
{
    QByteArray b = "<backupTlpsInfo version=\"1.1\">" + el("id", partId) + "<TlpsTasks>";
    for (int i = 0; i < tasks.size() && i < 100; ++i) {
        const QVariantMap t = tasks.at(i).toMap();
        b += "<taskInfo>" + el("uid", t.value(QStringLiteral("uid")).toString())
             + el("taskId", t.value(QStringLiteral("taskId")).toString())
             + el("taskType", QString::fromLatin1(t.value(QStringLiteral("type")).toString()
                                                       == QLatin1String("mp4") ? "mp4" : "jpeg"))
             + "</taskInfo>";
    }
    return wrap(b + "</TlpsTasks></backupTlpsInfo>");
}

// Which the host copy fills, the cmd-199 host <timelapse>. No "listed" flag
// is read.
bool timelapseExportSupported(const QHash<QString, int> *a)
{
    if (!a)
        return false;
    for (auto it = a->constBegin(); it != a->constEnd(); ++it)
        if (it.key().compare(QLatin1String("timelapse"), Qt::CaseInsensitive) == 0)
            return it.value() & 0x4;
    return false;
}

// <timelapseTaskDel version="1.1">, <uid/> when not empty, <id/>.
QByteArray buildTimelapseTaskDelete(const QString &uid, const QString &taskId)
{
    QByteArray b = "<timelapseTaskDel version=\"1.1\">";
    if (!uid.isEmpty())
        b += el("uid", uid);
    return wrap(b + el("id", taskId) + "</timelapseTaskDel>");
}

// <timelapseFileDel version="1.1"><taskType/> then an <item><id/></item> per
// file, at most 40.
QByteArray buildTimelapseFileDelete(bool mp4, const QStringList &ids)
{
    QByteArray b = "<timelapseFileDel version=\"1.1\">"
                   + el("taskType", QString::fromLatin1(mp4 ? "mp4" : "jpeg"));
    for (int i = 0; i < ids.size() && i < 40; ++i)
        b += "<item>" + el("id", ids.at(i)) + "</item>";
    return wrap(b + "</timelapseFileDel>");
}

// 508: <RecDecKey version="1.1"><key/><fileName/><type/>. key =
// base64(SHA-256 of the password).
QByteArray buildRecDecKey(const QString &password, const QString &fileName, int type)
{
    const QByteArray key =
        QCryptographicHash::hash(password.toUtf8(), QCryptographicHash::Sha256).toBase64();
    return wrap("<RecDecKey version=\"1.1\">" + el("key", QString::fromLatin1(key))
                + el("fileName", fileName) + el("type", type) + "</RecDecKey>");
}

// A 431 reply: the file is encrypted with another key. The prompt is shown
// and the password asked for.
QVariantMap parseRecordPrompt(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"RecordPrompt", &n))
        return {};
    return {{QStringLiteral("fileName"), n.str(u"fileName")},
            {QStringLiteral("prompt"), n.str(u"prompt")}};
}

QByteArray buildStorageInit(int, const QVariantMap &v)
{
    QByteArray list = "<HddInitList version=\"1.1\">";
    for (const QVariant &it : v.value(QStringLiteral("init")).toList()) {
        const QVariantMap d = it.toMap();
        const QString type = d.value(QStringLiteral("storageType")).toString();
        list += "<HddInit>" + el("initId", d.value(QStringLiteral("number")).toInt());
        if (type == QLatin1String("hardDisk"))
            list += el("type", 0);
        else if (type == QLatin1String("sdCard"))
            list += el("type", 1);
        list += "</HddInit>";
    }
    list += "</HddInitList>";
    return wrap("<formatExpandCfg>" + el("time", 0) + "</formatExpandCfg>" + list);
}

QVariantMap storageRange(const QHash<QString, int> *a)
{
    const QString mode = QStringLiteral("storagemode");
    const int type = a ? a->value(kDeviceTypeKey) : 0;
    const bool sdInfo = a && a->value(kSdCardKey) != 0;
    bool hdd = false, sd = false, noReboot = false;
    if (a && a->contains(mode)) {
        const int bits = a->value(mode);
        hdd = bits & 1;
        sd = bits & 2;
        noReboot = bits & 4;
    } else {
        hdd = type == 1 || type == 3 || type == 5 || (type == 8 && !sdInfo);
        const bool camera = type == 2 || type == 4 || type == 6 || type == 7 || type == 10 || type == 12;
        sd = (camera && (sdInfo || (a && a->value(kDiskNumKey) > 0))) || (type == 8 && sdInfo);
    }
    QStringList types{QStringLiteral("unknown")};
    if (hdd)
        types << QStringLiteral("hardDisk");
    if (sd)
        types << QStringLiteral("sdCard");
    // The host <reboot> when listed, else every device that isn't a battery
    // one (host <battery>).
    const bool reboot = a && a->contains(QStringLiteral("reboot")) ? a->value(QStringLiteral("reboot")) != 0
                                                                   : !(a && a->value(QStringLiteral("battery")) > 0);
    // Cmd-199 host <nasVersion> bits 5 and 7.
    const int nas = a ? a->value(QStringLiteral("nasVersion")) : 0;
    return {{QStringLiteral("supported"), hdd || sd},
            {QStringLiteral("storageType"), types},
            {QStringLiteral("supportHomehub"), (nas & 0x20) != 0},
            {QStringLiteral("supportHomehubMini"), (nas & 0x80) != 0},
            // ability.recordBackUp.
            {QStringLiteral("recordBackUp"), recordBackupSupported(a)},
            {QStringLiteral("exportTimelapseFiles"), timelapseExportSupported(a)},
            {QStringLiteral("supportSdCardFormatWithoutReboot"), noReboot},
            {QStringLiteral("reboot"), reboot},
            {QStringLiteral("deviceType"), type}};
}

QHash<QString, int> parseUserAbility(const QByteArray &xml)
{
    // <AbilityInfo><network><subModule><abilityValue>port_rw, ptop_rw, …
    // Device-wide entries as "@user.<module>.<name>"; a channel's as
    // "@user.<ch>.<module>.<name>".
    QHash<QString, int> out;
    QXmlStreamReader r(xml);
    QString module, value;
    bool inAbility = false;
    int channel = -1;
    int depth = 0;
    while (!r.atEnd()) {
        const auto tok = r.readNext();
        if (tok == QXmlStreamReader::StartElement) {
            ++depth;
            const QString n = r.name().toString();
            if (n == QLatin1String("AbilityInfo"))
                inAbility = true;
            else if (inAbility && depth == 3 && n != QLatin1String("userName"))
                module = n;
            else if (n == QLatin1String("subModule")) {
                channel = -1;
                value.clear();
            } else if (n == QLatin1String("channelId")) {
                bool ok = false;
                const int c = r.readElementText().trimmed().toInt(&ok);
                channel = ok && c >= 0 ? c : -2;
                --depth;
            } else if (n == QLatin1String("abilityValue"))
                value = r.readElementText(), --depth;
        } else if (tok == QXmlStreamReader::EndElement) {
            if (r.name() == QLatin1String("subModule") && channel != -2 && !module.isEmpty()) {
                const QString prefix = channel < 0 ? QStringLiteral("@user.%1.").arg(module)
                                                   : QStringLiteral("@user.%1.%2.").arg(channel).arg(module);
                for (const QString &item : value.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
                    const QString t = item.trimmed();
                    const qsizetype us = t.lastIndexOf(QLatin1Char('_'));
                    if (us > 0)
                        out.insert(prefix + t.left(us), 1);
                }
            }
            --depth;
        }
    }
    return out;
}

void addUserAbility(QHash<QString, int> &ability, const QHash<QString, int> &user, int channel)
{
    const QString own = QStringLiteral("@user.%1.").arg(channel);
    for (auto it = user.cbegin(); it != user.cend(); ++it) {
        if (it.key().size() > 6 && it.key().at(6).isDigit()) {
            if (channel >= 0 && it.key().startsWith(own))
                ability.insert(QStringLiteral("@user.chn.") + it.key().mid(own.size()), it.value());
        } else {
            ability.insert(it.key(), it.value());
        }
    }
}

QByteArray userAbilityExtension(const QString &userName)
{
    // The <Extension> sent with cmd 151.
    return "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<Extension version=\"1.1\">\n"
           + el("userName", userName) + "\n<token>system, network, alarm, record, video, image</token>\n"
           + "</Extension>\n";
}
} // namespace rl::bcfeatures
