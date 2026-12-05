#pragma once

#include "protocol/ReolinkApi.h"

#include <QByteArray>
#include <QHash>
#include <QString>
#include <QVariantMap>

// PTZ over the native Baichuan protocol (TCP 9000): the request bodies and the
// replies turned into the HTTP API's JSON shapes, so the PTZ panel reads one
// format whichever way the device answered. Many cameras without an HTTP API
// (the E1, issue #65) can only be steered this way.
//
// Clean-room, from MIT reolink_aio and our own captures of the official app:
// cmd 18 PtzControl (move/stop), 19 PtzPreset (go to), 190 preset list,
// 294/295 zoom and focus, 331/332 home ("guard") position, 199 abilities.
// No AGPL neolink code.
namespace rl::bcptz {

constexpr quint32 kCmdControl = 18;
constexpr quint32 kCmdPresetGo = 19;
constexpr quint32 kCmdPresetList = 190;
constexpr quint32 kCmdZoomFocusRead = 294;
constexpr quint32 kCmdZoomFocusSet = 295;
constexpr quint32 kCmdGuardSet = 331;
constexpr quint32 kCmdGuardRead = 332;
constexpr quint32 kCmdAbilities = 199;

// Move or stop. `op` is the HTTP API's word (Left, RightUp, ZoomInc, Stop…),
// which the native command takes as is. speed <= 0 leaves it out, for
// cameras that don't take one.
QByteArray controlXml(int channel, const QString &op, int speed);
// Go to a saved preset.
QByteArray presetGoXml(int channel, int presetId);
// Absolute zoom or focus position, as the official app sends it.
QByteArray zoomFocusXml(int channel, bool focus, int pos);
// Home position: command "toGrd" goes there, "setGrd" saves options, and with
// setPos the current view becomes home. enable/timeout are sent back as read,
// since the device takes the whole record.
QByteArray guardXml(int channel, const QString &command, bool enable, int timeoutSecs,
                    bool setPos);

// cmd 199: each channel's <item> as { leaf tag: integer value }. Sub-items
// (a second lens) are skipped; their values belong to that lens.
QHash<int, QHash<QString, int>> parseAbilityItems(const QByteArray &xml);
// The PTZ abilities in one channel's item, as reolink_aio reads them:
// ptzType 0 none; 1, 2, 5 zoom; 2, 3, 5, 6, 7 pan/tilt (with presets and
// speed per ptzPreset and ptzControl bit 6); ptzControl bit 1 set = no
// diagonal moves; supportPtz3DLocation with zoom = 3D positioning.
void applyPtzAbilities(const QHash<QString, int> &ability, api::ChannelCaps &caps);

// Replies as the HTTP API's Get* values (empty map when the reply has none):
// 190 → { PtzPreset: [{ id, name, enable: 1 }] }
QVariantMap presetsState(const QByteArray &xml);
// 294 → { ZoomFocus: { zoom: { pos }, focus: { pos } },
//         _range: { ZoomFocus: { zoom: { pos: { min, max } }, focus: … } } }
QVariantMap zoomFocusState(const QByteArray &xml);
// 332 → { PtzGuard: { benable, timeout, bexistPos } }
QVariantMap guardState(const QByteArray &xml);

} // namespace rl::bcptz
