import QtQuick
import QtQuick.Controls.Basic

// Forge's button. "primary" is the one copper action on a surface; "quiet"
// sits in toolbars; "danger" is for removal. Tooltips are delayed and short.
Button {
    id: control
    property string kind: "secondary" // primary | secondary | quiet | danger
    property string iconName
    property string tip
    property bool busy: false

    implicitHeight: Theme.controlHeight
    implicitWidth: Math.max(implicitHeight, row.implicitWidth + (text.length > 0 ? 24 : 14))
    focusPolicy: Qt.StrongFocus
    hoverEnabled: true
    font.pixelSize: Theme.fontMd
    font.weight: kind === "primary" ? Font.DemiBold : Font.Medium

    // A disabled primary keeps a faint copper wash with readable muted text,
    // instead of dimmed copper with dark text on it.
    readonly property color foreground: !enabled ? (kind === "primary" ? Qt.rgba(0.93, 0.78, 0.66, 0.45) : Theme.textDisabled)
        : kind === "primary" ? Theme.onAccent
        : kind === "danger" ? Theme.bad
        : hovered ? Theme.text : (kind === "quiet" ? Theme.textSecondary : Theme.text)

    contentItem: Item {
        implicitWidth: row.implicitWidth
        implicitHeight: row.implicitHeight
        Row {
            id: row
            anchors.centerIn: parent
            spacing: 6
            Icon {
                visible: control.iconName.length > 0 && !control.busy
                name: control.iconName
                size: 14
                color: control.foreground
                anchors.verticalCenter: parent.verticalCenter
            }
            Spinner {
                visible: control.busy
                size: 12
                color: control.foreground
                anchors.verticalCenter: parent.verticalCenter
            }
            Text {
                visible: control.text.length > 0
                text: control.text
                font: control.font
                color: control.foreground
                anchors.verticalCenter: parent.verticalCenter
            }
        }
    }

    background: Rectangle {
        radius: Theme.radiusSm + 1
        color: control.kind === "primary"
            ? (!control.enabled ? Qt.rgba(0.80, 0.47, 0.25, 0.16) : control.down ? Theme.copper : control.hovered ? Theme.ember : Theme.copper)
            : control.kind === "quiet"
              ? (control.down ? Theme.pressed : control.hovered ? Theme.hover : "transparent")
              : control.kind === "danger"
                ? (control.down ? Theme.badWash : control.hovered ? Qt.rgba(0.81, 0.42, 0.36, 0.08) : "transparent")
                : (control.down ? Theme.overlay : control.hovered ? "#26272c" : Theme.raised)
        border.width: control.kind === "quiet" ? 0 : 1
        border.color: control.kind === "primary" ? Qt.rgba(1, 0.75, 0.55, control.enabled ? 0.25 : 0.08)
            : control.kind === "danger" ? Qt.rgba(0.81, 0.42, 0.36, control.hovered ? 0.45 : 0.25)
            : control.visualFocus ? Theme.copper : Theme.hairline
        Behavior on color { ColorAnimation { duration: Theme.fast } }
        Rectangle { // focus ring
            anchors.fill: parent
            anchors.margins: -3
            radius: parent.radius + 3
            color: "transparent"
            border.width: 1.5
            border.color: Theme.copper
            opacity: control.visualFocus ? 0.7 : 0
        }
    }

    ToolTip.visible: tip.length > 0 && hovered
    ToolTip.delay: Theme.tooltipDelay
    ToolTip.text: tip
}
