#include "SavedLayouts.h"

#include "core/Log.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QGuiApplication>
#include <QRegularExpression>
#include <QScreen>
#include <QSettings>

#include <algorithm>

namespace rl {

namespace {

const QString kKeepAwakeKey = QStringLiteral("savedLayouts/keepAwake");
const QString kStreamLimitKey = QStringLiteral("savedLayouts/streamsPerCamera");
constexpr int kPresets[] = {1, 2, 4, 6, 8, 9, 12, 16}; // as in Live View

bool isChosen(const LayoutDisplay &d)
{
    return !d.model.isEmpty() || !d.connector.isEmpty();
}

QString displayLabel(const LayoutDisplay &d)
{
    QString label = d.model.isEmpty() ? d.connector : d.model;
    if (d.size.isValid())
        label += QStringLiteral(": %1x%2").arg(d.size.width()).arg(d.size.height());
    if (!d.model.isEmpty() && !d.connector.isEmpty())
        label += QStringLiteral(" (%1)").arg(d.connector); // tells two of a model apart
    return label;
}

// qGuiApp isn't null in a test without a GUI: it is a plain cast.
bool hasGui()
{
    return qobject_cast<QGuiApplication *>(QCoreApplication::instance()) != nullptr;
}

QDBusMessage screenSaverCall(const QString &method)
{
    return QDBusMessage::createMethodCall(QStringLiteral("org.freedesktop.ScreenSaver"),
                                          QStringLiteral("/org/freedesktop/ScreenSaver"),
                                          QStringLiteral("org.freedesktop.ScreenSaver"), method);
}

} // namespace

SavedLayouts::SavedLayouts(Database *database, QObject *parent)
    : QObject(parent), m_db(database), m_layouts(database->layouts()),
      m_streamLimit(std::max(0, QSettings().value(kStreamLimitKey, 1).toInt())),
      m_keepAwake(QSettings().value(kKeepAwakeKey, true).toBool())
{
    if (!hasGui())
        return; // tests call setDisplays() themselves
    m_displays = connectedDisplays();
    // Queued: Qt is still moving windows off a display while it goes away.
    const auto refresh = [this] { setDisplays(connectedDisplays()); };
    connect(qGuiApp, &QGuiApplication::screenAdded, this, refresh, Qt::QueuedConnection);
    connect(qGuiApp, &QGuiApplication::screenRemoved, this, refresh, Qt::QueuedConnection);
}

SavedLayouts::~SavedLayouts()
{
    updateInhibit(false);
}

QVector<LayoutDisplay> SavedLayouts::connectedDisplays()
{
    QVector<LayoutDisplay> out;
    for (const QScreen *s : QGuiApplication::screens())
        if (!s->name().isEmpty()) // Qt's stand-in while no display is connected
            out.append({s->manufacturer(), s->model(), s->serialNumber(), s->name(),
                        s->size() * s->devicePixelRatio()});
    return out;
}

bool SavedLayouts::isConnected(const QString &name) const
{
    return std::any_of(m_displays.begin(), m_displays.end(),
                       [&](const LayoutDisplay &d) { return d.connector == name; });
}

void SavedLayouts::setDisplays(const QVector<LayoutDisplay> &displays)
{
    m_displays = displays;
    for (Running &r : m_running) {
        const LayoutDisplay &wanted = m_layouts[indexOf(r.id)].display;
        const int on = isConnected(r.display) ? -1 : displayFor(wanted);
        if (on >= 0) {
            r.display = m_displays[on].connector;
            r.opening = ++m_openings;
        }
    }
    notify();
}

SavedLayouts::Match SavedLayouts::matchDisplay(const LayoutDisplay &saved,
                                               const LayoutDisplay &connected)
{
    const bool sameConnector = !saved.connector.isEmpty() && saved.connector == connected.connector;
    // X11 often names only the connector.
    if (saved.model.isEmpty() || connected.model.isEmpty())
        return sameConnector ? Exact : NoMatch;
    if (saved.model != connected.model || saved.manufacturer != connected.manufacturer)
        return NoMatch;
    if (!saved.serial.isEmpty() && !connected.serial.isEmpty())
        return saved.serial == connected.serial ? Exact : NoMatch;
    return sameConnector ? Exact : SameModel; // SameModel: moved to another port
}

// A display on another port than when it was chosen still counts, unless some
// other layout knows it as its own: then it is a second one of the same model.
int SavedLayouts::displayFor(const LayoutDisplay &wanted) const
{
    if (!isChosen(wanted))
        return -1;
    for (int i = 0; i < m_displays.size(); ++i)
        if (matchDisplay(wanted, m_displays[i]) == Exact)
            return i;
    for (int i = 0; i < m_displays.size(); ++i)
        if (matchDisplay(wanted, m_displays[i]) == SameModel
            && std::none_of(m_layouts.begin(), m_layouts.end(), [&](const LayoutRecord &l) {
                   return isChosen(l.display) && matchDisplay(l.display, m_displays[i]) == Exact;
               }))
            return i;
    return -1;
}

int SavedLayouts::indexOf(qint64 id) const
{
    for (int i = 0; i < m_layouts.size(); ++i)
        if (m_layouts[i].id == id)
            return i;
    return -1;
}

QVector<SavedLayouts::Running> SavedLayouts::showing() const
{
    QVector<Running> out;
    for (const Running &r : m_running)
        if (isConnected(r.display))
            out.append(r);
    return out;
}

QVariantList SavedLayouts::layouts() const
{
    QVariantList out;
    for (const LayoutRecord &l : m_layouts) {
        const auto on = std::find_if(m_running.begin(), m_running.end(),
                                     [&](const Running &r) { return r.id == l.id; });
        const bool shown = on != m_running.end() && isConnected(on->display);
        const int index = displayFor(l.display);
        out.append(QVariantMap{
            {QStringLiteral("id"), l.id},
            {QStringLiteral("name"), l.name},
            {QStringLiteral("preset"), l.preset},
            {QStringLiteral("cameras"), l.cameras},
            {QStringLiteral("fullScreen"), l.fullScreen},
            {QStringLiteral("autostart"), l.autostart},
            {QStringLiteral("displayChosen"), isChosen(l.display)},
            {QStringLiteral("displayLabel"), displayLabel(index >= 0 ? m_displays[index] : l.display)},
            {QStringLiteral("displayIndex"), index},
            {QStringLiteral("showing"), shown},
            {QStringLiteral("waiting"), on != m_running.end() && !shown && isChosen(l.display)},
        });
    }
    return out;
}

QVariantMap SavedLayouts::layout(qint64 id) const
{
    const int i = indexOf(id);
    return i < 0 ? QVariantMap() : layouts().at(i).toMap();
}

QStringList SavedLayouts::displays() const
{
    QStringList out;
    for (const LayoutDisplay &d : m_displays)
        out << displayLabel(d);
    return out;
}

QVariantList SavedLayouts::windows() const
{
    QVariantList out;
    for (const Running &r : showing())
        out.append(QVariantMap{{QStringLiteral("layoutId"), r.id},
                               {QStringLiteral("displayName"), r.display},
                               {QStringLiteral("opening"), r.opening}});
    return out;
}

QVariantMap SavedLayouts::shownCameras() const
{
    // Who gets a camera first.
    QVector<Running> order = m_running;
    const auto single = [this](const Running &r) { return m_layouts[indexOf(r.id)].preset == 1; };
    std::sort(order.begin(), order.end(), [&](const Running &a, const Running &b) {
        return single(a) != single(b) ? single(a) : a.opening > b.opening;
    });
    QVariantMap out;
    for (const Running &r : order) {
        const LayoutRecord &l = m_layouts[indexOf(r.id)];
        // Waiting only for setAppDisplay(): about to show. Once that came
        // without a display, none is connected, and it may be a long wait.
        const bool opening = !m_appDisplayReported && r.display.isEmpty() && !isChosen(l.display);
        if (!opening && !isConnected(r.display))
            continue;
        for (const QString &camera : l.cameras) {
            if (camera.isEmpty())
                continue;
            QVariantMap entry = out.value(camera).toMap();
            QVariantList ids = entry.value(QStringLiteral("ids")).toList();
            if (ids.isEmpty())
                entry[QStringLiteral("name")] = l.name;
            if (m_streamLimit == 0 || ids.size() < m_streamLimit)
                ids << l.id;
            entry[QStringLiteral("ids")] = ids;
            entry[QStringLiteral("full")] = ids.size() == m_streamLimit;
            out[camera] = entry;
        }
    }
    return out;
}

qint64 SavedLayouts::save(const QVariantMap &map)
{
    const int existing = indexOf(map.value(QStringLiteral("id")).toLongLong());
    LayoutRecord rec = existing >= 0 ? m_layouts[existing] : LayoutRecord();
    rec.name = map.value(QStringLiteral("name")).toString().simplified();
    rec.preset = map.value(QStringLiteral("preset")).toInt();
    rec.fullScreen = map.value(QStringLiteral("fullScreen"), rec.fullScreen).toBool();
    rec.autostart = map.value(QStringLiteral("autostart"), rec.autostart).toBool();
    if (rec.name.isEmpty()
        || std::find(std::begin(kPresets), std::end(kPresets), rec.preset) == std::end(kPresets))
        return -1;
    // One entry per pane, each camera once.
    const QStringList cameras = map.value(QStringLiteral("cameras")).toStringList();
    rec.cameras.clear();
    for (int i = 0; i < rec.preset; ++i) {
        const QString camera = cameras.value(i);
        rec.cameras.append(rec.cameras.contains(camera) ? QString() : camera);
    }
    const int display = map.value(QStringLiteral("displayIndex"), -1).toInt();
    if (!map.value(QStringLiteral("displayChosen"), isChosen(rec.display)).toBool()) {
        rec.display = LayoutDisplay();
    } else if (display >= 0 && display < m_displays.size()) {
        rec.display = m_displays[display];
        // Others that know this display from another port move along; else it
        // would now look like a second one of the model to them.
        for (LayoutRecord &l : m_layouts) {
            if (l.id == rec.id || displayFor(l.display) != display
                || matchDisplay(l.display, rec.display) == Exact)
                continue;
            LayoutRecord moved = l;
            moved.display = rec.display;
            if (m_db->updateLayout(moved))
                l = moved;
        }
    }

    if (existing >= 0) {
        if (!m_db->updateLayout(rec))
            return -1;
        m_layouts[existing] = rec;
    } else {
        rec.id = m_db->addLayout(rec);
        if (rec.id < 0)
            return -1;
        m_layouts.append(rec);
    }
    // On, and given another display: open it there.
    const int target = displayFor(rec.display);
    if (target >= 0
        && m_running.removeIf([&](const Running &r) {
               return r.id == rec.id && r.display != m_displays[target].connector;
           }) > 0)
        start(rec.id, QString());
    else
        notify();
    return rec.id;
}

void SavedLayouts::remove(qint64 id)
{
    const int i = indexOf(id);
    if (i < 0 || !m_db->removeLayout(id))
        return;
    m_running.removeIf([id](const Running &r) { return r.id == id; });
    m_layouts.removeAt(i);
    notify();
}

qint64 SavedLayouts::duplicate(qint64 id)
{
    const int i = indexOf(id);
    if (i < 0)
        return -1;
    LayoutRecord copy = m_layouts[i];
    static const QRegularExpression number(QStringLiteral("^(.*\\S) (\\d{1,6})$"));
    const QRegularExpressionMatch m = number.match(copy.name);
    const QString base = m.hasMatch() ? m.captured(1) : copy.name;
    int n = m.hasMatch() ? m.captured(2).toInt() : 1;
    do {
        const QString suffix = QStringLiteral(" %1").arg(++n);
        copy.name = base.left(60 - suffix.size()) + suffix; // 60: the editor's limit
    } while (std::any_of(m_layouts.begin(), m_layouts.end(), [&](const LayoutRecord &l) {
        return l.name.compare(copy.name, Qt::CaseInsensitive) == 0;
    }));
    copy.autostart = false;
    copy.id = m_db->addLayout(copy);
    if (copy.id < 0)
        return -1;
    m_layouts.append(copy);
    notify();
    return copy.id;
}

void SavedLayouts::start(qint64 id, const QString &appDisplay)
{
    const int i = indexOf(id);
    const auto on = showing();
    if (i < 0 || std::any_of(on.begin(), on.end(), [id](const Running &r) { return r.id == id; }))
        return;
    const LayoutRecord &l = m_layouts[i];
    const int own = displayFor(l.display);
    const QString display = own >= 0 ? m_displays[own].connector
                          : isChosen(l.display) ? QString() : appDisplay;
    m_running.removeIf([&](const Running &r) {
        return r.id == id
               || (l.fullScreen && r.fullScreen && !display.isEmpty() && r.display == display);
    });
    m_running.append({id, display, l.fullScreen, ++m_openings});
    qCInfo(lcCore).noquote() << "saved layouts: showing" << l.name << "on"
                             << (display.isEmpty() ? QStringLiteral("(waiting for its display)") : display);
    notify();
}

void SavedLayouts::stop(qint64 id)
{
    if (m_running.removeIf([id](const Running &r) { return r.id == id; }) > 0)
        notify();
}

void SavedLayouts::stopAll()
{
    m_running.clear();
    notify();
}

bool SavedLayouts::coversAnother(const Running &one) const
{
    return one.fullScreen
           && std::any_of(m_running.begin(), m_running.end(), [&](const Running &r) {
                  return r.id != one.id && r.fullScreen && isConnected(r.display)
                         && r.display == one.display;
              });
}

// Of several full-screen ones for one display, the first stays; so does one on
// its own display over one that merely opens where the app is.
void SavedLayouts::startAutomatic()
{
    for (const LayoutRecord &l : m_layouts) {
        if (!l.autostart)
            continue;
        const int own = displayFor(l.display);
        const Running r{l.id, own >= 0 ? m_displays[own].connector : QString(), l.fullScreen,
                        ++m_openings};
        if (!coversAnother(r))
            m_running.append(r);
    }
    notify();
}

void SavedLayouts::setAppDisplay(const QString &display)
{
    m_appDisplayReported = true;
    QVector<qint64> covering;
    for (Running &r : m_running) {
        if (!r.display.isEmpty() || isChosen(m_layouts[indexOf(r.id)].display))
            continue;
        r.display = display;
        if (coversAnother(r)) {
            r.display.clear();
            covering << r.id;
        }
    }
    m_running.removeIf([&](const Running &r) { return covering.contains(r.id); });
    notify();
}

void SavedLayouts::placed(qint64 id, const QString &display, bool fullScreen)
{
    for (Running &r : m_running) {
        if (r.id != id)
            continue;
        const auto now = hasGui() ? connectedDisplays() : m_displays;
        if (fullScreen && std::none_of(now.begin(), now.end(), [&](const LayoutDisplay &d) {
                return d.connector == r.display;
            }))
            return;
        r.fullScreen = fullScreen;
        if (r.display == display)
            return;
        r.display = display;
        notify();
        return;
    }
}

void SavedLayouts::setStreamLimit(int limit)
{
    limit = std::max(0, limit);
    if (m_streamLimit == limit)
        return;
    m_streamLimit = limit;
    QSettings().setValue(kStreamLimitKey, limit);
    notify();
}

void SavedLayouts::setKeepAwake(bool on)
{
    if (m_keepAwake == on)
        return;
    m_keepAwake = on;
    QSettings().setValue(kKeepAwakeKey, on);
    notify();
}

void SavedLayouts::notify()
{
    updateInhibit(m_keepAwake && !showing().isEmpty());
    emit changed();
}

// The desktop would blank the displays (and lock) after a few idle minutes,
// which is just when a layout is being watched from across the room.
void SavedLayouts::updateInhibit(bool showing)
{
    if (!hasGui() || m_inhibitWanted == showing)
        return;
    m_inhibitWanted = showing;
    QDBusConnection bus = QDBusConnection::sessionBus();
    const auto release = [](uint cookie) {
        QDBusMessage call = screenSaverCall(QStringLiteral("UnInhibit"));
        call << cookie;
        QDBusConnection::sessionBus().send(call);
    };
    if (!showing) {
        if (m_inhibitCookie)
            release(m_inhibitCookie);
        m_inhibitCookie = 0;
        return;
    }
    QDBusMessage call = screenSaverCall(QStringLiteral("Inhibit"));
    call << QGuiApplication::desktopFileName() << tr("Showing cameras");
    auto *watcher = new QDBusPendingCallWatcher(bus.asyncCall(call), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher, release] {
        const QDBusPendingReply<uint> reply = *watcher;
        watcher->deleteLater();
        if (reply.isError()) {
            qCWarning(lcCore) << "saved layouts: can't keep the displays awake:" << reply.error().message();
            return;
        }
        // Turned off, or off and on again, before the answer came.
        if (!m_inhibitWanted || m_inhibitCookie)
            release(reply.value());
        else
            m_inhibitCookie = reply.value();
    });
}

} // namespace rl
