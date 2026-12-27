import QtQuick
import QtQuick.Layouts

// Short notices at the bottom right. They fade on their own; errors stay
// a little longer.
Item {
    id: toasts
    anchors.fill: parent
    z: 100
    function show(text, tone) {
        model.append({ text: text, tone: tone })
        if (model.count > 4) model.remove(0)
    }
    ListModel { id: model }
    Column {
        anchors { right: parent.right; bottom: parent.bottom; margins: Theme.s5 }
        spacing: Theme.s2
        Repeater {
            model: model
            delegate: Rectangle {
                id: toast
                required property string text
                required property string tone
                required property int index
                width: Math.min(440, label.implicitWidth + 52)
                height: label.implicitHeight + 22
                radius: Theme.radius
                color: "#25262b"
                border.width: 1
                border.color: tone === "bad" ? Qt.rgba(0.81, 0.42, 0.36, 0.5) : tone === "warn" ? Qt.rgba(0.81, 0.64, 0.33, 0.45)
                    : tone === "good" ? Qt.rgba(0.5, 0.66, 0.54, 0.4) : Theme.hairline
                opacity: 0
                Component.onCompleted: opacity = 1
                Behavior on opacity { NumberAnimation { duration: Theme.normal } }
                Rectangle { width: 3; radius: 1.5; anchors { left: parent.left; top: parent.top; bottom: parent.bottom; margins: 8 }
                    color: toast.tone === "bad" ? Theme.bad : toast.tone === "warn" ? Theme.warn : toast.tone === "good" ? Theme.good : Theme.copper }
                Text {
                    id: label
                    anchors { left: parent.left; leftMargin: 22; right: parent.right; rightMargin: 14; verticalCenter: parent.verticalCenter }
                    text: toast.text
                    color: Theme.text
                    font.pixelSize: Theme.fontMd
                    wrapMode: Text.WordWrap
                    width: 380
                }
                Timer { running: true; interval: toast.tone === "bad" ? 7000 : 3500; onTriggered: model.remove(toast.index) }
                MouseArea { anchors.fill: parent; onClicked: model.remove(toast.index) }
            }
        }
    }
}
