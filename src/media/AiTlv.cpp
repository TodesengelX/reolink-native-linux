#include "AiTlv.h"

#include <QtEndian>

#include <lz4frame.h>

namespace rl {

namespace {

quint16 le16(const uchar *p) { return qFromLittleEndian<quint16>(p); }

// Empty on error.
QByteArray lz4Frame(const uchar *src, int len)
{
    LZ4F_dctx *ctx = nullptr;
    if (LZ4F_isError(LZ4F_createDecompressionContext(&ctx, LZ4F_VERSION)))
        return {};
    QByteArray out(0x40000, Qt::Uninitialized);
    size_t outPos = 0;
    const uchar *p = src;
    const uchar *end = src + len;
    bool ok = true;
    while (p < end && outPos < size_t(out.size())) {
        size_t dst = size_t(out.size()) - outPos;
        size_t in = size_t(end - p);
        const size_t rc = LZ4F_decompress(ctx, out.data() + outPos, &dst, p, &in, nullptr);
        if (LZ4F_isError(rc)) {
            ok = false;
            break;
        }
        p += in;
        outPos += dst;
        if (rc == 0 || (in == 0 && dst == 0))
            break;
    }
    LZ4F_freeDecompressionContext(ctx);
    if (!ok)
        return {};
    out.truncate(int(outPos));
    return out;
}

// The map [outer][inner][tag] -> field id; 151 entries. A key not in it stops
// the level.
struct TlvType {
    int outer, inner, tag, id;
};
const TlvType kTlvTypes[] = {
    {1, 1, 1, 0x0a},
    {1, 1, 2, 0x0b},
    {1, 1, 3, 0x0c},
    {1, 1, 4, 0x0d},
    {1, 1, 5, 0x09},
    {1, 2, 1, 0x0f},
    {1, 2, 2, 0x10},
    {1, 2, 3, 0x11},
    {1, 2, 4, 0x12},
    {1, 2, 5, 0x0e},
    {1, 3, 1, 0x14},
    {1, 3, 2, 0x15},
    {1, 3, 3, 0x16},
    {1, 3, 4, 0x17},
    {1, 3, 5, 0x13},
    {1, 3, 6, 0x18},
    {1, 3, 7, 0x19},
    {1, 5, 1, 0x1b},
    {1, 5, 2, 0x1c},
    {1, 5, 3, 0x1d},
    {1, 5, 4, 0x1e},
    {1, 5, 5, 0x1a},
    {1, 6, 1, 0x67},
    {1, 6, 2, 0x69},
    {1, 6, 3, 0x6a},
    {1, 6, 5, 0x68},
    {1, 6, 8, 0x6b},
    {2, 1, 1, 0x20},
    {2, 1, 2, 0x21},
    {2, 1, 3, 0x22},
    {2, 1, 4, 0x23},
    {2, 1, 5, 0x1f},
    {2, 2, 1, 0x25},
    {2, 2, 2, 0x26},
    {2, 2, 3, 0x27},
    {2, 2, 4, 0x28},
    {2, 2, 5, 0x24},
    {2, 3, 1, 0x2a},
    {2, 3, 2, 0x2b},
    {2, 3, 3, 0x2c},
    {2, 3, 4, 0x2d},
    {2, 3, 5, 0x29},
    {2, 3, 6, 0x2e},
    {2, 3, 7, 0x2f},
    {2, 5, 1, 0x31},
    {2, 5, 2, 0x32},
    {2, 5, 3, 0x33},
    {2, 5, 4, 0x34},
    {2, 5, 5, 0x30},
    {2, 6, 1, 0x6c},
    {2, 6, 2, 0x6e},
    {2, 6, 3, 0x6f},
    {2, 6, 5, 0x6d},
    {2, 6, 8, 0x70},
    {3, 1, 1, 0x36},
    {3, 1, 2, 0x37},
    {3, 1, 3, 0x38},
    {3, 1, 4, 0x39},
    {3, 1, 5, 0x35},
    {3, 2, 1, 0x3b},
    {3, 2, 2, 0x3c},
    {3, 2, 3, 0x3d},
    {3, 2, 4, 0x3e},
    {3, 2, 5, 0x3a},
    {3, 3, 1, 0x40},
    {3, 3, 2, 0x41},
    {3, 3, 3, 0x42},
    {3, 3, 4, 0x43},
    {3, 3, 5, 0x3f},
    {3, 3, 6, 0x44},
    {3, 3, 7, 0x45},
    {3, 5, 1, 0x47},
    {3, 5, 2, 0x48},
    {3, 5, 3, 0x49},
    {3, 5, 4, 0x4a},
    {3, 5, 5, 0x46},
    {3, 6, 1, 0x71},
    {3, 6, 2, 0x73},
    {3, 6, 3, 0x74},
    {3, 6, 5, 0x72},
    {3, 6, 8, 0x75},
    {5, 5, 1, 0x5c},
    {5, 5, 2, 0x5d},
    {5, 5, 3, 0x5e},
    {6, 6, 1, 0x78},
    {6, 6, 2, 0x79},
    {6, 6, 3, 0x7a},
    {6, 6, 4, 0x7b},
    {6, 6, 5, 0x7c},
    {248, 2, 1, 0x07},
    {248, 2, 2, 0x08},
    {249, 249, 1, 0x56},
    {249, 249, 2, 0x57},
    {249, 249, 3, 0x58},
    {249, 249, 4, 0x59},
    {249, 249, 5, 0x5a},
    {249, 249, 6, 0x5b},
    {251, 251, 1, 0x54},
    {251, 251, 2, 0x55},
    {253, 2, 1, 0x05},
    {253, 2, 2, 0x06},
    {254, 2, 1, 0x03},
    {254, 2, 2, 0x04},
    {255, 1, 1, 0x00},
    {255, 2, 1, 0x01},
    {255, 2, 2, 0x02},
    {300, 1, 1, 0x5f},
    {300, 1, 2, 0x60},
    {300, 1, 3, 0x61},
    {300, 1, 4, 0x62},
    {300, 1, 5, 0x63},
    {300, 1, 6, 0x64},
    {300, 1, 7, 0x65},
    {300, 1, 8, 0x66},
    {300, 2, 1, 0x5f},
    {300, 2, 2, 0x60},
    {300, 2, 3, 0x61},
    {300, 2, 4, 0x62},
    {300, 2, 5, 0x63},
    {300, 2, 6, 0x64},
    {300, 2, 7, 0x65},
    {300, 3, 1, 0x5f},
    {300, 3, 2, 0x60},
    {300, 3, 3, 0x61},
    {300, 3, 4, 0x62},
    {300, 3, 5, 0x63},
    {300, 3, 6, 0x64},
    {300, 3, 7, 0x65},
    {300, 4, 1, 0x5f},
    {300, 4, 2, 0x60},
    {300, 4, 3, 0x61},
    {300, 4, 4, 0x62},
    {300, 4, 5, 0x63},
    {300, 4, 6, 0x64},
    {300, 4, 7, 0x65},
    {300, 5, 1, 0x5f},
    {300, 5, 2, 0x60},
    {300, 5, 3, 0x61},
    {300, 5, 4, 0x62},
    {300, 5, 5, 0x63},
    {300, 5, 6, 0x64},
    {300, 5, 7, 0x65},
    {0xabcdef, 1, 3, 0x4b},
    {0xabcdef, 1, 4, 0x4c},
    {0xabcdef, 2, 3, 0x4d},
    {0xabcdef, 2, 4, 0x4e},
    {0xabcdef, 3, 3, 0x4f},
    {0xabcdef, 3, 4, 0x50},
    {0xabcdef, 3, 6, 0x51},
    {0xabcdef, 5, 3, 0x52},
    {0xabcdef, 5, 4, 0x53},
};

int tlvId(int outer, int inner, int tag)
{
    for (const TlvType &t : kTlvTypes) {
        if (t.outer == outer && t.inner == inner && t.tag == tag)
            return t.id;
    }
    return -1;
}

// Outer 3 is the block the motion track reads: ids 0x35-0x39 the list,
// 0x3f-0x45, 0x3a-0x3e. 0x37/0x41/0x3c copy the list from the previous frame,
// 0x38/ 0x42/0x3d set the boxes' width/height, 0x39/0x43/0x44/0x45/ 0x3e add
// a box. 0x56 is the rotate byte (this+ 0x5fdc). Ids 1/3/5/7 are the "lz4"
// marker, 2/4/6/8 LZ4 frames: only id 2 is parsed again from the top into
// this frame; 4/6/8 feed other blocks.
enum class Leaf { Ignore, Prev, Size, Box13, Box14, Box16, Rotate, PicType, Lz4Mark, Lz4Top, Lz4Other };

Leaf leafOf(int id, int *list)
{
    *list = -1;
    switch (id) {
    case 0x37: *list = 0; return Leaf::Prev;
    case 0x41: *list = 1; return Leaf::Prev;
    case 0x3c: *list = 2; return Leaf::Prev;
    case 0x38: *list = 0; return Leaf::Size;
    case 0x42: *list = 1; return Leaf::Size;
    case 0x3d: *list = 2; return Leaf::Size;
    case 0x39: *list = 0; return Leaf::Box13;
    case 0x43: *list = 1; return Leaf::Box13;
    case 0x44: *list = 1; return Leaf::Box14;
    case 0x45: *list = 1; return Leaf::Box16;
    case 0x3e: *list = 2; return Leaf::Box13;
    case 0x56: return Leaf::Rotate;
    case 0x54: return Leaf::PicType;
    case 1: case 3: case 5: case 7: return Leaf::Lz4Mark;
    case 2: return Leaf::Lz4Top;
    case 4: case 6: case 8: return Leaf::Lz4Other;
    default: return Leaf::Ignore;
    }
}

} // namespace

// Elements of [tag u8][len u16 LE][value]; a zero tag or an element past the
// end stops the level. At the top, tags 5/6/0xf9/0xfb open a level keyed
// (tag, tag), others (tag, 0); a (outer, 0) level opens (outer, tag); a full
// key looks the tag up, and a tag not in the table stops that level.
void AiTlvParser::parseLevel(const uchar *p, int len, int outer, int inner, std::array<List, 3> &out)
{
    if (!p || len < 3 || m_depth > 8)
        return;
    ++m_depth;
    int pos = 0;
    while (len - pos >= 3) {
        const int tag = p[pos];
        const int vlen = le16(p + pos + 1);
        const int vpos = pos + 3;
        if (vpos + vlen > len || tag == 0)
            break;
        const uchar *v = p + vpos;
        pos = vpos + vlen;

        if (outer == 0) {
            const bool keyed = tag == 5 || tag == 6 || tag == 0xf9 || tag == 0xfb;
            parseLevel(v, vlen, tag, keyed ? tag : 0, out);
            continue;
        }
        if (inner == 0) {
            parseLevel(v, vlen, outer, tag, out);
            continue;
        }
        const int id = tlvId(outer, inner, tag);
        if (id < 0)
            break;
        int li = -1;
        const Leaf leaf = leafOf(id, &li);
        bool stop = false;
        switch (leaf) {
        case Leaf::Ignore:
            break;
        case Leaf::Prev:
            out[li] = m_prev[li];
            break;
        case Leaf::Size:
            if (vlen >= 4) {
                out[li].width = le16(v);
                out[li].height = le16(v + 2);
            }
            break;
        case Leaf::Box13:
        case Leaf::Box14:
        case Leaf::Box16: {
            // The element length must match the id's record (0x39/0x3e/0x43
            // 13 bytes, 0x44 14, 0x45 16); at most 16 boxes.
            const int need = leaf == Leaf::Box13 ? 13 : leaf == Leaf::Box14 ? 14 : 16;
            if (vlen == need && out[li].boxes.size() < 16) {
                const quint16 x1 = le16(v), y1 = le16(v + 2), x2 = le16(v + 4), y2 = le16(v + 6);
                Box b;
                b.x = x1;
                b.y = y1;
                b.w = quint16(x2 - x1);
                b.h = quint16(y2 - y1);
                out[li].boxes.append(b);
            }
            break;
        }
        case Leaf::Rotate:
            if (vlen >= 1)
                m_rotate = v[0] == 1;
            break;
        case Leaf::PicType:
            if (vlen >= 1)
                m_picType = v[0];
            break;
        case Leaf::Lz4Mark:
            // Ids 1/3/5/7: the value must start "lz4", else the level ends.
            if (vlen < 3 || qstrncmp(reinterpret_cast<const char *>(v), "lz4", 3) != 0
                || len - pos <= 2)
                stop = true;
            break;
        case Leaf::Lz4Top: {
            const QByteArray raw = lz4Frame(v, vlen);
            if (raw.isEmpty())
                stop = true;
            else
                parseLevel(reinterpret_cast<const uchar *>(raw.constData()), int(raw.size()), 0, 0, out);
            break;
        }
        case Leaf::Lz4Other:
            if (lz4Frame(v, vlen).isEmpty())
                stop = true;
            break;
        }
        if (stop)
            break;
    }
    --m_depth;
}

AiTlvParser::Frame AiTlvParser::parse(const QByteArray &tlv)
{
    Frame f;
    std::array<List, 3> lists;
    parseLevel(reinterpret_cast<const uchar *>(tlv.constData()), int(tlv.size()), 0, 0, lists);
    m_prev = lists; // This keeps the frame before the turn below
    // With the rotate byte at 1, every list swaps its width/height and each
    // box turns: x' = H - (y + h), y' = x, w' = h, h' = w.
    if (m_rotate) {
        for (List &l : lists) {
            const quint16 H = l.height;
            l.height = l.width;
            l.width = H;
            for (Box &b : l.boxes) {
                const Box o = b;
                b.x = quint16(H - (o.h + o.y));
                b.y = o.x;
                b.w = o.h;
                b.h = o.w;
            }
        }
    }
    f.lists = lists;
    f.rotated = m_rotate;
    f.picType = m_picType;
    return f;
}

} // namespace rl
