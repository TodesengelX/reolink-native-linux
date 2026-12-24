// Device Info's version rows and Diagnostics over Baichuan.
#include "BaichuanFeatures.h"
#include "BaichuanFeaturesInternal.h"

#include <QDate>

namespace rl::bcfeatures {
namespace detail {
int abilityValue(const QHash<QString, int> *a, QLatin1String key);
}
using namespace detail;

namespace {
// Tests fileTypeRange bits 0..4 the same way.
const char *const kLogTypes[] = {"dbg", "runtime", "opr", "stat", "system"};
} // namespace

QStringList logFileTypeNames(int bits)
{
    QStringList out;
    for (int i = 0; i < 5; ++i)
        if (bits & (1 << i))
            out << QString::fromLatin1(kLogTypes[i]);
    return out;
}

int logFileTypeBits(const QStringList &names)
{
    int bits = 0;
    for (int i = 0; i < 5; ++i)
        if (names.contains(QLatin1String(kLogTypes[i])))
            bits |= 1 << i;
    return bits;
}

// cmd 848 <logFileCfg>: <enable/>, <fileTypeRange/> (the type bits) and
// <moduleExceptionList> with up to 8 <moduleException> strings (32 bytes
// each). Only checks the list for "storageMediaAbnormal".
QVariantMap parseLogFileCfg(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"logFileCfg", &n))
        return {};
    QStringList modules;
    if (const Node *list = n.child(u"moduleExceptionList"))
        for (const Node &c : list->children)
            if (c.name.compare(QLatin1String("moduleException"), Qt::CaseInsensitive) == 0 && modules.size() < 8)
                modules << c.text.trimmed();
    return {{QStringLiteral("enable"), n.num(u"enable") != 0},
            {QStringLiteral("fileTypeRange"), logFileTypeNames(int(n.num(u"fileTypeRange")))},
            {QStringLiteral("moduleExceptionList"), modules}};
}

// cmd 849: <logFileCfg version="1.1"> <enable/></logFileCfg>, the only field
// written.
QByteArray buildLogFileCfg(int, const QVariantMap &v)
{
    return wrap("<logFileCfg version=\"1.1\">" + el("enable", qint64(v.value(QStringLiteral("enable")).toBool() ? 1 : 0))
                + "</logFileCfg>");
}

// Block, the cmd-199 <logFileVersion> of the host (-1) or the channel. The
// same tag's bit 0.
bool logFileCfgSupported(const QHash<QString, int> *a)
{
    return (abilityValue(a, QLatin1String("logFileVersion")) & 2) != 0;
}

QVariantMap logFileCfgRange(const QHash<QString, int> *a)
{
    return {{QStringLiteral("exportLogFile"), (abilityValue(a, QLatin1String("logFileVersion")) & 1) != 0}};
}

// cmd 633 request: <logFileList version="1.1">
// <year/><month/><startDay/><endDay/><type/> (the type bits).
QByteArray logFileListBody(int year, int month, int startDay, int endDay, int typeBits)
{
    return wrap("<logFileList version=\"1.1\">" + el("year", year) + el("month", month) + el("startDay", startDay)
                + el("endDay", endDay) + el("type", typeBits) + "</logFileList>");
}

QVariantList parseLogFileList(const QByteArray &xml)
{
    QVariantList out;
    Node n;
    if (!parseTree(xml, u"logFileList", &n))
        return out;
    for (const Node &c : n.children) {
        if (c.name.compare(QLatin1String("logFile"), Qt::CaseInsensitive) != 0)
            continue;
        const QStringList type = logFileTypeNames(int(c.num(u"fileType")));
        out << QVariantMap{{QStringLiteral("filePath"), c.str(u"fileName")},
                           {QStringLiteral("fileSize"), c.num(u"fileSize")},
                           {QStringLiteral("fileType"), type.isEmpty() ? QString() : type.first()}};
    }
    return out;
}

// Today and the 7 days before, one request per month (startDay..endDay within
// it).
QList<QVariantMap> logSearchRanges(const QDate &today)
{
    QList<QVariantMap> out;
    for (int i = 0; i <= 7; ++i) {
        const QDate d = today.addDays(-i);
        bool merged = false;
        for (QVariantMap &r : out) {
            if (r.value(QStringLiteral("year")).toInt() == d.year() && r.value(QStringLiteral("month")).toInt() == d.month()) {
                if (d.day() < r.value(QStringLiteral("startDay")).toInt())
                    r.insert(QStringLiteral("startDay"), d.day());
                merged = true;
            }
        }
        if (!merged)
            out << QVariantMap{{QStringLiteral("year"), d.year()},
                               {QStringLiteral("month"), d.month()},
                               {QStringLiteral("startDay"), d.day()},
                               {QStringLiteral("endDay"), d.day()}};
    }
    return out;
}

// cmd 634 request: <logFileList version="1.1"><logFile><fileName/>
// </logFile></logFileList>. The device answers an XML 200, then the file in
// binary replies (201 ends).
QByteArray logFileExportBody(const QString &filePath)
{
    return wrap("<logFileList version=\"1.1\"><logFile>" + el("fileName", filePath) + "</logFile></logFileList>");
}

QVariantMap channelVersionRange(const QHash<QString, int> *a)
{
    const bool hub = a && a->value(kDeviceTypeKey) == 13;
    const int ai = hub ? abilityValue(a, QLatin1String("host.aiUpdateAbility"))
                       : abilityValue(a, QLatin1String("aiUpdateAbility"));
    return {{QStringLiteral("aiUpdate"), (ai & 1) != 0}};
}

// ---- Network Information rows (IP 8192, MAC, ICCID, IMEI) -----------------

// The host's <wifi>; wifiCfg is read only then.
bool wifiInfoSupported(const QHash<QString, int> *a)
{
    return abilityValue(a, QLatin1String("wifi")) != 0;
}

// cmd 116 <Wifi>: the row shows wifiInfo.ssid (hidden when empty) and the
// signal icon's protocol.
QVariantMap parseWifiInfo(const QByteArray &xml)
{
    if (!xml.contains("<Wifi"))
        return {};
    return {{QStringLiteral("ssid"), firstLeaf(xml, QLatin1String("ssid"))},
            {QStringLiteral("protocol"), firstLeaf(xml, QLatin1String("protocol"))}};
}

// cmd 115 <WifiSignal><signal/>. Below -80 1, below -70 2, below -50 3, else
// 4; isWiredConnect = signal 100.
QVariantMap parseWifiSignal(const QByteArray &xml)
{
    if (!xml.contains("<WifiSignal"))
        return {};
    const int signal = leafInt(xml, QLatin1String("signal"));
    const int level = signal < -80 ? 1 : signal < -70 ? 2 : signal < -50 ? 3 : 4;
    return {{QStringLiteral("signal"), signal},
            {QStringLiteral("level"), level},
            {QStringLiteral("isWiredConnect"), signal == 100}};
}

bool simInfoSupported(const QHash<QString, int> *a)
{
    return (abilityValue(a, QLatin1String("mobComVersion")) & 2) != 0;
}

// cmd 257: <phoneNumber/><iccid/><imei/>, reported as phoneNum / ICCID /
// IMEI.
QVariantMap parseSimInfo(const QByteArray &xml)
{
    if (!xml.contains("<iccid") && !xml.contains("<imei"))
        return {};
    return {{QStringLiteral("ICCID"), firstLeaf(xml, QLatin1String("iccid"))},
            {QStringLiteral("IMEI"), firstLeaf(xml, QLatin1String("imei"))},
            {QStringLiteral("phoneNum"), firstLeaf(xml, QLatin1String("phoneNumber"))}};
}

} // namespace rl::bcfeatures
