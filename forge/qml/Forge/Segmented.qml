import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

// A small set of exclusive choices: [{value, label, count?}]
Rectangle {
    id: seg
    property var options: []
    property string value
    signal chosen(string value)
    implicitHeight: Theme.controlHeight
    implicitWidth: row.implicitWidth + 6
    radius: Theme.radiusSm + 2
    color: Theme.sunken
    border.width: 1
    border.color: Theme.hairline
    RowLayout {
        id: row
        anchors.fill: parent
        anchors.margins: 3
        spacing: 2
        Repeater {
            model: seg.options
            delegate: AbstractButton {
                id: option
                required property var modelData
                readonly property bool selected: seg.value === modelData.value
                Layout.fillHeight: true
                Layout.fillWidth: true
                implicitWidth: text.implicitWidth + (count.visible ? count.implicitWidth + 6 : 0) + 22
                hoverEnabled: true
                focusPolicy: Qt.StrongFocus
                onClicked: seg.chosen(modelData.value)
                background: Rectangle {
                    radius: Theme.radiusSm
                    color: option.selected ? "#2a2b30" : option.hovered ? Theme.hover : "transparent"
                    border.width: option.visualFocus ? 1 : 0
                    border.color: Theme.copper
                    Behavior on color { ColorAnimation { duration: Theme.fast } }
                }
                contentItem: Item {
                    Row {
                        anchors.centerIn: parent
                        spacing: 6
                        Text { id: text; text: option.modelData.label; color: option.selected ? Theme.text : Theme.textSecondary; font.pixelSize: Theme.fontSm; font.weight: option.selected ? Font.DemiBold : Font.Medium }
                        Text { id: count; visible: option.modelData.count !== undefined; text: option.modelData.count !== undefined ? option.modelData.count : ""; color: Theme.textTertiary; font.pixelSize: Theme.fontXs; anchors.verticalCenter: parent.verticalCenter }
                    }
                }
            }
        }
    }
}
