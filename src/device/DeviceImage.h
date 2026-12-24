#pragma once

#include <QString>

namespace rl {

class BcRpc;

// A picture the device keeps (preset, home position, tracking range), by
// name over cmd 421 into the file at `path`; false when the device has none
// or the transfer failed. DeviceManagerTrack.cpp.
// storageType: the request's <storageType> when the image isn't a preset
// one (Alert Training samples: "clipFp").
bool downloadDeviceImage(BcRpc &bc, int channel, const QString &name, const QString &path,
                         const QString &storageType = {});

} // namespace rl
