import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

// Where Forge's disk space goes, and a clean-up plan that only ever
// lists things Forge made and can rebuild. Nothing is removed until the
// person ticks it and presses Clean up.
Item {
    id: page
    property bool active: false
    property var chosen: ({})
    readonly property var areas: forge.storage.areas || []
    readonly property real total: areas.reduce((sum, a) => sum + (a.id === "compiler-cache" ? 0 : (a.bytes || 0)), 0)
    readonly property var items: forge.cleanupPlan.items || []
    readonly property real chosenBytes: items.filter(i => chosen[i.id]).reduce((s, i) => s + (i.bytes || 0), 0)
    readonly property var areaColors: [Theme.copper, "#9c6a4a", Theme.info, "#7d7f86", Theme.good, "#5b5d63", "#45474c"]

    onActiveChanged: if (active) { chosen = ({}); forge.loadStorage() }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Theme.s6
        anchors.topMargin: Theme.s5
        spacing: Theme.s4

        RowLayout {
            Layout.fillWidth: true
            ColumnLayout {
                spacing: 2
                TextLabel { role: "title"; text: "Storage" }
                TextLabel { role: "secondary"; text: forge.storageLoading && page.areas.length === 0 ? "Measuring…" : forge.formatBytes(page.total) + " used by Forge  ·  " + forge.formatBytes(forge.storage.freeBytes || -1) + " free on this disk" }
            }
            Item { Layout.fillWidth: true }
            FButton { kind: "quiet"; iconName: "refresh"; text: "Measure again"; busy: forge.storageLoading; onClicked: forge.loadStorage() }
        }

        // One bar, split by area.
        Panel {
            Layout.fillWidth: true
            implicitHeight: areaCol.implicitHeight + Theme.s5 * 2
            ColumnLayout {
                id: areaCol
                anchors { left: parent.left; right: parent.right; top: parent.top; margins: Theme.s5 }
                spacing: Theme.s4
                Rectangle {
                    Layout.fillWidth: true
                    height: 10
                    radius: 5
                    color: Qt.rgba(1, 1, 1, 0.05)
                    clip: true
                    Row {
                        anchors.fill: parent
                        Repeater {
                            model: page.areas.filter(a => a.id !== "compiler-cache")
                            delegate: Rectangle {
                                required property var modelData
                                required property int index
                                width: page.total > 0 ? parent.width * (modelData.bytes || 0) / page.total : 0
                                height: parent.height
                                color: page.areaColors[index % page.areaColors.length]
                                Rectangle { anchors.right: parent.right; width: 1; height: parent.height; color: Theme.base; opacity: 0.6 }
                            }
                        }
                    }
                }
                GridLayout {
                    Layout.fillWidth: true
                    columns: 2
                    columnSpacing: Theme.s8
                    rowSpacing: Theme.s2
                    Repeater {
                        model: page.areas
                        delegate: RowLayout {
                            required property var modelData
                            required property int index
                            Layout.fillWidth: true
                            spacing: Theme.s3
                            Rectangle { width: 8; height: 8; radius: 2; color: modelData.id === "compiler-cache" ? "transparent" : page.areaColors[index % page.areaColors.length]; border.width: modelData.id === "compiler-cache" ? 1 : 0; border.color: Theme.textTertiary }
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 1
                                TextLabel { text: modelData.label }
                                TextLabel { Layout.fillWidth: true; role: "caption"; font.letterSpacing: 0; text: modelData.note || "" }
                            }
                            TextLabel { text: modelData.bytes >= 0 ? forge.formatBytes(modelData.bytes) : "—"; font.family: Theme.mono; font.pixelSize: Theme.fontSm; color: Theme.textSecondary }
                        }
                    }
                }
            }
        }

        // The plan
        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: Theme.s2
            SectionLabel { text: "Safe to remove" }
            TextLabel { role: "caption"; font.letterSpacing: 0; text: page.items.length > 0 ? forge.formatBytes(forge.cleanupPlan.reclaimableBytes || 0) + " in " + page.items.length + (page.items.length === 1 ? " item" : " items") : "" }
            Item { Layout.fillWidth: true }
            FButton {
                kind: "quiet"
                text: "Select all"
                visible: page.items.length > 0
                onClicked: { const c = {}; page.items.forEach(i => c[i.id] = true); page.chosen = c }
            }
            FButton {
                kind: "primary"
                iconName: "trash"
                text: page.chosenBytes > 0 ? "Clean up " + forge.formatBytes(page.chosenBytes) : "Clean up"
                enabled: Object.keys(page.chosen).filter(k => page.chosen[k]).length > 0
                onClicked: { forge.cleanup(Object.keys(page.chosen).filter(k => page.chosen[k])); page.chosen = ({}) }
            }
        }
        Panel {
            Layout.fillWidth: true
            Layout.fillHeight: true
            ListView {
                id: plan
                anchors.fill: parent
                anchors.margins: 6
                clip: true
                spacing: 1
                model: page.items
                ScrollBar.vertical: ScrollBar { width: 6 }
                delegate: AbstractButton {
                    id: row
                    required property var modelData
                    readonly property bool ticked: page.chosen[modelData.id] === true
                    width: ListView.view.width
                    implicitHeight: 50
                    hoverEnabled: true
                    onClicked: { const c = Object.assign({}, page.chosen); c[modelData.id] = !ticked; page.chosen = c }
                    background: Rectangle { radius: Theme.radius; color: row.hovered ? Theme.hover : "transparent" }
                    contentItem: RowLayout {
                        spacing: Theme.s3
                        Rectangle {
                            Layout.leftMargin: 12
                            width: 16; height: 16; radius: 4
                            color: row.ticked ? Theme.copper : Theme.sunken
                            border.width: 1
                            border.color: row.ticked ? Theme.copper : "#2e2f35"
                            Icon { anchors.centerIn: parent; visible: row.ticked; name: "check"; size: 11; weight: 2.6; color: Theme.onAccent }
                        }
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 2
                            TextLabel { text: row.modelData.label || row.modelData.id; font.weight: Font.Medium }
                            TextLabel { Layout.fillWidth: true; role: "caption"; font.letterSpacing: 0; text: (row.modelData.reason || "") + "  ·  " + (row.modelData.path || "") ; elide: Text.ElideMiddle }
                        }
                        TextLabel { Layout.rightMargin: 12; text: forge.formatBytes(row.modelData.bytes || 0); font.family: Theme.mono; font.pixelSize: Theme.fontSm; color: Theme.textSecondary }
                    }
                }
                TextLabel {
                    anchors.centerIn: parent
                    visible: plan.count === 0
                    role: "secondary"
                    text: forge.storageLoading ? "Measuring…" : "Nothing to clean up."
                }
            }
        }
        TextLabel {
            Layout.fillWidth: true
            role: "caption"
            font.letterSpacing: 0
            wrapMode: Text.WordWrap
            text: "Never removed: " + (forge.cleanupPlan.neverRemoved || []).join(", ") + "."
        }
    }
}
