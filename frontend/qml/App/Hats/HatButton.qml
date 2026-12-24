import QtQuick
import QtQuick.Controls

// A Hat's portrait you can press: it lifts a little under the pointer,
// settles back when the pointer leaves, shows the Hat's name and line after
// a short rest, and opens whatever its owner chooses (usually the Hat picker).
Item {
    id: root

    required property var theme
    property var hat: ({})
    property int size: theme.px(22)
    property color outline: "transparent"
    // Where the tip goes: "below" | "above", lined up "center" | "end".
    property string tipPlacement: "below"
    property string tipAlign: "center"
    // A small dot: something waits for review.
    property bool attention: false
    // Hide the tip while the thing it opens is showing.
    property bool suppressTip: false

    readonly property bool hovered: hover.hovered
    // A press dismisses the tip until the pointer leaves, as tooltips do.
    property bool tipDismissed: false
    onHoveredChanged: if (!hovered) tipDismissed = false

    signal clicked()

    implicitWidth: size
    implicitHeight: size
    activeFocusOnTab: true
    Accessible.role: Accessible.Button
    Accessible.name: "Hat: " + String(hat.name || "")
    Accessible.description: String(hat.description || "")
    Keys.onSpacePressed: root.clicked()
    Keys.onReturnPressed: root.clicked()
    Keys.onEnterPressed: root.clicked()

    HatPortrait {
        id: portrait

        anchors.centerIn: parent
        theme: root.theme
        size: root.size
        raised: root.hovered && !tap.pressed
        outline: root.outline
        ring: root.activeFocus
        name: String(root.hat.name || "")
        icon: String(root.hat.icon || "")
        image: String(root.hat.imageUrl || "")
        colorKey: String(root.hat.color || "")
    }

    Rectangle {
        visible: root.attention
        x: parent.width - width * 0.8
        y: -height * 0.2
        width: Math.max(root.theme.px(6), Math.round(root.size * 0.28))
        height: width
        radius: width / 2
        color: root.theme.accent
        border.width: 1.5
        border.color: root.outline.a > 0 ? root.outline : root.theme.surfaceBg
    }

    HoverHandler {
        id: hover

        cursorShape: Qt.PointingHandCursor
    }

    TapHandler {
        id: tap

        onTapped: {
            root.tipDismissed = true
            root.clicked()
        }
    }

    HatTip {
        theme: root.theme
        target: portrait
        hat: root.hat
        placement: root.tipPlacement
        align: root.tipAlign
        wanted: root.hovered && !root.suppressTip && !tap.pressed && !root.tipDismissed
    }
}
