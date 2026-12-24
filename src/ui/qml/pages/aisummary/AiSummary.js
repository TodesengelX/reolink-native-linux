.pragma library

// Turns the reports of the Smart Security Summary into what its pages show:
// names, counts, chart points and one or two sentences about the week.
// A report lists event types: {type, dayStatistics: [{day, count, clipInfo}]}.

var MAX_VISIBLE_TYPES = 5;      // rows before "show all"
var PEOPLE_DASHBOARD_ITEMS = 8; // faces before "show all"
var PIE_MAX_SLICES = 10;        // slices before the rest gets its own list
var DAY_MS = 86400000;

// What we call the event types a recorder reports; the same name can stand
// for several of its words.
function typeName(t) {
    switch (t) {
    case "md": return qsTr("Motion");
    case "pir": return qsTr("Any Motion");
    case "people": case "person": return qsTr("Person");
    case "vehicle": return qsTr("Vehicle");
    case "motor vehicle": return qsTr("Motor vehicle");
    case "nonMotorVehicle": case "non-motor vehicle": return qsTr("Bike");
    case "animal": case "dogCat": return qsTr("Animal");
    case "face": return qsTr("Face");
    case "package": return qsTr("Package");
    case "visitor": return qsTr("Doorbell");
    case "lmsg": return qsTr("Message from a visitor");
    case "unlock": return qsTr("Unlock");
    case "BTC": return qsTr("Picture turned to color");
    case "CTB": return qsTr("Picture turned black and white");
    case "crossline": return qsTr("Line crossed");
    case "intrusion": return qsTr("Zone entered");
    case "loitering": return qsTr("Lingering in a zone");
    case "region_statistic": return qsTr("Crowded zone");
    case "legacy": return qsTr("Object left behind");
    case "loss": return qsTr("Object taken away");
    case "cry": return qsTr("Crying");
    case "sound": return qsTr("Sound");
    case "movementDetect": return qsTr("Out of view");
    case "tamper": return qsTr("Tampering");
    case "default": return qsTr("Standard");
    }
    return qsTr("Other");
}
var TYPE_ICONS = { "visitor": "🔔", "md": "👁", "people": "🚶", "vehicle": "🚗", "nonMotorVehicle": "🚲",
                   "dogCat": "🐾", "package": "📦", "cry": "👶", "intrusion": "⛔", "loitering": "⏳",
                   "legacy": "🎒", "loss": "❔", "crossline": "↔", "tamper": "✋" };
function typeIcon(t) { return TYPE_ICONS.hasOwnProperty(t) ? TYPE_ICONS[t] : "•"; }

// What a person in a clip looked like. The key is "age:v", "hair:v",
// "accessory:v" or "cloth:colour:sleeve"; "" for one we have no words for.
function labelText(key) {
    var part = String(key).split(":");
    if (part[0] === "cloth")
        return clothText(part[1], part[2]);
    switch (part[0] + ":" + part[1]) {
    case "age:teenager": return qsTr("child");
    case "age:middleAged": return qsTr("adult");
    case "age:senior": return qsTr("elderly");
    case "hair:hairShort": return qsTr("short hair");
    case "hair:hairLong": return qsTr("long hair");
    case "accessory:hat": return qsTr("hat");
    case "accessory:glasses": return qsTr("glasses");
    case "accessory:handbag": return qsTr("handbag");
    case "accessory:onBodyBag": return qsTr("shoulder bag or backpack");
    }
    return "";
}
function clothText(colour, sleeve) {
    var name = colourName(colour);
    if (name === "")
        return "";
    return sleeve === "sleeveShort" ? qsTr("short sleeves, %1").arg(name)
         : sleeve === "sleeveLong" ? qsTr("long sleeves, %1").arg(name) : "";
}
function colourName(c) {
    switch (c) {
    case "black": return qsTr("black");
    case "blue": return qsTr("blue");
    case "brown": return qsTr("brown");
    case "green": return qsTr("green");
    case "grey": return qsTr("gray");
    case "orange": return qsTr("orange");
    case "pink": return qsTr("pink");
    case "purple": return qsTr("purple");
    case "red": return qsTr("red");
    case "white": return qsTr("white");
    case "yellow": return qsTr("yellow");
    }
    return "";
}

// Counting. A tally is {name: number}.
function addTo(tally, name, n) { tally[name] = (tally[name] || 0) + (Number(n) || 0); }
function perDay(types) {
    var days = {};
    types.forEach(function (t) {
        t.dayStatistics.forEach(function (s) { addTo(days, s.day, s.count); });
    });
    return days;
}
function countOf(types) {
    var days = perDay(types);
    return Object.keys(days).reduce(function (sum, day) { return sum + days[day]; }, 0);
}
// Biggest count first, equal counts by name.
function ranked(list, nameKey) {
    return list.sort(function (a, b) {
        return b.count - a.count || String(a[nameKey]).localeCompare(String(b[nameKey]));
    });
}

// One row per event type: {type, name, count, labels: [{text, count}]}.
// labelsOf(clipInfo) gives a day's keys for labelText with their counts.
function summarize(types, labelsOf) {
    return ranked(types.map(function (t) {
        var looks = {};
        t.dayStatistics.forEach(function (s) {
            if (s.clipInfo)
                labelsOf(s.clipInfo).forEach(function (l) {
                    var text = labelText(l.key);
                    if (text !== "")
                        addTo(looks, text, l.count);
                });
        });
        var labels = Object.keys(looks).map(function (text) { return { text: text, count: looks[text] }; });
        return { type: t.type, name: typeName(t.type), count: countOf([t]), labels: ranked(labels, "text") };
    }), "name");
}

// Days.
function pad(n) { return String(n).padStart(2, "0"); }
function isoDay(d) { return [d.getFullYear(), pad(d.getMonth() + 1), pad(d.getDate())].join("-"); }
function addDays(d, n) { return new Date(d.getFullYear(), d.getMonth(), d.getDate() + n); }
function startOfDay(d) { return addDays(d, 0); }
// The first day of d's week, for weeks that start on firstDay (0 = Sunday).
function weekStart(d, firstDay) { return addDays(d, -((d.getDay() - firstDay + 7) % 7)); }

// The order of day, month and year in the locale's short date:
// 0 month first, 1 year first, 2 day first.
function dateFormatOf(locale) {
    var first = /[dMy]/.exec(String(locale.dateFormat(1 /* Locale.ShortFormat */)));
    return first ? "Myd".indexOf(first[0]) : 0;
}
function dayMonthText(d, fmt) {
    var parts = [pad(d.getMonth() + 1), pad(d.getDate())];
    return (fmt === 2 ? parts.reverse() : parts).join("/");
}
function dateText(d, fmt) {
    return fmt === 1 ? d.getFullYear() + "/" + dayMonthText(d, fmt) : dayMonthText(d, fmt) + "/" + d.getFullYear();
}

// Chart points, one for each day of the week that begins on start.
function weekPoints(types, start, fmt, valueOf) {
    var days = perDay(types);
    return [0, 1, 2, 3, 4, 5, 6].map(function (n) {
        var d = addDays(start, n);
        return { x: dayMonthText(d, fmt), y: valueOf(d, days[isoDay(d)] || 0) };
    });
}
function weekBars(type, start, fmt) {
    return weekPoints([type], start, fmt, function (d, n) { return n; });
}
// The line stops at today: later days have no value.
function trendLine(types, start, fmt) {
    var now = new Date();
    return weekPoints(types, start, fmt, function (d, n) { return d > now ? null : n; });
}

// This week next to the week before, then its three most common types.
function trendText(cur, prev) {
    var now = countOf(cur), before = countOf(prev), text;
    if (before === 0) {
        text = qsTr("%1 events this week, none the week before.").arg(now);
    } else {
        var percent = Math.round(Math.abs(now - before) / before * 100);
        text = percent === 0 ? qsTr("%1 events this week, about as many as the week before.").arg(now)
             : (now > before ? qsTr("%1 events this week, %2% more than the week before.")
                             : qsTr("%1 events this week, %2% fewer than the week before.")).arg(now).arg(percent);
    }
    var top = cur.map(function (t) {
        return { type: t.type, count: countOf([t]), name: typeName(t.type),
                 before: countOf(prev.filter(function (p) { return p.type === t.type; })) };
    });
    var list = ranked(top, "name").slice(0, 3).map(function (t) {
        var way = t.count > t.before ? qsTr("%1 (more)") : t.count < t.before ? qsTr("%1 (fewer)") : qsTr("%1 (the same)");
        return way.arg(t.name);
    });
    return list.length > 0 ? text + " " + qsTr("Most common: %1.").arg(list.join(", ")) : text;
}

// Pie slices: eight hues, then the same ones lighter, then lighter again.
var PIE_COLORS = ["#2f7bf5", "#f08a24", "#e5484d", "#3fb26b", "#8e5cf0", "#e8c22e", "#22b8cf", "#7fc8ff",
                  "#5d9bff", "#f5a654", "#ee7377", "#6cc78e", "#ab85f5", "#efd263", "#5acbdc", "#a3d8ff",
                  "#8ab7ff", "#f8c286", "#f39fa2", "#98d9b0", "#c7aef8", "#f4e195", "#8cdbe7", "#c5e6ff"];
function pieData(labels) {
    return labels.map(function (l, i) {
        return { value: l.count, label: l.text, color: PIE_COLORS[i % PIE_COLORS.length] };
    });
}

// Weekly Insights: one fixed hue per type so a type keeps its colour week to
// week, the top-3 medal colours and the busiest day's bar highlight.
var TYPE_COLORS = {
    "md": "#f59e0b", "people": "#f43f5e", "vehicle": "#22c55e", "dogCat": "#a78bfa",
    "visitor": "#38bdf8", "package": "#fb923c", "nonMotorVehicle": "#2dd4bf", "cry": "#f472b6",
    "intrusion": "#ef4444", "loitering": "#eab308", "legacy": "#84cc16", "loss": "#06b6d4",
    "crossline": "#6366f1", "tamper": "#e879f9"
};
var MEDAL_COLORS = ["#fbbf24", "#cbd5e1", "#d97706"];
var BAR_HIGHLIGHT = "#7dd3fc";

// People seen most often first; equal ones keep a fixed order by their id.
function sortPeople(people) {
    return ranked(people.map(function (p) {
        return { person: p, count: p.eventLogGroup.length, id: p.clusterId };
    }), "id").map(function (r) { return r.person; });
}
function timesText(n) { return n === 1 ? qsTr("once") : qsTr("%1 times").arg(n); }
