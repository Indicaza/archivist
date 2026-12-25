import QtQuick
import "LabFormat.js" as Fmt

// "Requests 264 of 800" with a thin bar: how close a run is to a limit.
Column {
    id: root

    required property var theme
    property string label: ""
    property real value: 0
    property real maximum: 0
    // "count" | "tokens" | "money"
    property string format: "count"
    property string detail: ""

    readonly property real share: maximum > 0 ? Math.min(1, value / maximum) : 0

    function show(v) {
        return format === "tokens" ? Fmt.tokens(v) : format === "money" ? Fmt.money(v) : String(Math.round(v))
    }

    width: theme.px(150)
    spacing: theme.px(4)

    Row {
        spacing: root.theme.px(5)

        Text {
            text: root.label
            color: root.theme.mutedText
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.typeMicro
        }
        Text {
            text: root.show(root.value) + (root.maximum > 0 ? " of " + root.show(root.maximum) : "")
            color: root.theme.appText
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.typeMicro
            font.weight: root.theme.textWeightEmphasis
        }
    }
    Rectangle {
        width: root.width
        height: root.theme.px(3)
        radius: height / 2
        color: root.theme.quietBorder
        visible: root.maximum > 0

        Rectangle {
            width: parent.width * root.share
            height: parent.height
            radius: height / 2
            color: root.share >= 0.9 ? root.theme.warning : Qt.rgba(root.theme.accentBright.r, root.theme.accentBright.g, root.theme.accentBright.b, 0.8)

            Behavior on width { NumberAnimation { duration: root.theme.motionHover; easing.type: Easing.OutCubic } }
        }
    }
    Text {
        width: root.width
        visible: root.detail.length > 0
        text: root.detail
        elide: Text.ElideRight
        color: Qt.rgba(root.theme.mutedText.r, root.theme.mutedText.g, root.theme.mutedText.b, 0.8)
        font.family: root.theme.bodyFontFamily
        font.pixelSize: root.theme.typeMicro
    }
}
