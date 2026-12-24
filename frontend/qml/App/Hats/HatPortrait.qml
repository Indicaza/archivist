import QtQuick
import QtQuick.Effects
import Archivist.Services 1.0
import "../Icons"

// A Hat's portrait, the same everywhere: the person's picture for it, or a
// circle in the Hat's colour with its icon (its initial when it has none).
// Circles, like Agent portraits, so the identity area reads as one family.
Item {
    id: root

    required property var theme
    property string name: ""
    property string icon: ""
    // A file URL (HatStore's imageUrl); wins over the icon.
    property string image: ""
    property string colorKey: ""
    property int size: theme.px(28)
    property bool editable: false
    property bool ring: false
    // Grows a little under the pointer and settles back gently.
    property bool lift: false
    // A thin outline in this colour around the circle ("transparent": none),
    // so a small portrait laid over another stays legible.
    property color outline: "transparent"

    readonly property color hue: colorKey.length > 0 ? colorKey : theme.agentHue(name)
    readonly property bool hovered: hover.hovered
    readonly property bool hasImage: image.length > 0 && picture.status === Image.Ready

    signal clicked()

    implicitWidth: size
    implicitHeight: size
    width: size
    height: size

    // Raised while the pointer is on it (an owner can drive this itself).
    property bool raised: lift && hovered

    scale: raised ? 1.08 : 1.0
    Behavior on scale {
        enabled: !root.theme.reducedMotion
        // In quickly; out with a soft spring so it settles rather than snaps.
        SpringAnimation { spring: root.raised ? 6 : 3.2; damping: root.raised ? 0.5 : 0.34; epsilon: 0.002 }
    }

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
        anchors.margins: -Math.max(1, Math.round(root.size / 14))
        visible: root.outline.a > 0
        radius: width / 2
        color: root.outline
    }

    Rectangle {
        anchors.fill: parent
        radius: width / 2
        color: root.hasImage ? root.theme.surfaceBg : Qt.rgba(root.hue.r, root.hue.g, root.hue.b, 0.22)
        border.width: 1
        border.color: root.editable && root.hovered ? root.theme.accent
            : root.hasImage ? Qt.rgba(1, 1, 1, 0.14) : Qt.rgba(root.hue.r, root.hue.g, root.hue.b, 0.6)

        Behavior on border.color { ColorAnimation { duration: root.theme.motionFast } }

        Text {
            anchors.centerIn: parent
            visible: !root.hasImage && root.icon.length === 0
            text: String(root.name || "?").trim().charAt(0).toUpperCase() || "?"
            color: Qt.lighter(root.hue, 1.5)
            font.family: root.theme.titleFontFamily
            font.pixelSize: Math.max(root.theme.typeMicro, Math.round(root.size * 0.44))
            font.weight: root.theme.textWeightStrong
        }

        AppIcon {
            anchors.centerIn: parent
            visible: !root.hasImage && root.icon.length > 0
            name: root.icon.length > 0 ? root.icon : "file"
            tone: "normal"
            // AppIcon scales with the interface itself; size already has.
            iconSize: root.size * 0.48 / InterfaceScale.scale
        }
    }

    // The picture, cut to the circle.
    Image {
        id: picture

        anchors.fill: parent
        anchors.margins: 1
        source: root.image
        visible: false
        fillMode: Image.PreserveAspectCrop
        sourceSize.width: root.size * 2
        sourceSize.height: root.size * 2
        // Local copies, small: loading at once means the circle is never
        // drawn from a picture that hasn't arrived yet.
        asynchronous: false
        smooth: true
    }
    Item {
        id: circleMask

        anchors.fill: picture
        visible: false
        layer.enabled: true

        Rectangle {
            anchors.fill: parent
            radius: width / 2
        }
    }
    MultiEffect {
        anchors.fill: picture
        visible: root.hasImage
        source: picture
        maskEnabled: true
        maskSource: circleMask
        maskThresholdMin: 0.5
        maskSpreadAtMin: 1.0
    }

    HoverHandler {
        id: hover

        enabled: root.editable || root.lift
        cursorShape: root.editable ? Qt.PointingHandCursor : Qt.ArrowCursor
    }

    TapHandler {
        enabled: root.editable
        onTapped: root.clicked()
    }
}
