.pragma library
// Timed Sleep schedule helpers. The camera keeps the schedule as 168
// characters: 7 days (Sunday first) of 24 hours, '1' = asleep. Our page
// shows one pair of hours and the days it applies to.

function defaultState() {
    return { "startHours": 20, "endHours": 8,
             "weekdays": [true, true, true, true, true, true, true] };
}

function isDefault(s) {
    return JSON.stringify([s.startHours, s.endHours, s.weekdays])
        === JSON.stringify([20, 8, defaultState().weekdays]);
}

// Asleep at this hour? A start later than the end runs past midnight.
function asleepAt(hour, start, end) {
    return start < end ? hour >= start && hour < end
                       : hour >= start || hour < end;
}

function tableFromState(s) {
    var table = "";
    for (var i = 0; i < 168; ++i)
        table += s.weekdays[Math.floor(i / 24)] && asleepAt(i % 24, s.startHours, s.endHours) ? "1" : "0";
    return table;
}

// The hours come from the first day with any sleep, and the days are those
// that match it. Null if the table is damaged or has no sleep in it.
function stateFromTable(table) {
    var days = table && table.length === 168 ? table.match(/.{24}/g) : [];
    var day = days.find(function(d) { return d.includes("1"); });
    if (!day)
        return null;
    // Where sleep begins and ends, seen from the hour before (23 before 0).
    var start = 0, end = 0;
    for (var h = 23; h >= 0; --h) {
        var change = day[(h + 23) % 24] + day[h];
        if (change === "01")
            start = h;
        else if (change === "10")
            end = h;
    }
    return { "startHours": start, "endHours": end,
             "weekdays": days.map(function(d) { return d === day; }) };
}

// `names` are the translated Sun..Sat, `words` {everyDay, weekend, weekdays}.
function weekText(days, names, words) {
    var groups = { "1111111": words.everyDay, "1000001": words.weekend, "0111110": words.weekdays };
    var picked = days.map(function(d) { return d ? "1" : "0"; }).join("");
    return groups[picked] || names.filter(function(n, i) { return days[i]; }).join(" ");
}
