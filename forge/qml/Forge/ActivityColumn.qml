import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "Format.js" as F

// The right column of the panes layout: what's running and what just ended.
ColumnLayout {
    spacing: Theme.s3
    SectionLabel { text: "Running"; Layout.leftMargin: 4 }
    Repeater {
        model: forge.activeOperations
        delegate: OperationCard { required property var modelData; Layout.fillWidth: true; operation: modelData; compact: true }
    }
    TextLabel { visible: forge.activeOperations.length === 0; role: "caption"; text: "Nothing running"; Layout.leftMargin: 4; font.letterSpacing: 0 }

    SectionLabel { text: "Recent"; Layout.leftMargin: 4; Layout.topMargin: Theme.s3 }
    Panel {
        Layout.fillWidth: true
        Layout.fillHeight: true
        ListView {
            anchors.fill: parent
            anchors.margins: 6
            clip: true
            model: forge.recentOperations
            spacing: 1
            delegate: AbstractButton {
                id: entry
                required property var modelData
                width: ListView.view.width
                implicitHeight: 46
                hoverEnabled: true
                onClicked: { forge.selectedOperationId = modelData.id; window.go("activity") }
                background: Rectangle { radius: Theme.radiusSm; color: entry.hovered ? Theme.hover : "transparent" }
                contentItem: RowLayout {
                    spacing: Theme.s2
                    StatusDot { tone: F.operationTone(entry.modelData.state); Layout.leftMargin: 8 }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2
                        TextLabel { Layout.fillWidth: true; text: entry.modelData.summary || F.kindLabel(entry.modelData.kind); font.pixelSize: Theme.fontSm }
                        TextLabel {
                            Layout.fillWidth: true
                            role: "caption"
                            font.letterSpacing: 0
                            text: F.operationState(entry.modelData.state) + " · " + forge.relativeTime(entry.modelData.endedAt || entry.modelData.createdAt)
                                + (entry.modelData.elapsedMs ? " · " + forge.formatDuration(entry.modelData.elapsedMs) : "")
                        }
                    }
                }
            }
        }
    }
}
