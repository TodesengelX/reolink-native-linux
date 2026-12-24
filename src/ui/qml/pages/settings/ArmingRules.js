// Arming Rules helpers (time range text, weekday bits).
.pragma library

var EVERY_DAY = 127;
var TIMER_ACTIONS = ["ftp", "record"];
var DEFAULT_TIME = { "startHour": 0, "startMin": 0, "endHour": 23, "endMin": 59, "weekday": EVERY_DAY };

function pad(n) { return (n < 10 ? "0" : "") + n; }

// "<days> HH:MM-HH:MM"; every day = "Daily".
function rangeText(t, dayNames, daily) {
    var w = t.weekday & EVERY_DAY, days;
    if (w === EVERY_DAY) {
        days = daily;
    } else {
        var out = [];
        for (var i = 0; i < 7; i++) if (w & (1 << i)) out.push(dayNames[i]);
        days = out.join(", ");
    }
    return days + " " + pad(t.startHour) + ":" + pad(t.startMin) + "-" + pad(t.endHour) + ":" + pad(t.endMin);
}

// the detection keys shown for a rule (alarm names, "io" when ioType is 1,
// then the AI condition types); none for a timer rule.
function detectKeys(rule) {
    if (rule.timer) return [];
    var keys = (rule.alarmType || []).filter(function(k) { return k.length > 0; });
    if (rule.ioType === 1) keys.push("io");
    (rule.aiCondition || []).forEach(function(c) { if (c.aiType && c.aiType.length > 0) keys.push(c.aiType); });
    return keys;
}

// o / f: the actions switched on (a timer rule shows only ftp and record).
function actionKeys(rule) {
    var a = rule.actions || {}, out = [];
    ["record", "ftp", "email", "push", "speaker", "cloud", "io"].forEach(function(k) { if (a[k] === true) out.push(k); });
    if (rule.timer) out = out.filter(function(k) { return TIMER_ACTIONS.indexOf(k) >= 0; });
    return out;
}

// From the editor's fields onto the rule as read: one condition and one
// action on channel 0 (type ipc). Actions and detection types the page
// doesn't offer keep their old values (see BaichuanFeaturesIfttt.cpp).
function toRule(base, form, offeredActions, yoloKeys) {
    var r = JSON.parse(JSON.stringify(base || {}));
    r.id = base && base.id !== undefined ? base.id : 0;
    r.name = form.name;
    r.enable = base ? base.enable !== false : true;
    r.abandon = false;
    r.timeRange = form.timeRange;
    r.timer = form.timer;
    r.srcType = 1; r.srcChannel = 0; r.dstType = 1; r.dstChannel = 0;
    if (!form.timer) {
        r.alarmType = form.detect.filter(function(k) { return yoloKeys.indexOf(k) < 0 && k !== "io"; });
        r.aiCondition = form.detect.filter(function(k) { return yoloKeys.indexOf(k) >= 0; })
                            .map(function(k) { return { "aiType": k, "aiName": k }; });
        r.ioType = form.detect.indexOf("io") >= 0 ? 1 : 0;
    }
    var act = Object.assign({}, r.actions || {});
    offeredActions.forEach(function(k) { act[k] = form.actions.indexOf(k) >= 0; });
    r.actions = act;
    return r;
}
