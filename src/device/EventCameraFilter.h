#pragma once

#include <QString>
#include <QStringList>

// The Events page's camera filter, keyed by host id and channel ("17:3").
// The camera's name is only the label: two cameras with the same name stay
// apart, and a renamed camera keeps matching its older events.
namespace eventfilter {

inline QString cameraKey(qint64 hostId, int channel)
{
    return QString::number(hostId) + QLatin1Char(':') + QString::number(channel);
}

// Splits a key; false for "" (all cameras) or anything not a key, such as a
// camera name from an older build.
inline bool parseCameraKey(const QString &key, qint64 *hostId, int *channel)
{
    const QStringList parts = key.split(QLatin1Char(':'));
    if (parts.size() != 2)
        return false;
    bool okHost = false, okChannel = false;
    const qint64 h = parts.at(0).toLongLong(&okHost);
    const int c = parts.at(1).toInt(&okChannel);
    if (!okHost || !okChannel)
        return false;
    if (hostId)
        *hostId = h;
    if (channel)
        *channel = c;
    return true;
}

// True when an event on (hostId, channel) passes the filter key; an empty
// or unreadable key lets everything through.
inline bool cameraMatches(const QString &key, qint64 hostId, int channel)
{
    qint64 h = 0;
    int c = 0;
    if (!parseCameraKey(key, &h, &c))
        return true;
    return h == hostId && c == channel;
}

// A host-wide record (a whole device went offline / came back) belongs to no
// one camera: it passes only "all cameras", or the filter on a standalone
// camera's own channel 0 (where the host is the camera).
inline bool cameraMatches(const QString &key, qint64 hostId, int channel, bool hostWide, bool standaloneHost)
{
    if (!hostWide)
        return cameraMatches(key, hostId, channel);
    qint64 h = 0;
    int c = 0;
    if (!parseCameraKey(key, &h, &c))
        return true;
    return standaloneHost && h == hostId && c == 0;
}

} // namespace eventfilter
