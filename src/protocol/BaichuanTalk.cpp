#include "BaichuanTalk.h"

#include "media/AudioFileCodec.h"

#include <QXmlStreamReader>

namespace rl::bctalk {

namespace {
void putLE16(QByteArray &b, int at, quint16 v)
{
    b[at] = char(v & 0xFF);
    b[at + 1] = char((v >> 8) & 0xFF);
}
} // namespace

TalkAbility parseTalkAbility(const QByteArray &xml)
{
    // <TalkAbility version="1.1"><duplexList><duplex>FDX</duplex>…
    // <audioStreamModeList><audioStreamMode>…<audioConfigList><audioConfig>
    // <priority/><audioType/><sampleRate/><samplePrecision/>
    // <lengthPerEncoder/><soundTrack/></audioConfig>…
    TalkAbility out;
    QXmlStreamReader r(xml);
    AudioConfig cur;
    bool inConfig = false;
    while (!r.atEnd()) {
        const auto tok = r.readNext();
        if (tok == QXmlStreamReader::StartElement) {
            const QStringView n = r.name();
            if (n == QLatin1String("audioConfig")) {
                inConfig = true;
                cur = AudioConfig{};
            } else if (n == QLatin1String("duplex")) {
                out.duplex << r.readElementText().trimmed();
            } else if (n == QLatin1String("audioStreamMode")) {
                out.audioStreamModes << r.readElementText().trimmed();
            } else if (inConfig) {
                const QString v = r.readElementText().trimmed();
                if (n == QLatin1String("priority"))
                    cur.priority = v.toInt();
                else if (n == QLatin1String("audioType"))
                    cur.audioType = v;
                else if (n == QLatin1String("sampleRate"))
                    cur.sampleRate = v.toInt();
                else if (n == QLatin1String("samplePrecision"))
                    cur.samplePrecision = v.toInt();
                else if (n == QLatin1String("lengthPerEncoder"))
                    cur.lengthPerEncoder = v.toInt();
                else if (n == QLatin1String("soundTrack"))
                    cur.soundTrack = v;
            }
        } else if (tok == QXmlStreamReader::EndElement && r.name() == QLatin1String("audioConfig")) {
            inConfig = false;
            out.configs << cur;
        }
    }
    return out;
}

QByteArray talkConfigBody(int channel, const QString &duplex, const QString &streamMode,
                          const AudioConfig &cfg)
{
    auto el = [](const char *name, const QByteArray &v) {
        return QByteArray("<") + name + ">" + v + "</" + name + ">\n";
    };
    QByteArray x = "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<TalkConfig version=\"1.1\">\n";
    x += el("channelId", QByteArray::number(channel));
    x += el("duplex", duplex.toUtf8());
    x += el("audioStreamMode", streamMode.toUtf8());
    x += "<audioConfig>\n";
    x += el("audioType", cfg.audioType.toUtf8());
    x += el("sampleRate", QByteArray::number(cfg.sampleRate));
    x += el("samplePrecision", QByteArray::number(cfg.samplePrecision));
    x += el("lengthPerEncoder", QByteArray::number(cfg.lengthPerEncoder));
    x += el("soundTrack", cfg.soundTrack.toUtf8());
    x += "</audioConfig>\n</TalkConfig>\n</body>\n";
    return x;
}

QByteArray talkStreamExtension(int channel)
{
    // declaration ("1.0", "UTF-8", ""), <Extension version="1.1"> +
    // binaryData 1 + channelId, printed with no indent and "\n" line breaks.
    return QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n"
                             "<Extension version=\"1.1\">\n<binaryData>1</binaryData>\n<channelId>")
        + QByteArray::number(channel) + QByteArrayLiteral("</channelId>\n</Extension>\n");
}

int talkBlockBytes(const AudioConfig &cfg)
{
    return cfg.samplePrecision * cfg.lengthPerEncoder / 8;
}

QByteArray talkAudioFrame(const QByteArray &pcmBlock, int &valpred, int &index)
{
    // Body bytes after the Extension: +0 "01wb" +4 u16 outLen + 8 (payload
    // size) +6 u16 outLen + 8 (the same, added to a zeroed field) +8 00 01
    // (strh 0x100) +10 u8 (outLen/2 + 2), +11 00 (strb: only the low byte is
    // kept) +12 u16 valpred, +14 u16 index (coder state BEFORE this block)
    // +16 ADPCM bytes
    const quint16 prevValpred = quint16(qint16(valpred));
    const quint16 prevIndex = quint16(index);
    QByteArray adpcm;
    rl::audiofile::adpcmEncodeBlock(reinterpret_cast<const qint16 *>(pcmBlock.constData()),
                                    int(pcmBlock.size() / 2), valpred, index, adpcm);
    const int outLen = int(adpcm.size());
    QByteArray f(16, '\0');
    f[0] = '0';
    f[1] = '1';
    f[2] = 'w';
    f[3] = 'b';
    putLE16(f, 4, quint16(outLen + 8));
    putLE16(f, 6, quint16(outLen + 8));
    f[8] = char(0x00);
    f[9] = char(0x01);
    f[10] = char((outLen / 2 + 2) & 0xFF);
    f[11] = char(0x00);
    putLE16(f, 12, prevValpred);
    putLE16(f, 14, prevIndex);
    f += adpcm;
    return f;
}

bool parseMixFrame(const QByteArray &media, MixFrame *out)
{
    auto u16 = [&](int at) { return int(quint8(media[at])) | (int(quint8(media[at + 1])) << 8); };
    auto u32 = [&](int at) { return quint32(u16(at)) | (quint32(u16(at + 2)) << 16); };
    if (media.size() < 24 || !media.startsWith("01dc"))
        return false;
    const qint64 payloadSize = u32(8);
    const qint64 extraSize = u32(12);
    if (24 + extraSize + payloadSize > media.size())
        return false;
    int nearOff = -1, nearLen = -1, farOff = -1, farLen = -1;
    int at = 24;
    const int extraEnd = int(24 + extraSize);
    while (at + 3 <= extraEnd) {
        const int type = quint8(media[at]);
        const int len = u16(at + 1);
        const int value = at + 3;
        if (type == 0xf9) { // the container: walk into it
            at = value;
            continue;
        }
        if (type == 0 || value + len > extraEnd)
            break; // padding
        if (len == 4) {
            const int v = int(u32(value));
            switch (type) {
            case 3: nearOff = v; break;
            case 4: nearLen = v; break;
            case 5: farOff = v; break;
            case 6: farLen = v; break;
            default: break;
            }
        }
        at = value + len;
    }
    if (nearOff < 0 || nearLen <= 0 || nearOff + nearLen > payloadSize)
        return false;
    const QByteArray payload = media.mid(extraEnd, int(payloadSize));
    out->nearEnd = payload.mid(nearOff, nearLen);
    out->farEnd = farOff >= 0 && farLen > 0 && farOff + farLen <= payloadSize ? payload.mid(farOff, farLen)
                                                                            : QByteArray();
    return true;
}

} // namespace rl::bctalk
