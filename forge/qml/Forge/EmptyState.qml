import QtQuick
import QtQuick.Layouts

Item {
    id: empty
    property string iconName: "flame"
    property string title
    property string message
    property string actionText
    signal action()

    ColumnLayout {
        anchors.centerIn: parent
        width: Math.min(460, parent.width - 40)
        spacing: Theme.s3
        Rectangle {
            Layout.alignment: Qt.AlignHCenter
            width: 56; height: 56; radius: 28
            color: Theme.copperWash
            border.width: 1
            border.color: Qt.rgba(0.76, 0.45, 0.24, 0.3)
            Icon { anchors.centerIn: parent; name: empty.iconName; size: 24; color: Theme.ember }
        }
        TextLabel { Layout.alignment: Qt.AlignHCenter; Layout.topMargin: Theme.s2; role: "heading"; text: empty.title }
        TextLabel {
            Layout.fillWidth: true
            role: "secondary"
            text: empty.message
            wrapMode: Text.WordWrap
            horizontalAlignment: Text.AlignHCenter
            lineHeight: 1.15
        }
        FButton {
            Layout.alignment: Qt.AlignHCenter
            Layout.topMargin: Theme.s2
            visible: empty.actionText.length > 0
            kind: "primary"
            text: empty.actionText
            onClicked: empty.action()
        }
    }
}
