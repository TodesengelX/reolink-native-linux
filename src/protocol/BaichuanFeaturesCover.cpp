// Playback covers
// <CoverPreview version="1.1"> [destination when != -1], channelId, [uid when
// set], [logicChnBitmap when != 0], desc, streamType (subStream,
// mobileStream, "", externStream, "", featureTrack), startTime, endTime,
// frameList/frameNo (each frames[i] >= 0, at most 16).
// - The reply is a 200, then media messages, then 300; 431 is the
//   encrypted-file answer (as for the MP4 cover 326).
#include "BaichuanFeaturesInternal.h"

#include <QDateTime>

namespace rl::bcfeatures {

QList<int> coverFrameNumbers(qint64 durationSec)
{
    // JAbs = |end - start| / 1000; > 4 -> 2, else 1.
    const int first = qAbs(durationSec) > 4 ? 2 : 1;
    return {first, first + 2, first + 4};
}

QByteArray coverStreamTypeName(int streamType)
{
    switch (streamType) {
    case 0: return QByteArrayLiteral("mainStream");
    case 1: return QByteArrayLiteral("subStream");
    case 2: return QByteArrayLiteral("mobileStream");
    case 4: return QByteArrayLiteral("externStream");
    case 6: return QByteArrayLiteral("featureTrack");
    default: return {};
    }
}

int coverStreamType(int fileStreamType, bool binocular, bool previewSubStream)
{
    if (fileStreamType == 6)
        return 6;
    int i = (fileStreamType == 2 || fileStreamType == 4) && binocular ? 2 : 1;
    if (i == 1 && !previewSubStream)
        i = 0;
    return i;
}

QByteArray buildCoverPreview(int channel, int destination, const QString &uid, int streamType,
                             const QDateTime &start, const QDateTime &end, bool desc,
                             const QList<int> &frames)
{
    auto time = [](const char *tag, const QDateTime &t) {
        const QDate d = t.date();
        const QTime c = t.time();
        return QByteArray("<") + tag + "><year>" + QByteArray::number(d.year()) + "</year><month>"
               + QByteArray::number(d.month()) + "</month><day>" + QByteArray::number(d.day())
               + "</day><hour>" + QByteArray::number(c.hour()) + "</hour><minute>"
               + QByteArray::number(c.minute()) + "</minute><second>" + QByteArray::number(c.second())
               + "</second></" + tag + ">";
    };
    QByteArray x = "<CoverPreview version=\"1.1\">";
    if (destination != -1)
        x += "<destination>" + QByteArray::number(destination) + "</destination>";
    x += "<channelId>" + QByteArray::number(channel) + "</channelId>";
    if (!uid.isEmpty())
        x += "<uid>" + uid.toHtmlEscaped().toUtf8() + "</uid>";
    x += QByteArray("<desc>") + (desc ? "1" : "0") + "</desc><streamType>" + coverStreamTypeName(streamType) + "</streamType>";
    x += time("startTime", start) + time("endTime", end);
    x += "<frameList>";
    for (int n : frames.isEmpty() ? coverFrameNumbers(start.secsTo(end)) : frames)
        x += "<frameNo>" + QByteArray::number(n) + "</frameNo>";
    x += "</frameList></CoverPreview>";
    return wrap(x);
}

int playbackCoverCaps(const QHash<QString, int> &item, const QHash<QString, int> &host, int deviceType)
{
    // SD files also need the channel's own bit (Channel ability).
    int caps = 0;
    if (deviceType == 8 || deviceType == 13 || (host.value(QStringLiteral("replayVersion")) & 0x4))
        caps |= 1;
    if (item.value(QStringLiteral("replayVersion")) & 0x4)
        caps |= 2;
    // Bit 2: a Home Hub: the cover request then names the channel's uid.
    if (deviceType == 13)
        caps |= 4;
    return caps;
}

int evtFileFasterCaps(const QHash<QString, int> &item, const QHash<QString, int> &host)
{
    int caps = 0;
    if (host.value(QStringLiteral("replayVersion")) & 0x8000)
        caps |= 1;
    if (item.value(QStringLiteral("replayVersion")) & 0x8000)
        caps |= 2;
    return caps;
}

// Bit 0 of the cmd-199 <replayVersion>: 1 = the host has it, 2 = the channel
// (used when a channel's SD card plays).
int replaySpeedCaps(const QHash<QString, int> &item, const QHash<QString, int> &host)
{
    int caps = 0;
    if (host.value(QStringLiteral("replayVersion")) & 0x1)
        caps |= 1;
    if (item.value(QStringLiteral("replayVersion")) & 0x1)
        caps |= 2;
    return caps;
}

// bit 4 of the block's (<replayVersion>), the host's or the channel's.
int replayV2Caps(const QHash<QString, int> &item, const QHash<QString, int> &host)
{
    int caps = 0;
    if (host.value(QStringLiteral("replayVersion")) & 0x10)
        caps |= 1;
    if (item.value(QStringLiteral("replayVersion")) & 0x10)
        caps |= 2;
    return caps;
}

bool previewSubStream(const QHash<QString, int> &item, const QHash<QString, int> &host, bool ipcHost)
{
    // A camera asks the device, an NVR channel its own ability (unlisted
    // reads as 0).
    const QHash<QString, int> &a = ipcHost ? host : item;
    return (a.value(QStringLiteral("previewVersion")) & 0x10) == 0;
}

} // namespace rl::bcfeatures
