import QtQuick
import Archivist.Services 1.0
import "../Icons"

// A Hat's portrait, the same everywhere: a circle in the Hat's colour with
// its icon, or its initial when it has none. Circles, like Agent portraits,
// so the person's identity area reads as one family.
Item {
    id: root

    required property var theme
    property string name: ""
    property string icon: ""
    property string colorKey: ""
    property int size: theme.px(28)
    property bool editable: false
    property bool ring: false

    readonly property color hue: colorKey.length > 0 ? colorKey : theme.agentHue(name)
    readonly property bool hovered: hover.hovered

    signal clicked()

    implicitWidth: size
    implicitHeight: size
    width: size
    height: size

    Rectangle {
        anchors.fill: parent
        anchors.margins: root.ring ? -root.theme.px(3) : 0
        visible: root.ring
        radius: width / 2
        color: "transparent"
        border.width: 1.5
        border.color: root.theme.accent
    }

    Rectangle {
        anchors.fill: parent
        radius: width / 2
        color: Qt.rgba(root.hue.r, root.hue.g, root.hue.b, 0.22)
        border.width: 1
        border.color: root.editable && root.hovered ? root.theme.accent : Qt.rgba(root.hue.r, root.hue.g, root.hue.b, 0.6)

        Behavior on border.color { ColorAnimation { duration: root.theme.motionFast } }

        Text {
            anchors.centerIn: parent
            visible: root.icon.length === 0
            text: String(root.name || "?").trim().charAt(0).toUpperCase() || "?"
            color: Qt.lighter(root.hue, 1.5)
            font.family: root.theme.titleFontFamily
            font.pixelSize: Math.max(root.theme.typeMicro, Math.round(root.size * 0.44))
            font.weight: root.theme.textWeightStrong
        }

        AppIcon {
            anchors.centerIn: parent
            visible: root.icon.length > 0
            name: root.icon.length > 0 ? root.icon : "file"
            tone: "normal"
            // AppIcon scales with the interface itself; size already has.
            iconSize: root.size * 0.48 / InterfaceScale.scale
        }
    }

    HoverHandler {
        id: hover

        enabled: root.editable
        cursorShape: Qt.PointingHandCursor
    }

    TapHandler {
        enabled: root.editable
        onTapped: root.clicked()
    }
}
