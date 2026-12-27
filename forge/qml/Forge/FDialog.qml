import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

// Forge's modal: a raised glass sheet over a dimmed window.
Popup {
    id: dialog
    property string title
    default property alias content: body.data
    property alias footer: footerRow.data
    parent: Overlay.overlay
    anchors.centerIn: parent
    width: 560
    modal: true
    focus: true
    padding: 0
    closePolicy: Popup.CloseOnEscape
    Overlay.modal: Rectangle { color: Qt.rgba(0.02, 0.02, 0.03, 0.62) }
    enter: Transition { NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Theme.normal } NumberAnimation { property: "scale"; from: 0.98; to: 1; duration: Theme.normal; easing.type: Easing.OutCubic } }
    exit: Transition { NumberAnimation { property: "opacity"; from: 1; to: 0; duration: Theme.fast } }
    background: Rectangle {
        radius: Theme.radiusLg + 2
        color: "#1b1c20"
        border.width: 1
        border.color: Qt.rgba(1, 1, 1, 0.08)
        Rectangle {
            anchors { left: parent.left; right: parent.right; top: parent.top; margins: 1 }
            height: 60
            radius: parent.radius
            gradient: Gradient { GradientStop { position: 0; color: Qt.rgba(1, 1, 1, 0.04) } GradientStop { position: 1; color: "transparent" } }
        }
    }
    contentItem: ColumnLayout {
        spacing: 0
        TextLabel { Layout.margins: Theme.s6; Layout.bottomMargin: Theme.s4; role: "heading"; text: dialog.title; font.pixelSize: 17 }
        ColumnLayout { id: body; Layout.fillWidth: true; Layout.leftMargin: Theme.s6; Layout.rightMargin: Theme.s6; spacing: Theme.s3 }
        RowLayout {
            Layout.fillWidth: true
            Layout.margins: Theme.s6
            Layout.topMargin: Theme.s5
            Item { Layout.fillWidth: true }
            RowLayout { id: footerRow; spacing: Theme.s2 }
        }
    }
}
