#pragma once

#include <QSize>
#include <QString>

#include <optional>

namespace rl {

// Where a PTZ panorama lives on disk and the stored result of each lens. The
// files are in the data dir (Paths::dataDir()); the "device UUID" is the
// host's id (see panoramaDeviceName). Nothing here is shown to or sent to the
// camera.

struct PanoramaKey {
    QString device;     // PanoramaSessionKey.deviceUUID
    int channel = 0;    // channelId
    int subChannel = 0; // subChannelId (the lens; 0 on a single-lens camera)
    bool operator==(const PanoramaKey &o) const
    {
        return device == o.device && channel == o.channel && subChannel == o.subChannel;
    }
    QString toString() const; // for logs
};

// PanoramaResult: the panorama picture, its size, the metadata JSON
// setLocation uploads (may be missing) and its size, and the default ROI the
// tap box uses (0 = none).
struct PanoramaResult {
    QString imagePath;
    int width = 0;
    int height = 0;
    QString metadataPath;
    int metadataFileSize = 0;
    int roiWidth = 0;
    int roiHeight = 0;
};

class PanoramaStore
{
public:
    explicit PanoramaStore(QString filesDir);

    QString filesDir() const { return m_filesDir; }
    // "<files>/panorama" and "<files>/panorama_process"; a session's folder
    // is <safe device>/<channel>/<subChannel> below them.
    QString resultRootDir() const;
    QString processRootDir() const;
    QString resultSessionDir(const PanoramaKey &key) const;
    QString processSessionBaseDir(const PanoramaKey &key) const;
    QString resultDeviceDir(const QString &device) const;
    QString processDeviceDir(const QString &device) const;
    // <device>/<channel>.
    QString resultChannelDir(const QString &device, int channel) const;
    QString processChannelDir(const QString &device, int channel) const;
    // prepareProcessSessionDir: deletes the session's old work folders and
    // makes <base>/<token>; empty on failure.
    QString prepareProcessSessionDir(const PanoramaKey &key, qint64 token) const;
    // isProcessSessionDir: strictly below the session's base folder; The file
    // is inside processDir (canonical paths).
    bool isProcessSessionDir(const PanoramaKey &key, const QString &processDir) const;
    bool isProcessFile(const PanoramaKey &key, const QString &processDir, const QString &file) const;
    // deleteProcessSessionDir: only a folder isProcessSessionDir accepts.
    bool deleteProcessSessionDir(const PanoramaKey &key, const QString &processDir) const;

    // Result.json, ignored when its picture is gone; a size <= 0 is read from
    // the picture.
    std::optional<PanoramaResult> read(const PanoramaKey &key) const;
    // The staged picture and metadata must lie in the session's work folder
    // ("generated panorama result is outside process directory"); copies them
    // to unique files in the result folder, rewrites result.json (temp file +
    // rename) and deletes the previous result's files. Returns the stored
    // result.
    std::optional<PanoramaResult> commit(const PanoramaKey &key, const QString &processDir,
                                         const PanoramaResult &staged, QString *error = nullptr) const;
    bool deleteSession(const PanoramaKey &key) const;
    bool deleteDevice(const QString &device) const;        // results + work folders
    bool deleteChannel(const QString &device, int channel) const;

    // Blank -> "unknown_device", then every char outside [A-Za-z0-9._-] ->
    // "_".
    static QString safeDeviceName(const QString &device);

private:
    QString m_filesDir;
};

// The host's database id.
QString panoramaDeviceName(qint64 hostId);

// How the panorama sits in a view of viewW x viewH. Scaled to the view's
// height; when that is wider by 0 < overflow <= 150 px it is fitted to the
// width instead (centred vertically), wider still it scrolls sideways,
// narrower it is centred.
struct PanoramaDisplayLayout {
    double displayWidth = 0, displayHeight = 0;
    bool scrollable = false;
    double maxScroll = 0;
    double baseLeft = 0, baseTop = 0;
    bool valid = false;
};
PanoramaDisplayLayout panoramaDisplayLayout(double viewW, double viewH, int sourceW, int sourceH);

// A tap at (x, y) inside the shown picture (display coordinates, clamped to
// it) -> the panorama pixel (clamped to the picture), less half the ROI;
// width / height = the ROI, each falling back to the picture's HEIGHT when <=
// 0. Invalid sizes give nothing.
struct PanoramaLocationPoint {
    int x = 0, y = 0, width = 0, height = 0;
};
std::optional<PanoramaLocationPoint> panoramaLocationPoint(double x, double y, double displayW,
                                                           double displayH, QSize source, QSize roi);

// For the panorama states: the cmd-810 task status (bcptz::PtzTask) and
// whether this app runs the lens's panorama. "" = not busy (for the
// panorama), else "selfChecking", "generating" or "thirdParty". Task 2 (self
// testing) is not ours: "".
QString panoramaBusyState(int taskStatus, bool localSession);

} // namespace rl
