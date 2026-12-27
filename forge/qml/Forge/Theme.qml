pragma Singleton
import QtQuick

// Forge's tokens (FORGE.md#visual-language). Charcoal and graphite
// surfaces with smoked-glass layers; one restrained copper accent that
// warms to ember on interaction. Status colours stay muted so the accent
// keeps meaning "this is the thing to act on".
QtObject {
    id: theme

    property bool reduceMotion: false

    // Surfaces, darkest to lightest.
    readonly property color base: "#101113"
    readonly property color sunken: "#0c0d0f"
    readonly property color surface: "#16171a"
    readonly property color raised: "#1c1d21"
    readonly property color overlay: "#232429"
    readonly property color glass: Qt.rgba(0.11, 0.115, 0.13, 0.82)
    readonly property color glassEdge: Qt.rgba(1, 1, 1, 0.06)
    readonly property color glassHighlight: Qt.rgba(1, 1, 1, 0.035)
    readonly property color hairline: "#26272c"
    readonly property color divider: "#1f2024"
    readonly property color hover: Qt.rgba(1, 1, 1, 0.035)
    readonly property color pressed: Qt.rgba(1, 1, 1, 0.06)

    // Text.
    readonly property color text: "#e7e4df"
    readonly property color textSecondary: "#a19d96"
    readonly property color textTertiary: "#6f6c67"
    readonly property color textDisabled: "#4c4a47"

    // The accent.
    readonly property color copper: "#c2733d"
    readonly property color ember: "#de8a4c"
    readonly property color copperDim: "#7a4a2a"
    readonly property color copperWash: Qt.rgba(0.76, 0.45, 0.24, 0.12)
    readonly property color copperWashStrong: Qt.rgba(0.76, 0.45, 0.24, 0.2)
    readonly property color onAccent: "#1a0f08"

    // Status.
    readonly property color good: "#7fa889"
    readonly property color goodWash: Qt.rgba(0.5, 0.66, 0.54, 0.12)
    readonly property color warn: "#cfa255"
    readonly property color warnWash: Qt.rgba(0.81, 0.64, 0.33, 0.12)
    readonly property color bad: "#cf6a5d"
    readonly property color badWash: Qt.rgba(0.81, 0.42, 0.36, 0.13)
    readonly property color info: "#8ea3b8"
    readonly property color infoWash: Qt.rgba(0.56, 0.64, 0.72, 0.12)

    // Channels.
    function channelColor(channel) {
        return channel === "stable" ? copper : channel === "preview" ? info : textSecondary
    }
    function channelName(channel) {
        return channel === "stable" ? "Stable" : channel === "preview" ? "Preview" : "Experimental"
    }

    // Type.
    readonly property string mono: Qt.platform.os === "osx" ? "Menlo" : Qt.platform.os === "windows" ? "Consolas" : "DejaVu Sans Mono"
    readonly property int fontXs: 11
    readonly property int fontSm: 12
    readonly property int fontMd: 13
    readonly property int fontLg: 15
    readonly property int fontXl: 19
    readonly property int fontHero: 24

    // Space and shape.
    readonly property int s1: 4
    readonly property int s2: 8
    readonly property int s3: 12
    readonly property int s4: 16
    readonly property int s5: 20
    readonly property int s6: 24
    readonly property int s8: 32
    readonly property int radius: 8
    readonly property int radiusSm: 5
    readonly property int radiusLg: 12
    readonly property int controlHeight: 30
    readonly property int rowHeight: 52

    // Motion: short, eased, and off when asked.
    readonly property int fast: reduceMotion ? 0 : 110
    readonly property int normal: reduceMotion ? 0 : 180
    readonly property int slow: reduceMotion ? 0 : 320
    readonly property int tooltipDelay: 650
}
