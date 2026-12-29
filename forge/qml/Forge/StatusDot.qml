import QtQuick

// A dot for state: running pulses softly (unless motion is reduced).
Rectangle {
    id: dot
    property string tone: "neutral"
    property bool pulse: false
    width: 7
    height: 7
    radius: 3.5
    color: tone === "good" ? Theme.good : tone === "warn" ? Theme.warn : tone === "bad" ? Theme.bad
        : tone === "copper" ? Theme.ember : tone === "info" ? Theme.info : Theme.textTertiary
    SequentialAnimation on opacity {
        running: dot.pulse && !Theme.reduceMotion
        loops: Animation.Infinite
        NumberAnimation { to: 0.35; duration: 700; easing.type: Easing.InOutSine }
        NumberAnimation { to: 1; duration: 700; easing.type: Easing.InOutSine }
    }
}
