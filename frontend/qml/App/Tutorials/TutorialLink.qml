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

    // Its own tooltip, placed over the link: the attached one, on a Text
    // rather than a Control, landed beside the card.
    ToolTip {
        parent: root
        x: Math.round((root.width - width) / 2)
        y: -height - 6
        visible: mouse.containsMouse && root.toolTip.length > 0
        delay: 700
        text: root.toolTip
    }
}
