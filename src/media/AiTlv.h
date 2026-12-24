#pragma once

#include <QByteArray>
#include <QVector>

#include <array>

namespace rl {

// The AI target boxes a camera sends inside its video frames: the TLV data in
// a BCMedia video frame's extra header (after the 8-byte time/size prefix on
// an I-frame; the whole extra header on a P-frame).
class AiTlvParser
{
public:
    struct Box {
        quint16 x = 0, y = 0, w = 0, h = 0; // in the list's own width x height space
    };
    struct List {
        quint16 width = 0; // The coordinate space of the boxes
        quint16 height = 0;
        QVector<Box> boxes; // At most 16
    };
    struct Frame {
        std::array<List, 3> lists;
        bool rotated = false; // Encoder turned 90 degrees
        // The picture type byte: 1-3 = a fisheye picture.
        int picType = 0;
        bool any() const
        {
            return !lists[0].boxes.isEmpty() || !lists[1].boxes.isEmpty()
                   || !lists[2].boxes.isEmpty();
        }
    };

    // One frame's TLV bytes. Keeps the previous frame (a list can be sent as
    // "same as before") and the rotate byte.
    Frame parse(const QByteArray &tlv);

private:
    void parseLevel(const uchar *p, int len, int outer, int inner, std::array<List, 3> &out);

    std::array<List, 3> m_prev; // The last frame, before rotation
    bool m_rotate = false;
    int m_picType = 0; // This, kept across frames (TLV id 0x54)
    int m_depth = 0;
};

} // namespace rl
