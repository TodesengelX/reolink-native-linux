#include "ui/TimelineTrack.h"

#include <QQuickWindow>
#include <QSGGeometryNode>
#include <QSGRectangleNode>
#include <QSGRendererInterface>
#include <QSGVertexColorMaterial>

#include <algorithm>
#include <cmath>
#include <functional>

namespace rl {

using timeline::Bar;
using timeline::Span;

namespace {

// Opacity per layer, as the QML delegates had them.
constexpr float kEventAlpha = 0.95f;
constexpr float kSegmentAlpha = 0.85f;
constexpr float kLaneBackAlpha = 0.25f;
constexpr float kLaneSegmentAlpha = 0.9f;
// Bars: recordings at least 3 px (1 px in a lane), markers 3 px and one
// pixel left of their start; recordings sit 14 px in from the track's edges.
constexpr double kMinSegmentPx = 3, kMinLaneSegmentPx = 1, kMinEventPx = 3, kEventLeftPad = 1;
constexpr float kSegmentInset = 14, kEventTop = 2, kEventBottom = 12, kMinorTickHeight = 8;

QColor colorFrom(const QVariant &v)
{
    if (v.typeId() == QMetaType::QString)
        return QColor::fromString(v.toString());
    return v.value<QColor>();
}

quint32 argbOf(const QColor &c)
{
    return c.isValid() && c.alpha() > 0 ? quint32(c.rgba()) : 0;
}

std::vector<Span> spansFrom(const QVariantList &list, const std::function<quint32(int, const QVariantMap &)> &color)
{
    std::vector<Span> out;
    out.reserve(size_t(list.size()));
    for (int i = 0; i < list.size(); ++i) {
        const QVariantMap m = list.at(i).toMap();
        const quint32 argb = color(i, m);
        out.push_back({m.value(QStringLiteral("start")).toDouble(), m.value(QStringLiteral("end")).toDouble(),
                       argb, i});
    }
    return out;
}

// Every rectangle of one frame, in drawing order.
struct Quad {
    float x0, y0, x1, y1;
    quint32 argb;
    float alpha;
};
struct Painter {
    std::vector<Quad> quads;
    void rect(float x0, float y0, float x1, float y1, quint32 argb, float alpha)
    {
        if (argb != 0)
            quads.push_back({x0, y0, x1, y1, argb, alpha});
    }
};

// The GPU (RHI) path: all of them as one geometry node, two triangles each,
// premultiplied colour per vertex.
QSGNode *geometryNodeFor(QSGNode *old, const std::vector<Quad> &quads)
{
    auto *node = static_cast<QSGGeometryNode *>(old);
    if (!node) {
        node = new QSGGeometryNode;
        auto *geometry = new QSGGeometry(QSGGeometry::defaultAttributes_ColoredPoint2D(), 0);
        geometry->setDrawingMode(QSGGeometry::DrawTriangles);
        node->setGeometry(geometry);
        node->setFlag(QSGNode::OwnsGeometry);
        node->setMaterial(new QSGVertexColorMaterial);
        node->setFlag(QSGNode::OwnsMaterial);
    }
    QSGGeometry *geometry = node->geometry();
    geometry->allocate(int(quads.size() * 6));
    QSGGeometry::ColoredPoint2D *p = geometry->vertexDataAsColoredPoint2D();
    for (const Quad &q : quads) {
        const int a = int(std::lround(qAlpha(q.argb) * q.alpha));
        const auto pm = [a](int c) { return uchar(c * a / 255); };
        const uchar r = pm(qRed(q.argb)), g = pm(qGreen(q.argb)), b = pm(qBlue(q.argb)), al = uchar(a);
        p[0].set(q.x0, q.y0, r, g, b, al);
        p[1].set(q.x1, q.y0, r, g, b, al);
        p[2].set(q.x0, q.y1, r, g, b, al);
        p[3].set(q.x1, q.y0, r, g, b, al);
        p[4].set(q.x1, q.y1, r, g, b, al);
        p[5].set(q.x0, q.y1, r, g, b, al);
        p += 6;
    }
    node->markDirty(QSGNode::DirtyGeometry);
    return node;
}

// The software renderer (VMs, headless captures) draws no custom geometry:
// one rectangle node per bar there, reused. The root is a transform node on
// purpose: that renderer places a node added later by its parent's remembered
// state, which it keeps for transform, clip and opacity nodes only; under a
// plain node new bars land in the window's corner.
QSGNode *rectangleNodesFor(QQuickWindow *window, QSGNode *old, const std::vector<Quad> &quads)
{
    QSGNode *root = old ? old : new QSGTransformNode;
    int have = root->childCount();
    while (have > int(quads.size())) {
        QSGNode *last = root->lastChild();
        root->removeChildNode(last);
        delete last;
        --have;
    }
    QSGNode *child = root->firstChild();
    for (const Quad &q : quads) {
        QSGRectangleNode *rect;
        if (child) {
            rect = static_cast<QSGRectangleNode *>(child);
            child = child->nextSibling();
        } else {
            rect = window->createRectangleNode();
            root->appendChildNode(rect);
        }
        rect->setRect(QRectF(QPointF(q.x0, q.y0), QPointF(q.x1, q.y1)));
        QColor c = QColor::fromRgba(q.argb);
        c.setAlphaF(c.alphaF() * q.alpha);
        rect->setColor(c);
    }
    return root;
}

} // namespace

TimelineTrack::TimelineTrack(QQuickItem *parent)
    : QQuickItem(parent)
{
    setFlag(ItemHasContents);
}

timeline::Mapping TimelineTrack::mapping() const
{
    return {m_viewStart, m_span, width()};
}

void TimelineTrack::setSegments(const QVariantList &list)
{
    m_segmentsRaw = list;
    rebuildSegments();
    emit segmentsChanged();
}

void TimelineTrack::TwoTone::assign(const std::vector<Span> &spans, quint32 alarmArgb)
{
    std::vector<Span> cont, alarmSpans;
    for (const Span &s : spans)
        (s.argb == alarmArgb ? alarmSpans : cont).push_back(s);
    continuous.assign(std::move(cont));
    alarm.assign(std::move(alarmSpans));
}

void TimelineTrack::rebuildSegments()
{
    const quint32 alarm = argbOf(m_alarmColor), cont = argbOf(m_continuousColor);
    m_encrypted.assign(size_t(m_segmentsRaw.size()), false);
    m_hasEncrypted = false;
    std::vector<Span> spans = spansFrom(m_segmentsRaw, [&](int i, const QVariantMap &m) {
        if (m.value(QStringLiteral("encrypted")).toBool()) {
            m_encrypted[size_t(i)] = true;
            m_hasEncrypted = true;
        }
        return m.value(QStringLiteral("type")).toString() == QLatin1String("alarm") ? alarm : cont;
    });
    m_segmentsDrawn.assign(spans, alarm);
    m_segments.assign(std::move(spans));
    updateLocks();
    update();
}

void TimelineTrack::setEvents(const QVariantList &list)
{
    m_eventsRaw = list;
    rebuildEvents();
    emit eventsChanged();
}

static quint32 eventArgb(int, const QVariantMap &m)
{
    return argbOf(colorFrom(m.value(QStringLiteral("color"))));
}

void TimelineTrack::rebuildEvents()
{
    m_events.assign(spansFrom(m_eventsRaw, eventArgb));
    update();
}

void TimelineTrack::setLanes(const QVariantList &list)
{
    m_lanesRaw = list;
    rebuildLanes();
    emit lanesChanged();
}

void TimelineTrack::rebuildLanes()
{
    const quint32 alarm = argbOf(m_alarmColor), cont = argbOf(m_continuousColor);
    m_lanes.clear();
    m_lanes.resize(size_t(m_lanesRaw.size()));
    for (int l = 0; l < m_lanesRaw.size(); ++l) {
        const QVariantMap lane = m_lanesRaw.at(l).toMap();
        m_lanes[size_t(l)].segments.assign(spansFrom(lane.value(QStringLiteral("segments")).toList(),
            [&](int, const QVariantMap &m) {
                return m.value(QStringLiteral("type")).toString() == QLatin1String("alarm") ? alarm : cont;
            }), alarm);
        m_lanes[size_t(l)].events.assign(spansFrom(lane.value(QStringLiteral("events")).toList(), eventArgb));
    }
    update();
}

void TimelineTrack::viewMoved()
{
    updateLocks();
    update();
    emit viewChanged();
}

void TimelineTrack::setViewStart(double v)
{
    if (v != m_viewStart) {
        m_viewStart = v;
        viewMoved();
    }
}

void TimelineTrack::setVisibleSpan(double v)
{
    if (v != m_span) {
        m_span = v;
        viewMoved();
    }
}

void TimelineTrack::setTickStep(double v)
{
    if (v != m_tickStep) {
        m_tickStep = v;
        update();
        emit viewChanged();
    }
}

void TimelineTrack::setRangeEnd(double v)
{
    if (v != m_rangeEnd) {
        m_rangeEnd = v;
        update();
        emit viewChanged();
    }
}

#define RL_METRIC_SETTER(name, member)          \
    void TimelineTrack::name(double v)          \
    {                                           \
        if (v != member) {                      \
            member = v;                         \
            updateLocks();                      \
            update();                           \
            emit metricsChanged();              \
        }                                       \
    }
RL_METRIC_SETTER(setTrackHeight, m_trackHeight)
RL_METRIC_SETTER(setLaneHeight, m_laneHeight)
RL_METRIC_SETTER(setLaneGap, m_laneGap)
#undef RL_METRIC_SETTER

void TimelineTrack::setAlarmColor(const QColor &c)
{
    if (c != m_alarmColor) {
        m_alarmColor = c;
        rebuildSegments();
        rebuildLanes();
        emit colorsChanged();
    }
}

void TimelineTrack::setContinuousColor(const QColor &c)
{
    if (c != m_continuousColor) {
        m_continuousColor = c;
        rebuildSegments();
        rebuildLanes();
        emit colorsChanged();
    }
}

void TimelineTrack::setTickColor(const QColor &c)
{
    if (c != m_tickColor) {
        m_tickColor = c;
        update();
        emit colorsChanged();
    }
}

void TimelineTrack::setLaneBackColor(const QColor &c)
{
    if (c != m_laneBackColor) {
        m_laneBackColor = c;
        update();
        emit colorsChanged();
    }
}

void TimelineTrack::geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry)
{
    QQuickItem::geometryChange(newGeometry, oldGeometry);
    if (newGeometry.size() != oldGeometry.size()) {
        updateLocks();
        update();
    }
}

// The lock icon sits centred on each encrypted recording at least 14 px wide.
void TimelineTrack::updateLocks()
{
    std::vector<double> locks;
    if (m_hasEncrypted) {
        const timeline::Mapping map = mapping();
        const auto [first, last] = m_segments.candidates(map.viewStart, map.viewStart + map.span);
        for (size_t i = first; i < last; ++i) {
            const Span &s = m_segments.spans()[i];
            if (!m_encrypted[size_t(s.index)] || s.end < map.viewStart)
                continue;
            const double x0 = map.x(s.start);
            const double w = std::max(kMinSegmentPx, map.x(s.end) - x0);
            if (w >= 14)
                locks.push_back(x0 + w / 2);
        }
    }
    if (locks != m_locks) {
        m_locks = std::move(locks);
        ++m_lockRevision;
        emit locksChanged();
    }
}

QVariant TimelineTrack::segmentNear(double sec, double toleranceSec) const
{
    const int i = m_segments.near(sec, toleranceSec);
    return i >= 0 && i < m_segmentsRaw.size() ? m_segmentsRaw.at(i) : QVariant();
}

std::vector<Bar> TimelineTrack::segmentBars() const
{
    std::vector<Bar> out;
    timeline::appendBars(m_segmentsDrawn.continuous, mapping(), kMinSegmentPx, 0, out);
    timeline::appendBars(m_segmentsDrawn.alarm, mapping(), kMinSegmentPx, 0, out);
    return out;
}

std::vector<Bar> TimelineTrack::eventBars() const
{
    std::vector<Bar> out;
    timeline::appendBars(m_events, mapping(), kMinEventPx, kEventLeftPad, out);
    return out;
}

QSGNode *TimelineTrack::updatePaintNode(QSGNode *old, UpdatePaintNodeData *)
{
    const timeline::Mapping map = mapping();
    const float w = float(width());
    const float th = float(m_trackHeight);

    // Collect every bar first so the geometry is allocated once.
    const std::vector<Bar> events = eventBars();
    const std::vector<Bar> segments = segmentBars();
    const std::vector<double> ticks =
        timeline::tickSeconds(map.viewStart, std::min(map.viewStart + map.span, m_rangeEnd), m_tickStep);
    struct LaneBars { std::vector<Bar> segments, events; };
    std::vector<LaneBars> lanes(m_lanes.size());
    size_t count = events.size() + segments.size() + ticks.size();
    for (size_t l = 0; l < m_lanes.size(); ++l) {
        timeline::appendBars(m_lanes[l].segments.continuous, map, kMinLaneSegmentPx, 0, lanes[l].segments);
        timeline::appendBars(m_lanes[l].segments.alarm, map, kMinLaneSegmentPx, 0, lanes[l].segments);
        timeline::appendBars(m_lanes[l].events, map, kMinEventPx, kEventLeftPad, lanes[l].events);
        count += 1 + lanes[l].segments.size() + lanes[l].events.size();
    }

    Painter paint;
    paint.quads.reserve(count);

    // Detection markers in the strip above the recordings.
    for (const Bar &b : events)
        paint.rect(b.x0, kEventTop, b.x1, kEventBottom, b.argb, kEventAlpha);
    // Recordings: continuous, then alarm on top.
    for (const Bar &b : segments)
        paint.rect(b.x0, kSegmentInset, b.x1, th - kSegmentInset, b.argb, kSegmentAlpha);
    // Tick lines, full height at each quarter of a day.
    const quint32 tick = argbOf(m_tickColor);
    for (double t : ticks) {
        const float x = float(map.x(t));
        const bool quarter = std::fmod(timeline::secondOfDay(t), 21600.0) == 0;
        paint.rect(x, 0, x + 1, quarter ? th : kMinorTickHeight, tick, 1.f);
    }
    // Per-camera lanes under the track: an empty strip behind (a camera with
    // no footage still reads as present), its recordings, its detections.
    const quint32 laneBack = argbOf(m_laneBackColor);
    for (size_t l = 0; l < lanes.size(); ++l) {
        const float y0 = th + float(l) * float(m_laneHeight + m_laneGap);
        const float y1 = y0 + float(m_laneHeight);
        paint.rect(0, y0, w, y1, laneBack, kLaneBackAlpha);
        for (const Bar &b : lanes[l].segments)
            paint.rect(b.x0, y0, b.x1, y1, b.argb, kLaneSegmentAlpha);
        for (const Bar &b : lanes[l].events)
            paint.rect(b.x0, y0, b.x1, y1, b.argb, 1.f);
    }

    if (window()->rendererInterface()->graphicsApi() == QSGRendererInterface::Software)
        return rectangleNodesFor(window(), old, paint.quads);
    return geometryNodeFor(old, paint.quads);
}

} // namespace rl
