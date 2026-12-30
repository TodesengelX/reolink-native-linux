#pragma once

#include <QFutureWatcher>
#include <QImage>
#include <QPointer>
#include <QQuickItem>
#include <QVideoFrame>

#include <memory>

class QVideoSink;

namespace rl {

// The last resort for a window that draws without a graphics card. Qt's
// VideoOutput shows nothing there: the picture stays black (issue #70, a KDE
// setting that makes every app draw in software). Put one inside a
// VideoOutput, and it paints that output's frames itself, scaled by the
// processor on a worker thread.
//
// With a graphics card it is inactive: it connects to nothing, never touches a
// frame and has nothing to draw.
class SoftwarePicture : public QQuickItem
{
    Q_OBJECT
    // The window draws in software, so this item shows the video.
    Q_PROPERTY(bool active READ active NOTIFY activeChanged)

public:
    explicit SoftwarePicture(QQuickItem *parent = nullptr);
    ~SoftwarePicture() override;

    bool active() const { return m_active; }

signals:
    void activeChanged();

protected:
    void componentComplete() override;
    void itemChange(ItemChange change, const ItemChangeData &data) override;
    QSGNode *updatePaintNode(QSGNode *old, UpdatePaintNodeData *) override;

private:
    struct Scaler;

    void checkActive();
    void frameArrived();
    void convert();       // starts a conversion, unless one runs or nothing changed
    void converted();
    QRectF contentRect() const;
    int rotation() const; // clockwise degrees: the frame's own plus the output's
    QSize targetSize() const;

    bool m_active = false;
    QPointer<QQuickItem> m_output;
    QPointer<QVideoSink> m_sink;
    QVideoFrame m_frame;  // the newest one
    QImage m_image;       // what is painted
    QVideoFrame m_done;   // the frame, size and rotation of the last conversion
    QSize m_doneSize;
    int m_doneRotation = 0;
    bool m_imageChanged = false;
    std::shared_ptr<Scaler> m_scaler;
    QFutureWatcher<QImage> m_job;
};

} // namespace rl
