#pragma once

#include "device/PanoramaStore.h"

#include <QHash>
#include <QMap>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QThreadPool>
#include <QVariantMap>

#include <functional>
#include <memory>
#include <optional>

namespace rl {

// A session runs from the start request until the camera's pictures are
// stitched or it fails / stops.
//   - each file report (DeviceManager::panoramaStitchFileReport / Finished)
//     is consumed in order; the stitch parameters pick the stitcher's config,
//     pictures that come before them wait.
//   - pictures go to our PanoramaStitcher as they arrive; progress =
//     submitted / expected (the stitchParam's images count).
//   - once the device finished and every expected picture is in, the metadata
//     is written, the panorama is finalized and stored with
//     PanoramaStore::commit (the old result is replaced).
//   - failures, a stop and a device clear end the session; its work folder
//     goes. The state machine runs on the GUI thread; the stitcher runs off
//     it, its jobs one at a time in order (one worker thread, or the executor
//     given).
class PanoramaSessions : public QObject
{
    Q_OBJECT
public:
    enum State {
        WaitingDeviceReport,
        ReceivingDeviceReport,
        DeviceReportCompleted,
        Cancelled,
        Completed,
        Failed,
    };
    using Executor = std::function<void(std::function<void()>)>;

    explicit PanoramaSessions(PanoramaStore store, QObject *parent = nullptr, Executor executor = {});
    ~PanoramaSessions() override;

    const PanoramaStore &store() const { return m_store; }

    struct Token {
        qint64 value = 0;   // 0 = the work folder could not be made
        QString processDir; // the start request's saveDir
    };
    // Ends the device's other lens / channel session and this key's old one,
    // makes a fresh work folder, emits "started".
    Token startLocal(const PanoramaKey &key);
    // Ends the key's session, emits "stopped".
    void stopLocal(const PanoramaKey &key);
    // Only when `token` still is the key's session; false (and nothing
    // emitted) otherwise.
    bool stopLocalIfCurrent(const PanoramaKey &key, qint64 token);
    // A failure stops that call's local session if it still is the current
    // one; a stale call's failure is ignored and counts as a success. Returns
    // the call's outcome (false = show the failure).
    bool startAnswered(const PanoramaKey &key, qint64 token, bool ok, const QString &error);
    // Every session of a device (it went away).
    void clearDevice(const QString &device);
    // Every lens session of one channel (the channel went offline, or its
    // camera changed). Same outcome as clearDevice.
    void clearChannel(const QString &device, int channel);

    bool isLocalSession(const PanoramaKey &key) const;
    bool isCurrent(const PanoramaKey &key, qint64 token) const;
    bool hasCompletedDeviceReport(const PanoramaKey &key) const;
    std::optional<State> state(const PanoramaKey &key) const;
    struct Progress {
        int submitted = 0;
        int expected = 0;
        // Submitted * 100 / expected, 0..99 (100 only comes with the
        // completion), 0 without expected.
        int percent() const;
    };
    std::optional<Progress> progress(const PanoramaKey &key) const;

    // A file report as PanoramaLink gives it ({seqNo, fileType, fileSize,
    // savedFilePath, status, finished}).
    void consumeReport(const PanoramaKey &key, const QVariantMap &report);

signals:
    // type: "started" | "progress" ({submitted, expected, percent}) |
    // "completed" ({imagePath, width, height, metadataPath,
    // metadataFileSize, roiWidth, roiHeight}) | "failed" ({message}) |
    // "stopped".
    void sessionEvent(const QString &device, int channel, int subChannel, const QString &type,
                      const QVariantMap &data);

private:
    struct Backend;
    struct Streaming {
        qint64 generation = 0;
        QString configFile;
        QString outputFile;
        int expected = 0;
        bool begun = false;            // the begin job answered
        QSet<int> sequences;           // taken (submitted or in flight)
        QMap<int, QString> paths;      // submitted, by sequence
        int stitcherSubmitted = 0;
        bool finalizeStarted = false;
    };
    struct Session {
        PanoramaKey key;
        qint64 token = 0;
        QString processDir;
        State state = WaitingDeviceReport;
        QString latestStitchParam;
        QString selectedConfig;
        QList<QVariantMap> pending; // pictures before the stitch parameters
        // Each submit job is waited for (onSubmitted).
        QList<QVariantMap> replay;
        bool replayWaiting = false; // a replayed picture's submit is in flight
        std::optional<Streaming> streaming;
        bool deviceFinished = false;
        Progress progress;
        std::shared_ptr<Backend> backend;
    };

    static QString keyString(const PanoramaKey &key);
    Session *find(const PanoramaKey &key);
    const Session *find(const PanoramaKey &key) const;
    void run(std::function<void()> job);
    void emitEvent(const PanoramaKey &key, const QString &type, const QVariantMap &data = {});
    void setState(Session &s, State state, const char *reason);
    void destroy(const PanoramaKey &key);
    void fail(const PanoramaKey &key, const QString &message);
    void consumeStitchParam(Session &s, const QVariantMap &report);
    // True when a submit job was queued for the picture.
    bool consumeImage(Session &s, const QVariantMap &report, bool fromReplay = false);
    void replayNext(const PanoramaKey &key);
    void clearMatching(const std::function<bool(const PanoramaKey &)> &match);
    void ensureStreaming(Session &s);
    void updateProgress(Session &s, int submitted, int expected);
    void finalizeIfReady(Session &s, const char *reason);
    void onBegun(const PanoramaKey &key, qint64 token, qint64 generation, bool ok, int expected,
                 const QString &error);
    void onSubmitted(const PanoramaKey &key, qint64 token, qint64 generation, int sequence,
                     const QString &path, bool ok, int stitcherSubmitted, const QString &error,
                     bool skipped);
    struct FinalizeOutcome;
    void onFinalized(const PanoramaKey &key, qint64 token, const FinalizeOutcome &outcome);

    PanoramaStore m_store;
    Executor m_executor;
    QThreadPool m_pool; // the default executor: one thread, jobs in order
    QHash<QString, Session> m_sessions;       // by keyString
    QHash<QString, QString> m_activeDevice; // device -> keyString
    qint64 m_lastToken = 0;
    qint64 m_lastGeneration = 0;
};

const char *panoramaStateName(PanoramaSessions::State state);

} // namespace rl
