import QtQuick
import QtQuick.Controls

// A quiet text action on the lesson card ("Show me", "Do it for me"):
// accent on hover, reachable with Tab and Enter, with a short delayed
// tooltip.
Text {
    id: root

    required property var theme
    property string toolTip: ""

    signal activated()

    color: mouse.containsMouse || activeFocus ? theme.accentBright : theme.accent
    font.family: theme.bodyFontFamily
    font.pixelSize: theme.textCaptionSize
    font.weight: Font.DemiBold
    font.underline: mouse.containsMouse || activeFocus
    activeFocusOnTab: true

    Accessible.role: Accessible.Button
    Accessible.name: text
    Accessible.description: toolTip

    Keys.onReturnPressed: root.activated()
    Keys.onEnterPressed: root.activated()
    Keys.onSpacePressed: root.activated()

    MouseArea {
        id: mouse

        anchors.fill: parent
        anchors.margins: -4
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: root.activated()
    }

    ToolTip.visible: mouse.containsMouse && toolTip.length > 0
    ToolTip.delay: 700
    ToolTip.text: toolTip
}
