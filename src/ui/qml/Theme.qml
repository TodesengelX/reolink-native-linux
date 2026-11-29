pragma Singleton
import QtQuick

// Dark palette approximating the official Reolink Client. Single source of
// truth for colors/metrics — no literal colors anywhere else in the UI.
QtObject {
    readonly property color window: "#10161d"
    readonly property color surface: "#1a222b"
    readonly property color surfaceAlt: "#222d38"
    readonly property color border: "#2c3945"
    readonly property color accent: "#2aa7ff"
    readonly property color accentDim: "#1d6faa"
    readonly property color text: "#e8eef4"
    readonly property color textMuted: "#8b98a5"
    readonly property color paneBackground: "#05080b"
    readonly property color danger: "#e5484d"
    readonly property color online: "#46a758"

    // Settings: each scope has its own color so it's clear what a change hits.
    readonly property color scopeCamera: accent
    readonly property color scopeNvr: "#e8a33d"
    readonly property color scopeApp: "#9aa6b2"
    readonly property color nvrTile: "#2a2418"
    readonly property color cameraTile: "#1d3446"
    readonly property color rail: "#131b23"
    readonly property color navActive: "#1f2c38"
    readonly property color divider: "#243039"
    readonly property color textSoft: "#a9b4bf"
    readonly property color toggleOff: "#3a4855"
    readonly property color dangerText: "#ff7b80"
    readonly property color dangerBorder: "#4a2428"
    readonly property int cardRadius: 12

    readonly property int radius: 6
    readonly property int spacing: 8
    // How far the pointer must move before a press becomes a drag rather than
    // a click, for dragging cameras between grid cells.
    readonly property int dragThreshold: 8
    readonly property int sidebarWidth: 240
    readonly property int navHeight: 48
}
