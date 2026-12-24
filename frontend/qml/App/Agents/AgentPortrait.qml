import QtQuick
import Archivist.Services 1.0

// An Agent's portrait, the same everywhere: a circle with its profile image,
// or its initial on its hue. `agentId` is the saved Agent's id (its image
// and hue); `source` overrides the image (a new Agent's preview). With
// `editable`, hovering shows that a click changes it.
Item {
    id: root

    required property var theme
    property string agentId: ""
    property string name: ""
    property string hueKey: agentId.length > 0 ? agentId : name
    property string source: ""
    property bool editable: false
    property int size: theme.px(36)

    readonly property color hue: theme.agentHue(hueKey)
    readonly property string imageUrl: {
        void AgentStore.avatarRevision
        return source.length > 0 ? source : agentId.length > 0 ? AgentStore.avatarUrl(agentId) : ""
    }
    readonly property bool hasImage: imageUrl.length > 0 && image.status === Image.Ready
    readonly property bool hovered: hover.hovered

    signal clicked()

    implicitWidth: size
    implicitHeight: size
    width: size
    height: size

    Rectangle {
        anchors.fill: parent
        radius: width / 2
        color: Qt.rgba(root.hue.r, root.hue.g, root.hue.b, root.hasImage ? 0 : 0.2)
        border.width: 1
        border.color: root.editable && root.hovered
            ? root.theme.accent
            : Qt.rgba(root.hue.r, root.hue.g, root.hue.b, root.hasImage ? 0.35 : 0.5)

        Behavior on border.color { ColorAnimation { duration: root.theme.motionFast } }

        Text {
            anchors.centerIn: parent
            visible: !root.hasImage && !(root.editable && root.hovered)
            text: String(root.name || "?").trim().charAt(0).toUpperCase() || "?"
            color: Qt.lighter(root.hue, 1.45)
            font.family: root.theme.titleFontFamily
            font.pixelSize: Math.max(root.theme.typeMicro, Math.round(root.size * 0.42))
            font.weight: root.theme.textWeightStrong
        }
    }

    // Stored already cropped to a circle (AgentStore.setAvatar).
    Image {
        id: image

        anchors.fill: parent
        anchors.margins: 1
        source: root.imageUrl
        visible: root.hasImage
        fillMode: Image.PreserveAspectCrop
        smooth: true
        mipmap: true
        cache: false
        asynchronous: true
        sourceSize: Qt.size(root.size * 2, root.size * 2)
    }

    // What a click does, shown on hover.
    Rectangle {
        anchors.fill: parent
        radius: width / 2
        visible: root.editable
        color: "#000000"
        opacity: root.hovered ? (root.hasImage ? 0.55 : 0.25) : 0
        Behavior on opacity { NumberAnimation { duration: root.theme.motionFast } }

        Text {
            anchors.centerIn: parent
            text: root.hasImage ? "Change" : "Add photo"
            color: "#ffffff"
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.typeMicro
            font.weight: root.theme.textWeightStrong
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
