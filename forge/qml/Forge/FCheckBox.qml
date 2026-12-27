import QtQuick
import QtQuick.Controls.Basic as B
import QtQuick.Layouts

B.CheckBox {
    id: box
    property string detail
    font.pixelSize: Theme.fontMd
    spacing: 10
    Layout.fillWidth: true
    indicator: Rectangle {
        x: box.leftPadding
        y: box.topPadding + 2
        width: 16; height: 16; radius: 4
        color: box.checked ? Theme.copper : Theme.sunken
        border.width: 1
        border.color: box.checked ? Theme.copper : box.visualFocus ? Theme.copper : box.hovered ? "#3a3b41" : "#2e2f35"
        Icon { anchors.centerIn: parent; visible: box.checked; name: "check"; size: 11; weight: 2.6; color: Theme.onAccent }
    }
    contentItem: Item {
        implicitWidth: box.indicator.width + box.spacing + title.implicitWidth
        implicitHeight: column.implicitHeight
        Column {
            id: column
            x: box.indicator.width + box.spacing
            width: Math.max(0, parent.width - x)
            spacing: 2
            Text { id: title; text: box.text; color: box.enabled ? Theme.text : Theme.textDisabled; font: box.font }
            Text { visible: box.detail.length > 0; text: box.detail; color: Theme.textTertiary; font.pixelSize: Theme.fontSm; width: parent.width; wrapMode: Text.WordWrap }
        }
    }
}
