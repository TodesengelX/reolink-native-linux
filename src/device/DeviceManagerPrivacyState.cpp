// Where the state comes from (per channel): - a 574 read and a 575 state write.
// - cmd-623 pushes. On a binocular device (two channels) a change sets the
// other channel too. The covered picture is QML (LivePane.qml).
// Device list: an open device / channel in privacy mode shows State.Sleep
// ("Privacy Mode"); the privacy button is hidden unless the channel supports
// it (<remoteAbility> bit 0) and the user is an admin of a non-shared device,
// and on an NVR channel with video loss; else On / Off. A standalone device
// is one item (channel 0), an NVR / hub lists its channels. A tap asks first,
// then switchPrivacyMode. Without privacy mode the same button may be the PIR
// switch, on = the RF alarm enabled; a tap switches it at once (switchPir).
// SideBar.qml.
#include "DeviceManager.h"
#include "device/BcJobSession.h"
#include "core/Log.h"
#include "device/NativePtzLink.h"
#include "protocol/BaichuanControl.h"
#include "protocol/BaichuanFeatures.h"

#include <QDateTime>
#include <QTimer>
#include <QtConcurrent>

namespace rl {

namespace {
constexpr quint32 kCmdSleepGet = 574;
constexpr quint32 kCmdSleepSet = 575;
constexpr quint32 kCmdRfAlarmGet = 212;
constexpr quint32 kCmdRfAlarmSet = 213;
} // namespace

bool DeviceManager::privacyModeOn(int row) const
{
    if (row < 0 || row >= m_entries.size())
        return false;
    const Entry &e = m_entries.at(row);
    return e.online && m_privacyOn.value(e.rec.id).value(e.channel, false);
}

bool DeviceManager::privacyDeviceItem(const Entry &e) const
{
    // The device list makes one item of a standalone device and lists an
    // NVR's or hub's channels.
    return e.rec.kind != QLatin1String("nvr") || privacyBinocular(e.rec.id);
}

bool DeviceManager::privacyListState(const Entry &e, int channel) const
{
    // For 10 s after a tap the list ignores states other than the target
    // (until the target arrives, which ends the wait; setPrivacyMode drops it
    // then).
    const bool actual = m_privacyOn.value(e.rec.id).value(channel, false);
    const auto it = m_privacyListPending.constFind({e.rec.id, channel});
    if (it != m_privacyListPending.cend() && QDateTime::currentMSecsSinceEpoch() <= it->expireAt)
        return it->target;
    return actual;
}

int DeviceManager::privacyChannelCount(qint64 hostId) const
{
    // Before any native login, the channels we list.
    const int known = m_privacyHosts.value(hostId).channelCount;
    if (known > 0)
        return known;
    int count = 0;
    for (const Entry &e : std::as_const(m_entries))
        if (e.rec.id == hostId)
            count = qMax(count, e.channel + 1);
    return count;
}

bool DeviceManager::privacyBinocular(qint64 hostId) const
{
    // Not a base station (type 8) or a plug (9), and two channels. A Home Hub
    // isn't excluded. Only once a native login told the count: an NVR with
    // cameras on two channels must not pass for one.
    const PrivacyHost h = m_privacyHosts.value(hostId);
    if (h.deviceType == 8 || h.deviceType == 9)
        return false;
    return h.channelCount == 2;
}

QString DeviceManager::privacyAction(const Entry &e) const
{
    // A standalone two-lens device is one item: its first row has the button.
    if (privacyDeviceItem(e) && e.channel != 0)
        return QStringLiteral("hide");
    if (e.caps.sleepMode && e.isAdmin)
        return QStringLiteral("privacy");
    const PirState pir = m_pir.value(e.rec.id).value(privacyDeviceItem(e) ? -1 : e.channel);
    // The wired state and the RF alarm come from what was last read; here
    // they come from a read after each sign-in (probePirHost).
    if (e.isAdmin && e.caps.rfConfig && pir.known && !pir.wired)
        return QStringLiteral("pir");
    return QStringLiteral("hide");
}

QString DeviceManager::privacyButtonState(const Entry &e) const
{
    const QString action = privacyAction(e);
    if (action == QLatin1String("pir")) {
        const PirState pir = m_pir.value(e.rec.id).value(privacyDeviceItem(e) ? -1 : e.channel);
        return pir.on ? QStringLiteral("on") : QStringLiteral("off");
    }
    if (action != QLatin1String("privacy"))
        return QStringLiteral("hide");
    // An NVR channel with video loss has none. An offline device item keeps
    // the button and its last state (a tap then fails its 574 read).
    const int type = m_privacyHosts.value(e.rec.id).deviceType;
    if (!privacyDeviceItem(e) && (type == 3 || type == 5) && !e.online)
        return QStringLiteral("hide");
    return privacyListState(e, e.channel) ? QStringLiteral("on") : QStringLiteral("off");
}

void DeviceManager::emitPrivacyRows(qint64 hostId)
{
    for (int row = 0; row < m_entries.size(); ++row)
        if (m_entries.at(row).rec.id == hostId)
            emit dataChanged(index(row), index(row), {PrivacyModeRole, PrivacyOnRole, PrivacyActionRole});
}

void DeviceManager::setPrivacyMode(qint64 hostId, int channel, bool on, bool syncBinocular)
{
    QSet<int> channels{channel};
    // On a binocular device the other channel follows.
    if (syncBinocular && privacyBinocular(hostId))
        channels = {0, 1};
    QHash<int, bool> &state = m_privacyOn[hostId];
    QSet<int> changed;
    for (int c : std::as_const(channels)) {
        const auto pending = m_privacyListPending.constFind({hostId, c});
        if (pending != m_privacyListPending.cend() && pending->target == on) {
            m_privacyListPending.remove({hostId, c});
            changed.insert(c); // the list shows the real state again
        }
        if (state.contains(c) && state.value(c) == on)
            continue;
        state.insert(c, on);
        changed.insert(c);
    }
    if (changed.isEmpty())
        return;
    qCInfo(lcCore) << "privacy mode: host" << hostId << "channels" << changed.values() << (on ? "on" : "off");
    for (int row = 0; row < m_entries.size(); ++row) {
        const Entry &e = m_entries.at(row);
        if (e.rec.id == hostId && changed.contains(e.channel)) {
            emit dataChanged(index(row), index(row), {PrivacyModeRole, PrivacyOnRole, PrivacyActionRole});
            emit privacyModeChanged(row);
        }
    }
    updatePrivacyBackground(hostId);
}

void DeviceManager::setHostPrivacyMode(qint64 hostId, bool on)
{
    // Every channel of the device.
    QSet<int> channels;
    for (int c = 0; c < privacyChannelCount(hostId) && c < 64; ++c)
        channels.insert(c);
    for (const Entry &e : std::as_const(m_entries))
        if (e.rec.id == hostId)
            channels.insert(e.channel);
    for (int c : std::as_const(channels))
        setPrivacyMode(hostId, c, on, false);
}

void DeviceManager::onSleepStatusPush(qint64 hostId, const QByteArray &xml)
{
    bool ok = false;
    const auto items = bcfeatures::parseSleepStatusReport(xml, &ok);
    qCDebug(lcCore) << "privacy mode push: host" << hostId << "ok" << ok << "items" << items.size();
    const int count = privacyChannelCount(hostId);
    for (const auto &item : items) {
        // Is null past the device's channel list, and the loop stops there.
        if (item.channel < 0 || item.channel >= count)
            break;
        setPrivacyMode(hostId, item.channel, item.sleep, true);
    }
}

void DeviceManager::updatePrivacyBackground(qint64 hostId)
{
    // The device session stays open while the device is, so it hears every
    // 623 report. Here the host's native session stays listening while the
    // device is online and a camera of it can be in privacy mode (has the
    // ability, or is in it); that is one TCP session and login per such
    // device for as long as it is online. Not for a battery camera: a held
    // session would keep it awake; its live pane's own watch covers it while
    // shown.
    bool want = false;
    for (const Entry &e : std::as_const(m_entries))
        if (e.rec.id == hostId && e.online && e.primed && e.rec.kind != QLatin1String("stream")
            && (e.caps.sleepMode || m_privacyOn.value(hostId).value(e.channel, false)))
            want = true;
    want = want && !hostIsBatteryDevice(hostId);
    if (want == m_privacyBackground.contains(hostId))
        return;
    if (want) {
        m_privacyBackground.insert(hostId);
        ptzLinkFor(rowForHostId(hostId));
    } else {
        m_privacyBackground.remove(hostId);
    }
    updatePinpointListening(hostId);
}

void DeviceManager::watchPrivacyMode(int row, bool on)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    const qint64 hostId = e.rec.id;
    QHash<int, int> &channels = m_privacyWatchers[hostId];
    int &count = channels[e.channel];
    count = qMax(0, count + (on ? 1 : -1));
    if (count == 0)
        channels.remove(e.channel);
    if (channels.isEmpty())
        m_privacyWatchers.remove(hostId);
    // ptzLinkFor makes the session (its login reports <sleep>) and keeps it
    // listening while a view watches.
    if (on)
        ptzLinkFor(row);
    updatePinpointListening(hostId);
}

void DeviceManager::switchPrivacyMode(int row, bool on)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    if (privacyAction(e) != QLatin1String("privacy")) {
        emit privacyModeSwitched(row, on, false);
        return;
    }
    BaichuanControl::Params p;
    p.host = e.rec.addr;
    p.username = e.rec.username;
    p.password = e.password;
    // switchPrivacyMode: a device item's channel 0, else the channel.
    const int ch = privacyDeviceItem(e) ? 0 : e.channel;
    const qint64 hostId = e.rec.id;
    // The state at the tap. The list shows the target at once (applyState)
    // and ignores other states for 10 s (now + 10000).
    const bool previous = m_privacyOn.value(hostId).value(ch, false);
    m_privacyListPending.insert({hostId, ch}, {on, QDateTime::currentMSecsSinceEpoch() + 10000});
    emitPrivacyRows(hostId);
    QTimer::singleShot(10001, this, [this, hostId] { emitPrivacyRows(hostId); });
    QPointer<DeviceManager> self(this);
    auto post = [self](auto fn) {
        QMetaObject::invokeMethod(self, [self, fn] {
            if (self)
                fn();
        }, Qt::QueuedConnection);
    };
    runHostJob(row, true, p, [this, post, ref = rowRef(row), hostId, p, ch, on, previous](BcJobSession &bc) {
        bool ok = false;
        bool read = false;
        if (bc.open()) {
            // A failed read is a failed switch.
            quint16 st = 0;
            const QByteArray cfg = bc.transact(kCmdSleepGet, ch, {}, &st);
            const QVariantMap now = st == 200 ? bcfeatures::parseSleepCfg(cfg) : QVariantMap();
            if (!now.isEmpty()) {
                read = true;
                const bool got = now.value(QStringLiteral("state")).toBool();
                // The target state is set before the 575 goes out (this
                // channel).
                post([this, hostId, ch, got, on] {
                    setPrivacyMode(hostId, ch, got, true);
                    setPrivacyMode(hostId, ch, on, false);
                });
                st = 0;
                bc.transact(kCmdSleepSet, ch, bcfeatures::buildSleepState(ch, {{QStringLiteral("state"), on}}), &st);
                ok = st == 200;
            }
            bc.close();
        }
        qCInfo(lcProto) << p.host << "privacy mode switch ch" << ch << (on ? "on" : "off") << "read" << read
                        << "ok" << ok;
        post([this, ref, hostId, ch, on, ok, previous] {
            if (!ok)
                m_privacyListPending.remove({hostId, ch});
            setPrivacyMode(hostId, ch, ok ? on : previous, ok);
            emitPrivacyRows(hostId);
            // The row the camera has now (rows move on a reconnect).
            if (const int row = rowOfExact(ref); row >= 0)
                emit privacyModeSwitched(row, on, ok);
        });
    });
}

void DeviceManager::probePirHost(qint64 hostId)
{
    // Where the button can be the PIR switch: one session for all of the
    // host's items, run once per sign-in, never two at a time for a host.
    struct Item {
        int key; // -1 a device item
        int channel;  // its row's channel (the battery info's)
        bool battery;
    };
    QList<Item> items;
    BaichuanControl::Params p;
    for (const Entry &e : std::as_const(m_entries)) {
        if (e.rec.id != hostId || !e.online || !e.isAdmin || !e.caps.rfConfig || e.caps.sleepMode)
            continue;
        if (privacyDeviceItem(e) && e.channel != 0)
            continue;
        items.append({privacyDeviceItem(e) ? -1 : e.channel, e.channel, e.caps.battery});
        p.host = e.rec.addr;
        p.username = e.rec.username;
        p.password = e.password;
    }
    if (items.isEmpty() || m_pirProbing.contains(hostId))
        return;
    m_pirProbing.insert(hostId);
    QPointer<DeviceManager> self(this);
    runHostJob(rowForHostId(hostId), false, p, [self, hostId, items](BcJobSession &bc) {
        QHash<int, PirState> got;
        if (bc.open()) {
            for (const Item &it : items) {
                PirState pir;
                quint16 st = 0;
                // 0 until one was read.
                if (it.battery) {
                    const QVariantMap bi =
                        bcfeatures::parseBatteryInfo(bc.get(bcfeatures::kCmdBatteryInfo, it.channel, &st));
                    pir.wired = bi.value(QStringLiteral("powerSupplyStatus")).toString() == QLatin1String("normal");
                }
                st = 0;
                const QVariantMap rf = bcfeatures::parseRfAlarmCfg(
                    bc.transactExt(kCmdRfAlarmGet, it.key, {}, bcfeatures::rfAlarmExtension(it.key, {}), &st));
                if (st == 200 && !rf.isEmpty()) {
                    pir.known = true;
                    pir.on = rf.value(QStringLiteral("enable")).toBool();
                    pir.rfId = rf.value(QStringLiteral("rfID")).toInt();
                }
                got.insert(it.key, pir);
            }
            bc.close();
        }
        QMetaObject::invokeMethod(self, [self, hostId, got] {
            if (!self)
                return;
            self->m_pirProbing.remove(hostId);
            for (auto it = got.cbegin(); it != got.cend(); ++it)
                self->m_pir[hostId].insert(it.key(), it.value());
            self->emitPrivacyRows(hostId);
        }, Qt::QueuedConnection);
    });
}

void DeviceManager::switchPir(int row, bool on)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    if (privacyAction(e) != QLatin1String("pir")) {
        emit pirSwitched(row, on, false);
        return;
    }
    BaichuanControl::Params p;
    p.host = e.rec.addr;
    p.username = e.rec.username;
    p.password = e.password;
    const qint64 hostId = e.rec.id;
    const int key = privacyDeviceItem(e) ? -1 : e.channel;
    const int rfId = m_pir.value(hostId).value(key).rfId;
    // The item shows the target at once (applyState); a failure redraws the
    // stored state.
    const bool previous = m_pir.value(hostId).value(key).on;
    m_pir[hostId][key].on = on;
    emitPrivacyRows(hostId);
    QPointer<DeviceManager> self(this);
    runHostJob(row, true, p, [self, ref = rowRef(row), hostId, key, rfId, p, on, previous](BcJobSession &bc) {
        bool ok = false;
        if (bc.open()) {
            quint16 st = 0;
            bc.transactExt(kCmdRfAlarmSet, key, bcfeatures::buildRfAlarmEnable(rfId, on),
                           bcfeatures::rfAlarmExtension(key, {{QStringLiteral("rfID"), rfId}}), &st);
            ok = st == 200;
            bc.close();
        }
        qCInfo(lcProto) << p.host << "PIR switch" << key << (on ? "on" : "off") << "ok" << ok;
        QMetaObject::invokeMethod(self, [self, ref, hostId, key, on, ok, previous] {
            if (!self)
                return;
            // Done: the set callback stores the new enable.
            self->m_pir[hostId][key].on = ok ? on : previous;
            self->emitPrivacyRows(hostId);
            if (const int row = self->rowOfExact(ref); row >= 0)
                emit self->pirSwitched(row, on, ok);
        }, Qt::QueuedConnection);
    });
}

void DeviceManager::installPrivacyHooks()
{
    connect(this, &DeviceManager::featureLoaded, this,
            [this](int row, const QString &name, const QVariantMap &value, bool supported) {
                if (name != QLatin1String("privacyMode") || !supported || !value.contains(QStringLiteral("state"))
                    || row < 0 || row >= m_entries.size())
                    return;
                const Entry &e = m_entries.at(row);
                setPrivacyMode(e.rec.id, e.channel, value.value(QStringLiteral("state")).toBool(), true);
            });
    // (A standalone camera's page reads channel 0; the device item's state is
    // kept in step with it here so the list doesn't go stale.)
    connect(this, &DeviceManager::featureLoaded, this,
            [this](int row, const QString &name, const QVariantMap &value, bool supported) {
                if ((name != QLatin1String("rfAlarmCfg") && name != QLatin1String("rfAlarmIot")) || !supported
                    || !value.contains(QStringLiteral("enable")) || row < 0 || row >= m_entries.size())
                    return;
                const Entry &e = m_entries.at(row);
                const int key = privacyDeviceItem(e) ? -1 : e.channel;
                PirState &pir = m_pir[e.rec.id][key];
                if (!pir.known)
                    return; // not probed yet: the wired state isn't known
                pir.on = value.value(QStringLiteral("enable")).toBool();
                pir.rfId = value.value(QStringLiteral("rfID"), pir.rfId).toInt();
                emitPrivacyRows(e.rec.id);
            });
}

} // namespace rl
