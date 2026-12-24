#include "BaichuanPtz.h"

#include <QXmlStreamReader>

// Preset editing and patrol ("cruise") over Baichuan. Formats, cited per
// entry; replies checked read-only on an X16 behind an RLN8-410 (12-10).

namespace rl::bcptz {

namespace {
QByteArray esc(const QString &s)
{
    return s.toHtmlEscaped().toUtf8();
}
QByteArray el(const char *name, const QByteArray &v)
{
    return QByteArray("<") + name + ">" + v + "</" + name + ">\n";
}
QByteArray el(const char *name, int v)
{
    return el(name, QByteArray::number(v));
}
QByteArray elF(const char *name, double v)
{
    return el(name, QString::asprintf("%e", v).toLatin1());
}
} // namespace

// <PtzPreset version="1.1"><channelId/><presetList><preset><id/>, <command>
// only for the codes 15-17 (toPos, delPos), <name> unless it is "invalid",
// <imageName> when set, then <xpos/><ypos/> <height/><width/> and
// <mode>global</mode> (mode 0).
static QByteArray presetXml(int channel, int presetId, const char *command, const QString &name,
                            const QString &imageName, const FocusArea &area = {})
{
    QByteArray p = el("id", presetId);
    if (command)
        p += el("command", command);
    if (name != QLatin1String("invalid"))
        p += el("name", esc(name));
    if (!imageName.isEmpty())
        p += el("imageName", esc(imageName));
    // Another value writes no <mode>.
    p += elF("xpos", area.x) + elF("ypos", area.y) + elF("height", area.height)
         + elF("width", area.width);
    if (area.mode >= 0 && area.mode <= 2)
        p += el("mode", area.mode == 0 ? "global" : area.mode == 1 ? "center" : "area");
    return "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<PtzPreset version=\"1.1\">\n"
           + el("channelId", channel) + "<presetList>\n<preset>\n" + p
           + "</preset>\n</presetList>\n</PtzPreset>\n</body>\n";
}

QByteArray presetMarkXml(int channel, int presetId, const QString &name, const QString &imageName,
                         bool onlyEditName)
{
    return presetXml(channel, presetId, onlyEditName ? nullptr : "setPos", name, imageName);
}

int focusModeFromText(const QString &text)
{
    const QString t = text.trimmed();
    if (t.compare(QLatin1String("center"), Qt::CaseInsensitive) == 0)
        return 1;
    if (t.compare(QLatin1String("area"), Qt::CaseInsensitive) == 0)
        return 2;
    return 0;
}

FocusArea focusAreaFrom(const QVariantMap &m)
{
    FocusArea a;
    a.mode = m.value(QStringLiteral("focusMode")).toInt();
    a.x = m.value(QStringLiteral("focusX")).toDouble();
    a.y = m.value(QStringLiteral("focusY")).toDouble();
    a.width = m.value(QStringLiteral("focusWidth")).toDouble();
    a.height = m.value(QStringLiteral("focusHeight")).toDouble();
    return a;
}

QByteArray presetFocusXml(int channel, int presetId, const QString &name, const QString &imageName,
                          const FocusArea &area)
{
    return presetXml(channel, presetId, nullptr, name, imageName, area);
}

QByteArray presetDeleteXml(int channel, int presetId)
{
    return presetXml(channel, presetId, "delPos", QStringLiteral("invalid"), {});
}

// <PtzControl version="1.1"><channelId/><speed/> (every command but
// lock/unlock), <command>startPatrol|stopPatrol</command><patrolId/>.
QByteArray patrolControlXml(int channel, bool start, int patrolId)
{
    return "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<PtzControl version=\"1.1\">\n"
           + el("channelId", channel) + el("speed", 3)
           + el("command", start ? "startPatrol" : "stopPatrol") + el("patrolId", patrolId)
           + "</PtzControl>\n</body>\n";
}

// cmd 64 reply: <PtzCruise><channelId/><intervalTime/>
// <maxKeyPosCount/><cruiseList><cruise><patrolId/><enable/><starting/>
// <cruising/><name/><keyPosList><keyPos><keyPosId/><presetId/><speed/>
// <dwellTime/><trackEnable/><trackTime/></keyPos>…</keyPosList>
// <valueTable/></cruise></cruiseList>. Every <cruise> of the list (patrol 0);
// each carries the reply's header fields. Empty when the reply lists none.
QVector<Cruise> parseCruises(const QByteArray &xml)
{
    Cruise h; // header fields
    QVector<Cruise> list;
    QXmlStreamReader r(xml);
    QStringList path; // open elements
    Cruise *cur = nullptr;
    int slot = -1;
    while (!r.atEnd()) {
        const auto tok = r.readNext();
        if (tok == QXmlStreamReader::EndElement) {
            if (cur && path.size() >= 2 && path.last() == QLatin1String("cruise")
                && path.at(path.size() - 2) == QLatin1String("cruiseList")) {
                cur = nullptr;
            } else if (path.value(path.size() - 1) == QLatin1String("keyPos")) {
                slot = -1;
            }
            if (!path.isEmpty())
                path.removeLast();
            continue;
        }
        if (tok != QXmlStreamReader::StartElement)
            continue;
        const QString n = r.name().toString();
        const QString parent = path.value(path.size() - 1);
        path.append(n);
        auto text = [&] {
            path.removeLast(); // readElementText consumes the end element
            return r.readElementText().trimmed();
        };
        if (n == QLatin1String("PtzCruise")) {
            h.ok = true;
        } else if (n == QLatin1String("cruise") && parent == QLatin1String("cruiseList")) {
            list.append(Cruise{});
            cur = &list.last();
            cur->present = true;
        } else if (parent == QLatin1String("PtzCruise")) {
            if (n == QLatin1String("intervalTime")) h.intervalTime = text().toInt();
            else if (n == QLatin1String("maxKeyPosCount")) h.maxKeyPosCount = text().toInt();
            else if (n == QLatin1String("defSchedule")) h.defSchedule = text();
        } else if (n == QLatin1String("time") && parent == QLatin1String("timeList")) {
            // <timeList><time/>… = the interval choices.
            if (h.intervals.size() < 32)
                h.intervals.append(text().toInt());
        } else if (!cur) {
            continue;
        } else if (n == QLatin1String("keyPos")) {
            slot = -2; // until its keyPosId
        } else if (parent == QLatin1String("keyPos")) {
            const int v = text().toInt();
            if (n == QLatin1String("keyPosId")) {
                slot = v >= 0 && v < Cruise::kSlots ? v : -1;
            } else if (slot >= 0) {
                Cruise::Stop &s = cur->stops[slot];
                if (n == QLatin1String("presetId")) s.presetId = v;
                else if (n == QLatin1String("speed")) s.speed = v;
                else if (n == QLatin1String("dwellTime")) s.dwellTime = v;
                else if (n == QLatin1String("trackTime")) s.trackTime = v;
                // The cruise record's flag, repeated in each set slot; an
                // empty slot's copy doesn't count (the X16 sends one there
                // that doesn't follow writes).
                else if (n == QLatin1String("trackEnable") && s.presetId >= 0) cur->trackEnable = v;
            }
        } else if (parent == QLatin1String("cruise")) {
            if (n == QLatin1String("patrolId")) cur->patrolId = text().toInt();
            else if (n == QLatin1String("enable")) cur->enable = text().toInt() != 0;
            else if (n == QLatin1String("cruising")) cur->cruising = text().toInt() != 0;
            else if (n == QLatin1String("name")) cur->name = text();
            else if (n == QLatin1String("valueTable")) cur->valueTable = text();
        }
    }
    for (Cruise &c : list) {
        c.ok = h.ok;
        c.intervalTime = h.intervalTime;
        c.maxKeyPosCount = h.maxKeyPosCount;
        c.defSchedule = h.defSchedule;
        c.intervals = h.intervals;
    }
    return list;
}

Cruise parseCruise(const QByteArray &xml)
{
    const QVector<Cruise> all = parseCruises(xml);
    if (!all.isEmpty())
        return all.first();
    // A reply listing no route: its header fields only.
    Cruise c;
    c.ok = xml.contains("<PtzCruise");
    QXmlStreamReader r(xml);
    QString parent;
    while (!r.atEnd()) {
        if (r.readNext() != QXmlStreamReader::StartElement)
            continue;
        const auto n = r.name();
        if (n == QLatin1String("intervalTime")) c.intervalTime = r.readElementText().toInt();
        else if (n == QLatin1String("maxKeyPosCount")) c.maxKeyPosCount = r.readElementText().toInt();
        else if (n == QLatin1String("defSchedule")) c.defSchedule = r.readElementText().trimmed();
        else if (n == QLatin1String("time") && parent == QLatin1String("timeList")) c.intervals.append(r.readElementText().toInt());
        else if (n == QLatin1String("timeList")) parent = n.toString();
    }
    return c;
}

// <PtzCruise
// version="1.1"><channelId/><intervalTime/><cruiseList><cruise><patrolId/>
// <enable/>, <name> unless "invalid", <valueTable/> (168 hourly '0'/'1'),
// <keyPosList> with every one of the 32 slots whose presetId is -1..63:
// <keyPosId/><presetId/>, and for a set slot <speed/><dwellTime/>
// <trackTime/><trackEnable/> (the cruise's).
QByteArray buildCruise(int channel, const Cruise &c)
{
    QByteArray stops;
    for (int i = 0; i < Cruise::kSlots; ++i) {
        const Cruise::Stop &s = c.stops[i];
        if (s.presetId < -1 || s.presetId > 63)
            continue;
        stops += "<keyPos>\n" + el("keyPosId", i) + el("presetId", s.presetId);
        if (s.presetId >= 0)
            stops += el("speed", s.speed) + el("dwellTime", s.dwellTime) + el("trackTime", s.trackTime)
                     + el("trackEnable", c.trackEnable);
        stops += "</keyPos>\n";
    }
    QByteArray cruise = el("patrolId", c.patrolId) + el("enable", c.enable ? 1 : 0);
    if (c.name != QLatin1String("invalid"))
        cruise += el("name", esc(c.name));
    cruise += el("valueTable", c.valueTable.toLatin1()) + "<keyPosList>\n" + stops + "</keyPosList>\n";
    return "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<PtzCruise version=\"1.1\">\n"
           + el("channelId", channel) + el("intervalTime", c.intervalTime) + "<cruiseList>\n<cruise>\n"
           + cruise + "</cruise>\n</cruiseList>\n</PtzCruise>\n</body>\n";
}

// The first empty slot (presetId < 0) among min(maxKeyPosCount or 16, 32)
// takes the preset with dwell 10 s and speed 32; the cruise turns valid. Drop
// the preset's slots, close the gap, fill the tail with -1. The same for
// every preset no longer valid. Each returns whether anything changed.
bool cruiseAddPreset(Cruise &c, int presetId)
{
    for (const auto &s : c.stops)
        if (s.presetId == presetId)
            return false;
    const int n = qMin(c.maxKeyPosCount > 0 ? c.maxKeyPosCount : 16, int(Cruise::kSlots));
    for (int i = 0; i < n; ++i) {
        if (c.stops[i].presetId < 0) {
            c.stops[i] = {presetId, 32, 10, c.stops[i].trackTime};
            c.enable = true;
            return true;
        }
    }
    return false;
}

bool cruiseKeepPresets(Cruise &c, const std::function<bool(int)> &keep)
{
    Cruise::Stop out[Cruise::kSlots];
    int k = 0;
    bool changed = false;
    for (const auto &s : c.stops) {
        if (s.presetId >= 0 && !keep(s.presetId)) {
            changed = true;
            continue;
        }
        if (s.presetId >= 0)
            out[k++] = s;
    }
    for (int i = 0; i < Cruise::kSlots; ++i)
        c.stops[i] = i < k ? out[i] : Cruise::Stop{};
    return changed;
}

void cruiseSetStops(Cruise &c, const QVector<Cruise::Stop> &stops)
{
    bool hadStop = false;
    for (const auto &s : c.stops)
        hadStop = hadStop || s.presetId >= 0;
    for (int i = 0; i < Cruise::kSlots; ++i) {
        Cruise::Stop &slot = c.stops[i];
        if (i < stops.size()) {
            slot.presetId = stops.at(i).presetId;
            slot.speed = stops.at(i).speed;
            slot.dwellTime = stops.at(i).dwellTime;
        } else {
            slot.presetId = -1;
        }
    }
    c.enable = true;
    if (!hadStop && !stops.isEmpty()) {
        c.trackEnable = 1;
        // A cruise without a table of its own takes the default whenever the
        // device sent one.
        if (c.valueTable.isEmpty())
            c.valueTable = c.defSchedule;
    }
}

QVariantMap cruiseState(const QVector<Cruise> &list, const Cruise &header)
{
    if (!header.ok)
        return {};
    // Has one mainTrackEnable, but the X16 keeps <trackEnable> per route (a
    // write to route 0 left route 1's as it was, 12-11): each route reports
    // its own. The interval and its choices are the reply's; a route's
    // schedule counts when it sent a full <valueTable>.
    QVariantList intervals;
    for (int v : header.intervals)
        intervals.append(v);
    QVariantList patrols;
    for (const Cruise &c : list) {
        QVariantList stops;
        for (const auto &s : c.stops)
            if (s.presetId >= 0)
                stops.append(QVariantMap{{QStringLiteral("id"), s.presetId},
                                         {QStringLiteral("speed"), s.speed},
                                         {QStringLiteral("dwellTime"), s.dwellTime}});
        patrols.append(QVariantMap{{QStringLiteral("id"), c.patrolId},
                                   {QStringLiteral("enable"), c.enable ? 1 : 0},
                                   {QStringLiteral("name"), c.name},
                                   {QStringLiteral("running"), c.cruising},
                                   {QStringLiteral("maxStops"),
                                    qMin(c.maxKeyPosCount > 0 ? c.maxKeyPosCount : 16, int(Cruise::kSlots))},
                                   {QStringLiteral("valueTable"), c.valueTable},
                                   {QStringLiteral("hasSchedule"), c.valueTable.size() == 168},
                                   {QStringLiteral("trackEnable"), c.trackEnable != 0},
                                   {QStringLiteral("preset"), stops}});
    }
    return {{QStringLiteral("PtzPatrol"), patrols},
            {QStringLiteral("native"), true},
            {QStringLiteral("intervalTime"), header.intervalTime},
            {QStringLiteral("intervals"), intervals}};
}

QVariantMap cruiseState(const Cruise &c)
{
    return cruiseState(c.present ? QVector<Cruise>{c} : QVector<Cruise>{}, c);
}

} // namespace rl::bcptz
