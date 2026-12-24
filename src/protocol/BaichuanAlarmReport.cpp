/*
The small XML tree and the reading of entities below follow TinyXML 2.6,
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
#include "BaichuanAlarmReport.h"

#include "protocol/TinyXml.h"

#include <QSet>
#include <QXmlStreamReader>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace rl::bcalarm {

namespace {

struct Word {
    const char *text;
    quint64 bit;
};

// Each word is looked up anywhere in the text, ignoring case, so "MD,visitor"
// sets both.
quint64 wordBits(const QString &text, std::initializer_list<Word> words)
{
    quint64 bits = 0;
    for (const Word &w : words)
        if (text.contains(QLatin1String(w.text), Qt::CaseInsensitive))
            bits |= w.bit;
    return bits;
}

quint64 statusBits(const QString &text, bool *ok)
{
    const quint64 bits = wordBits(text, {{"MD", kMotion},
                                         {"videoLoss", kVideoLoss},
                                         {"blind", kBlind},
                                         {"IOAlarm", kIoAlarm},
                                         {"visitor", kVisitor},
                                         {"package", kPackage},
                                         {"answer", kAnswer},
                                         {"tamper", kTamper},
                                         {"lmsg", kLeaveMessage},
                                         {"unlock", kUnlock}});
    // "none" with any other word is a parse error there.
    *ok = !(bits && text.contains(QLatin1String("none"), Qt::CaseInsensitive));
    return bits;
}

quint64 aiTypeBits(const QString &text)
{
    quint64 bits = wordBits(text, {{"people", kPeople},
                                   {"vehicle", kVehicle},
                                   {"face", kFace},
                                   {"dog_cat", kDogCat},
                                   {"package", kPackage},
                                   {"cry", kCry},
                                   {"sound", kSound}});
    // Both cry and sound: only sound is kept.
    if ((bits & (kCry | kSound)) == (kCry | kSound))
        bits &= ~kCry;
    return bits;
}

quint64 smartAiBits(const QString &text)
{
    return wordBits(text, {{"crossline", kCrossline},
                           {"intrusion", kIntrusion},
                           {"loitering", kLoitering},
                           {"legacy", kLegacy},
                           {"loss", kLoss}});
}

} // namespace

namespace {

// The wire-33 reader's element tree, walked child by child. Wire 145 has its
// own tree (tinyxml::Node).
struct Node {
    QString name;
    QString text;
    bool hasText = false;
    std::vector<Node> children; // element children only
    // While reading: the first child's raw source text, and whether a
    // non-text child has come.
    QString raw;
    bool sealed = false;
};

// TinyXML's white space (plus \n and \r): ' ' and 0x09..0x0d. Not NBSP or
// other Unicode spaces.
bool tinyXmlSpace(QChar c)
{
    return c == u' ' || (c.unicode() >= 0x09 && c.unicode() <= 0x0d);
}

// TinyXML's entities: &#x...; and &#...; character references and the five
// named ones; anything else keeps its '&'.
QString decodeEntities(const QString &in)
{
    static const struct { const char *name; QChar ch; } named[] = {
        {"&amp;", u'&'}, {"&lt;", u'<'}, {"&gt;", u'>'}, {"&quot;", u'"'}, {"&apos;", u'\''}};
    QString out;
    out.reserve(in.size());
    for (int i = 0; i < in.size(); ++i) {
        if (in.at(i) != u'&') {
            out += in.at(i);
            continue;
        }
        if (in.mid(i, 2) == QLatin1String("&#")) {
            const int semi = in.indexOf(u';', i);
            if (semi > i + 2) {
                const bool hex = in.at(i + 2) == u'x' || in.at(i + 2) == u'X';
                bool numOk = false;
                const uint code = in.mid(i + (hex ? 3 : 2), semi - i - (hex ? 3 : 2)).toUInt(&numOk, hex ? 16 : 10);
                if (numOk) {
                    const char32_t c32 = char32_t(code);
                    out += QString::fromUcs4(&c32, 1);
                    i = semi;
                    continue;
                }
            }
        }
        bool done = false;
        for (const auto &e : named)
            if (in.mid(i, int(qstrlen(e.name))) == QLatin1String(e.name)) {
                out += e.ch;
                i += int(qstrlen(e.name)) - 1;
                done = true;
                break;
            }
        if (!done)
            out += u'&';
    }
    return out;
}

// Leading white space dropped, each run inside turned into one ' ', trailing
// white space dropped. The check runs on the source characters before
// entities are decoded, so "&#32;" is a kept space, not white space.
QString condenseRaw(const QString &raw)
{
    QString out;
    bool space = false;
    for (const QChar c : raw) {
        if (tinyXmlSpace(c)) {
            space = !out.isEmpty();
            continue;
        }
        if (space)
            out += u' ';
        space = false;
        out += c;
    }
    return decodeEntities(out);
}

void finishText(Node &n)
{
    if (n.hasText)
        n.text = condenseRaw(n.raw);
    n.raw.clear();
}

// A child that isn't text (an element, comment or processing instruction)
// ends the run of text a first text child could take.
void sealNode(Node &n)
{
    n.sealed = true;
}

// Read the document into a tree. On a truncated document the tree read so far
// is kept, open elements included, as TinyXML links each node into its parent
// after its parse returns, even a failed one. Other XML errors fail the
// document. Element children only: what the wire-33 alarm parser walks.
bool readTree(const QByteArray &xml, Node &root)
{
    // The source as the reader counts it (characterOffset), to see each
    // text's characters before entities are decoded.
    const QString src = QString::fromUtf8(xml);
    QXmlStreamReader r(xml);
    std::vector<Node *> stack;
    bool rootSeen = false;
    qint64 lastOffset = 0;
    while (!r.atEnd()) {
        const auto token = r.readNext();
        qint64 offset = r.characterOffset();
        if (token == QXmlStreamReader::StartElement) {
            if (stack.empty()) {
                if (rootSeen)
                    return false;
                rootSeen = true;
                root = Node{};
                root.name = r.name().toString();
                stack.push_back(&root);
            } else {
                Node &parent = *stack.back();
                sealNode(parent);
                parent.children.push_back(Node{});
                parent.children.back().name = r.name().toString();
                stack.push_back(&parent.children.back());
            }
        } else if (token == QXmlStreamReader::Characters && !stack.empty()) {
            Node &n = *stack.back();
            // The token's source span; CDATA and anything that doesn't
            // look like plain source text fall back to the decoded text.
            // The reader has already taken the '<' that ends the text.
            QString raw = src.mid(lastOffset, offset - lastOffset);
            if (raw.endsWith(u'<')) {
                raw.chop(1);
                --offset;
            }
            if (r.isCDATA() || raw.contains(u'<'))
                raw = r.text().toString().toHtmlEscaped();
            bool allSpace = true;
            for (const QChar c : std::as_const(raw))
                allSpace = allSpace && tinyXmlSpace(c);
            // White-space-only text makes no TinyXML node (condensed mode).
            if (!allSpace && !n.sealed && n.children.empty()) {
                n.hasText = true;
                n.raw += raw;
            } else if (!allSpace) {
                sealNode(n);
            }
        } else if (token == QXmlStreamReader::Comment
                   || token == QXmlStreamReader::ProcessingInstruction) {
            if (!stack.empty()) {
                Node &n = *stack.back();
                sealNode(n);
            }
        } else if (token == QXmlStreamReader::EndElement && !stack.empty()) {
            finishText(*stack.back());
            stack.pop_back();
        }
        lastOffset = offset;
    }
    if (r.hasError() && r.error() != QXmlStreamReader::PrematureEndOfDocumentError)
        return false;
    for (Node *n : stack)
        finishText(*n);
    return rootSeen;
}

// strncasecmp(name, tag, strlen(name)) == 0: the element's name matches
// the start of the tag, ignoring case.
bool tagIs(const QString &name, const char *tag)
{
    const QLatin1String t(tag);
    return name.size() <= t.size()
           && QLatin1String(t.data(), name.size()).compare(name, Qt::CaseInsensitive) == 0;
}

// The element's first child's text, or none (an empty element, or one whose
// first child is an element).
bool nodeText(const Node &n, QString *out)
{
    *out = n.hasText ? n.text : QString();
    return !out->isEmpty();
}

// At most maxLen characters, an optional '-' then digits only, read with atoi
// ("-" alone reads 0).
bool sdkDigits(const Node &n, int maxLen, int *out)
{
    QString t;
    if (!nodeText(n, &t) || t.size() > maxLen)
        return false;
    for (int i = t.startsWith(u'-') ? 1 : 0; i < t.size(); ++i)
        if (t.at(i) < u'0' || t.at(i) > u'9')
            return false;
    *out = int(std::atoi(t.toLatin1().constData()));
    return true;
}

bool sdkInt(const Node &n, int *out)
{
    return sdkDigits(n, 12, out);
}

// Up to 9 characters, and only 0 or 1.
bool sdkBool(const Node &n)
{
    int v = -1;
    return sdkDigits(n, 9, &v) && quint32(v) <= 1;
}

// An empty element reads as ""; 128 characters or more fail.
bool sdkStr(const Node &n, QString *out)
{
    nodeText(n, out);
    return out->toUtf8().size() < 128;
}

constexpr int kMaxRows = 128;

// 128 rows, each subChannel -1 until set; `count` rows are reported.
struct ReportBuilder {
    std::vector<ChannelAlarm> rowSlots = std::vector<ChannelAlarm>(kMaxRows, ChannelAlarm{-1, -1, 0});
    int count = 0;
    bool full() const { return count > kMaxRows - 1; }
};

// One <AlarmEvent>'s children, in order; false. The row written to starts at
// row 0 on every call, so a field before any <channelId> lands in the
// report's first row; each <channelId> starts the next row. Once 128 rows are
// taken reading stops, with success.
bool readEvent(const Node &event, ReportBuilder &b)
{
    ChannelAlarm *row = &b.rowSlots[0];
    for (const Node &c : event.children) {
        if (b.full())
            return true;
        if (tagIs(c.name, "channelId")) {
            int ch = -1;
            if (!sdkInt(c, &ch))
                return false;
            row = &b.rowSlots[std::size_t(b.count++)];
            row->channel = ch;
        } else if (tagIs(c.name, "subChannel")) {
            int sub = -1;
            if (!sdkInt(c, &sub) || quint32(sub) > 1)
                return false;
            row->subChannel = sub;
        } else if (tagIs(c.name, "status")) {
            QString text;
            bool statusOk = true;
            if (!sdkStr(c, &text))
                return false;
            row->bits |= statusBits(text, &statusOk);
            if (!statusOk)
                return false;
        } else if (tagIs(c.name, "recording")) {
            if (!sdkBool(c))
                return false;
        } else if (tagIs(c.name, "timeStamp")) {
            int t = -1;
            if (!sdkInt(c, &t) || t < 0)
                return false;
        } else if (tagIs(c.name, "AItype")) {
            QString text;
            if (!sdkStr(c, &text))
                return false;
            row->bits |= aiTypeBits(text);
        } else if (tagIs(c.name, "smartAiTypeList")) {
            for (const Node &item : c.children)
                if (tagIs(item.name, "smartAiType"))
                    for (const Node &f : item.children)
                        if (tagIs(f.name, "type")) {
                            QString text;
                            if (!sdkStr(f, &text))
                                return false;
                            row->bits |= smartAiBits(text);
                        }
        }
    }
    return true;
}

AlarmReport finish(const ReportBuilder &b, bool range)
{
    AlarmReport r;
    r.rows = QVector<ChannelAlarm>(b.rowSlots.begin(), b.rowSlots.begin() + b.count);
    r.range = range;
    return r;
}

// <AlarmEvent> rows and an optional <range><start/><end/>.
bool readEventList(const Node &list, AlarmReport *out)
{
    ReportBuilder b;
    int start = -1, end = -1;
    for (const Node &c : list.children) {
        if (tagIs(c.name, "AlarmEvent")) {
            if (!readEvent(c, b))
                return false;
        } else if (tagIs(c.name, "range")) {
            for (const Node &f : c.children) {
                int *dest = tagIs(f.name, "start") ? &start : tagIs(f.name, "end") ? &end : nullptr;
                if (dest && !sdkInt(f, dest))
                    return false;
            }
        }
    }
    *out = finish(b, start != -1 && end != -1);
    return true;
}

// Picks a decoder by the element's name (strncasecmp over 31 characters).
bool decoderIs(const QString &name, const char *decoder)
{
    return name.left(31).compare(QLatin1String(decoder).left(31), Qt::CaseInsensitive) == 0;
}

} // namespace

AlarmReport parseAlarmReport(const QByteArray &xml, bool *ok)
{
    AlarmReport first;
    bool haveReport = false;
    Node root;
    // The document's first element must be <body> (its name matching the
    // start of "body").
    bool good = readTree(xml, root) && tagIs(root.name, "body");
    for (std::size_t i = 0; good && i < root.children.size(); ++i) {
        const Node &c = root.children[i];
        AlarmReport r;
        if (decoderIs(c.name, "AlarmEventList")) {
            good = readEventList(c, &r);
        } else if (decoderIs(c.name, "AlarmEvent")) {
            // One event, the same report.
            ReportBuilder b;
            good = readEvent(c, b);
            r = finish(b, false);
        } else {
            continue; // not a 1501 decoder's
        }
        // After one, a second (even an empty list) returns -1 and the message
        // is dropped.
        if (good && haveReport)
            good = false;
        if (good) {
            first = r;
            haveReport = true;
        }
    }
    good = good && haveReport;
    if (ok)
        *ok = good;
    return good ? first : AlarmReport{};
}

bool sdkIsIpc(int deviceType, int channelCount)
{
    switch (deviceType) {
    case 2: case 4: case 6: case 7:
        return true;
    case 1: case 3: case 5: case 8: case 0x7e:
        return false;
    default:
        return channelCount == 1;
    }
}

namespace {

// False where it fails. Tags it doesn't know are skipped.
bool knownContentTag(const QByteArray &t)
{
    using tinyxml::tagIs;
    for (const char *k : {"channelId", "state", "changed", "abilityChanged", "uid", "fakeUid", "streamSupport",
                          "loginState", "url", "index", "devName", "wifiState", "deviceLinkType",
                          "doorbellCoverCrop", "networkSegment", "meshState"})
        if (tagIs(t, k))
            return true;
    return false;
}

bool contentInfoRow(const tinyxml::Node &row, int *channel, ChannelInfoRow *out)
{
    using tinyxml::Node, tinyxml::tagIs, tinyxml::sdkInt, tinyxml::sdkStrFits, tinyxml::sdkFloat;
    *channel = 0; // The row is zeroed
    for (const Node &c : row.children) {
        const QByteArray &t = c.value;
        if (c.kind != Node::Kind::Element) {
            if (knownContentTag(t))
                return false;
            continue;
        }
        int v = 0;
        if (tagIs(t, "channelId")) {
            if (!sdkInt(c, channel))
                return false;
        } else if (tagIs(t, "state")) {
            if (!sdkStrFits(c, 32))
                return false;
            const QByteArray &s = c.text;
            // strncasecmp(value, keyword, strlen(value)), in this order;
            // anything else leaves 0.
            if (tagIs(s, "disconnect"))
                out->state = 0;
            else if (tagIs(s, "connect"))
                out->state = 1;
            else if (tagIs(s, "none"))
                out->state = 2;
        } else if (tagIs(t, "changed")) {
            if (!sdkInt(c, &v))
                return false;
        } else if (tagIs(t, "abilityChanged")) {
            if (!sdkInt(c, &v))
                return false;
            out->abilityChanged = v;
        } else if (tagIs(t, "uid") || tagIs(t, "fakeUid")) {
            if (!sdkStrFits(c, 128))
                return false;
        } else if (tagIs(t, "streamSupport")) {
            if (!sdkStrFits(c, 64))
                return false;
        } else if (tagIs(t, "loginState")) {
            if (!sdkStrFits(c, 32))
                return false;
        } else if (tagIs(t, "url")) {
            if (!sdkStrFits(c, 256))
                return false;
        } else if (tagIs(t, "index")) {
            if (!sdkInt(c, &v))
                return false;
        } else if (tagIs(t, "devName") || tagIs(t, "wifiState") || tagIs(t, "deviceLinkType")) {
            if (!sdkStrFits(c, 32))
                return false;
        } else if (tagIs(t, "doorbellCoverCrop")) {
            if (!sdkFloat(c))
                return false;
        } else if (tagIs(t, "networkSegment")) {
            if (!sdkStrFits(c, 32))
                return false;
        } else if (tagIs(t, "meshState")) {
            if (!sdkInt(c, &v))
                return false;
        }
    }
    return true;
}

} // namespace

namespace {

// The node can be any kind: a comment or text under <body> whose value names
// the decoder has no children, so it reads as an empty table (no rows) and
// succeeds.
ChannelInfoReport readChannelInfoList(const tinyxml::Node &list)
{
    using tinyxml::Node, tinyxml::tagIs;
    ChannelInfoReport out;
    for (const Node &c : list.children) {
        // IOTInfo tried first, then ChannelInfo, on every child node's value
        // (a matching comment or text is read as an empty row); anything else
        // sets the type to -1 and is skipped.
        if (tagIs(c.value, "IOTInfo"))
            out.type = 1;
        else if (tagIs(c.value, "ChannelInfo"))
            out.type = 0;
        else {
            out.type = -1;
            continue;
        }
        int channel = 0;
        ChannelInfoRow row;
        if (!contentInfoRow(c, &channel, &row))
            return ChannelInfoReport{}; // the whole report is dropped
        // Channels 0-64 are copied, each into its slot of the 64-slot table
        // on the stack. Channel 64 lands past the table: its channelId goes
        // over the row count, the next words over chnType and the stack
        // canary at x29-0x10, then the saved x29/x30. The row is dropped here
        // and the rest of the report kept.
        if (quint32(channel) < 64)
            out.rows[size_t(channel)] = row;
    }
    out.ok = true;
    return out;
}

// 12 lists fit, a 13th fails the message.
constexpr int kMaxChannelInfoLists = 0x80000 / 0xa410;

} // namespace

ChannelInfoReport parseChannelInfoReport(const QByteArray &xml)
{
    using tinyxml::Node, tinyxml::tagIs, tinyxml::decoderIs;
    Node root;
    if (!tinyxml::readDocument(xml, root) || !tagIs(root.value, "body"))
        return {};
    // A decoder that fails (-1) drops the whole message. The cmd-145 handler
    // then copies the first param of type 5801. So the first node named
    // ChannelInfoList is the report, even a comment, which reads as an empty
    // table of type -1; every later one must still parse. Other decoders'
    // children aren't modelled (their own failures and buffer use).
    ChannelInfoReport first;
    int lists = 0;
    for (const Node &c : root.children) {
        if (!decoderIs(c.value, "ChannelInfoList"))
            continue;
        if (++lists > kMaxChannelInfoLists)
            return {};
        const ChannelInfoReport r = readChannelInfoList(c);
        if (!r.ok)
            return {};
        if (lists == 1)
            first = r;
    }
    return first; // ok only when a list was found
}

int channelInfoListType(const QByteArray &xml)
{
    const ChannelInfoReport report = parseChannelInfoReport(xml);
    return report.ok ? report.type : -1;
}

QVector<ChannelInfoRow> sdkChannelRows(const ChannelInfoReport &report)
{
    QVector<ChannelInfoRow> out;
    for (const auto &row : report.rows) {
        if (!row)
            break;
        out.append(*row);
    }
    return out;
}

QHash<int, bool> cameraStateOnline(const QByteArray &xml)
{
    QHash<int, bool> online;
    const ChannelInfoReport report = parseChannelInfoReport(xml);
    if (!report.ok || report.type != 0)
        return online;
    const QVector<ChannelInfoRow> rows = sdkChannelRows(report);
    for (int ch = 0; ch < rows.size(); ++ch)
        online.insert(ch, rows.at(ch).state == 1);
    return online;
}

QVector<ChannelAlarm> rowsToApply(const AlarmReport &report, int channelCount)
{
    QVector<ChannelAlarm> out;
    const int count = report.range ? report.rows.size() : qMin<int>(report.rows.size(), channelCount);
    for (int i = 0; i < count; ++i) {
        const ChannelAlarm &r = report.rows.at(i);
        if (r.channel < 0 || r.channel >= channelCount)
            break;
        out.append(r);
    }
    return out;
}

api::DetectionState detectionFromBits(quint64 bits)
{
    api::DetectionState d;
    d.motion = bits & kMotion;
    d.person = bits & kPeople;
    d.vehicle = bits & kVehicle;
    d.pet = bits & kDogCat;
    d.face = bits & kFace;
    d.package = bits & kPackage;
    d.visitor = bits & kVisitor;
    return d;
}

static quint64 rowKey(int channel, int lens)
{
    return (quint64(quint32(channel)) << 32) | quint32(lens);
}

QList<int> AlarmStore::apply(const QVector<ChannelAlarm> &report)
{
    QList<int> listed;
    for (const ChannelAlarm &a : report) {
        if (a.bits)
            m_rows.insert(rowKey(a.channel, a.subChannel), a.bits);
        else
            m_rows.remove(rowKey(a.channel, a.subChannel));
        if (!listed.contains(a.channel))
            listed.append(a.channel);
    }
    return listed;
}

quint64 AlarmStore::channelBits(int channel, int lensCount) const
{
    // A channel without lenses reads its -1 entry, one with n lenses its
    // entries 0 .. n-1.
    if (lensCount <= 0)
        return m_rows.value(rowKey(channel, -1));
    quint64 bits = 0;
    for (int lens = 0; lens < lensCount; ++lens)
        bits |= m_rows.value(rowKey(channel, lens));
    return bits;
}

QList<int> AlarmStore::activeChannels() const
{
    QSet<int> set;
    for (auto it = m_rows.cbegin(); it != m_rows.cend(); ++it)
        set.insert(int(it.key() >> 32));
    QList<int> out(set.cbegin(), set.cend());
    std::sort(out.begin(), out.end());
    return out;
}

} // namespace rl::bcalarm
