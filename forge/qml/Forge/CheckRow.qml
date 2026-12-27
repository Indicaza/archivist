import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

// One check: a mark, what was checked and what was found. Expands to show
// its parts when it has them.
ColumnLayout {
    id: check
    property string title
    property var ok: null          // true | false | null (not run)
    property string detailText
    property bool expandable: false
    property var items: []
    property bool expanded: false
    Layout.fillWidth: true
    spacing: 0

    AbstractButton {
        Layout.fillWidth: true
        implicitHeight: 38
        hoverEnabled: check.expandable
        enabled: check.expandable && check.items.length > 0
        onClicked: check.expanded = !check.expanded
        background: Rectangle { radius: Theme.radiusSm; color: parent.hovered ? Theme.hover : "transparent" }
        contentItem: RowLayout {
            spacing: Theme.s3
            Rectangle {
                Layout.leftMargin: 4
                width: 18
                height: 18
                radius: 9
                color: check.ok === true ? Theme.goodWash : check.ok === false ? Theme.badWash : Qt.rgba(1, 1, 1, 0.04)
                Icon {
                    anchors.centerIn: parent
                    name: check.ok === true ? "check" : check.ok === false ? "cross" : "dot"
                    size: 11
                    weight: 2.2
                    color: check.ok === true ? Theme.good : check.ok === false ? Theme.bad : Theme.textTertiary
                }
            }
            TextLabel { text: check.title; Layout.preferredWidth: 250 }
            TextLabel { Layout.fillWidth: true; role: "secondary"; text: check.detailText }
            Icon {
                visible: check.expandable && check.items.length > 0
                name: check.expanded ? "chevronDown" : "chevron"
                size: 12
                color: Theme.textTertiary
                Layout.rightMargin: 6
            }
        }
    }
    Divider { Layout.fillWidth: true; Layout.leftMargin: 34; visible: !check.expanded }

    ColumnLayout {
        visible: check.expanded
        Layout.fillWidth: true
        Layout.leftMargin: 34
        Layout.bottomMargin: Theme.s2
        spacing: 2
        Repeater {
            model: check.expanded ? check.items : []
            delegate: RowLayout {
                required property var modelData
                Layout.fillWidth: true
                spacing: Theme.s2
                Icon { name: modelData.ok ? "check" : "cross"; size: 11; weight: 2.2; color: modelData.ok ? Theme.good : Theme.bad }
                TextLabel { text: modelData.name || ""; Layout.preferredWidth: 216; role: "secondary"; color: Theme.text }
                TextLabel { Layout.fillWidth: true; role: "caption"; font.letterSpacing: 0; text: modelData.detail || "" }
            }
        }
    }
}
