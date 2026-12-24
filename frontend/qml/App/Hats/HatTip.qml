import QtQuick
import QtQuick.Controls
import "HatTipClock.js" as HatTipClock

// The small card a Hat portrait shows after the pointer rests on it: the
// Hat's name and its one-line description, nothing more. It waits like a
// system tooltip (about 0.7 s), appears at once when another tip was just
// showing, leaves as soon as the pointer does, and never takes input.
Popup {
    id: root

    required property var theme
    // The portrait it belongs to.
    required property Item target
    property var hat: ({})
    // True while the pointer rests on the target (and nothing else is open).
    property bool wanted: false
    // "below" | "above" the target.
    property string placement: "below"
    // "center" | "end": lined up with the target's centre or its right edge.
    property string align: "center"

    readonly property string title: String(hat && hat.name ? hat.name : "")
    readonly property string line: String(hat && hat.description ? hat.description : "")

    parent: Overlay.overlay
    padding: 0
    focus: false
    modal: false
    closePolicy: Popup.NoAutoClose
    width: Math.round(Math.min(theme.px(280), Math.max(titleMetrics.advanceWidth, lineMetrics.advanceWidth) + theme.px(24)))
    height: Math.round(body.implicitHeight + theme.px(14))

    // Placed when it opens: the target may have moved since it was made.
    function place() {
        if (!target || !parent) return
        var p = target.mapToItem(parent, 0, 0)
        var left = align === "end" ? p.x + target.width - width : p.x + (target.width - width) / 2
        x = Math.round(Math.max(theme.px(8), Math.min(parent.width - width - theme.px(8), left)))
        y = Math.round(placement === "above" ? p.y - height - theme.px(8) : p.y + target.height + theme.px(8))
    }

    onAboutToShow: place()

    onWantedChanged: {
        if (wanted && title.length > 0) {
            showTimer.interval = HatTipClock.warm() ? 0 : 700
            showTimer.restart()
        } else {
            showTimer.stop()
            if (opened) {
                HatTipClock.cooled()
                close()
            }
        }
    }

    TextMetrics {
        id: titleMetrics

        text: root.title
        font.family: root.theme.bodyFontFamily
        font.pixelSize: root.theme.typeLabel
        font.weight: root.theme.textWeightEmphasis
    }
    TextMetrics {
        id: lineMetrics

        text: root.line
        font.family: root.theme.bodyFontFamily
        font.pixelSize: root.theme.typeMicro
    }

    Timer {
        id: showTimer

        onTriggered: if (root.wanted) root.open()
    }

    enter: Transition {
        ParallelAnimation {
            NumberAnimation { property: "opacity"; from: 0; to: 1; duration: root.theme.reducedMotion ? 0 : 120; easing.type: Easing.OutCubic }
            NumberAnimation { property: "scale"; from: root.theme.reducedMotion ? 1 : 0.97; to: 1; duration: root.theme.reducedMotion ? 0 : 120; easing.type: Easing.OutCubic }
        }
    }
    exit: Transition {
        NumberAnimation { property: "opacity"; to: 0; duration: root.theme.reducedMotion ? 0 : 80 }
    }

    background: Item {
        // A soft shadow, so it reads over anything.
        Rectangle {
            anchors.fill: parent
            anchors.topMargin: root.theme.px(2)
            anchors.bottomMargin: -root.theme.px(4)
            radius: frame.radius + 1
            color: "#000000"
            opacity: 0.25
        }
        Rectangle {
            id: frame

            anchors.fill: parent
            radius: root.theme.radiusSmall + 2
            color: root.theme.controlSurfaceBg
            border.width: 1
            border.color: root.theme.panelBorder
        }
    }

    contentItem: Item {
        // Never in the way: the pointer still reaches what is underneath.
        enabled: false

        Column {
            id: body

            x: root.theme.px(11)
            y: root.theme.px(7)
            width: root.width - root.theme.px(22)
            spacing: root.theme.px(1)

            Text {
                id: titleText

                width: Math.min(implicitWidth, parent.width)
                text: root.title
                elide: Text.ElideRight
                color: root.theme.appText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.typeLabel
                font.weight: root.theme.textWeightEmphasis
            }
            Text {
                id: lineText

                width: parent.width
                visible: root.line.length > 0
                text: root.line
                wrapMode: Text.WordWrap
                maximumLineCount: 2
                elide: Text.ElideRight
                color: root.theme.mutedText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.typeMicro
            }
        }
    }
}
