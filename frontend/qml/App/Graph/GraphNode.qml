import QtQuick

// Something placed on a GraphViewport: it has a world position (its centre),
// can be hovered, pressed, selected and dragged. What it looks like is its
// content; what it means is up to whoever uses it.
//
// A drag is reported, not applied: the owner decides what moves (usually
// the whole selection) and where it lands (snapped), by setting `offsetX`
// and `offsetY` while the drag lasts and committing positions on drop.
Item {
    id: root

    required property Item viewport
    property string nodeId: ""
    // The centre, in world units.
    property real worldX: 0
    property real worldY: 0
    // Extra displacement in world units while a drag is in progress.
    property real offsetX: 0
    property real offsetY: 0
    property bool selected: false
    property bool draggable: true
    // Press and drag belong to someone else (a connect tool).
    property bool passive: false

    readonly property bool hovered: hover.hovered
    readonly property bool pressed: press.pressed
    readonly property bool dragging: press.dragging
    // The pointer inside the node, each from -1 to 1 about its centre.
    readonly property real pointerX: hover.hovered ? Math.max(-1, Math.min(1, (hover.point.position.x - width / 2) / (width / 2))) : 0
    readonly property real pointerY: hover.hovered ? Math.max(-1, Math.min(1, (hover.point.position.y - height / 2) / (height / 2))) : 0

    default property alias content: holder.data

    signal pressedAt(real worldX, real worldY, int modifiers)
    signal clicked(int modifiers)
    signal doubleClicked()
    signal dragStarted()
    signal dragMoved(real deltaX, real deltaY)
    signal dragEnded(bool cancelled)
    signal contextRequested(real x, real y)

    x: Math.round((worldX + offsetX) * viewport.unit - width / 2)
    y: Math.round((worldY + offsetY) * viewport.unit - height / 2)
    z: dragging ? 30 : selected ? 20 : hovered ? 10 : 0

    Item {
        id: holder

        anchors.fill: parent
        // Above the press area, so a port on the card can take its own
        // press; everything else on the card lets presses through.
        z: 1
    }

    HoverHandler {
        id: hover

        cursorShape: root.passive ? Qt.CrossCursor : root.draggable ? (press.dragging ? Qt.ClosedHandCursor : Qt.PointingHandCursor) : Qt.ArrowCursor
    }

    MouseArea {
        id: press

        property bool dragging: false
        property real startSceneX: 0
        property real startSceneY: 0
        property bool wasPress: false

        anchors.fill: parent
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        // Lets a pan or a connect drag that starts here reach the canvas.
        propagateComposedEvents: false
        preventStealing: true

        onPressed: function(mouse) {
            root.viewport.forceActiveFocus()
            if (mouse.button === Qt.RightButton) {
                root.contextRequested(mouse.x, mouse.y)
                wasPress = false
                return
            }
            var scene = press.mapToItem(root.viewport, mouse.x, mouse.y)
            startSceneX = scene.x
            startSceneY = scene.y
            wasPress = true
            var at = root.viewport.toWorld(scene.x, scene.y)
            root.pressedAt(at.x, at.y, mouse.modifiers)
        }
        onPositionChanged: function(mouse) {
            if (!wasPress) {
                return
            }
            var scene = press.mapToItem(root.viewport, mouse.x, mouse.y)
            var dx = scene.x - startSceneX
            var dy = scene.y - startSceneY
            if (!dragging && Math.abs(dx) + Math.abs(dy) > 4 && (root.draggable || root.passive)) {
                dragging = true
                root.dragStarted()
            }
            if (dragging) {
                root.dragMoved(dx / root.viewport.pixelsPerUnit, dy / root.viewport.pixelsPerUnit)
            }
        }
        onReleased: function(mouse) {
            if (!wasPress) {
                return
            }
            wasPress = false
            if (dragging) {
                dragging = false
                root.dragEnded(false)
            } else {
                root.clicked(mouse.modifiers)
            }
        }
        onCanceled: {
            wasPress = false
            if (dragging) {
                dragging = false
                root.dragEnded(true)
            }
        }
        onDoubleClicked: function(mouse) {
            if (mouse.button === Qt.LeftButton) {
                root.doubleClicked()
            }
        }
    }
}
