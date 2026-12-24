import QtQuick

// The spatial design system, in one human-editable place: the recessed
// grid, the raised glass cards that sit on it, the three lights, and the
// relationship lines. Graph surfaces read these; nothing about an agent's
// identity lives here, so the same canvas can show other things later.
//
// Lengths are in world units unless they say px. One world unit is `unit`
// pixels at zoom 1.
QtObject {
    id: tokens

    required property var theme

    // ---- space ---------------------------------------------------------
    readonly property real unit: 8
    readonly property real gridStep: 5            // minor lines, and snapping
    readonly property real majorStep: 10          // red lines
    readonly property real breathingRoom: 100     // empty canvas kept around the graph
    readonly property real minZoom: 0.3
    readonly property real maxZoom: 2.2
    readonly property real zoomStep: 1.18

    // ---- the recessed surface ---------------------------------------
    readonly property color surface: "#0c0b0a"
    readonly property color surfaceLift: "#151311"       // the centre, where the key light lands
    readonly property color surfaceEdge: "#050505"       // shadow gathered at the rim
    readonly property color minorLine: "#ffffff"
    readonly property real minorOpacity: 0.07
    readonly property color majorLine: "#c4564a"
    readonly property real majorOpacity: 0.13
    readonly property color axisLine: "#e0604f"
    readonly property real axisOpacity: 0.78
    readonly property real axisWidth: 1.6                // px
    // Lines fade out as they crowd together: fully drawn above `full`
    // pixels between lines, gone below `none`.
    readonly property real fadeFull: 14
    readonly property real fadeNone: 6

    // ---- the three lights --------------------------------------------
    readonly property color keyLight: "#ffdcae"          // warm, from the upper left
    readonly property color fillLight: "#86a9e8"         // cool, from the lower right
    readonly property color rimLight: "#f4efe6"          // a thin edge catching light

    // ---- cards ---------------------------------------------------------
    readonly property real cardWidth: 26
    readonly property real cardHeight: 12.5
    readonly property real cardRadius: 13                // px
    readonly property color glassTop: "#2e2a26"
    readonly property color glassBottom: "#1a1816"
    readonly property real glassOpacity: 0.93
    readonly property color glassBorder: "#4a443c"
    readonly property color glassBorderHover: "#6a6257"
    readonly property color bevelLight: "#ffffff"
    readonly property real bevelLightOpacity: 0.13
    readonly property color bevelDark: "#000000"
    readonly property real bevelDarkOpacity: 0.42
    readonly property color shadow: "#000000"
    readonly property real shadowOpacity: 0.34
    readonly property real liftRest: 5                   // px the shadow falls at rest
    readonly property real liftHover: 6                  // ... and hovered: a slight lift
    readonly property real hoverScale: 0.004             // how much larger a hovered card is
    readonly property real tiltDepth: 0.016               // how much smaller a sunk edge is drawn
    readonly property real orbOpacity: 0.035              // the light under the pointer
    readonly property real glintOpacity: 0.26             // the rim catching it as an edge sinks

    // ---- state colours (muted on purpose) ------------------------------
    readonly property color selected: theme.accentBright
    readonly property color selectedGlow: theme.accent
    readonly property color invalid: "#c9736b"
    readonly property color warning: "#c29a60"
    readonly property color active: "#8fbf9a"
    readonly property color coordinator: "#c9a66b"
    readonly property color sketch: "#8a8479"

    // ---- relationships -------------------------------------------------
    readonly property color delegates: "#b9a7dc"
    readonly property color reviews: "#7fb3b0"
    readonly property color informs: "#8a8479"
    readonly property real edgeWidth: 1.7                // px
    readonly property real edgeWidthHover: 2.6
    readonly property real edgeOpacity: 0.72
    readonly property real arrowSize: 9                  // px
    readonly property int pulseDuration: 1400            // ms for one pulse to travel an edge

    // ---- motion ----------------------------------------------------------
    readonly property int zoomDuration: 150
    readonly property int cameraDuration: 380
    readonly property int hoverDuration: 160

    function relationshipColor(kind) {
        return kind === "reviews" ? reviews : kind === "informs" ? informs : delegates
    }
}
