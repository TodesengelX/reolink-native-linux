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

// ---- Email (cmd 42 read, 43 write; host scope) ----------------------------
//  <attachment> (int) and <attachmentType> (none 0, picture 1, video 2) fill
//  the same field, the later one winning; <textType> mustBeText 0, withText
//  1, withoutText 2; <emailLoginType> password 0, oauth2 1;
//  <senderMaxLen>/<loginUserMaxLen>/<pwdMaxLen> are the field limits (127
//  when absent or < 1).
//  * the writer sends, in order: <Email
//    version="1.1"><smtpServer/><anonymous/><loginUser/><userName/>
//    <password/><address1/><address2/><address3/><smtpPort/><sendNickname/>
//    then none:
//    <attachment>0</attachment><attachmentType>none</attachmentType>,
//    picture:
//    <attachment>1</attachment><attachmentType>picture</attachmentType>,
//    video: <attachmentType>video</attachmentType> alone; then <textType>
//    (withText|withoutText) only when the reply carried withText or
//    withoutText; then <ssl/><interval/><emailLoginType>password|oauth2.
//  * the content choices (range.attachment): the reply's <emailAttachAbility>
//    bits when non-zero, else 0x19 when <emailAttachType> is 0 (or absent)
//    and 0x09 otherwise, plus 0x02 when the reply carried
//    withText/withoutText. Bits: textOnly, picOnly, videoOnly, picAndText,
//    videoAndText.
//  * the current choice: with withoutText, picture -> picOnly and video ->
//    videoOnly (none has no choice); otherwise none -> textOnly, picture ->
//    picAndText, video -> videoAndText. Writing a choice sets the attachment
//    type and withText (textOnly) or withoutText (…Only). Sender.address is
//    <userName>, the custom login name sender.userName is <loginUser>,
//    nickName is <sendNickname>.
namespace detail {
const char *const kEmailContents[] = {"textOnly", "picOnly", "videoOnly", "picAndText", "videoAndText"};
const char *const kAttachTypes[] = {"none", "picture", "video"};

QString emailContentFor(int attachmentType, bool hasTextType, const QString &textType)
{
    if (hasTextType && textType == QLatin1String("withoutText")) {
        if (attachmentType == 1)
            return QStringLiteral("picOnly");
        if (attachmentType == 2)
            return QStringLiteral("videoOnly");
        return {};
    }
    if (attachmentType == 0)
        return QStringLiteral("textOnly");
    if (attachmentType == 1)
        return QStringLiteral("picAndText");
    if (attachmentType == 2)
        return QStringLiteral("videoAndText");
    return {};
}
} // namespace detail

QVariantMap parseEmail(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"Email", &n))
        return {};
    int attachment = 0, textCode = 0, loginType = 0;
    QString textType;
    for (const Node &c : n.children) {
        const QString v = c.text.trimmed();
        if (c.name.compare(QLatin1String("attachment"), Qt::CaseInsensitive) == 0) {
            bool ok = false;
            const int i = v.toInt(&ok);
            if (ok)
                attachment = i;
        } else if (c.name.compare(QLatin1String("attachmentType"), Qt::CaseInsensitive) == 0) {
            for (int i = 0; i < 3; ++i)
                if (v.compare(QLatin1String(kAttachTypes[i]), Qt::CaseInsensitive) == 0)
                    attachment = i;
        } else if (c.name.compare(QLatin1String("textType"), Qt::CaseInsensitive) == 0) {
            if (v == QLatin1String("mustBeText"))
                textCode = 0, textType = v;
            else if (v == QLatin1String("withText"))
                textCode = 1, textType = v;
            else if (v == QLatin1String("withoutText"))
                textCode = 2, textType = v;
        } else if (c.name.compare(QLatin1String("emailLoginType"), Qt::CaseInsensitive) == 0) {
            if (v.compare(QLatin1String("password"), Qt::CaseInsensitive) == 0)
                loginType = 0;
            else if (v.compare(QLatin1String("oauth2"), Qt::CaseInsensitive) == 0)
                loginType = 1;
        }
    }
    const bool hasTextType = textCode == 1 || textCode == 2;
    auto maxLen = [&](QStringView tag) {
        const qint64 v = n.num(tag, 0);
        return v < 1 ? 127 : int(v);
    };

    QVariantMap m;
    for (const char *k : {"smtpServer", "loginUser", "userName", "password", "address1", "address2",
                          "address3", "sendNickname"})
        m.insert(QString::fromLatin1(k), n.str(QString::fromLatin1(k)));
    m.insert(QStringLiteral("anonymous"), n.num(u"anonymous") != 0);
    m.insert(QStringLiteral("smtpPort"), int(n.num(u"smtpPort")));
    m.insert(QStringLiteral("ssl"), n.num(u"ssl") != 0);
    m.insert(QStringLiteral("interval"), int(n.num(u"interval")));
    m.insert(QStringLiteral("attachmentType"), attachment);
    m.insert(QStringLiteral("textType"), textType);
    m.insert(QStringLiteral("hasTextType"), hasTextType);
    m.insert(QStringLiteral("loginType"), loginType == 1 ? QStringLiteral("oauth2") : QStringLiteral("password"));
    m.insert(QStringLiteral("senderMaxLen"), maxLen(u"senderMaxLen"));
    m.insert(QStringLiteral("loginUserMaxLen"), maxLen(u"loginUserMaxLen"));
    m.insert(QStringLiteral("pwdMaxLen"), maxLen(u"pwdMaxLen"));
    // Zeroes the struct, then sets delayEnable to -1; the rest are plain
    // ints.
    m.insert(QStringLiteral("delay"), int(n.num(u"delay")));
    m.insert(QStringLiteral("delayEnable"), int(n.num(u"delayEnable", -1)));
    m.insert(QStringLiteral("picStreamType"), int(n.num(u"picStreamType")));
    m.insert(QStringLiteral("videoStreamType"), int(n.num(u"videoStreamType")));

    quint32 mask = quint32(n.num(u"emailAttachAbility"));
    if (mask == 0) {
        mask = n.num(u"emailAttachType") == 0 ? 0x19u : 0x09u;
        if (hasTextType)
            mask |= 0x2u;
    }
    QStringList contents;
    for (int b = 0; b < 5; ++b)
        if (mask & (1u << b))
            contents << QString::fromLatin1(kEmailContents[b]);
    m.insert(QStringLiteral("contents"), contents);
    m.insert(QStringLiteral("content"), emailContentFor(attachment, hasTextType, textType));
    return m;
}

namespace detail {
// The fields both email writers share, up to <textType>.
QByteArray emailHead(const QVariantMap &v)
{
    int attachment = v.value(QStringLiteral("attachmentType")).toInt();
    QString textType = v.value(QStringLiteral("textType")).toString();
    const QString content = v.value(QStringLiteral("content")).toString();
    if (!content.isEmpty()) {
        const bool only = content.endsWith(QLatin1String("Only")) && content != QLatin1String("textOnly");
        attachment = content.startsWith(QLatin1String("pic")) ? 1 : content.startsWith(QLatin1String("video")) ? 2 : 0;
        textType = only ? QStringLiteral("withoutText") : QStringLiteral("withText");
    }
    QByteArray x = "<Email version=\"1.1\">";
    x += el("smtpServer", v.value(QStringLiteral("smtpServer")).toString());
    x += el("anonymous", v.value(QStringLiteral("anonymous")).toBool() ? 1 : 0);
    x += el("loginUser", v.value(QStringLiteral("loginUser")).toString());
    x += el("userName", v.value(QStringLiteral("userName")).toString());
    x += el("password", v.value(QStringLiteral("password")).toString());
    x += el("address1", v.value(QStringLiteral("address1")).toString());
    x += el("address2", v.value(QStringLiteral("address2")).toString());
    x += el("address3", v.value(QStringLiteral("address3")).toString());
    x += el("smtpPort", v.value(QStringLiteral("smtpPort")).toInt());
    x += el("sendNickname", v.value(QStringLiteral("sendNickname")).toString());
    if (attachment == 0)
        x += el("attachment", 0) + "<attachmentType>none</attachmentType>";
    else if (attachment == 1)
        x += el("attachment", 1) + "<attachmentType>picture</attachmentType>";
    else if (attachment == 2)
        x += "<attachmentType>video</attachmentType>";
    if (v.value(QStringLiteral("hasTextType")).toBool())
        x += el("textType", textType == QLatin1String("withText") ? QStringLiteral("withText")
                                                                  : QStringLiteral("withoutText"));
    return x;
}

QByteArray emailLoginType(const QVariantMap &v)
{
    return el("emailLoginType", v.value(QStringLiteral("loginType")).toString() == QLatin1String("oauth2")
                                    ? QStringLiteral("oauth2") : QStringLiteral("password"));
}
} // namespace detail

// The save: the shared head, then <emailLoginType/><ssl/><interval/>,
// <delay/> and <delayEnable/> unless delayEnable is -1 (the reply had none),
// then <picStreamType/> and <videoStreamType/> unless -1.
QByteArray buildEmail(int, const QVariantMap &v)
{
    QByteArray x = emailHead(v);
    x += emailLoginType(v);
    x += el("ssl", v.value(QStringLiteral("ssl")).toBool() ? 1 : 0);
    x += el("interval", v.value(QStringLiteral("interval")).toInt());
    const int delayEnable = v.value(QStringLiteral("delayEnable"), -1).toInt();
    if (delayEnable != -1) {
        x += el("delay", v.value(QStringLiteral("delay")).toInt());
        x += el("delayEnable", delayEnable);
    }
    for (const char *k : {"picStreamType", "videoStreamType"}) {
        const int t = v.value(QString::fromLatin1(k)).toInt();
        if (t != -1)
            x += el(k, t);
    }
    x += "</Email>";
    return wrap(x);
}

// The test (cmd 141): the shared head, then <ssl/>
// <interval/><emailLoginType/>; no delay or stream types.
QByteArray buildEmailTest(const QVariantMap &v)
{
    QByteArray x = emailHead(v);
    x += el("ssl", v.value(QStringLiteral("ssl")).toBool() ? 1 : 0);
    x += el("interval", v.value(QStringLiteral("interval")).toInt());
    x += emailLoginType(v);
    x += "</Email>";
    return wrap(x);
}

namespace detail {
// The text of the first <tag> anywhere in a reply; null when absent.
QString firstLeaf(const QByteArray &xml, QLatin1String tag)
{
    QXmlStreamReader r(xml);
    while (!r.atEnd())
        if (r.readNext() == QXmlStreamReader::StartElement && r.name() == tag)
            return r.readElementText(QXmlStreamReader::SkipChildElements).trimmed();
    return {};
}

int leafInt(const QByteArray &xml, QLatin1String tag)
{
    bool ok = false;
    const int v = firstLeaf(xml, tag).toInt(&ok);
    return ok ? v : -1;
}
} // namespace detail

// -1: not in the reply.
QVariantMap parseEmailTest(const QByteArray &xml)
{
    return {{QStringLiteral("code"), leafInt(xml, QLatin1String("rspCode"))},
            {QStringLiteral("smtpRsp"), leafInt(xml, QLatin1String("errCode"))}};
}

int deviceTypeCode(const QString &type)
{
    // The login DeviceInfo's words, in order.
    static const char *const kTypes[] = {"dvr", "ipc", "nvr", "wifi_ipc", "wifi_nvr", "nxp_ipc",
                                         "wifi_solo_ipc", "base", "smart_plug", "smart_bell",
                                         "light", "fisheye_ipc", "homehub", "repeater"};
    for (int i = 0; i < 14; ++i)
        if (type.compare(QLatin1String(kTypes[i]), Qt::CaseInsensitive) == 0)
            return i + 1;
    return 0;
}

bool emailSupported(const QHash<QString, int> *a)
{
    return !a || a->value(kDeviceTypeKey) != 4;
}

// Bit 1 nickname, bit 5 custom login name, bit 6 anonymous login; the
// interval is bit 3 when bit 2 is set, else off on a Wi-Fi camera and on a
// battery device (host <battery> > 0, which the LAN doesn't carry).
QVariantMap emailRange(const QHash<QString, int> *a)
{
    const quint32 ver = a ? quint32(a->value(QStringLiteral("emailVersion"))) : 0;
    bool interval;
    if (ver & 0x4u)
        interval = (ver >> 3) & 1u;
    else
        interval = !(a && a->value(kDeviceTypeKey) == 4) && !(a && a->value(QStringLiteral("battery")) > 0);
    QVariantMap r;
    r.insert(QStringLiteral("nickName"), bool((ver >> 1) & 1u));
    r.insert(QStringLiteral("userName"), bool((ver >> 5) & 1u));
    r.insert(QStringLiteral("anonymous"), bool((ver >> 6) & 1u));
    r.insert(QStringLiteral("interval"), interval);
    r.insert(QStringLiteral("batteryDevice"), a && a->value(kBatteryDeviceKey) > 0);
    // The email interval choices, seconds.
    r.insert(QStringLiteral("intervals"), QVariantList{30, 60, 300, 600, 1800});
    return r;
}

// ---- FTP (cmd 68 read, 69 write; host scope) ------------------------------
//  <fileLen>, <streamType>, <intervals>, <picPolicy>, <videoPolicy>,
//  <picWidth>, <picHeight> and <picIntervals> are -1 when absent; <nonymous>
//  is the anonymous flag (sic); <mode> keeps 1 and 2, anything else is 0;
//  <picType> is capped at 3; <autoDir> above 2 is dropped (0); a
//  <periodicClipCfg> block turns on <clipIntervalSec>; <videoDelayList> lists
//  the video intervals (default 15, 30, 60, 300, 600, 1800), the picture
//  intervals are always 2, 5, 10, 15, 30, 60, 300, 600, 1800;
//  <pwdMaxLen>/<userMaxLen> under 31 count as 31.
//  * the writer sends, in order: <Ftp version="1.1">
//    <server/><port/><nonymous/><remoteDir/><userName/><password/>[<fileLen/>
//    unless -1]<streamType/><intervals/><bNameEncrypt>1</bNameEncrypt>
//    <picPolicy/><picHeight/><picWidth/><videoPolicy/><onlyFtps/><picName/>
//    <videoName/><picType/><batteryStreamType/><batteryProlongTime/>
//    [<periodicClipCfg><clipIntervalSec/></periodicClipCfg> when on]
//    [<picIntervals/> unless -1]<mode/><autoDir/>.
//  streamType is upload + video resolution: 0-2 video&image, 3 image, 4-6
//  video, the offset being clear, fluent, balanced; transportMode
//  auto/port/pasv is <mode> (shown only when the reply has one); subDirFormat
//  close/YYYY-MM-DD/YYYY-MM is <autoDir>; overWrite close/single/swap is
//  <videoPolicy> (video) and <picPolicy> (picture).
namespace detail {
const char *const kFtpModes[] = {"auto", "port", "pasv"};
const char *const kFtpSubDirs[] = {"close", "YYYY-MM-DD", "YYYY-MM"};
const char *const kFtpOverwrite[] = {"close", "single", "swap"};
const char *const kFtpVideoRes[] = {"clear", "fluent", "balanced"};
const char *const kFtpPicRes[] = {"clear", "standard", "fluent", "custom"};

int indexIn(const char *const *table, int n, const QString &v)
{
    for (int i = 0; i < n; ++i)
        if (v == QLatin1String(table[i]))
            return i;
    return -1;
}

QVariantList intList(const Node *list)
{
    QVariantList out;
    if (list)
        for (const Node &c : list->children) {
            bool ok = false;
            const int v = c.text.trimmed().toInt(&ok);
            if (ok && out.size() < 15)
                out << v;
        }
    return out;
}
} // namespace detail

QVariantMap parseFtp(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"Ftp", &n))
        return {};
    QVariantMap m;
    for (const char *k : {"server", "remoteDir", "userName", "password", "picName", "videoName"})
        m.insert(QString::fromLatin1(k), n.str(QString::fromLatin1(k)));
    m.insert(QStringLiteral("port"), int(n.num(u"port")));
    m.insert(QStringLiteral("anonymous"), n.num(u"nonymous") != 0);
    for (const char *k : {"fileLen", "streamType", "intervals", "picPolicy", "videoPolicy", "picWidth",
                          "picHeight", "picIntervals"})
        m.insert(QString::fromLatin1(k), int(n.num(QString::fromLatin1(k), -1)));
    m.insert(QStringLiteral("onlyFtps"), n.num(u"onlyFtps") != 0);
    m.insert(QStringLiteral("supportTest"), n.num(u"supportTest") != 0);
    const int pt = int(n.num(u"picType"));
    m.insert(QStringLiteral("picType"), pt < 0 || pt > 3 ? 3 : pt);
    const int ad = int(n.num(u"autoDir"));
    m.insert(QStringLiteral("autoDir"), ad >= 0 && ad <= 2 ? ad : 0);
    const bool hasMode = n.child(u"mode") != nullptr;
    const int mode = int(n.num(u"mode"));
    m.insert(QStringLiteral("hasMode"), hasMode);
    m.insert(QStringLiteral("mode"), mode == 1 || mode == 2 ? mode : 0);
    m.insert(QStringLiteral("batteryStreamType"), int(n.num(u"batteryStreamType")));
    m.insert(QStringLiteral("batteryProlongTime"), int(n.num(u"batteryProlongTime")));
    const Node *clip = n.child(u"periodicClipCfg");
    m.insert(QStringLiteral("periodicClip"), clip != nullptr);
    m.insert(QStringLiteral("clipIntervalSec"), clip ? int(clip->num(u"clipIntervalSec")) : 0);
    auto atLeast31 = [&](QStringView tag) { const qint64 v = n.num(tag); return v <= 30 ? 31 : int(v); };
    m.insert(QStringLiteral("pwdMaxLen"), atLeast31(u"pwdMaxLen"));
    m.insert(QStringLiteral("userMaxLen"), atLeast31(u"userMaxLen"));

    QVariantList videoIntervals = intList(n.child(u"videoDelayList"));
    if (videoIntervals.isEmpty())
        videoIntervals = {15, 30, 60, 300, 600, 1800};
    m.insert(QStringLiteral("videoIntervals"), videoIntervals);
    m.insert(QStringLiteral("picIntervalList"), QVariantList{2, 5, 10, 15, 30, 60, 300, 600, 1800});

    // The names of the encoded fields.
    const int st = m.value(QStringLiteral("streamType")).toInt();
    m.insert(QStringLiteral("upload"), st >= 0 && st < 3 ? QStringLiteral("video&image")
                                       : st == 3            ? QStringLiteral("image")
                                       : st >= 4 && st <= 6 ? QStringLiteral("video")
                                                            : QString());
    m.insert(QStringLiteral("resolution"),
             st >= 0 && st <= 6 && st != 3 ? QString::fromLatin1(kFtpVideoRes[st > 3 ? st - 4 : st])
                                           : QString());
    m.insert(QStringLiteral("transportMode"), QString::fromLatin1(kFtpModes[m.value(QStringLiteral("mode")).toInt()]));
    m.insert(QStringLiteral("subDirFormat"), QString::fromLatin1(kFtpSubDirs[m.value(QStringLiteral("autoDir")).toInt()]));
    const int vp = m.value(QStringLiteral("videoPolicy")).toInt(), pp = m.value(QStringLiteral("picPolicy")).toInt();
    m.insert(QStringLiteral("overWrite"), vp >= 0 && vp <= 2 ? QString::fromLatin1(kFtpOverwrite[vp]) : QString());
    m.insert(QStringLiteral("picOverWrite"), pp >= 0 && pp <= 2 ? QString::fromLatin1(kFtpOverwrite[pp]) : QString());
    m.insert(QStringLiteral("picResolution"), QString::fromLatin1(kFtpPicRes[m.value(QStringLiteral("picType")).toInt()]));
    return m;
}

namespace detail {
QByteArray ftpBody(const QVariantMap &in, bool test)
{
    QVariantMap v = in;
    // These names win over the raw fields they encode.
    const QString upload = v.value(QStringLiteral("upload")).toString();
    if (!upload.isEmpty()) {
        const int res = qMax(0, indexIn(kFtpVideoRes, 3, v.value(QStringLiteral("resolution")).toString()));
        v[QStringLiteral("streamType")] = upload == QLatin1String("image") ? 3
                                          : upload == QLatin1String("video") ? 4 + res
                                                                             : res;
    }
    auto fromTable = [&](const char *key, const char *raw, const char *const *table, int n) {
        const int i = indexIn(table, n, v.value(QString::fromLatin1(key)).toString());
        if (i >= 0)
            v[QString::fromLatin1(raw)] = i;
    };
    fromTable("transportMode", "mode", kFtpModes, 3);
    fromTable("subDirFormat", "autoDir", kFtpSubDirs, 3);
    fromTable("overWrite", "videoPolicy", kFtpOverwrite, 3);
    fromTable("picOverWrite", "picPolicy", kFtpOverwrite, 3);
    fromTable("picResolution", "picType", kFtpPicRes, 4);
    auto i = [&](const char *k, int def = 0) { return v.value(QString::fromLatin1(k), def).toInt(); };
    auto t = [&](const char *k) { return v.value(QString::fromLatin1(k)).toString(); };

    QByteArray x = "<Ftp version=\"1.1\">";
    x += el("server", t("server"));
    x += el("port", i("port"));
    x += el("nonymous", v.value(QStringLiteral("anonymous")).toBool() ? 1 : 0);
    x += el("remoteDir", t("remoteDir"));
    x += el("userName", t("userName"));
    x += el("password", t("password"));
    if (i("fileLen", -1) != -1)
        x += el("fileLen", i("fileLen"));
    x += el("streamType", i("streamType", -1));
    x += el("intervals", i("intervals", -1));
    x += el("bNameEncrypt", 1);
    x += el("picPolicy", i("picPolicy", -1));
    x += el("picHeight", i("picHeight", -1));
    x += el("picWidth", i("picWidth", -1));
    x += el("videoPolicy", i("videoPolicy", -1));
    x += el("onlyFtps", v.value(QStringLiteral("onlyFtps")).toBool() ? 1 : 0);
    x += el("picName", t("picName"));
    x += el("videoName", t("videoName"));
    x += el("picType", i("picType"));
    if (!test) {
        x += el("batteryStreamType", i("batteryStreamType"));
        x += el("batteryProlongTime", i("batteryProlongTime"));
    }
    if (!test && v.value(QStringLiteral("periodicClip")).toBool())
        x += "<periodicClipCfg>" + el("clipIntervalSec", i("clipIntervalSec")) + "</periodicClipCfg>";
    if (i("picIntervals", -1) != -1)
        x += el("picIntervals", i("picIntervals"));
    const int mode = i("mode");
    x += el("mode", mode == 1 || mode == 2 ? mode : 0);
    x += el("autoDir", i("autoDir"));
    x += "</Ftp>";
    return wrap(x);
}
} // namespace detail

QByteArray buildFtp(int, const QVariantMap &v)
{
    return ftpBody(v, false);
}

// The test (cmd 194): the cmd-69 body without <batteryStreamType>,
// <batteryProlongTime> and <periodicClipCfg>.
QByteArray buildFtpTest(const QVariantMap &v)
{
    return ftpBody(v, true);
}

// <rspCode> and <detail>; -1: not in the reply.
QVariantMap parseFtpTest(const QByteArray &xml)
{
    return {{QStringLiteral("code"), leafInt(xml, QLatin1String("rspCode"))},
            {QStringLiteral("detail"), firstLeaf(xml, QLatin1String("detail"))}};
}

namespace detail {
// * on the scope's cmd-199 <ftp> word: bit 14 set trusts the bits; otherwise
//   0 or a battery device (<battery> > 0) means none.
bool ftpGate(const QHash<QString, int> *a)
{
    const quint32 f = a ? quint32(a->value(QStringLiteral("ftp"))) : 0;
    if (f & (1u << 14))
        return true;
    return f != 0 && !(a && a->value(QStringLiteral("battery")) > 0);
}
bool ftpBit(const QHash<QString, int> *a, int bit)
{
    return ftpGate(a) && (quint32(a->value(QStringLiteral("ftp"))) >> bit) & 1u;
}
} // namespace detail

bool ftpSupported(const QHash<QString, int> *a)
{
    return ftpGate(a);
}

QVariantMap ftpRange(const QHash<QString, int> *a)
{
    QVariantMap r;
    r.insert(QStringLiteral("supportFtps"), ftpBit(a, 8));
    QStringList subDirs;
    if (ftpBit(a, 5)) {
        subDirs << QStringLiteral("close") << QStringLiteral("YYYY-MM-DD");
        if (ftpBit(a, 13))
            subDirs << QStringLiteral("YYYY-MM");
    }
    r.insert(QStringLiteral("subDirFormat"), subDirs);
    QStringList upload{QStringLiteral("video")};
    if (ftpGate(a) && !((quint32(a->value(QStringLiteral("ftp"))) >> 3) & 1u))
        upload << QStringLiteral("image") << QStringLiteral("video&image");
    r.insert(QStringLiteral("upload"), upload);
    QStringList res{QStringLiteral("clear")};
    if (ftpBit(a, 1))
        res << QStringLiteral("fluent");
    if (ftpBit(a, 2))
        res << QStringLiteral("balanced");
    r.insert(QStringLiteral("resolution"), res);
    QStringList vo{QStringLiteral("close")}, po{QStringLiteral("close")};
    if (ftpBit(a, 7))
        vo << QStringLiteral("single");
    if (ftpBit(a, 10))
        vo << QStringLiteral("swap");
    if (ftpBit(a, 6))
        po << QStringLiteral("single");
    if (ftpBit(a, 9))
        po << QStringLiteral("swap");
    r.insert(QStringLiteral("overWrite"), vo);
    r.insert(QStringLiteral("picOverWrite"), po);
    // Picture resolution: "clear" needs the channel's main-stream snapshot,
    // which a host-scope read has no channel for.
    QStringList pr;
    if (ftpBit(a, 2))
        pr << QStringLiteral("standard");
    if (ftpBit(a, 1))
        pr << QStringLiteral("fluent");
    if (ftpBit(a, 11))
        pr << QStringLiteral("custom");
    r.insert(QStringLiteral("picResolution"), pr);
    r.insert(QStringLiteral("supportResolutionConfig"), ftpBit(a, 12));
    r.insert(QStringLiteral("supportPeriodicClip"), a && (quint32(a->value(QStringLiteral("ftp"))) >> 15) & 1u);
    r.insert(QStringLiteral("supportTest"), a && a->value(QStringLiteral("ftpTest")) != 0);
    return r;
}

// ---- Buzzer (NVR main switch cmds 316/317, per-channel task 306/307) ------
// That function zeroes the struct, so the writer (field mask 0) sends both
// fields.
//   <BuzzerEnable version="1.1"><enable>{channel bitmask}</enable>
//   <mainSwitch>0|1</mainSwitch></BuzzerEnable> enable carries bit i for
//   channel i; what was read is sent back.

// EmailEnable (310/311) and FtpEnable (312/313) have the same shape and
// writer.
namespace detail {
QVariantMap parseMainSwitch(const QByteArray &xml, QStringView root)
{
    Node n;
    if (!parseTree(xml, root, &n))
        return {};
    QVariantMap v;
    v.insert(QStringLiteral("enable"), n.num(u"enable"));
    v.insert(QStringLiteral("mainSwitch"), n.num(u"mainSwitch") != 0);
    return v;
}

QByteArray buildMainSwitch(const char *root, const QVariantMap &v)
{
    QByteArray b = QByteArray("<") + root + " version=\"1.1\">";
    b += el("enable", v.value(QStringLiteral("enable")).toLongLong());
    b += el("mainSwitch", v.value(QStringLiteral("mainSwitch")).toBool() ? 1 : 0);
    b += QByteArray("</") + root + ">";
    return wrap(b);
}
} // namespace detail

QVariantMap parseBuzzerEnable(const QByteArray &xml) { return parseMainSwitch(xml, u"BuzzerEnable"); }
QByteArray buildBuzzerEnable(int, const QVariantMap &v) { return buildMainSwitch("BuzzerEnable", v); }
QVariantMap parseEmailEnable(const QByteArray &xml) { return parseMainSwitch(xml, u"EmailEnable"); }
QByteArray buildEmailEnable(int, const QVariantMap &v) { return buildMainSwitch("EmailEnable", v); }
QVariantMap parseFtpEnable(const QByteArray &xml) { return parseMainSwitch(xml, u"FtpEnable"); }
QByteArray buildFtpEnable(int, const QVariantMap &v) { return buildMainSwitch("FtpEnable", v); }

bool buzzerEnableSupported(const QHash<QString, int> *a)
{
    return a && (a->value(QStringLiteral("switchCtrl")) & 1);
}

// ---- Email motion track (cmds 520/521) ------------------------------------
// The camera email page's "Motion Track" cell opens a page with two switches:
// Motion Track (<enable>) and, while it is on, Motion Timestamp
// (<osdEnable>). Write: <body><aiSnapTlps version="1.1">
// <enable/><osdEnable/></aiSnapTlps></body>, channel in the header. Only the
// camera email layouts place the module; the NVR's settings page doesn't, so
// an NVR never offers it. A Home Hub camera's email page has it; its <enable>
// is snapTlpsEnable.
QVariantMap parseAiSnapTlps(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"aiSnapTlps", &n))
        return {};
    return {{QStringLiteral("enable"), n.num(u"enable") != 0},
            {QStringLiteral("osdEnable"), n.num(u"osdEnable") != 0}};
}

QByteArray buildAiSnapTlps(int, const QVariantMap &v)
{
    QByteArray x = "<aiSnapTlps version=\"1.1\">";
    x += el("enable", qint64(v.value(QStringLiteral("enable")).toBool() ? 1 : 0));
    x += el("osdEnable", qint64(v.value(QStringLiteral("osdEnable")).toBool() ? 1 : 0));
    x += "</aiSnapTlps>";
    return wrap(x);
}

bool aiSnapTlpsSupported(const QHash<QString, int> *a)
{
    return a && (isIpc(a) || a->value(kDeviceTypeKey) == 13)
           && ((quint32(a->value(QStringLiteral("aitype"))) >> 16) & 1u);
}

// A camera's own switch is its EmailTask / FtpTask.
bool nvrMainSwitchSupported(const QHash<QString, int> *a)
{
    if (!buzzerEnableSupported(a))
        return false;
    const int type = a->value(kDeviceTypeKey);
    return type == 3 || type == 5;
}


// ---- Alarm schedules (BuzzerTask and the other *Task configs) -------------
// A task's XML is never edited directly. It goes XML -> bits -> value -> bits
// -> XML
//  Both match names case-insensitively by substring (strcasestr), and every
//  match sets its bit. Each '1' in the first 168 characters of <valueTable>
//  ORs the item's bits into that hour.
//  Other bits (IO, videoloss, RF, face, answer...) are left out.
//  timeTable values here use the names md, people, dogCat...

namespace detail {

struct XmlName {
    const char *name;
    quint64 bit;
};
const XmlName kXmlTypeIn[] = {
    {"IO", 0x4},          {"MD", 0x1},           {"RF", 0x100},          {"pir", 0x8000},
    {"videoloss", 0x2},   {"people", 0x20000},   {"face", 0x40000},      {"vehicle", 0x80000},
    {"dog_cat", 0x100000}, {"other", 0x200000},  {"Normal", 0x10000},    {"visitor", 0x400000},
    {"package", 0x800000}, {"answer", 0x20000000000ull}, {"cry", 0x1000000}, {"sound", 0x2000000},
    {"crossline", 0x4000000}, {"intrude", 0x20000000}, {"loitering", 0x100000000ull},
    {"legacy", 0x800000000ull}, {"loss", 0x4000000000ull}, {"nonmotorveh", 0x40000000000ull},
    {"movementDetect", 0x80000000000ull}, {"lmsg", 0x400000000000ull},
    {"linkage", 0x100000000000ull}, {"unlock", 0x800000000000ull},
    {"periodicClip", 0x1000000000000ull}, {"tamper", 0x200000000000ull},
};
// Rule types by <index> 0..2.
const XmlName kXmlSmartAi[] = {
    {"crossline", 1ull << 26}, {"intrude", 1ull << 29}, {"loitering", 1ull << 32},
    {"legacy", 1ull << 35},    {"loss", 1ull << 38},
};

quint64 xmlTypeBits(const QString &type, int index)
{
    quint64 bits = 0;
    if (index >= 0) {
        for (const XmlName &t : kXmlSmartAi)
            if (index <= 2 && type.contains(QLatin1String(t.name), Qt::CaseInsensitive))
                bits |= t.bit << index;
        return bits;
    }
    for (const XmlName &t : kXmlTypeIn)
        if (type.contains(QLatin1String(t.name), Qt::CaseInsensitive))
            bits |= t.bit;
    return bits;
}

// The JSON timeTable order.
const XmlName kJsonTypes[] = {
    {"md", 0x1},
    {"pir", 0x8000},
    {"people", 0x20000},
    {"vehicle", 0x80000},
    {"dogCat", 0x100000},
    {"other", 0x200000},
    {"timer", 0x10000},
    {"visitor", 0x400000},
    {"cry", 0x1000000},
    {"package", 0x800000},
    {"crossline0", 1ull << 26}, {"crossline1", 1ull << 27}, {"crossline2", 1ull << 28},
    {"intrusion0", 1ull << 29}, {"intrusion1", 1ull << 30}, {"intrusion2", 1ull << 31},
    {"loitering0", 1ull << 32}, {"loitering1", 1ull << 33}, {"loitering2", 1ull << 34},
    {"legacy0", 1ull << 35},    {"legacy1", 1ull << 36},    {"legacy2", 1ull << 37},
    {"loss0", 1ull << 38},      {"loss1", 1ull << 39},      {"loss2", 1ull << 40},
    {"nonMotorVehicle", 0x40000000000ull},
    {"movementDetect", 0x80000000000ull},
    {"lmsg", 0x400000000000ull},
    {"unlock", 0x800000000000ull},
    {"sound", 0x2000000},
    {"periodicClip", 0x1000000000000ull},
};

// JSON name -> bit; "animal" is dogCat's other name. 0 = unknown.
quint64 jsonTypeBit(const QString &type)
{
    if (type == QLatin1String("animal"))
        return 0x100000;
    if (type == QLatin1String("rf"))
        return 0x100;
    for (const XmlName &t : kJsonTypes)
        if (type == QLatin1String(t.name))
            return t.bit;
    return 0;
}

// A bitmap's JSON names, in kJsonTypes order.
QStringList jsonTypeNames(quint64 mask)
{
    QStringList out;
    for (const XmlName &t : kJsonTypes)
        if (mask & t.bit)
            out << QString::fromLatin1(t.name);
    return out;
}

// Bit -> XML name; Smart AI bits carry an index.
QString xmlTypeName(int bit, int *index)
{
    *index = -1;
    if (bit >= 26 && bit <= 40) {
        static const char *const kRules[] = {"crossline", "intrude", "loitering", "legacy", "loss"};
        *index = (bit - 26) % 3;
        return QString::fromLatin1(kRules[(bit - 26) / 3]);
    }
    switch (bit) {
    case 0: return QStringLiteral("MD");
    case 1: return QStringLiteral("videoloss");
    case 2: return QStringLiteral("IO");
    case 8: return QStringLiteral("RF");
    case 15: return QStringLiteral("pir");
    case 16: return QStringLiteral("Normal");
    case 17: return QStringLiteral("people");
    case 18: return QStringLiteral("face");
    case 19: return QStringLiteral("vehicle");
    case 20: return QStringLiteral("dog_cat");
    case 21: return QStringLiteral("other");
    case 22: return QStringLiteral("visitor");
    case 23: return QStringLiteral("package");
    case 24: return QStringLiteral("cry");
    case 25: return QStringLiteral("sound");
    case 41: return QStringLiteral("answer");
    case 42: return QStringLiteral("nonmotorveh");
    case 43: return QStringLiteral("movementDetect");
    case 46: return QStringLiteral("lmsg");
    case 47: return QStringLiteral("unlock");
    case 48: return QStringLiteral("periodicClip");
    default: return QStringLiteral("none");
    }
}

constexpr int kScheduleCells = 7 * 24;

QByteArray nodeXml(const Node &n)
{
    QByteArray b = "<" + n.name.toUtf8() + ">";
    if (n.children.isEmpty())
        b += esc(n.text.trimmed()).toUtf8();
    for (const Node &c : n.children)
        b += nodeXml(c);
    return b + "</" + n.name.toUtf8() + ">";
}

// Each hour's type bits (and their OR in *mask).
QVector<quint64> typedScheduleCells(const Node *list, quint64 *maskOut)
{
    quint64 mask = 0;
    QVector<quint64> cells(kScheduleCells, 0);
    if (list) {
        for (const Node &it : list->children) {
            if (it.name != QLatin1String("item"))
                continue;
            bool hasIndex = false;
            const int index = it.child(u"index") ? int(it.num(u"index", -1)) : -1;
            hasIndex = index >= 0;
            const quint64 bits = xmlTypeBits(it.str(u"type"), hasIndex ? index : -1);
            if (!bits)
                continue;
            mask |= bits;
            const QString table = it.str(u"valueTable");
            for (int i = 0; i < qMin(int(table.size()), kScheduleCells); ++i)
                if (table.at(i) == QLatin1Char('1'))
                    cells[i] |= bits;
        }
    }
    if (maskOut)
        *maskOut = mask;
    return cells;
}

QVariantList timeTableFromXml(const Node *list)
{
    quint64 mask = 0;
    const QVector<quint64> cells = typedScheduleCells(list, &mask);
    QVariantList out;
    for (const XmlName &t : kJsonTypes) {
        if (!(mask & t.bit))
            continue;
        QString table(kScheduleCells, QLatin1Char('0'));
        for (int i = 0; i < kScheduleCells; ++i)
            if (cells[i] & t.bit)
                table[i] = QLatin1Char('1');
        out << QVariantMap{{QStringLiteral("type"), QString::fromLatin1(t.name)},
                           {QStringLiteral("valueTable"), table}};
    }
    return out;
}

QByteArray typeScheduleListXml(const QVariantList &timeTable)
{
    quint64 mask = 0;
    QVector<quint64> cells(kScheduleCells, 0);
    for (const QVariant &rv : timeTable) {
        const QVariantMap r = rv.toMap();
        const quint64 bit = jsonTypeBit(r.value(QStringLiteral("type")).toString());
        if (!bit)
            continue;
        mask |= bit;
        const QString table = r.value(QStringLiteral("valueTable")).toString();
        for (int i = 0; i < qMin(int(table.size()), kScheduleCells); ++i)
            if (table.at(i) == QLatin1Char('1'))
                cells[i] |= bit;
    }
    QByteArray b = "<typeScheduleList>";
    for (int bit = 0; bit < 64; ++bit) {
        if (!(mask & (1ull << bit)))
            continue;
        int index = -1;
        const QString name = xmlTypeName(bit, &index);
        QString table(kScheduleCells, QLatin1Char('0'));
        for (int i = 0; i < kScheduleCells; ++i)
            if (cells[i] & (1ull << bit))
                table[i] = QLatin1Char('1');
        b += "<item>" + el("type", name);
        if (index >= 0)
            b += el("index", index);
        b += el("valueTable", table) + "</item>";
    }
    return b + "</typeScheduleList>";
}

} // namespace detail

// The schedule editor's type order. It sorts by rank, highest first.
QStringList sortScheduleTypes(const QStringList &types)
{
    static const char *const kOrder[] = {
        "visitor", "md", "people", "vehicle", "nonMotorVehicle", "dogCat", "animal", "package",
        "sound", "cry", "lmsg", "crossline", "intrusion", "loitering", "legacy", "loss",
        "region_statistic", "io", "unlock", "other", "movementDetect"};
    const int n = int(std::size(kOrder));
    auto rank = [&](const QString &t) {
        for (int i = 0; i < n; ++i) {
            const QLatin1String k(kOrder[i]);
            // Smart AI rule types (crossline0, ...) rank by their prefix.
            if (t == k || (i >= 11 && i <= 15 && t.startsWith(k)))
                return n - i;
        }
        return std::numeric_limits<int>::max();
    };
    QStringList out = types;
    std::stable_sort(out.begin(), out.end(),
                     [&](const QString &a, const QString &b) { return rank(a) > rank(b); });
    return out;
}

bool isSmartAiScheduleType(const QString &type)
{
    for (const char *p : {"crossline", "intrusion", "loitering", "legacy", "loss"})
        if (type.startsWith(QLatin1String(p)))
            return true;
    return false;
}

// Each camera's switch is BuzzerTask.schedule.enable when the ability's
// buzzer is on. Without it the camera's MD alarm output is used (feature
// mdAlarmAudio). Zeroes the struct, so the writer takes its full path
//   <BuzzerTask version="1.1"><channelId/><enable/><typeScheduleList/>
//   [customAiScheduleList][IOInTableList]</BuzzerTask> The custom-AI and
//   IO-input tables go back as read; here they are kept as read.

namespace detail {
// ---- The legacy <ScheduleList> (EmailTask / FtpTask before
// typeScheduleList) ----
// Every child must be a <Schedule>, at most 8 are read. Each <alarmType> is
// matched by substring, case ignored: IO -> 0x4, MD -> 0x1, videoloss -> 0x2
// (ORed), then "Normal" -> and "none" -> 0 replace them. Every child of
// <timeBlockList> must be a <timeBlock> (at most 168); each needs <enable>,
// <weekDay>, <beginHour> and <endHour>, 0 <= begin <= end <= 23, or the whole
// read fails; an enabled block sets (not ORs) the hours begin..end of that
// day to the Schedule's bits.



enum class Legacy { None, EmailFtp };

bool legacyScheduleCells(const Node &list, QVector<quint64> *cells)
{
    int schedules = 0;
    for (const Node &sch : list.children) {
        if (schedules == 8)
            break;
        ++schedules;
        if (sch.name.compare(QLatin1String("Schedule"), Qt::CaseInsensitive) != 0)
            return false;
        const Node *typeNode = sch.child(u"alarmType");
        if (!typeNode)
            return false;
        const QString type = typeNode->text.trimmed();
        quint64 bits = 0;
        if (type.contains(QLatin1String("IO"), Qt::CaseInsensitive))
            bits |= 0x4;
        if (type.contains(QLatin1String("MD"), Qt::CaseInsensitive))
            bits |= 0x1;
        if (type.contains(QLatin1String("videoloss"), Qt::CaseInsensitive))
            bits |= 0x2;
        if (type.contains(QLatin1String("Normal"), Qt::CaseInsensitive))
            bits = 0x10000;
        if (type.contains(QLatin1String("none"), Qt::CaseInsensitive))
            bits = 0;
        const Node *blocks = sch.child(u"timeBlockList");
        if (!blocks)
            return false;
        int count = 0;
        for (const Node &tb : blocks->children) {
            if (count == kScheduleCells)
                break;
            ++count;
            if (tb.name.compare(QLatin1String("timeBlock"), Qt::CaseInsensitive) != 0)
                return false;
            const Node *en = tb.child(u"enable");
            const Node *wd = tb.child(u"weekDay");
            const Node *bh = tb.child(u"beginHour");
            const Node *eh = tb.child(u"endHour");
            if (!en || !wd || !bh || !eh)
                return false;
            int day = -1;
            for (int d = 0; d < 7; ++d)
                if (wd->text.trimmed().compare(QLatin1String(kWeekDays[d]), Qt::CaseInsensitive) == 0)
                    day = d;
            bool ok1 = false, ok2 = false;
            const int begin = bh->text.trimmed().toInt(&ok1);
            const int end = eh->text.trimmed().toInt(&ok2);
            if (day < 0 || !ok1 || !ok2 || begin < 0 || end > 23 || begin > end)
                return false;
            if (en->text.trimmed().toInt() != 1)
                continue;
            for (int h = begin; h <= end; ++h)
                (*cells)[day * 24 + h] = bits;
        }
    }
    return true;
}

// One <Schedule> per alarm-type combination that some hour holds exactly, in
// this order, each with one <timeBlock> per run of hours per weekday.
QByteArray legacyScheduleListXml(const QVector<quint64> &cells)
{
    struct Combo {
        quint64 mask;
        const char *name;
    };
    static const Combo kCombos[] = {
        {0x4, "IO"},          {0x1, "MD"},           {0x2, "videoloss"},
        {0x5, "IO,MD"},       {0x6, "IO,videoloss"}, {0x3, "MD,videoloss"},
        {0x7, "IO,MD,videoloss"}, {0x10000, "Normal"}, {0x0, "none"},
    };
    const quint64 keep = 0x10007;
    QByteArray b = "<ScheduleList>";
    for (const Combo &c : kCombos) {
        bool any = false;
        for (quint64 cell : cells)
            any = any || (cell & keep) == c.mask;
        if (!any)
            continue;
        b += "<Schedule>" + el("alarmType", QString::fromLatin1(c.name)) + "<timeBlockList>";
        for (int d = 0; d < 7; ++d) {
            int run = 0;
            for (int h = 0; h < 24; ++h) {
                const bool on = (cells[d * 24 + h] & keep) == c.mask;
                if (on)
                    ++run;
                const bool close = run > 0 && (!on || h == 23);
                if (!close)
                    continue;
                const int end = on ? h : h - 1;
                b += "<timeBlock>" + el("enable", 1) + el("weekDay", QString::fromLatin1(kWeekDays[d]))
                     + el("beginHour", end - run + 1) + el("endHour", end) + "</timeBlock>";
                run = 0;
            }
        }
        b += "</timeBlockList></Schedule>";
    }
    return b + "</ScheduleList>";
}

// Md 0x1, rf 0x100 and timer, each only when some hour holds it.
QVariantList legacyTimeTable(const QVector<quint64> &cells)
{
    static const XmlName kLegacy[] = {{"md", 0x1}, {"rf", 0x100}, {"timer", 0x10000}};
    QVariantList out;
    for (const XmlName &t : kLegacy) {
        QString table(kScheduleCells, QLatin1Char('0'));
        bool any = false;
        for (int i = 0; i < kScheduleCells; ++i)
            if (cells[i] & t.bit) {
                table[i] = QLatin1Char('1');
                any = true;
            }
        if (any)
            out << QVariantMap{{QStringLiteral("type"), QString::fromLatin1(t.name)},
                               {QStringLiteral("valueTable"), table}};
    }
    return out;
}

// Each type's '1' hours OR its bit into the cell.
QVector<quint64> cellsFromTimeTable(const QVariantList &timeTable)
{
    QVector<quint64> cells(kScheduleCells, 0);
    for (const QVariant &rv : timeTable) {
        const QVariantMap r = rv.toMap();
        const quint64 bit = jsonTypeBit(r.value(QStringLiteral("type")).toString());
        const QString table = r.value(QStringLiteral("valueTable")).toString();
        for (int i = 0; i < qMin(int(table.size()), kScheduleCells); ++i)
            if (table.at(i) == QLatin1Char('1'))
                cells[i] |= bit;
    }
    return cells;
}

// The *Task configs. Readers keep channelId, enable, the schedule
// (typeScheduleList, or for email/FTP the legacy ScheduleList) and the
// IO-input and custom-AI tables; the last two are carried through as read.
QVariantMap parseTask(const QByteArray &xml, QStringView root, Legacy kind)
{
    Node n;
    if (!parseTree(xml, root, &n))
        return {};
    QVariantMap v;
    v.insert(QStringLiteral("enable"), n.num(u"enable") != 0);
    const Node *typed = n.child(u"typeScheduleList");
    const Node *old = kind != Legacy::None ? n.child(u"ScheduleList") : nullptr;
    if (old && !typed) {
        QVector<quint64> cells(kScheduleCells, 0);
        if (!legacyScheduleCells(*old, &cells))
            return {};
        v.insert(QStringLiteral("scheduleVersion"), 1);
        v.insert(QStringLiteral("timeTable"), legacyTimeTable(cells));
    } else {
        v.insert(QStringLiteral("scheduleVersion"), 2);
        v.insert(QStringLiteral("timeTable"), timeTableFromXml(typed));
    }
    for (const char *k : {"customAiScheduleList", "IOInTableList"})
        if (const Node *c = n.child(QString::fromLatin1(k)))
            v.insert(QString::fromLatin1(k), QString::fromUtf8(nodeXml(*c)));
    return v;
}

// The writers zero the struct, so each takes its full path: channelId,
// enable, the schedule, then the tables in the writer's own order (BuzzerTask:
// customAi, IOIn; EmailTask and FtpTask: IOIn, customAi).
QByteArray buildTask(const char *root, int channel, const QVariantMap &v, bool ioFirst)
{
    QByteArray b = QByteArray("<") + root + " version=\"1.1\">";
    b += el("channelId", channel);
    b += el("enable", v.value(QStringLiteral("enable")).toBool() ? 1 : 0);
    const QVariantList timeTable = v.value(QStringLiteral("timeTable")).toList();
    const int version = v.value(QStringLiteral("scheduleVersion"), 2).toInt();
    if (version == 1) {
        b += legacyScheduleListXml(cellsFromTimeTable(timeTable));
    } else {
        b += typeScheduleListXml(timeTable);
    }
    const QByteArray io = v.value(QStringLiteral("IOInTableList")).toString().toUtf8();
    const QByteArray ai = v.value(QStringLiteral("customAiScheduleList")).toString().toUtf8();
    b += ioFirst ? io + ai : ai + io;
    b += QByteArray("</") + root + ">";
    return wrap(b);
}
} // namespace detail

QVariantMap parseBuzzerTask(const QByteArray &xml)
{
    QVariantMap v = parseTask(xml, u"BuzzerTask", Legacy::None);
    v.remove(QStringLiteral("scheduleVersion"));
    return v;
}

QByteArray buildBuzzerTask(int channel, const QVariantMap &v)
{
    QVariantMap w = v;
    w.remove(QStringLiteral("scheduleVersion"));
    return buildTask("BuzzerTask", channel, w, false);
}

// EmailTask: get 217, set 216. FtpTask: get 70, set 71.
QVariantMap parseEmailTask(const QByteArray &xml) { return parseTask(xml, u"EmailTask", Legacy::EmailFtp); }
QByteArray buildEmailTask(int channel, const QVariantMap &v) { return buildTask("EmailTask", channel, v, true); }
QVariantMap parseFtpTask(const QByteArray &xml) { return parseTask(xml, u"FtpTask", Legacy::EmailFtp); }
QByteArray buildFtpTask(int channel, const QVariantMap &v) { return buildTask("FtpTask", channel, v, true); }

// ---- Recording schedule ---------------------------------------------------
// channelId, enable, the legacy ScheduleList, typeScheduleList, IOInTableList
// and customAiScheduleList. The stripped writer builds <Record version="1.1">
// with channelId, enable, then the typed list (or the legacy ScheduleList),
// IOInTableList and customAiScheduleList; passes no field path, so all are
// written. Value.schedule, and range.supportContinuousRecording = typed list
// and the "Normal" (timer) bit in the read types.
QVariantMap parseRecordSchedule(const QByteArray &xml)
{
    QVariantMap v = parseTask(xml, u"Record", Legacy::EmailFtp);
    if (v.isEmpty())
        return v;
    bool timer = false;
    for (const QVariant &r : v.value(QStringLiteral("timeTable")).toList())
        if (r.toMap().value(QStringLiteral("type")).toString() == QLatin1String("timer"))
            timer = true;
    v.insert(QStringLiteral("supportContinuousRecording"),
             v.value(QStringLiteral("scheduleVersion")).toInt() == 2 && timer);
    return v;
}

QByteArray buildRecordSchedule(int channel, const QVariantMap &v)
{
    return buildTask("Record", channel, v, true);
}

namespace detail {
bool supportMd(const QHash<QString, int> *a);
int leaf(const QHash<QString, int> *a, const QString &key, bool *listed)
{
    if (listed)
        *listed = false;
    for (auto it = a->constBegin(); it != a->constEnd(); ++it)
        if (it.key().compare(key, Qt::CaseInsensitive) == 0) {
            if (listed)
                *listed = true;
            return it.value();
        }
    return 0;
}

// On one ability block (the channel item, or with "host." the host leaves):
// device types 1, 3, 5, 8 and 13 go straight to the block; 126 never; the
// rest need the login <sdCard> or <diskNum> >= 1. Then <recordCfg> bit 5 when
// listed, else not a battery device.
bool recScheduleBlock(const QHash<QString, int> *a, const QString &prefix)
{
    if (!recordBlockGate(a))
        return false;
    bool listed = false;
    const int rec = leaf(a, prefix + QStringLiteral("recordCfg"), &listed);
    if (listed)
        return rec & 0x20;
    return !(leaf(a, prefix + QStringLiteral("battery")) > 0);
}
} // namespace detail

// Range flags the record schedule screens use
// Host <newRecordType> bit 1 when listed; else true for device types 1, 3, 5,
// false for 126, otherwise with an SD card or disk the host <record> bit 1,
// without one false.
// Login DeviceInfo <IOInputPortNum>.
// - md = the channel's md.ver.
QVariantMap recordScheduleRange(const QHash<QString, int> *a)
{
    if (!a)
        return {};
    const int type = a->value(kDeviceTypeKey);
    bool listed = false;
    const int nrt = leaf(a, QStringLiteral("host.newrecordtype"), &listed);
    bool timing = false;
    if (listed)
        timing = nrt & 0x2;
    else if (type == 1 || type == 3 || type == 5)
        timing = true;
    else if (type != 126 && (a->value(kSdCardKey) != 0 || a->value(kDiskNumKey) >= 1))
        timing = leaf(a, QStringLiteral("host.record")) & 0x2;
    return {{QStringLiteral("supportRecordSchedule"),
             recScheduleBlock(a, QString()) || recScheduleBlock(a, QStringLiteral("host."))},
            {QStringLiteral("supportTimingRecord"), timing},
            {QStringLiteral("alarmInPortCount"), a->value(kIoInPortsKey)},
            {QStringLiteral("md"), supportMd(a)},
            {QStringLiteral("ifttt"), linkageIpcSupported(a)}};
}

// The host's leaves reach channel features with a "host." prefix (fetchFeature).
bool buzzerTaskSupported(const QHash<QString, int> *a)
{
    return a && (a->value(QStringLiteral("host.buzzerVersion")) & 1);
}

QVariantMap buzzerTaskRange(const QHash<QString, int> *a)
{
    const int v = a ? a->value(QStringLiteral("host.buzzerVersion")) : 0;
    return {{QStringLiteral("supportBuzzerSchedule"), (v & 3) == 3}};
}

// ---- MD alarm output "audio" (cmds 46/47): the buzzer without a BuzzerTask
// ----
// Otherwise false on a Wi-Fi camera, else !(<battery> when listed, which
// isn't on the LAN), else true. Buzz -> audio, snap -> email, io -> io, push
// -> push. Zeroes the struct, so the MD writer writes everything. The rest of
// <MD> is sent as read.

namespace detail {
const char *const kHandleNames[] = {"io", "snap", "rec", "led", "buzz", "ptz",
                                    "ftp", "screen", "rfspeaker", "push", "audio"};

// Strcasestr for each name, in bit order.
int handleTypeBits(const QString &s)
{
    int bits = 0;
    for (int i = 0; i < int(std::size(kHandleNames)); ++i)
        if (s.contains(QLatin1String(kHandleNames[i]), Qt::CaseInsensitive))
            bits |= 1 << i;
    return bits;
}

QString handleTypeString(int bits)
{
    QStringList parts;
    for (int i = 0; i < int(std::size(kHandleNames)); ++i)
        if (bits & (1 << i))
            parts << QString::fromLatin1(kHandleNames[i]);
    return parts.isEmpty() ? QStringLiteral("none") : parts.join(QLatin1Char(','));
}
} // namespace detail

QVariantMap parseMdAlarmAudio(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"MD", &n))
        return {};
    // The BC struct keeps only these four outputs.
    const Node *he = n.child(u"handleException");
    const int ht = he ? handleTypeBits(he->str(u"handleType")) : 0;
    QVariantMap v;
    v.insert(QStringLiteral("audio"), (ht & 0x10) != 0);
    v.insert(QStringLiteral("email"), (ht & 0x2) != 0);
    v.insert(QStringLiteral("io"), (ht & 0x1) != 0);
    v.insert(QStringLiteral("push"), (ht & 0x200) != 0);
    // The whole <MD> element as read, for the write.
    const int s = xml.indexOf("<MD");
    const int e = xml.lastIndexOf("</MD>");
    if (s >= 0 && e > s)
        v.insert(QStringLiteral("raw"), QString::fromUtf8(xml.mid(s, e + 5 - s)));
    return v;
}

QByteArray buildMdAlarmAudio(int, const QVariantMap &v)
{
    int bits = 0;
    if (v.value(QStringLiteral("io")).toBool())
        bits |= 0x1;
    if (v.value(QStringLiteral("email")).toBool())
        bits |= 0x2;
    if (v.value(QStringLiteral("audio")).toBool())
        bits |= 0x10;
    if (v.value(QStringLiteral("push")).toBool())
        bits |= 0x200;
    const QByteArray ht = "<handleType>" + handleTypeString(bits).toUtf8() + "</handleType>";
    QByteArray md = v.value(QStringLiteral("raw")).toString().toUtf8();
    const int h0 = md.indexOf("<handleType>");
    const int h1 = md.indexOf("</handleType>");
    if (h0 >= 0 && h1 > h0) {
        md = md.left(h0) + ht + md.mid(h1 + 13);
    } else if (const int he = md.indexOf("<handleException>"); he >= 0) {
        md.insert(he + 17, ht);
    } else {
        // The writer emits handleException after the time blocks.
        QByteArray block = "<handleException>" + ht + "</handleException>";
        int at = md.indexOf("</timeBlockList>");
        if (at >= 0) {
            at += 16;
        } else if ((at = md.indexOf("<timeBlockList />")) >= 0) {
            at += 17;
        } else {
            at = md.lastIndexOf("</MD>");
        }
        md.insert(at, block);
    }
    return wrap(md);
}

namespace detail {
// the NVR-like types are not; any other type counts as one when it has a
// single channel.
bool isIpc(const QHash<QString, int> *a)
{
    switch (a->value(kDeviceTypeKey)) {
    case 2: case 4: case 6: case 7: return true;
    case 1: case 3: case 5: case 8: return false;
    default: return a->value(QStringLiteral("host.channelNum")) == 1;
    }
}

bool supportMd(const QHash<QString, int> *a)
{
    if (a->contains(QStringLiteral("motion")))
        return a->value(QStringLiteral("motion")) != 0;
    if (a->value(kDeviceTypeKey) == 4)
        return false;
    if (a->contains(QStringLiteral("battery")))
        return a->value(QStringLiteral("battery")) == 0;
    return true;
}

// Channel items use the host ability layout; a lone camera that lists no item
// is read from the host leaves, when it has fewer than two channels.
bool supportRf(const QHash<QString, int> *a)
{
    auto ok = [](int v) { return v == 2 || v == 4; };
    if (a->contains(QStringLiteral("rfVersion")))
        return ok(a->value(QStringLiteral("rfVersion")));
    return a->value(QStringLiteral("host.channelNum")) < 2 && ok(a->value(QStringLiteral("host.rfVersion")));
}

// Host <emailVersion> bit 0.
bool supportEmailTask(const QHash<QString, int> *a)
{
    return a && (a->value(QStringLiteral("host.emailVersion")) & 1);
}
} // namespace detail

// The MD route only without the buzzer ability.
bool mdAlarmAudioSupported(const QHash<QString, int> *a)
{
    if (!a || (a->value(QStringLiteral("host.buzzerVersion")) & 1))
        return false;
    if (!supportMd(a))
        return false;
    if (a->contains(QStringLiteral("mdConfig")))
        return a->value(QStringLiteral("mdConfig")) & 1;
    return !isIpc(a);
}

// ---- Each camera's email switch -------------------------------------------
// In order: with supportEmailSchedule it is EmailTask.enable; else none.
bool emailTaskSupported(const QHash<QString, int> *a)
{
    return supportEmailTask(a);
}

// The legacy schedule editor's types: timer always, pir when the device's
// pir.ver > 0 (host scope: host <rfVersion> 2 or 4 and fewer than two
// channels), md when any channel's md.ver > 0 (each channel reports its own
// here; the page ORs them).
QVariantMap emailTaskRange(const QHash<QString, int> *a)
{
    auto rf = [](int v) { return v == 2 || v == 4; };
    return {{QStringLiteral("supportEmailSchedule"), supportEmailTask(a)},
            {QStringLiteral("md"), a && supportMd(a)},
            {QStringLiteral("pir"), a && a->value(QStringLiteral("host.channelNum")) < 2
                                        && rf(a->value(QStringLiteral("host.rfVersion")))}};
}

bool mdAlarmEmailSupported(const QHash<QString, int> *a)
{
    return a && !supportEmailTask(a) && supportMd(a);
}

bool rfAlarmEmailSupported(const QHash<QString, int> *a)
{
    return a && !supportEmailTask(a) && !supportMd(a) && supportRf(a);
}

// Each camera's FTP switch is FtpTask.enable. FtpTask is read for every
// channel and the switch is offered when the read returns a schedule; so no
// support check here either.

// ---- RF (PIR) alarm (cmd 212 read, 213 write) -----------------------------
// The read sends no body, only <Extension
// version="1.1"><rfId/>[<channelId/>]</Extension>; The reply lists
// <alarmHandle><item><channel/><handleType/></item>…; The write rebuilds
// <rfAlarmCfg> from the read struct and the changed handle (net = (old &
// ~0x606) | audio | push | snap/rec from the JSON), with the same extension
// carrying the read's <rfID>. Here the reply is sent back with only item 0's
// snap bit changed, which leaves every other field and handle bit.
namespace detail {
// One handle bit of item 0 (email = snap 0x2, push 0x200), under `key`.
QVariantMap parseRfAlarmHandle(const QByteArray &xml, const QString &key, int bit)
{
    Node n;
    if (!parseTree(xml, u"rfAlarmCfg", &n))
        return {};
    int ht = 0;
    if (const Node *ah = n.child(u"alarmHandle")) {
        const Node *first = nullptr;
        for (const Node &it : ah->children) {
            if (it.name != QLatin1String("item"))
                continue;
            if (!first || it.num(u"channel", -1) == 0)
                first = &it;
            if (it.num(u"channel", -1) == 0)
                break;
        }
        if (first)
            ht = handleTypeBits(first->str(u"handleType"));
    }
    QVariantMap v;
    v.insert(QStringLiteral("rfID"), int(n.num(u"rfID")));
    v.insert(key, (ht & bit) != 0);
    const int s = xml.indexOf("<rfAlarmCfg");
    const int e = xml.lastIndexOf("</rfAlarmCfg>");
    if (s >= 0 && e > s)
        v.insert(QStringLiteral("raw"), QString::fromUtf8(xml.mid(s, e + 13 - s)));
    return v;
}

QByteArray buildRfAlarmHandle(const QVariantMap &v, const QString &key, int bit)
{
    QByteArray cfg = v.value(QStringLiteral("raw")).toString().toUtf8();
    const bool on = v.value(key).toBool();
    // Item 0: the one with <channel>0</channel>, else the first.
    int item = -1;
    for (int at = cfg.indexOf("<item>"); at >= 0; at = cfg.indexOf("<item>", at + 6)) {
        const int end = cfg.indexOf("</item>", at);
        const QByteArray body = cfg.mid(at, end - at);
        if (item < 0)
            item = at;
        if (body.contains("<channel>0</channel>")) {
            item = at;
            break;
        }
    }
    if (item >= 0) {
        const int end = cfg.indexOf("</item>", item);
        const int h0 = cfg.indexOf("<handleType>", item);
        const int h1 = cfg.indexOf("</handleType>", item);
        if (h0 >= 0 && h1 > h0 && h1 < end) {
            int bits = handleTypeBits(QString::fromUtf8(cfg.mid(h0 + 12, h1 - h0 - 12)));
            bits = on ? (bits | bit) : (bits & ~bit);
            cfg = cfg.left(h0 + 12) + handleTypeString(bits).toUtf8() + cfg.mid(h1);
        } else {
            cfg.insert(end, "<handleType>" + handleTypeString(on ? bit : 0).toUtf8() + "</handleType>");
        }
    } else {
        const QByteArray block = "<alarmHandle><item><channel>0</channel><handleType>"
                                 + handleTypeString(on ? bit : 0).toUtf8()
                                 + "</handleType></item></alarmHandle>";
        const int ah = cfg.indexOf("<alarmHandle>");
        if (ah >= 0)
            cfg.insert(ah + 13, block.mid(13, block.size() - 13 - 14));
        else
            cfg.insert(cfg.lastIndexOf("</rfAlarmCfg>"), block);
    }
    return wrap(cfg);
}
} // namespace detail

QVariantMap parseRfAlarmEmail(const QByteArray &xml)
{
    return parseRfAlarmHandle(xml, QStringLiteral("email"), 0x2);
}

QByteArray buildRfAlarmEmail(int, const QVariantMap &v)
{
    return buildRfAlarmHandle(v, QStringLiteral("email"), 0x2);
}

QByteArray rfAlarmExtension(int channel, const QVariantMap &v)
{
    QByteArray x = "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<Extension version=\"1.1\">";
    x += el("rfId", v.value(QStringLiteral("rfID"), 0).toInt());
    if (channel >= 0)
        x += el("channelId", channel);
    return x + "</Extension>\n";
}

// ---- Push notifications: left out ---------------------------------------
// The device's phone-push settings belong to the phone app: Reolink Client
// neither reads nor writes them. Its own desktop notifications are configured
// locally (EventManager). The MD and RF alarm handles still carry their
// "push" bit through as read (see parseMdAlarmAudio and parseRfAlarmHandle),
// so other writes leave it untouched.
} // namespace rl::bcfeatures
