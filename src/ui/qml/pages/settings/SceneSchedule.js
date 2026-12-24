.pragma library

// The week plan of the scene schedule. An entry is {week: ["sunday", ...],
// startMinute, endMinute, sceneId[, index]}; minutes run 0-1440.
//
// Changes are made on blocks: one block is one scene on one day. An entry is
// taken apart into a block per day, the blocks are cut and added to, and
// blocks with the same scene and times are put back together as one entry.

var WEEKS = ["sunday", "monday", "tuesday", "wednesday", "thursday", "friday", "saturday"];
var DAY_END = 1440;
var SHORTEST = 10; // minutes a new block, or what is left of an old one, needs

function formatMinute(m) {
    return [Math.floor(m / 60), m % 60].map(function(n) { return String(n).padStart(2, "0"); }).join(":");
}

function toBlocks(entry) {
    return entry.week.map(function(name) {
        return { "day": WEEKS.indexOf(name), "from": entry.startMinute, "to": entry.endMinute, "scene": entry.sceneId };
    });
}

function toEntries(blocks) {
    var byTime = {};
    blocks.forEach(function(b) {
        var id = [b.from, b.to, b.scene].join("/");
        if (!byTime[id])
            byTime[id] = { "from": b.from, "to": b.to, "scene": b.scene, "days": {} };
        byTime[id].days[b.day] = true;
    });
    return Object.keys(byTime).map(function(id) { return byTime[id]; })
        .sort(function(a, b) { return a.from - b.from || a.to - b.to || a.scene - b.scene; })
        .map(function(g, i) {
            return { "week": WEEKS.filter(function(name, day) { return g.days[day] === true; }),
                     "startMinute": g.from, "endMinute": g.to, "sceneId": g.scene, "index": i };
        });
}

function blocksOf(entries, leaveOut) {
    var all = [];
    entries.forEach(function(e, i) { if (i !== leaveOut) all = all.concat(toBlocks(e)); });
    return all;
}

// The list as it is stored: no doubles, in time order, numbered.
function normalize(entries) { return toEntries(blocksOf(entries)); }

// The blocks of a new entry. Past midnight it goes on into the next day.
function newBlocks(draft) {
    var whole = toBlocks(draft);
    if (draft.startMinute < draft.endMinute)
        return whole;
    var evening = whole.map(function(b) { return Object.assign({}, b, { "to": DAY_END }); });
    var morning = whole.map(function(b) { return Object.assign({}, b, { "day": (b.day + 1) % 7, "from": 0 }); });
    return evening.concat(morning);
}

function overlap(a, b) { return a.day === b.day && a.from < b.to && b.from < a.to; }

// What stays of a block when another one is laid over it.
function leftOver(block, cover) {
    if (!overlap(block, cover))
        return [block];
    return [Object.assign({}, block, { "to": cover.from }), Object.assign({}, block, { "from": cover.to })]
        .filter(function(b) { return b.from < b.to; });
}

// Puts draft into the plan, in place of entry number editingIndex if given:
// {success: true, entries, hasConflict}, where hasConflict says that other
// entries lost time to it, or {success: false, reason}.
function prepare(current, draft, editingIndex, maxEntry, minInterval) {
    function refuse(why) { return { "success": false, "reason": why }; }
    if (draft.week.length === 0)
        return refuse("invalidEntry");
    var added = newBlocks(draft);
    if (added.some(function(b) { return b.to - b.from < SHORTEST; }))
        return refuse("intervalTooShort");

    var plan = blocksOf(current, editingIndex), conflict = false, sliver = false;
    added.forEach(function(cover) {
        plan.filter(function(b) { return overlap(b, cover); }).forEach(function(b) {
            conflict = true;
            sliver = sliver || leftOver(b, cover).some(function(r) { return r.to - r.from < SHORTEST; });
        });
    });
    if (sliver)
        return refuse("coverageIntervalTooShort");

    added.forEach(function(cover) {
        plan = plan.reduce(function(kept, b) { return kept.concat(leftOver(b, cover)); }, []);
    });
    var entries = toEntries(plan.concat(added));
    if (entries.some(function(e) {
            return e.startMinute < 0 || e.endMinute > DAY_END || e.endMinute - e.startMinute < minInterval; }))
        return refuse("invalidEntry");
    if (maxEntry > 0 && entries.length > maxEntry)
        return refuse("entryLimit");
    return { "success": true, "entries": entries, "hasConflict": conflict };
}

// The list view ticks single days: a key names one entry on one day.
function selectionKey(index, day) { return index + ":" + day; }
function allKeys(entries) {
    return entries.reduce(function(keys, e, i) {
        return keys.concat(e.week.map(function(day) { return selectionKey(i, day); }));
    }, []);
}
function removeSelected(entries, keys) {
    var left = [];
    entries.forEach(function(e, i) {
        var days = e.week.filter(function(day) { return keys.indexOf(selectionKey(i, day)) === -1; });
        if (days.length > 0)
            left.push({ "week": days, "startMinute": e.startMinute, "endMinute": e.endMinute, "sceneId": e.sceneId });
    });
    return left;
}
