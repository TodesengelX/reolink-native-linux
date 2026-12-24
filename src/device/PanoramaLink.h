#pragma once

#include "protocol/BaichuanControl.h"
#include "protocol/BaichuanPanorama.h"

#include <QElapsedTimer>
#include <QString>
#include <QVariantMap>

#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

namespace rl {

// One device's PTZ panorama stitch over wire 811, on its own native session
// thread. A new start, on any channel or lens, takes it over and the old
// stream's replies are dropped as stale ("skip forwarding stale panorama
// stitch response.") without a finished report. The stop / setLocation
// requests go out on the same connection under their own message numbers. The
// connection closes when nothing is left to do.
class PanoramaLink
{
public:
    struct Callbacks {
        // A request finished: action "start" (the device took it or not),
        // "stop" or "setLocation"; status = the device's reply status (0:
        // none came), error = what went wrong. Session thread.
        std::function<void(int channel, int inputId, const QString &action, bool ok, int status,
                           const QString &error)> controlDone;
        // A report of the start stream (bcpano::reportJson): a file, or the
        // finished report (finished true). Session thread.
        std::function<void(int channel, int inputId, const QVariantMap &report)> report;
    };

    PanoramaLink(BaichuanControl::Params params, Callbacks callbacks);
    const BaichuanControl::Params &params() const { return m_params; }
    // The owner's liveness token for this session's callbacks (GUI thread
    // only): reset when the session is dropped, so reports still queued from
    // it are ignored.
    void setToken(std::shared_ptr<int> token) { m_token = std::move(token); }
    ~PanoramaLink(); // drops what is queued, ends the thread

    // Any thread. inputId = the lens (-1: none), sent as <inputId>.
    void start(int channel, int inputId, const QString &saveDir);
    void stop(int channel, int inputId);
    // The metadata file of our panorama goes up with the tap (width / height
    // the panorama's size). fileSize <= 0: the file's own size.
    void setLocation(int channel, int inputId, const bcpano::Location &location, const QString &filePath,
                     int fileSize);

private:
    struct Command {
        bcpano::Action action = bcpano::Action::Stop;
        int channel = 0;
        int inputId = -1;
        QString saveDir;
        bcpano::Location location;
        QString filePath;
        int fileSize = 0;
    };
    struct Pending; // a stop / setLocation awaiting its replies

    void post(Command command);
    void run();
    void begin(BaichuanControl &bc, const Command &command, std::unique_ptr<Pending> &pending);
    void onPendingReply(BaichuanControl &bc, quint16 status, std::unique_ptr<Pending> &pending);
    void deliver();
    void endStream();
    void abandonStream(const QString &why);

    const BaichuanControl::Params m_params;
    std::shared_ptr<int> m_token;
    const Callbacks m_cb;

    // Session thread only.
    std::unique_ptr<bcpano::Receiver> m_receiver;
    quint32 m_streamMessId = 0;
    int m_streamChannel = 0;
    int m_streamInput = -1;
    QElapsedTimer m_streamIdle;

    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::deque<Command> m_queue;
    bool m_stop = false;
    std::thread m_thread;
};

} // namespace rl
