import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "Format.js" as F

// Running work: what it is, the stage it's in, real progress where the
// tools report it (Ninja's [n/m]), the elapsed time, and Cancel.
Panel {
    id: card
    property var operation: ({})
    property bool compact: false
    readonly property var stage: F.runningStage(operation)
    readonly property real progress: F.stageProgress(operation)
    readonly property bool cancellable: operation.kind !== "promote" && operation.kind !== "rollback" && operation.kind !== "recover" && operation.kind !== "import"

    implicitHeight: content.implicitHeight + Theme.s4 * 2
    border.color: Qt.rgba(0.76, 0.45, 0.24, 0.22)

    // Elapsed time ticks locally between refreshes.
    property real elapsed: operation.elapsedMs || 0
    onOperationChanged: elapsed = operation.elapsedMs || 0
    Timer { interval: 1000; repeat: true; running: card.visible && !card.operation.finished; onTriggered: card.elapsed += 1000 }

    ColumnLayout {
        id: content
        anchors { left: parent.left; right: parent.right; top: parent.top; margins: Theme.s4 }
        spacing: Theme.s2

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.s2
            Spinner { size: 14 }
            TextLabel { text: F.kindLabel(card.operation.kind); font.weight: Font.DemiBold }
            TextLabel { Layout.fillWidth: true; role: "secondary"; text: card.operation.summary || "" }
            TextLabel { role: "secondary"; text: forge.formatDuration(card.elapsed); font.family: Theme.mono; font.pixelSize: Theme.fontSm }
            FButton {
                visible: card.cancellable && !card.compact
                kind: "quiet"
                text: "Cancel"
                implicitHeight: 26
                onClicked: forge.cancel(card.operation.id)
            }
        }

        // Progress: copper fill, a soft ember edge.
        Rectangle {
            Layout.fillWidth: true
            height: 4
            radius: 2
            color: Qt.rgba(1, 1, 1, 0.06)
            Rectangle {
                width: Math.max(6, parent.width * card.progress)
                height: parent.height
                radius: 2
                color: Theme.copper
                Behavior on width { NumberAnimation { duration: Theme.slow; easing.type: Easing.OutCubic } }
                Rectangle { anchors.right: parent.right; width: 10; height: parent.height; radius: 2; color: Theme.ember; opacity: 0.8 }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 6
            Repeater {
                model: card.compact ? [] : (card.operation.stages || [])
                delegate: RowLayout {
                    required property var modelData
                    required property int index
                    spacing: 4
                    Icon {
                        name: modelData.state === "done" ? "check" : modelData.state === "failed" ? "cross" : modelData.state === "skipped" ? "dot" : modelData.state === "running" ? "dot" : "dot"
                        size: 11
                        weight: 2.2
                        color: modelData.state === "done" ? Theme.good : modelData.state === "failed" ? Theme.bad : modelData.state === "running" ? Theme.ember : Theme.textDisabled
                    }
                    Text {
                        text: modelData.label
                        font.pixelSize: Theme.fontXs
                        color: modelData.state === "running" ? Theme.text : modelData.state === "done" ? Theme.textSecondary : Theme.textTertiary
                        font.weight: modelData.state === "running" ? Font.DemiBold : Font.Normal
                    }
                    Text { visible: index < (card.operation.stages || []).length - 1; text: "›"; color: Theme.textDisabled; font.pixelSize: Theme.fontXs }
                }
            }
        }
        TextLabel {
            Layout.fillWidth: true
            visible: card.stage !== null
            role: "caption"
            font.letterSpacing: 0
            text: card.stage ? (card.stage.label + (card.stage.total > 0 ? "  " + card.stage.done + " of " + card.stage.total : "")
                + (card.stage.detail ? "  ·  " + card.stage.detail : "")) : ""
        }
    }
}
