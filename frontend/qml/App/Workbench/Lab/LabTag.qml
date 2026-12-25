import QtQuick

// A small rounded label: a variant's role, a verdict, a measurement kind.
Rectangle {
    id: root

    required property var theme
    property string text: ""
    property bool accent: false
    property color tint: accent ? theme.accentBright : theme.mutedText

    implicitWidth: label.implicitWidth + theme.px(12)
    implicitHeight: label.implicitHeight + theme.px(4)
    width: implicitWidth
    height: implicitHeight
    radius: height / 2
    color: Qt.rgba(tint.r, tint.g, tint.b, 0.14)
    border.width: 1
    border.color: Qt.rgba(tint.r, tint.g, tint.b, 0.32)

    Text {
        id: label

        anchors.centerIn: parent
        text: root.text
        color: root.tint
        font.family: root.theme.bodyFontFamily
        font.pixelSize: root.theme.typeMicro
        font.weight: root.theme.textWeightEmphasis
    }
}
