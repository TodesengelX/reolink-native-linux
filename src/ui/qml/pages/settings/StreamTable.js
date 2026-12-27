.pragma library
// The choices on the stream cards (StreamCard.qml). Pure functions, so
// tests/test_stream_table.cpp can check them.

function numbers(list) {
    var out = [];
    for (var i = 0; list && i < list.length; i++)
        out.push(Number(list[i]));
    return out;
}

function entry(s) {
    if (!s || !s.size)
        return null;
    var wh = String(s.size).split("*");
    var fr = numbers(s.frameRate), br = numbers(s.bitRate);
    if (wh.length !== 2 || !(Number(wh[0]) > 0) || !(Number(wh[1]) > 0) || !fr.length || !br.length)
        return null;
    var d = s["default"] || {};
    return { width: Number(wh[0]), height: Number(wh[1]), frameRate: fr, bitRate: br,
             defFrameRate: Number(d.frameRate || 0), defBitRate: Number(d.bitRate || 0) };
}

// The web interface's GetEnc range as the native encode table's groups
// (parseEncodeTable): one per main resolution, with the sub stream that goes
// with it. Some NVR firmware refuses the native table (cmd 730, status 405)
// but lists the same choices here.
function groupsFromRange(profiles) {
    var out = [];
    for (var i = 0; profiles && i < profiles.length; i++) {
        var main = entry(profiles[i].mainStream), sub = entry(profiles[i].subStream);
        if (!main)
            continue;
        var g = { mainStream: main };
        if (sub)
            g.subStream = sub;
        out.push(g);
    }
    return out;
}

// `list` with the value in use added when it isn't one of them, so a
// dropdown never shows another option in its place.
function withCurrent(list, current) {
    return current === undefined || current === null || list.indexOf(current) >= 0
            ? list : [current].concat(list);
}

// Whether a change (cmd-57 keys) restarts the camera: a new resolution always
// does, a new video format where the device says so.
function restartsCamera(changes, saysSo) {
    return Object.keys(changes).some(function (k) {
        return /\/width$/.test(k) || (saysSo === true && /\/(videoEncType|smartH265Enable)$/.test(k));
    });
}

// Cameras restarting for such a change: "hostId:channel" -> when it was sent
// (ms). The map is never changed in place, so QML bindings follow it.
var kRestartWait = 20000; // earlier, the camera may not have gone down yet

function withRestart(map, key, now) {
    var m = Object.assign({}, map);
    m[key] = now;
    return m;
}

function withoutRestart(map, key) {
    var m = Object.assign({}, map);
    delete m[key];
    return m;
}

// "" (not restarting), "wait" (too early to read it) or "read".
function restartState(map, key, now) {
    if (map[key] === undefined)
        return "";
    return now - map[key] < kRestartWait ? "wait" : "read";
}
