import QtQuick
import QtQuick.Controls.Basic

TextField {
    id: field
    property string iconName
    implicitHeight: Theme.controlHeight
    leftPadding: iconName.length > 0 ? 30 : 10
    rightPadding: 10
    color: Theme.text
    placeholderTextColor: Theme.textTertiary
    selectionColor: Theme.copperWashStrong
    selectedTextColor: Theme.text
    font.pixelSize: Theme.fontMd
    background: Rectangle {
        radius: Theme.radiusSm + 1
        color: Theme.sunken
        border.width: 1
        border.color: field.activeFocus ? Theme.copper : field.hovered ? "#303137" : Theme.hairline
        Behavior on border.color { ColorAnimation { duration: Theme.fast } }
        Icon {
            visible: field.iconName.length > 0
            name: field.iconName
            size: 14
            color: Theme.textTertiary
            anchors { left: parent.left; leftMargin: 10; verticalCenter: parent.verticalCenter }
        }
    }
}
