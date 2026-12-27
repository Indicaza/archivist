import QtQuick
import QtQuick.Layouts

// Shown when a change to Stable was interrupted. Forge can finish or undo
// it from its journal; until then Stable doesn't open.
Panel {
    id: banner
    property var item: ({})
    implicitHeight: 64
    color: Theme.warnWash
    border.color: Qt.rgba(0.81, 0.64, 0.33, 0.35)
    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: Theme.s4
        anchors.rightMargin: Theme.s4
        spacing: Theme.s3
        Icon { name: "warning"; size: 18; color: Theme.warn }
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 2
            TextLabel { text: "A change to Stable was interrupted"; font.weight: Font.DemiBold }
            TextLabel { Layout.fillWidth: true; role: "secondary"; text: (banner.item.summary || "") + ". Forge kept a backup and a journal; recovery finishes it or puts Stable back exactly as it was." }
        }
        FButton { kind: "primary"; text: "Recover Stable"; onClicked: forge.recover(banner.item.operation) }
    }
}
