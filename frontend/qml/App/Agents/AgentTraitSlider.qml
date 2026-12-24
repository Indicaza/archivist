import QtQuick
import QtQuick.Controls
import "../Icons"

// One continuous personality dimension: what its ends mean, a slider with
// the neutral point marked, the exact value, and a reset to neutral. The
// value is committed when the slider is released or moved with the keys,
// so a drag is one change to undo.
Item {
    id: root

    required property var theme
    required property var dimension   // {id, title, summary, lowLabel, highLabel, neutral, minimum, maximum}
    property real value: 0.5
    property bool readOnly: false
    readonly property real neutral: Number(dimension.neutral === undefined ? 0.5 : dimension.neutral)
    readonly property bool atNeutral: Math.abs(value - neutral) < 0.0005

    signal committed(real value)
    signal resetRequested()

    implicitHeight: column.implicitHeight
    height: implicitHeight

    Column {
        id: column

        width: parent.width
        spacing: root.theme.px(2)

        Item {
            width: parent.width
            height: root.theme.px(20)

            Text {
                id: title

                anchors.left: parent.left
                anchors.verticalCenter: parent.verticalCenter
                text: String(root.dimension.title || root.dimension.id)
                color: root.theme.appText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.textCaptionSize
            }
            Text {
                anchors.right: reset.left
                anchors.rightMargin: root.theme.px(4)
                anchors.verticalCenter: parent.verticalCenter
                text: (slider.pressed ? slider.value : root.value).toFixed(2)
                color: root.atNeutral && !slider.pressed ? root.theme.mutedText : root.theme.accentBright
                font.family: root.theme.monospaceFontFamily
                font.pixelSize: root.theme.typeMicro
            }
            Item {
                id: reset

                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                width: root.theme.px(18)
                height: width
                opacity: root.atNeutral || root.readOnly ? 0 : 1
                enabled: !root.atNeutral && !root.readOnly

                Behavior on opacity { NumberAnimation { duration: root.theme.motionFast } }

                AppIcon {
                    anchors.centerIn: parent
                    name: "undo"
                    tone: resetArea.containsMouse ? "normal" : "muted"
                    iconSize: 11
                }
                MouseArea {
                    id: resetArea

                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.resetRequested()

                    ToolTip.visible: containsMouse
                    ToolTip.delay: 600
                    ToolTip.text: "Back to neutral"
                }
            }
        }

        Slider {
            id: slider

            width: parent.width
            height: root.theme.px(20)
            from: Number(root.dimension.minimum === undefined ? 0 : root.dimension.minimum)
            to: Number(root.dimension.maximum === undefined ? 1 : root.dimension.maximum)
            stepSize: 0.01
            snapMode: Slider.SnapAlways
            enabled: !root.readOnly
            value: root.value
            padding: 0
            Accessible.name: String(root.dimension.title || root.dimension.id)
            Accessible.description: String(root.dimension.lowLabel || "") + " to " + String(root.dimension.highLabel || "")

            // A keyboard step is a whole change; a drag commits on release.
            onMoved: {
                if (!pressed) {
                    root.committed(Math.round(value * 1000) / 1000)
                }
            }
            onPressedChanged: {
                if (!pressed && Math.abs(value - root.value) > 0.0005) {
                    root.committed(Math.round(value * 1000) / 1000)
                }
            }

            Connections {
                target: root
                function onValueChanged() {
                    if (!slider.pressed) {
                        slider.value = root.value
                    }
                }
            }

            background: Item {
                x: slider.leftPadding
                y: slider.topPadding + slider.availableHeight / 2 - height / 2
                width: slider.availableWidth
                height: root.theme.px(3)

                Rectangle {
                    anchors.fill: parent
                    radius: height / 2
                    color: root.theme.quietBorder
                }
                // From neutral to the value, so the direction reads at a glance.
                Rectangle {
                    readonly property real centre: (root.neutral - slider.from) / (slider.to - slider.from) * parent.width
                    readonly property real at: slider.visualPosition * parent.width
                    x: Math.min(centre, at)
                    width: Math.abs(at - centre)
                    height: parent.height
                    radius: height / 2
                    color: Qt.rgba(root.theme.accent.r, root.theme.accent.g, root.theme.accent.b, 0.75)
                }
                Rectangle {
                    x: (root.neutral - slider.from) / (slider.to - slider.from) * parent.width - width / 2
                    anchors.verticalCenter: parent.verticalCenter
                    width: root.theme.px(1)
                    height: root.theme.px(9)
                    color: root.theme.mutedText
                    opacity: 0.6
                }
            }

            handle: Rectangle {
                x: slider.leftPadding + slider.visualPosition * (slider.availableWidth - width)
                y: slider.topPadding + slider.availableHeight / 2 - height / 2
                width: root.theme.px(12)
                height: width
                radius: width / 2
                color: slider.pressed ? root.theme.accentBright : root.theme.appText
                border.width: slider.activeFocus ? 2 : 0
                border.color: root.theme.accent
                opacity: root.readOnly ? 0.5 : 1
            }
        }

        Item {
            width: parent.width
            height: Math.max(lowText.implicitHeight, highText.implicitHeight)

            Text {
                id: lowText

                anchors.left: parent.left
                width: parent.width / 2 - root.theme.px(4)
                wrapMode: Text.WordWrap
                maximumLineCount: 2
                elide: Text.ElideRight
                text: String(root.dimension.lowLabel || "")
                color: root.theme.mutedText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.typeMicro
            }
            Text {
                id: highText

                anchors.right: parent.right
                width: parent.width / 2 - root.theme.px(4)
                horizontalAlignment: Text.AlignRight
                wrapMode: Text.WordWrap
                maximumLineCount: 2
                elide: Text.ElideRight
                text: String(root.dimension.highLabel || "")
                color: root.theme.mutedText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.typeMicro
            }
        }
    }
}
