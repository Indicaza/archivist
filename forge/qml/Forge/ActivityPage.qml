import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "Format.js" as F

// Every operation: running, finished, failed. Select one for its stages,
// its result and its log.
Item {
    id: page
    property bool active: false
    readonly property var operations: forge.activeOperations.concat(forge.recentOperations)
    readonly property var op: forge.selectedOperation

    function selectFirst() { if (active && forge.selectedOperationId.length === 0 && operations.length > 0) forge.selectedOperationId = operations[0].id }
    onActiveChanged: selectFirst()
    onOperationsChanged: selectFirst()
    Connections {
        target: forge
        function onActionFinished(action, response) {
            if (response.ok && response.result && response.result.operation) forge.selectedOperationId = response.result.operation
        }
    }

    RowLayout {
        anchors.fill: parent
        anchors.margins: Theme.s6
        anchors.topMargin: Theme.s5
        spacing: Theme.s5

        ColumnLayout {
            Layout.preferredWidth: 340
            Layout.fillWidth: false
            Layout.fillHeight: true
            spacing: Theme.s4
            ColumnLayout {
                spacing: 2
                TextLabel { role: "title"; text: "Activity" }
                TextLabel { role: "secondary"; text: forge.activeOperations.length > 0 ? forge.activeOperations.length + " running" : "Nothing running" }
            }
            Panel {
                Layout.fillWidth: true
                Layout.fillHeight: true
                ListView {
                    id: list
                    anchors.fill: parent
                    anchors.margins: 6
                    clip: true
                    spacing: 1
                    model: page.operations
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: ScrollBar { width: 6 }
                    delegate: AbstractButton {
                        id: row
                        required property var modelData
                        readonly property bool chosen: modelData.id === forge.selectedOperationId
                        width: ListView.view.width
                        implicitHeight: 54
                        hoverEnabled: true
                        onClicked: forge.selectedOperationId = modelData.id
                        background: Rectangle {
                            radius: Theme.radius
                            color: row.chosen ? Qt.rgba(0.76, 0.45, 0.24, 0.1) : row.hovered ? Theme.hover : "transparent"
                            Rectangle { visible: row.chosen; width: 2.5; radius: 1.25; color: Theme.copper; anchors { left: parent.left; top: parent.top; bottom: parent.bottom; topMargin: 14; bottomMargin: 14 } }
                        }
                        contentItem: RowLayout {
                            spacing: Theme.s3
                            Item {
                                Layout.leftMargin: 10
                                width: 14; height: 14
                                Spinner { anchors.centerIn: parent; visible: !row.modelData.finished; size: 12 }
                                StatusDot { anchors.centerIn: parent; visible: row.modelData.finished; tone: F.operationTone(row.modelData.state) }
                            }
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 3
                                RowLayout {
                                    spacing: 6
                                    TextLabel { text: F.kindLabel(row.modelData.kind); font.weight: Font.Medium }
                                    Chip { visible: row.modelData.actor && row.modelData.actor.kind === "agent"; text: "agent"; iconName: "agent"; tone: "info" }
                                }
                                TextLabel {
                                    Layout.fillWidth: true
                                    role: "caption"
                                    font.letterSpacing: 0
                                    text: (row.modelData.summary || "") + "  ·  " + F.operationState(row.modelData.state) + " " + forge.relativeTime(row.modelData.endedAt || row.modelData.startedAt || row.modelData.createdAt)
                                }
                            }
                            TextLabel { Layout.rightMargin: 10; role: "caption"; font.letterSpacing: 0; text: row.modelData.elapsedMs ? forge.formatDuration(row.modelData.elapsedMs) : "" }
                        }
                    }
                    TextLabel { anchors.centerIn: parent; visible: list.count === 0; role: "secondary"; text: "No activity yet" }
                }
            }
        }

        // The selected operation
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: Theme.s4
            visible: page.op.id !== undefined

            RowLayout {
                Layout.fillWidth: true
                Layout.topMargin: 2
                spacing: Theme.s2
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 4
                    RowLayout {
                        spacing: Theme.s2
                        Chip { text: F.operationState(page.op.state) || ""; tone: F.operationTone(page.op.state) }
                        Chip { text: F.kindLabel(page.op.kind) || ""; outline: true }
                        TextLabel { role: "caption"; font.letterSpacing: 0; text: (page.op.actor ? (page.op.actor.kind === "agent" ? "by agent " : "by ") + page.op.actor.name : "") + "  ·  " + (page.op.id || "") }
                    }
                    TextLabel { Layout.fillWidth: true; role: "heading"; text: page.op.summary || "" }
                }
                FButton {
                    visible: page.op.finished === false && ["build", "verify", "cleanup"].indexOf(page.op.kind) >= 0
                    text: "Cancel"
                    onClicked: forge.cancel(page.op.id)
                }
                FButton {
                    visible: (page.op.installation || "").length > 0
                    kind: "quiet"
                    text: "Show installation"
                    onClicked: { forge.selectedId = page.op.installation; window.go("installations") }
                }
                FButton { kind: "quiet"; iconName: "copy"; tip: "Copy the log"; onClicked: { forge.copyText(forge.operationLog); window.notify("Log copied", "neutral") } }
            }

            // Error with its hint, first, when there is one.
            Panel {
                Layout.fillWidth: true
                visible: page.op.error !== undefined && page.op.error.message !== undefined
                color: Theme.badWash
                border.color: Qt.rgba(0.81, 0.42, 0.36, 0.3)
                implicitHeight: errorCol.implicitHeight + Theme.s6
                ColumnLayout {
                    id: errorCol
                    anchors { left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter; margins: Theme.s4 }
                    spacing: 3
                    TextLabel { Layout.fillWidth: true; wrapMode: Text.WordWrap; text: page.op.error ? page.op.error.message || "" : ""; font.weight: Font.Medium; color: "#f0c8c0" }
                    TextLabel { Layout.fillWidth: true; wrapMode: Text.WordWrap; visible: text.length > 0; role: "secondary"; text: page.op.error ? page.op.error.hint || "" : "" }
                }
            }

            // Stages as a timeline
            Panel {
                Layout.fillWidth: true
                implicitHeight: stageList.implicitHeight + Theme.s4 * 2
                ColumnLayout {
                    id: stageList
                    anchors { left: parent.left; right: parent.right; top: parent.top; margins: Theme.s4 }
                    spacing: 0
                    Repeater {
                        model: page.op.stages || []
                        delegate: RowLayout {
                            required property var modelData
                            required property int index
                            Layout.fillWidth: true
                            Layout.preferredHeight: 32
                            spacing: Theme.s3
                            Item {
                                Layout.preferredWidth: 18
                                Layout.fillHeight: true
                                Rectangle { // the line between stages
                                    visible: index < (page.op.stages || []).length - 1
                                    width: 1
                                    color: modelData.state === "done" ? Qt.rgba(0.5, 0.66, 0.54, 0.4) : Theme.hairline
                                    anchors { horizontalCenter: parent.horizontalCenter; top: parent.verticalCenter; topMargin: 8 }
                                    height: 32 - 16
                                }
                                Rectangle {
                                    anchors.centerIn: parent
                                    width: 16; height: 16; radius: 8
                                    color: modelData.state === "done" ? Theme.goodWash : modelData.state === "failed" ? Theme.badWash : modelData.state === "running" ? Theme.copperWash : "transparent"
                                    border.width: modelData.state === "pending" || modelData.state === "skipped" ? 1 : 0
                                    border.color: Theme.hairline
                                    Icon {
                                        anchors.centerIn: parent
                                        visible: modelData.state !== "running"
                                        name: modelData.state === "done" ? "check" : modelData.state === "failed" ? "cross" : "dot"
                                        size: 10; weight: 2.4
                                        color: modelData.state === "done" ? Theme.good : modelData.state === "failed" ? Theme.bad : Theme.textDisabled
                                    }
                                    Spinner { anchors.centerIn: parent; visible: modelData.state === "running"; size: 10 }
                                }
                            }
                            TextLabel {
                                Layout.preferredWidth: 220
                                text: modelData.label
                                color: modelData.state === "pending" || modelData.state === "skipped" ? Theme.textTertiary : Theme.text
                                font.weight: modelData.state === "running" ? Font.DemiBold : Font.Normal
                            }
                            TextLabel {
                                Layout.fillWidth: true
                                role: "secondary"
                                text: (modelData.total > 0 && modelData.state === "running" ? modelData.done + " of " + modelData.total + "  " : "")
                                    + (modelData.state === "skipped" ? "skipped" + (modelData.detail ? ": " : "") : "") + (modelData.detail || "")
                            }
                            TextLabel {
                                role: "caption"
                                font.letterSpacing: 0
                                font.family: Theme.mono
                                text: modelData.startedAt && modelData.endedAt ? forge.formatDuration(new Date(modelData.endedAt) - new Date(modelData.startedAt)) : ""
                            }
                        }
                    }
                }
            }

            // Log
            Panel {
                Layout.fillWidth: true
                Layout.fillHeight: true
                color: Qt.rgba(0.04, 0.04, 0.05, 0.85)
                ScrollView {
                    id: logScroll
                    anchors.fill: parent
                    anchors.margins: 2
                    clip: true
                    TextArea {
                        id: log
                        readOnly: true
                        selectByMouse: true
                        text: forge.operationLog.length > 0 ? forge.operationLog : "No output yet."
                        color: "#b9b4ac"
                        font.family: Theme.mono
                        font.pixelSize: 12
                        wrapMode: TextEdit.NoWrap
                        padding: Theme.s4
                        background: null
                        selectionColor: Theme.copperWashStrong
                        onTextChanged: Qt.callLater(() => logScroll.ScrollBar.vertical.position = 1.0 - logScroll.ScrollBar.vertical.size)
                    }
                }
            }
        }

        EmptyState {
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: page.op.id === undefined
            iconName: "activity"
            title: "Nothing selected"
            message: "Builds, checks, promotions and rollbacks appear here with every stage and its log."
        }
    }
}
