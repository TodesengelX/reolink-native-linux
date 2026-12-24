.pragma library

// Lengths and times of day as text, in seconds.

function two(n) { return String(n).padStart(2, "0"); }

// "2 h 30 min", "45 s"; units that are zero are left out.
function words(seconds) {
    var left = Math.max(0, Math.round(seconds || 0));
    if (left === 0)
        return qsTr("%1 s").arg(0);
    return [[3600, qsTr("%1 h")], [60, qsTr("%1 min")], [1, qsTr("%1 s")]].map(function(unit) {
        var n = Math.floor(left / unit[0]);
        left -= n * unit[0];
        return n > 0 ? unit[1].arg(n) : "";
    }).filter(String).join(" ");
}

// "00:07:05" on a clock, "00:07" without the seconds.
function dayTime(seconds, withSeconds) {
    var minutes = Math.floor(seconds / 60);
    return two(Math.floor(minutes / 60)) + ":" + two(minutes % 60)
           + (withSeconds === false ? "" : ":" + two(Math.floor(seconds) % 60));
}

// A running time like a player shows it: "07:05", "1:07:05".
function clock(seconds) {
    var s = Math.max(0, Math.round(seconds || 0));
    return s < 3600 ? two(Math.floor(s / 60)) + ":" + two(s % 60) : dayTime(s).replace(/^0/, "");
}
