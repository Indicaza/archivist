import QtQuick
import "../Icons"

// A collapsed section of the Agent editor: a quiet header line that opens
// the content below it. `summary` says what is inside while it is closed.
Column {
    id: root

    required property var theme
    property string title: ""
    property string summary: ""
    property bool expanded: false
    default property alias content: holder.data

    spacing: theme.px(8)

    Item {
        id: header

        width: parent.width
        height: root.theme.px(30)
        activeFocusOnTab: true
        Accessible.role: Accessible.Button
        Accessible.name: root.title
        Keys.onSpacePressed: root.expanded = !root.expanded
        Keys.onReturnPressed: root.expanded = !root.expanded

        Rectangle {
            anchors.fill: parent
            radius: root.theme.radiusSmall
            color: area.containsMouse ? root.theme.hoverBg : "transparent"
            border.width: header.activeFocus ? 1 : 0
            border.color: root.theme.accent

            Behavior on color { ColorAnimation { duration: root.theme.motionFast } }
        }

        AppIcon {
            id: chevron

            anchors.left: parent.left
            anchors.leftMargin: root.theme.px(6)
            anchors.verticalCenter: parent.verticalCenter
            name: "chevron-right"
            tone: "muted"
            iconSize: 12
            rotation: root.expanded ? 90 : 0

            Behavior on rotation { NumberAnimation { duration: root.theme.motionFast; easing.type: Easing.OutCubic } }
        }
        Text {
            id: titleText

            anchors.left: chevron.right
            anchors.leftMargin: root.theme.px(6)
            anchors.verticalCenter: parent.verticalCenter
            text: root.title
            color: root.theme.appText
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.textCaptionSize
            font.weight: root.theme.textWeightEmphasis
        }
        Text {
            anchors.left: titleText.right
            anchors.leftMargin: root.theme.px(10)
            anchors.right: parent.right
            anchors.rightMargin: root.theme.px(8)
            anchors.verticalCenter: parent.verticalCenter
            visible: !root.expanded
            text: root.summary
            elide: Text.ElideRight
            horizontalAlignment: Text.AlignRight
            color: root.theme.mutedText
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.typeMicro
        }
        MouseArea {
            id: area

            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: root.expanded = !root.expanded
        }
    }

    Column {
        id: holder

        width: parent.width
        leftPadding: root.theme.px(4)
        spacing: root.theme.px(10)
        visible: root.expanded
    }
}
