import QtQuick

// A smoked-glass surface: translucent graphite, a faint top highlight and
// a hairline edge. Content goes inside with its own margins.
Rectangle {
    id: panel
    property bool emphasised: false
    property bool interactive: false
    property bool hovered: false
    radius: Theme.radiusLg
    color: emphasised ? Qt.rgba(0.13, 0.125, 0.125, 0.9) : Theme.glass
    border.width: 1
    border.color: emphasised ? Qt.rgba(0.76, 0.45, 0.24, 0.28) : (interactive && hovered ? Qt.rgba(1, 1, 1, 0.1) : Theme.glassEdge)
    Behavior on border.color { ColorAnimation { duration: Theme.fast } }

    Rectangle { // top highlight, the "glass" edge catching light
        anchors { left: parent.left; right: parent.right; top: parent.top; margins: 1 }
        height: Math.min(parent.height / 2, 44)
        radius: panel.radius - 1
        gradient: Gradient {
            GradientStop { position: 0; color: panel.emphasised ? Qt.rgba(0.87, 0.54, 0.3, 0.07) : Theme.glassHighlight }
            GradientStop { position: 1; color: "transparent" }
        }
    }
}
