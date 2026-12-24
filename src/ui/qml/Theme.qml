pragma Singleton
import QtCore
import QtQuick

// Dark palette. Single source of truth for colors/metrics — no literal colors
// anywhere else in the UI.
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
    // A settings text field holding typed text that isn't saved yet.
    readonly property color unsavedEdit: "#e8a33d"
    readonly property int cardRadius: 12

    readonly property int radius: 6
    // Push buttons, spin boxes, combo boxes and text fields share one height
    // and corner radius; dialogs one inner padding for header and body.
    readonly property int controlHeight: 34
    readonly property int controlRadius: 8
    readonly property int dialogPadding: 16
    // The narrowest a dropdown gets, however short its options.
    readonly property int comboMinWidth: 120
    readonly property int spacing: 8
    // How far the pointer must move before a press becomes a drag rather than
    // a click, for dragging cameras between grid cells.
    readonly property int dragThreshold: 8
    readonly property int sidebarWidth: 280
    readonly property int navHeight: 48
    // A live pane's status card (connecting, error, reconnecting): the
    // camera's name, the message, and the raw reason underneath.
    readonly property int paneTitleSize: 13
    readonly property int paneTextSize: 12
    readonly property int paneDetailSize: 10
    readonly property int paneStatusMaxWidth: 320

    // ---- Window, device list and type scale (P11) -------------------------
    // The window's first-run size, and the smallest it can be made.
    readonly property int windowDefaultWidth: 1400
    readonly property int windowDefaultHeight: 860
    readonly property int windowMinWidth: 970
    readonly property int windowMinHeight: 480
    // A restored window is kept this far inside its screen's usable area.
    readonly property int windowScreenMargin: 32
    // The narrowest the page area beside the device list may get: Playback
    // needs this for its video column plus the calendar. A window too
    // narrow for the list and this hides the list.
    readonly property int pageMinWidth: 960
    // The device list can be dragged between these widths (never past a
    // share of the window); its handle is this wide.
    readonly property int sidebarMinWidth: 220
    readonly property int sidebarMaxWidth: 560
    readonly property real sidebarMaxShare: 0.4
    readonly property int splitHandleWidth: 5
    // Dims the page behind the device list's drawer (narrow windows).
    readonly property color modalDim: "#99000000"
    // Text sizes: 10 pt (13.3 px) times the desktop font factor times the
    // app's own text scale. At the defaults they come to caption 11, small
    // 12, body 13, title 14, heading 17, display 22. The desktop font factor
    // is held at 1 until every page uses these tokens; mixed into a few files
    // it would make the shell text a different size from the pages'. Then it
    // becomes Math.max(1, _desktopPx / (40 / 3)): larger desktop fonts only,
    // since Qt's fallback when none is known (9 pt, on Sway or bare GNOME)
    // would shrink text.
    property Settings _appearance: Settings {
        category: "appearance"
        property real textScale: 1.0
    }
    readonly property real textScale: Math.max(0.75, Math.min(2.0, _appearance.textScale))
    readonly property real _desktopPx: Qt.application.font.pointSize > 0
                                       ? Qt.application.font.pointSize * 4 / 3
                                       : Qt.application.font.pixelSize
    readonly property real desktopFontFactor: 1.0
    readonly property real _basePx: 40 / 3 * desktopFontFactor * textScale
    readonly property int fontCaption: Math.max(10, Math.round(_basePx * 0.85))
    readonly property int fontBody: Math.round(_basePx)
    readonly property int fontTitle: Math.round(_basePx * 1.08)
    readonly property int fontHeading: Math.round(_basePx * 1.3)
    readonly property int fontDisplay: Math.round(_basePx * 1.65)
    // fontSmall (below, with the timeline) belongs to the same scale.
    // ---- end P11 ----

    // Playback timeline: recording / detection colours (also used by the file
    // grid, thumbnail card and Events page) and its smallest text.
    readonly property color recordingContinuous: "#4a5a68"
    readonly property color playhead: "#ff5a5a"
    readonly property color overlayScrim: "#cc000000"
    readonly property color kindPerson: accent
    readonly property color kindVehicle: "#e08a3c"
    readonly property color kindAnimal: online
    readonly property color kindVisitor: "#4fb3bf"
    readonly property color kindPackage: "#c9a227"
    readonly property color kindRule: "#d65f5f"
    readonly property color kindOther: "#b07fd6"
    readonly property color kindMotion: textMuted
    // Kind -> colour, one map for the timeline, file grid, thumbnail card and
    // Events page: the playback filter kinds (bcrecording::alarmKind) plus the
    // Events page's own names for the same kinds and the online/offline log.
    readonly property var kindColors: ({
        people: kindPerson, person: kindPerson, face: kindPerson,
        vehicle: kindVehicle, nonmotor: kindVehicle, nonMotorVehicle: kindVehicle,
        animal: kindAnimal, pet: kindAnimal,
        visitor: kindVisitor, visitorAnswered: kindVisitor, visitorNotAnswered: kindVisitor,
        lmsg: kindVisitor, unlock: kindVisitor,
        package: kindPackage,
        crossline: kindRule, intrusion: kindRule, loitering: kindRule, legacy: kindRule,
        loss: kindRule, tamper: kindRule,
        cry: kindOther, other: kindOther,
        md: kindMotion, motion: kindMotion, extra: kindMotion,
        offline: danger, online: online })
    readonly property int fontSmall: Math.round(_basePx * 0.92) // 12 at the default desktop font

    // Below this pane height the status block drops its detail line and
    // uses the short hint, so it still fits a 16-pane cell.
    readonly property int paneStatusCompactHeight: 130
    readonly property int paneRetryCooldownMs: 3000

    // ---- Wide-window layouts (Events split, Settings columns, Playback
    // list): breakpoints and sizes. Kept together for merging. ----
    // Event clip player: smallest picture height, the gap above it in the
    // dialog, and what the dialog needs besides the picture.
    readonly property int clipMinVideoHeight: 120
    readonly property int clipVideoTopMargin: 10
    readonly property int clipDialogChrome: 220
    // Events: the list plus an inline player from this page width; the
    // list's width range in that layout and the gap to the player pane.
    readonly property int eventsSplitMinWidth: 1600
    readonly property int eventsListMinWidth: 620
    readonly property int eventsListMaxWidth: 900
    readonly property real eventsListShare: 0.3
    readonly property int eventsNarrowMaxWidth: 820
    readonly property int eventsPaneGap: 24
    readonly property int eventsChipFade: 24
    // Up / Down in the Events list: the clip starts once the key rests this long.
    readonly property int eventsStepPlayDelay: 300
    // The pane's header, control bar, cluster strip and key hint together.
    readonly property int eventsPaneChrome: 190
    // Settings: cards in up to settingsMaxColumns columns, each at least
    // settingsCardMinWidth and at most settingsCardMaxWidth wide.
    readonly property int settingsCardMinWidth: 600
    readonly property int settingsCardMaxWidth: 880
    readonly property int settingsMaxColumns: 3
    readonly property int settingsCardGap: 16
    // How long a section's data must have been in before the columns are
    // dealt out the last time.
    readonly property int masonrySettleDelay: 500
    // Display: the camera preview's height range, and in one column at
    // most this share of the page's height, down to the narrow minimum.
    readonly property int settingsPreviewMinHeight: 160
    readonly property int settingsPreviewMaxHeight: 320
    readonly property real settingsPreviewMaxShare: 0.28
    readonly property int settingsPreviewNarrowMinHeight: 120
    // Playback list mode: the right column's width range and share of the
    // page, and the file grid's smallest cell.
    readonly property int playbackSideWidth: 240
    readonly property int playbackListMaxWidth: 960
    readonly property real playbackListShare: 0.24
    readonly property int playbackGridCellMin: 220
}
