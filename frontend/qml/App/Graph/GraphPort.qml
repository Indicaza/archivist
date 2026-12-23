import QtQuick

// A connection point on the side of a node. Dragging from it draws a line;
// the owner decides what the line may reach and what it becomes.
Item {
    id: root

    required property Item viewport
    property color color: "#b9a7dc"
    property bool shown: true
    property string toolTip: ""

    readonly property bool dragging: area.dragging

    // View coordinates of the pointer while dragging.
    signal dragStarted()
    signal dragMoved(real viewX, real viewY)
    signal dragEnded(real viewX, real viewY, bool cancelled)

    width: 22
    height: 22
    opacity: shown || area.dragging ? 1 : 0
    visible: opacity > 0.01

    Behavior on opacity { NumberAnimation { duration: 120 } }

    Rectangle {
        anchors.centerIn: parent
        width: area.containsMouse || area.dragging ? 14 : 10
        height: width
        radius: width / 2
        color: "#1b1917"
        border.width: 1.5
        border.color: root.color

        Behavior on width { NumberAnimation { duration: 110; easing.type: Easing.OutCubic } }

        Rectangle {
            anchors.centerIn: parent
            width: parent.width - 7
            height: width
            radius: width / 2
            color: root.color
            opacity: area.containsMouse || area.dragging ? 1 : 0.55
        }
    }

    MouseArea {
        id: area

        property bool dragging: false

        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.CrossCursor
        preventStealing: true

        onPressed: function(mouse) {
            root.viewport.forceActiveFocus()
            dragging = true
            root.dragStarted()
            var at = area.mapToItem(root.viewport, mouse.x, mouse.y)
            root.dragMoved(at.x, at.y)
        }
        onPositionChanged: function(mouse) {
            if (dragging) {
                var at = area.mapToItem(root.viewport, mouse.x, mouse.y)
                root.dragMoved(at.x, at.y)
            }
        }
        onReleased: function(mouse) {
            if (dragging) {
                dragging = false
                var at = area.mapToItem(root.viewport, mouse.x, mouse.y)
                root.dragEnded(at.x, at.y, false)
            }
        }
        onCanceled: {
            if (dragging) {
                dragging = false
                root.dragEnded(0, 0, true)
            }
        }
    }
}
