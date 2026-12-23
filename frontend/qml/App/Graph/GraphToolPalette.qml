import QtQuick
import QtQuick.Controls
import "../Icons"

// A compact, collapsible strip of canvas tools. It is told what the tools
// are and reports which was used; it knows nothing about what they do.
//
//   groups: [[{id, icon, tip, shortcut?, checked?, enabled?, draggable?}, ...], ...]
//
// A draggable tool can be dragged off the palette onto the canvas (to drop
// a new node where it is wanted).
Item {
    id: root

    required property var theme
    required property var tokens
    property var groups: []
    property bool collapsed: false
    property string title: "Tools"

    readonly property int cell: theme.px(30)
    readonly property int pad: theme.px(4)

    signal triggered(string toolId)
    signal dragStarted(string toolId)
    signal dragMoved(string toolId, real sceneX, real sceneY)
    signal dragEnded(string toolId, real sceneX, real sceneY, bool cancelled)

    implicitWidth: cell + pad * 2
    implicitHeight: column.implicitHeight + pad * 2
    width: implicitWidth
    height: implicitHeight

    Behavior on height { NumberAnimation { duration: root.theme.motionFast; easing.type: Easing.OutCubic } }

    // The same glass as the cards, so the palette belongs to the canvas.
    Rectangle {
        anchors.fill: parent
        anchors.topMargin: 3
        radius: root.theme.radiusMedium
        color: "#50000000"
    }
    Rectangle {
        id: plate

        anchors.fill: parent
        radius: root.theme.radiusMedium
        gradient: Gradient {
            GradientStop { position: 0; color: Qt.rgba(root.tokens.glassTop.r, root.tokens.glassTop.g, root.tokens.glassTop.b, 0.96) }
            GradientStop { position: 1; color: Qt.rgba(root.tokens.glassBottom.r, root.tokens.glassBottom.g, root.tokens.glassBottom.b, 0.96) }
        }
        border.width: 1
        border.color: root.tokens.glassBorder
    }
    Rectangle {
        x: plate.radius
        y: 1
        width: plate.width - plate.radius * 2
        height: 1
        color: Qt.rgba(1, 1, 1, root.tokens.bevelLightOpacity)
    }

    Column {
        id: column

        x: root.pad
        y: root.pad
        spacing: 0

        IconButton {
            theme: root.theme
            width: root.cell
            height: Math.round(root.cell * 0.72)
            iconName: root.collapsed ? "chevron-down" : "chevron-up"
            iconSize: 12
            toolTipText: root.collapsed ? "Show " + root.title.toLowerCase() : "Hide " + root.title.toLowerCase()
            onClicked: root.collapsed = !root.collapsed
        }

        Repeater {
            model: root.collapsed ? [] : root.groups

            delegate: Column {
                id: group

                required property var modelData
                required property int index

                spacing: 0

                Item {
                    width: root.cell
                    height: root.pad * 2 + 1

                    Rectangle {
                        anchors.centerIn: parent
                        width: parent.width - 10
                        height: 1
                        color: Qt.rgba(1, 1, 1, 0.08)
                    }
                }

                Repeater {
                    model: group.modelData

                    delegate: Item {
                        id: slot

                        required property var modelData

                        readonly property bool checked: slot.modelData.checked === true
                        readonly property bool usable: slot.modelData.enabled !== false

                        width: root.cell
                        height: root.cell
                        opacity: usable ? 1 : 0.35

                        Rectangle {
                            anchors.fill: parent
                            anchors.margins: 1
                            radius: root.theme.radiusSmall
                            color: slot.checked
                                ? Qt.rgba(root.tokens.selected.r, root.tokens.selected.g, root.tokens.selected.b, 0.20)
                                : area.pressed ? root.theme.activeBg : area.containsMouse ? Qt.rgba(1, 1, 1, 0.07) : "transparent"
                            border.width: slot.checked ? 1 : 0
                            border.color: Qt.rgba(root.tokens.selected.r, root.tokens.selected.g, root.tokens.selected.b, 0.65)

                            Behavior on color { ColorAnimation { duration: 110 } }
                        }

                        AppIcon {
                            anchors.centerIn: parent
                            name: String(slot.modelData.icon || "more")
                            tone: slot.checked ? "accent" : area.containsMouse ? "normal" : "muted"
                            iconSize: 15
                        }

                        MouseArea {
                            id: area

                            property bool dragging: false
                            property real pressX: 0
                            property real pressY: 0

                            anchors.fill: parent
                            enabled: slot.usable
                            hoverEnabled: true
                            preventStealing: slot.modelData.draggable === true

                            ToolTip.visible: containsMouse && !pressed
                            ToolTip.delay: 600
                            ToolTip.text: String(slot.modelData.tip || "") + (slot.modelData.shortcut ? "  (" + slot.modelData.shortcut + ")" : "")

                            onPressed: function(mouse) {
                                pressX = mouse.x
                                pressY = mouse.y
                            }
                            onPositionChanged: function(mouse) {
                                if (slot.modelData.draggable !== true || !pressed) {
                                    return
                                }
                                var scene = area.mapToItem(null, mouse.x, mouse.y)
                                if (!dragging && Math.abs(mouse.x - pressX) + Math.abs(mouse.y - pressY) > 6) {
                                    dragging = true
                                    root.dragStarted(String(slot.modelData.id))
                                }
                                if (dragging) {
                                    root.dragMoved(String(slot.modelData.id), scene.x, scene.y)
                                }
                            }
                            onReleased: function(mouse) {
                                if (dragging) {
                                    dragging = false
                                    var scene = area.mapToItem(null, mouse.x, mouse.y)
                                    root.dragEnded(String(slot.modelData.id), scene.x, scene.y, false)
                                } else if (containsMouse) {
                                    root.triggered(String(slot.modelData.id))
                                }
                            }
                            onCanceled: {
                                if (dragging) {
                                    dragging = false
                                    root.dragEnded(String(slot.modelData.id), 0, 0, true)
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
