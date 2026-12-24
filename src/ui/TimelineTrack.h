#pragma once

#include "ui/TimelineGeometry.h"

#include <QColor>
#include <QQuickItem>
#include <QVariantList>

namespace rl {

// The playback timeline's drawn layer: recordings, detection markers, tick
// lines and the per-camera lanes, all in one scene-graph node. A pan or zoom
// only refills the bars that are in view (binary search on sorted spans), so
// it costs the same for a quiet day and for 1200 recordings on an ultrawide.
// Timeline.qml keeps the interaction, labels, playhead and overlays.
//
// Colours come in from Theme.qml as properties; nothing here picks a colour.
class TimelineTrack : public QQuickItem
{
    Q_OBJECT
    // [{ start, end, type, encrypted }]: "alarm" draws in alarmColor, the rest
    // in continuousColor.
    Q_PROPERTY(QVariantList segments READ segments WRITE setSegments NOTIFY segmentsChanged)
    // [{ start, end, color }] (a transparent / missing colour = hidden).
    Q_PROPERTY(QVariantList events READ events WRITE setEvents NOTIFY eventsChanged)
    // [{ segments, events }] per camera, entries as above.
    Q_PROPERTY(QVariantList lanes READ lanes WRITE setLanes NOTIFY lanesChanged)

    Q_PROPERTY(double viewStart READ viewStart WRITE setViewStart NOTIFY viewChanged)
    Q_PROPERTY(double visibleSpan READ visibleSpan WRITE setVisibleSpan NOTIFY viewChanged)
    Q_PROPERTY(double tickStep READ tickStep WRITE setTickStep NOTIFY viewChanged)
    Q_PROPERTY(double rangeEnd READ rangeEnd WRITE setRangeEnd NOTIFY viewChanged)

    Q_PROPERTY(double trackHeight MEMBER m_trackHeight WRITE setTrackHeight NOTIFY metricsChanged)
    Q_PROPERTY(double laneHeight MEMBER m_laneHeight WRITE setLaneHeight NOTIFY metricsChanged)
    Q_PROPERTY(double laneGap MEMBER m_laneGap WRITE setLaneGap NOTIFY metricsChanged)

    Q_PROPERTY(QColor alarmColor MEMBER m_alarmColor WRITE setAlarmColor NOTIFY colorsChanged)
    Q_PROPERTY(QColor continuousColor MEMBER m_continuousColor WRITE setContinuousColor NOTIFY colorsChanged)
    Q_PROPERTY(QColor tickColor MEMBER m_tickColor WRITE setTickColor NOTIFY colorsChanged)
    Q_PROPERTY(QColor laneBackColor MEMBER m_laneBackColor WRITE setLaneBackColor NOTIFY colorsChanged)

    // Encrypted recordings wide enough for a lock icon, for the QML overlay:
    // lockCount() / lockX(i) (centre) change with lockRevision.
    Q_PROPERTY(bool hasEncrypted READ hasEncrypted NOTIFY segmentsChanged)
    Q_PROPERTY(int lockRevision READ lockRevision NOTIFY locksChanged)

public:
    explicit TimelineTrack(QQuickItem *parent = nullptr);

    QVariantList segments() const { return m_segmentsRaw; }
    void setSegments(const QVariantList &list);
    QVariantList events() const { return m_eventsRaw; }
    void setEvents(const QVariantList &list);
    QVariantList lanes() const { return m_lanesRaw; }
    void setLanes(const QVariantList &list);

    double viewStart() const { return m_viewStart; }
    void setViewStart(double v);
    double visibleSpan() const { return m_span; }
    void setVisibleSpan(double v);
    double tickStep() const { return m_tickStep; }
    void setTickStep(double v);
    double rangeEnd() const { return m_rangeEnd; }
    void setRangeEnd(double v);
    void setTrackHeight(double v);
    void setLaneHeight(double v);
    void setLaneGap(double v);
    void setAlarmColor(const QColor &c);
    void setContinuousColor(const QColor &c);
    void setTickColor(const QColor &c);
    void setLaneBackColor(const QColor &c);

    bool hasEncrypted() const { return m_hasEncrypted; }
    int lockRevision() const { return m_lockRevision; }
    Q_INVOKABLE int lockCount() const { return int(m_locks.size()); }
    Q_INVOKABLE double lockX(int i) const { return i >= 0 && i < int(m_locks.size()) ? m_locks[size_t(i)] : -100; }

    // The recording a click at `sec` belongs to (see SpanIndex::near): the
    // original segment map, or null.
    Q_INVOKABLE QVariant segmentNear(double sec, double toleranceSec) const;

    // Bars for the main track's recordings / markers in the current view
    // (also what the tests and the bench look at).
    std::vector<timeline::Bar> segmentBars() const;
    std::vector<timeline::Bar> eventBars() const;

signals:
    void segmentsChanged();
    void eventsChanged();
    void lanesChanged();
    void viewChanged();
    void metricsChanged();
    void colorsChanged();
    void locksChanged();

protected:
    QSGNode *updatePaintNode(QSGNode *old, UpdatePaintNodeData *) override;
    void geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry) override;

private:
    // Recordings are drawn continuous first, alarm second, so an alarm
    // recording is never hidden under a continuous one.
    struct TwoTone {
        timeline::SpanIndex continuous;
        timeline::SpanIndex alarm;
        void assign(const std::vector<timeline::Span> &spans, quint32 alarmArgb);
    };
    struct Lane {
        TwoTone segments;
        timeline::SpanIndex events;
    };
    timeline::Mapping mapping() const;
    void rebuildSegments();
    void rebuildEvents();
    void rebuildLanes();
    void viewMoved();
    void updateLocks();

    QVariantList m_segmentsRaw, m_eventsRaw, m_lanesRaw;
    timeline::SpanIndex m_segments, m_events;   // all recordings: hit-testing
    TwoTone m_segmentsDrawn;
    std::vector<Lane> m_lanes;
    std::vector<bool> m_encrypted;      // by original segment index
    bool m_hasEncrypted = false;
    std::vector<double> m_locks;
    int m_lockRevision = 0;

    double m_viewStart = 0, m_span = 86400, m_tickStep = 3600, m_rangeEnd = 86400;
    double m_trackHeight = 64, m_laneHeight = 7, m_laneGap = 3;
    QColor m_alarmColor, m_continuousColor, m_tickColor, m_laneBackColor;
};

} // namespace rl
