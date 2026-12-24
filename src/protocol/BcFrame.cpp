#include "BcFrame.h"

#include <QtEndian>

namespace rl::bc {

FrameStart checkFrameStart(const QByteArray &buf, qsizetype at)
{
    if (buf.size() - at < 4)
        return FrameStart::NeedMore;
    const quint32 magic = qFromLittleEndian<quint32>(buf.constData() + at);
    if (magic == kFrameMagic)
        return FrameStart::Valid;
    if (magic != kFrameMagicRev)
        return FrameStart::Invalid;
    if (buf.size() - at < 8)
        return FrameStart::NeedMore;
    return qFromLittleEndian<quint32>(buf.constData() + at + 4) == kReverseMagicCmd ? FrameStart::Valid
                                                                                 : FrameStart::Invalid;
}

qsizetype resyncFrame(QByteArray &buf, qsizetype from)
{
    from = qBound<qsizetype>(0, from, buf.size());
    qsizetype cut = -1;
    for (qsizetype i = from; i + 4 <= buf.size(); ++i) {
        if (checkFrameStart(buf, i) != FrameStart::Invalid) {
            cut = i;
            break;
        }
    }
    if (cut < 0)
        cut = qMax(from, buf.size() - 3);
    buf.remove(0, cut);
    return cut;
}

} // namespace rl::bc
