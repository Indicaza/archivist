import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

// The narrow rail on the left: the mark, the pages, and small counts for
// what's running and what's waiting on the person.
Rectangle {
    id: rail
    property int current: 0
    property int approvals: 0
    property int running: 0
    signal navigate(int index)
    readonly property string key: Qt.platform.os === "osx" ? "⌘" : "Ctrl+"

    implicitWidth: 64
    color: Qt.rgba(0.05, 0.05, 0.06, 0.55)
    Rectangle { anchors { right: parent.right; top: parent.top; bottom: parent.bottom } width: 1; color: Theme.divider }

    ColumnLayout {
        anchors.fill: parent
        anchors.topMargin: Theme.s4
        anchors.bottomMargin: Theme.s4
        spacing: Theme.s1

        Image {
            Layout.alignment: Qt.AlignHCenter
            Layout.bottomMargin: Theme.s4
            source: "qrc:/qt/qml/Forge/assets/forge-icon.svg"
            sourceSize: Qt.size(34, 34)
            width: 34
            height: 34
            smooth: true
        }

        Repeater {
            model: [
                { icon: "installations", tip: "Installations  " + rail.key + "1" },
                { icon: "build", tip: "New build  " + rail.key + "2" },
                { icon: "activity", tip: "Activity  " + rail.key + "3" },
                { icon: "storage", tip: "Storage  " + rail.key + "4" },
                { icon: "approvals", tip: "Approvals  " + rail.key + "5" }
            ]
            delegate: RailButton {
                required property var modelData
                required property int index
                Layout.alignment: Qt.AlignHCenter
                iconName: modelData.icon
                tip: modelData.tip
                selected: rail.current === index
                badge: index === 4 ? rail.approvals : 0
                activity: index === 2 && rail.running > 0
                onClicked: rail.navigate(index)
            }
        }

        Item { Layout.fillHeight: true }

        RailButton {
            Layout.alignment: Qt.AlignHCenter
            iconName: "settings"
            tip: "Settings"
            selected: rail.current === 5
            onClicked: rail.navigate(5)
        }
    }

    component RailButton: AbstractButton {
        id: button
        property string iconName
        property string tip
        property bool selected: false
        property int badge: 0
        property bool activity: false
        implicitWidth: 40
        implicitHeight: 40
        hoverEnabled: true
        focusPolicy: Qt.StrongFocus
        Accessible.name: tip

        background: Rectangle {
            radius: Theme.radius
            color: button.selected ? Theme.copperWash : button.down ? Theme.pressed : button.hovered ? Theme.hover : "transparent"
            border.width: button.visualFocus ? 1.5 : 0
            border.color: Theme.copper
            Behavior on color { ColorAnimation { duration: Theme.fast } }
            Rectangle {
                visible: button.selected
                width: 2.5
                height: 18
                radius: 1.25
                color: Theme.copper
                anchors { left: parent.left; leftMargin: -12; verticalCenter: parent.verticalCenter }
            }
        }
        contentItem: Item {
            Icon {
                anchors.centerIn: parent
                name: button.iconName
                size: 19
                color: button.selected ? Theme.ember : button.hovered ? Theme.text : Theme.textTertiary
            }
            Rectangle {
                visible: button.badge > 0
                width: Math.max(15, badgeText.implicitWidth + 7)
                height: 15
                radius: 7.5
                color: Theme.copper
                anchors { right: parent.right; top: parent.top; rightMargin: 2; topMargin: 2 }
                Text {
                    id: badgeText
                    anchors.centerIn: parent
                    text: String(button.badge)
                    color: Theme.onAccent
                    font.pixelSize: 10
                    font.weight: Font.Bold
                }
            }
            StatusDot {
                visible: button.activity
                tone: "copper"
                pulse: true
                anchors { right: parent.right; top: parent.top; rightMargin: 6; topMargin: 6 }
            }
        }
        ToolTip.visible: hovered
        ToolTip.delay: Theme.tooltipDelay
        ToolTip.text: tip
    }
}
