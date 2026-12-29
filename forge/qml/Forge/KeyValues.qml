import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

// Two columns of facts. Long values elide in the middle and copy on click.
ColumnLayout {
    id: kv
    property var rows: []
    property bool revealable: false
    spacing: 0
    Repeater {
        model: kv.rows
        delegate: AbstractButton {
            id: entry
            required property var modelData
            Layout.fillWidth: true
            implicitHeight: 30
            hoverEnabled: true
            onClicked: { forge.copyText(modelData[1]); window.notify("Copied " + modelData[0].toLowerCase(), "neutral") }
            background: Rectangle { radius: Theme.radiusSm; color: entry.hovered ? Theme.hover : "transparent" }
            contentItem: RowLayout {
                spacing: Theme.s3
                TextLabel { Layout.preferredWidth: 110; Layout.leftMargin: 6; role: "secondary"; text: entry.modelData[0] }
                TextLabel {
                    readonly property bool technical: /^[0-9a-f]{12,}$/.test(entry.modelData[1]) || entry.modelData[1].startsWith("/") || entry.modelData[1].startsWith("op-")
                    Layout.fillWidth: true
                    text: entry.modelData[1]
                    elide: Text.ElideMiddle
                    role: technical ? "mono" : "body"
                }
                Icon { visible: entry.hovered; name: "copy"; size: 12; color: Theme.textTertiary; Layout.rightMargin: 6 }
                FButton {
                    visible: kv.revealable && entry.modelData[1].startsWith("/") && entry.hovered
                    kind: "quiet"
                    iconName: "folder"
                    implicitHeight: 24
                    tip: "Show in folder"
                    onClicked: forge.revealPath(entry.modelData[1])
                }
            }
        }
    }
}
