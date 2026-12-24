#include "DetectionEdges.h"

namespace rl {

static bool anyAi(const api::DetectionState &s)
{
    return s.person || s.vehicle || s.pet || s.face || s.package;
}

QStringList detectionEdges(const api::DetectionState &prev, const api::DetectionState &now)
{
    QStringList out;
    auto edge = [&](bool on, bool was, const char *type) {
        if (on && !was)
            out.append(QString::fromLatin1(type));
    };
    edge(now.person, prev.person, "person");
    edge(now.vehicle, prev.vehicle, "vehicle");
    edge(now.pet, prev.pet, "pet");
    edge(now.face, prev.face, "face");
    edge(now.package, prev.package, "package");
    edge(now.visitor, prev.visitor, "visitor");
    if (!anyAi(now))
        edge(now.motion, prev.motion || anyAi(prev), "motion");
    return out;
}

QStringList DetectionTable::apply(qint64 hostId, int channel, const api::DetectionState &now)
{
    api::DetectionState &last = m_last[{hostId, channel}];
    const QStringList edges = detectionEdges(last, now);
    last = now;
    return edges;
}

QStringList DetectionTable::applyAt(qint64 hostId, int channel, const api::DetectionState &now,
                                    quint64 gen)
{
    if (gen != generation(hostId))
        return {};
    return apply(hostId, channel, now);
}

void DetectionTable::resetHost(qint64 hostId)
{
    for (auto it = m_last.begin(); it != m_last.end();)
        it = it.key().first == hostId ? m_last.erase(it) : std::next(it);
    ++m_gen[hostId];
}

} // namespace rl
