import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Archivist.Services 1.0
import "../../../Tutorials"

// Try the saved Agent on a sample assignment. The trial is a real task
// (agent_playground.h): read-only, capped, one attempt, never applied.
Rectangle {
    id: root

    required property var theme
    property string agentId: ""
    property bool formEnabled: true

    readonly property var trial: AgentStore.trial
    readonly property bool ours: String(trial.agentId || "") === agentId && agentId.length > 0
    readonly property string status: ours ? String(trial.status || "") : ""
    readonly property bool running: ["queued", "running", "waiting_dependencies", "waiting_input", "paused"].indexOf(status) >= 0
    readonly property bool awaitingApproval: status === "waiting_input" && trial.statusReason === "approval_required"
    readonly property var result: ours && trial.result ? trial.result : null

    function dollars(micros) {
        return "$" + (Number(micros || 0) / 1000000).toFixed(micros > 0 && micros < 10000 ? 4 : 2)
    }

    function statusText() {
        switch (status) {
        case "queued": return "Waiting to start…"
        case "running": return "Running…"
        case "waiting_input":
            if (trial.statusReason === "price_unknown") {
                return "Stopped: this model has no price in Archivist, so a paid request wasn't sent."
            }
            if (trial.statusReason === "budget_exhausted") {
                return "Stopped: the cap was reached."
            }
            if (trial.statusReason === "approval_required") {
                return "This Agent's policy asks for your approval before it runs."
            }
            return "The Agent asked a question. A trial can't answer it: stop, and make the sample clearer."
        case "paused": return "Paused."
        case "completed": return "Finished."
        case "failed": return "Didn't produce a usable result" + (trial.lastError ? ": " + trial.lastError : ".")
        case "cancelled": return "Stopped."
        default: return ""
        }
    }

    function spentText() {
        var budget = trial.budget || ({})
        var usage = trial.usage || ({})
        var tokens = Number(usage.inputTokens || 0) + Number(usage.outputTokens || 0)
        return dollars(budget.chargedMicros) + " of " + dollars(budget.limitMicros)
            + (budget.confirmedMicros > 0 ? "" : " (estimated)")
            + " · " + tokens + " tokens"
    }

    function run() {
        var cap = Number(capField.text)
        if (!isFinite(cap) || cap <= 0 || objectiveField.text.trim().length === 0) {
            return
        }
        AgentStore.tryAgent(agentId, objectiveField.text, doneWhenField.text, cap)
    }

    Layout.fillWidth: true
    Layout.leftMargin: 14
    Layout.rightMargin: 14
    implicitHeight: section.implicitHeight + 24
    color: theme.controlSurfaceBg
    border.width: 1
    border.color: theme.quietBorder
    radius: 6

    TutorialTarget { targetId: "agentEditor.playground" }

    component Field: TextArea {
        id: area

        Layout.fillWidth: true
        enabled: root.formEnabled && !root.running
        placeholderTextColor: root.theme.composerPlaceholder
        color: root.theme.appText
        selectionColor: root.theme.messageSelectionBg
        selectedTextColor: root.theme.messageSelectionText
        font.pixelSize: root.theme.typeLabel
        wrapMode: TextEdit.Wrap
        leftPadding: 10
        rightPadding: 10
        topPadding: 8
        bottomPadding: 8

        background: Rectangle {
            color: area.activeFocus ? "#211f1b" : root.theme.controlSurfaceBg
            border.width: 1
            border.color: area.activeFocus ? "#5a4d8c" : root.theme.quietBorder
            radius: 4
        }
    }

    component SmallButton: Button {
        id: button

        property bool primary: false

        Layout.preferredHeight: 30
        hoverEnabled: true

        contentItem: Text {
            text: button.text
            color: button.enabled ? root.theme.appText : root.theme.mutedText
            font.pixelSize: root.theme.textCaptionSize
            font.weight: button.primary ? Font.DemiBold : Font.Normal
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }

        background: Rectangle {
            color: button.primary && button.enabled
                ? button.hovered ? "#554a7b" : "#463d68"
                : button.hovered ? root.theme.hoverBg : root.theme.controlSurfaceBg
            border.width: 1
            border.color: button.primary && button.enabled ? "#6a5c99" : root.theme.quietBorder
            radius: 4
        }
    }

    ColumnLayout {
        id: section

        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: 12
        spacing: 8

        Text {
            text: "TRY IT"
            color: root.theme.accentBright
            font.pixelSize: root.theme.textCaptionSize
            font.weight: Font.Bold
            font.letterSpacing: 0.7
        }

        Text {
            Layout.fillWidth: true
            text: "Run the saved Agent on a sample task. It can only read, makes one attempt, stops at the cap, and nothing it produces is applied."
            color: root.theme.mutedText
            font.pixelSize: root.theme.textCaptionSize
            wrapMode: Text.Wrap
            opacity: 0.75
        }

        Field {
            id: objectiveField

            Layout.preferredHeight: 72
            placeholderText: "What should it do? For example: Draft release notes for a fix to file syncing."
        }

        Field {
            id: doneWhenField

            Layout.preferredHeight: 36
            placeholderText: "Done when… (optional)"
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            Text {
                text: "Cap (US$)"
                color: root.theme.mutedText
                font.pixelSize: root.theme.textCaptionSize
                font.weight: Font.DemiBold
            }

            TextField {
                id: capField

                Layout.preferredWidth: 72
                Layout.preferredHeight: 30
                enabled: root.formEnabled && !root.running
                text: "0.10"
                color: root.theme.appText
                font.pixelSize: root.theme.typeLabel
                leftPadding: 8
                validator: RegularExpressionValidator { regularExpression: /^\d{0,1}(\.\d{0,2})?$/ }

                background: Rectangle {
                    color: capField.activeFocus ? "#211f1b" : root.theme.controlSurfaceBg
                    border.width: 1
                    border.color: capField.activeFocus ? "#5a4d8c" : root.theme.quietBorder
                    radius: 4
                }
            }

            Item { Layout.fillWidth: true }

            SmallButton {
                visible: root.awaitingApproval
                text: "Approve"
                enabled: !AgentStore.mutating
                Layout.preferredWidth: 76
                onClicked: AgentStore.approveTrial()
            }

            SmallButton {
                visible: root.running
                text: "Stop"
                enabled: !AgentStore.mutating
                Layout.preferredWidth: 64
                onClicked: AgentStore.cancelTrial()
            }

            SmallButton {
                primary: true
                text: root.awaitingApproval ? "Waiting…" : root.running ? "Running…" : "Run trial"
                enabled: root.formEnabled && !root.running && !AgentStore.mutating && objectiveField.text.trim().length > 0
                Layout.preferredWidth: 92
                onClicked: root.run()

                ToolTip.visible: hovered
                ToolTip.delay: 600
                ToolTip.text: "Uses the Agent as last saved"
            }
        }

        Text {
            Layout.fillWidth: true
            visible: root.status.length > 0
            text: root.statusText()
            color: root.status === "failed" ? root.theme.warning : root.theme.appText
            font.pixelSize: root.theme.textCaptionSize
            wrapMode: Text.Wrap
        }

        Text {
            Layout.fillWidth: true
            visible: root.status.length > 0
            text: root.spentText()
            color: root.theme.mutedText
            font.pixelSize: root.theme.textCaptionSize
        }

        Rectangle {
            Layout.fillWidth: true
            visible: root.result !== null
            implicitHeight: resultColumn.implicitHeight + 16
            color: root.theme.surfaceBg
            border.width: 1
            border.color: root.theme.quietBorder
            radius: 4

            ColumnLayout {
                id: resultColumn

                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 8
                spacing: 4

                TextEdit {
                    Layout.fillWidth: true
                    readOnly: true
                    selectByMouse: true
                    text: root.result ? String(root.result.summary || "") : ""
                    color: root.theme.appText
                    selectionColor: root.theme.messageSelectionBg
                    font.pixelSize: root.theme.typeLabel
                    wrapMode: TextEdit.Wrap
                }

                Repeater {
                    model: root.result ? (root.result.acceptance || []) : []

                    delegate: Text {
                        required property var modelData

                        Layout.fillWidth: true
                        text: (modelData.met ? "✓ " : "✗ ") + String(modelData.criterion || "")
                            + (modelData.evidence ? " — " + String(modelData.evidence) : "")
                        color: modelData.met ? root.theme.success : root.theme.warning
                        font.pixelSize: root.theme.textCaptionSize
                        wrapMode: Text.Wrap
                    }
                }

                Repeater {
                    model: root.result ? (root.result.outstandingIssues || []) : []

                    delegate: Text {
                        required property var modelData

                        Layout.fillWidth: true
                        text: "Open: " + String(modelData)
                        color: root.theme.mutedText
                        font.pixelSize: root.theme.textCaptionSize
                        wrapMode: Text.Wrap
                    }
                }
            }
        }
    }
}
