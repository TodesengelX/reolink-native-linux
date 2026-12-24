#include "BaichuanRecording.h"

#include "protocol/TinyXml.h"

namespace rl::bcrecording {

namespace {

using tinyxml::Node;

// Looks at the list's first child and the 199 after it (records or not).
constexpr int kListChildren = 200;

// For the fields the search session reads. The record's own name must match
// the start of "FileInfo"; channelId reads as an int of 0..63, handle as an
// int; either failing fails the record. The other fields' own checks aren't
// modelled.
bool readRecord(const Node &node, FileInfoRecord *out)
{
    if (!tinyxml::tagIs(node.value, "FileInfo"))
        return false;
    FileInfoRecord rec;
    for (const Node &c : node.children) {
        if (tinyxml::tagIs(c.value, "channelId")) {
            int v = 0;
            if (!tinyxml::sdkInt(c, &v) || quint32(v) > 63)
                return false;
            rec.channelId = v;
        } else if (tinyxml::tagIs(c.value, "handle")) {
            if (!tinyxml::sdkInt(c, &rec.handle))
                return false;
            rec.hasHandle = true;
        }
    }
    *out = rec;
    return true;
}

bool readList(const Node &list, QList<FileInfoRecord> *out)
{
    // Every child whose name starts with "bFinished" is read as an int; the
    // last one wins, and one that doesn't read fails the list.
    bool finishedSeen = false;
    int finished = 0;
    for (const Node &c : list.children) {
        if (!tinyxml::startsWithTag(c.value, "bFinished"))
            continue;
        if (!tinyxml::sdkInt(c, &finished))
            return false;
        finishedSeen = true;
    }
    // Records: children whose name starts with "FileInfo" (strncasecmp 8);
    // the record parser then fails any longer name.
    QList<FileInfoRecord> records;
    const int n = std::min<int>(int(list.children.size()), kListChildren);
    for (int i = 0; i < n; ++i) {
        const Node &c = list.children[size_t(i)];
        if (!tinyxml::startsWithTag(c.value, "FileInfo"))
            continue;
        FileInfoRecord rec;
        if (!readRecord(c, &rec))
            return false;
        records.append(rec);
    }
    // The flag goes into the last record; with no record it makes one of its
    // own, channelId -1.
    if (finishedSeen) {
        if (records.isEmpty()) {
            FileInfoRecord rec;
            rec.channelId = -1;
            records.append(rec);
        }
        records.last().finished = finished;
    }
    *out = records;
    return true;
}

} // namespace

FileInfoListReply readFileInfoList(const QByteArray &xml)
{
    // The first element must match the start of "body"; each child goes to
    // its decoder by name (strncasecmp(decoder, name, 31)). A decoder that
    // fails drops the whole message; the search handler reads the first
    // (FileInfoList), and none fails the step ("Line(%-5d) failed."). Other
    // decoders' failures and the param and buffer limits aren't modelled.
    FileInfoListReply reply;
    Node root;
    if (!tinyxml::readDocument(xml, root) || !tinyxml::tagIs(root.value, "body"))
        return reply;
    bool found = false;
    for (const Node &c : root.children) {
        if (!tinyxml::decoderIs(c.value, "FileInfoList"))
            continue;
        QList<FileInfoRecord> records;
        if (!readList(c, &records))
            return {};
        if (!found)
            reply.records = records;
        found = true;
    }
    reply.ok = found;
    return reply;
}

} // namespace rl::bcrecording
