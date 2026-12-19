import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Archivist.Services 1.0
import "../../../Tutorials"

// What an Agent may do when it works on a task, and what it may assign.
// The rules live in Core (agent_policy.h, agent_tasks.h); this only edits
// them. A Chat reply isn't a task, so only "Assign tasks" changes chat.
Rectangle {
    id: root

    required property var theme
    property bool formEnabled: true
    // The Agent's model bills for requests (not a local model).
    property bool paidProvider: true

    // Kept as loaded: approvals have no control until the person has a
    // place to approve held tasks (the Agent Monitor).
    property var approvalRequired: []
    property var granted: []
    readonly property var catalog: AgentStore.permissionCatalog()
    readonly property bool delegates: granted.indexOf("tasks.delegate") >= 0
    readonly property bool paid: granted.indexOf("models.paid") >= 0
    readonly property var defaults: ({
        permissions: ["library.read", "library.propose_edits", "workspace.arrange", "models.paid"],
        approvalRequired: [],
        taskBudgetMicros: null,
        maxAttempts: 2,
        maxDelegationDepth: 0,
        maxDelegatedTasks: 0
    })

    function load(policy) {
        var value = policy || defaults
        granted = (value.permissions || defaults.permissions).slice()
        approvalRequired = (value.approvalRequired || []).slice()
        var micros = value.taskBudgetMicros
        budgetField.text = micros === null || micros === undefined
            ? ""
            : (Number(micros) / 1000000).toFixed(2)
        attemptsField.value = Number(value.maxAttempts || defaults.maxAttempts)
        depthField.value = Number(value.maxDelegationDepth || 0)
        delegatedField.value = Number(value.maxDelegatedTasks || 0)
    }

    function setGranted(permissionId, on) {
        var next = granted.filter(function(id) { return id !== permissionId })
        if (on) {
            next.push(permissionId)
        }
        granted = next
    }

    // Whole dollars and cents only; empty means no cap.
    function budgetMicros() {
        var text = budgetField.text.trim()
        if (text.length === 0) {
            return null
        }
        var dollars = Number(text)
        return isFinite(dollars) && dollars >= 0 ? Math.round(dollars * 100) * 10000 : null
    }

    function payload() {
        var permissions = granted.slice()
        return {
            permissions: permissions,
            approvalRequired: approvalRequired.filter(function(id) { return permissions.indexOf(id) >= 0 }),
            taskBudgetMicros: budgetMicros(),
            maxAttempts: attemptsField.value,
            maxDelegationDepth: delegates ? depthField.value : 0,
            maxDelegatedTasks: delegates ? delegatedField.value : 0
        }
    }

    Layout.fillWidth: true
    Layout.leftMargin: 14
    Layout.rightMargin: 14
    implicitHeight: section.implicitHeight + 24
    color: theme.controlSurfaceBg
    border.width: 1
    border.color: theme.quietBorder
    radius: 6

    // A small whole-number choice, styled like the editor's other menus.
    component NumberRow: RowLayout {
        id: row

        required property string label
        property int from: 0
        property int to: 1
        property int value: from

        Layout.fillWidth: true
        spacing: 8

        Text {
            Layout.fillWidth: true
            text: row.label
            color: root.theme.mutedText
            font.pixelSize: root.theme.textCaptionSize
            font.weight: Font.DemiBold
            wrapMode: Text.Wrap
        }

        ComboBox {
            id: choice

            Layout.preferredWidth: 72
            Layout.preferredHeight: 30
            enabled: root.formEnabled
            model: {
                var values = []
                for (var number = row.from; number <= row.to; ++number) {
                    values.push(number)
                }
                return values
            }
            currentIndex: Math.max(0, row.value - row.from)
            onActivated: function(index) { row.value = row.from + index }

            contentItem: Text {
                leftPadding: 10
                text: choice.displayText
                color: root.theme.appText
                font.pixelSize: root.theme.typeLabel
                verticalAlignment: Text.AlignVCenter
            }

            background: Rectangle {
                color: root.theme.controlSurfaceBg
                border.width: 1
                border.color: choice.activeFocus ? "#5a4d8c" : root.theme.quietBorder
                radius: 4
            }
        }
    }

    TutorialTarget { targetId: "agentEditor.policy" }

    ColumnLayout {
        id: section

        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: 12
        spacing: 10

        Text {
            text: "PERMISSIONS AND BUDGET"
            color: root.theme.accentBright
            font.pixelSize: root.theme.textCaptionSize
            font.weight: Font.Bold
            font.letterSpacing: 0.7
        }

        Text {
            Layout.fillWidth: true
            text: "What this Agent may do on a task it's assigned. A task never gets more than its Agent, or than whoever assigned it."
            color: root.theme.mutedText
            font.pixelSize: root.theme.textCaptionSize
            wrapMode: Text.Wrap
            opacity: 0.75
        }

        Repeater {
            model: root.catalog

            delegate: CheckBox {
                id: permissionBox

                required property var modelData

                Layout.fillWidth: true
                enabled: root.formEnabled
                checked: root.granted.indexOf(String(modelData.id)) >= 0
                onToggled: root.setGranted(String(modelData.id), checked)
                padding: 2
                spacing: 10
                hoverEnabled: true

                indicator: Rectangle {
                    x: permissionBox.leftPadding
                    y: permissionBox.topPadding + 2
                    width: 14
                    height: 14
                    radius: 3
                    color: permissionBox.checked ? root.theme.accent : root.theme.controlSurfaceBg
                    border.width: 1
                    border.color: permissionBox.checked
                        ? root.theme.accentBright
                        : permissionBox.hovered ? "#6557a0" : Qt.rgba(root.theme.mutedText.r, root.theme.mutedText.g, root.theme.mutedText.b, 0.45)
                    opacity: permissionBox.enabled ? 1 : 0.5

                    Text {
                        anchors.centerIn: parent
                        visible: permissionBox.checked
                        text: "✓"
                        color: root.theme.appBgDeep
                        font.pixelSize: root.theme.typeMicro
                        font.weight: Font.Bold
                    }
                }

                contentItem: Column {
                    leftPadding: permissionBox.indicator.width + permissionBox.spacing
                    spacing: 1

                    Text {
                        text: String(permissionBox.modelData.title)
                        color: root.theme.appText
                        font.pixelSize: root.theme.typeLabel
                    }

                    Text {
                        width: permissionBox.availableWidth - permissionBox.indicator.width - permissionBox.spacing
                        text: String(permissionBox.modelData.summary)
                        color: root.theme.mutedText
                        font.pixelSize: root.theme.textCaptionSize
                        wrapMode: Text.Wrap
                    }
                }
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 4

            Text {
                text: "Spending cap per task (US$)"
                color: root.theme.mutedText
                font.pixelSize: root.theme.textCaptionSize
                font.weight: Font.DemiBold
            }

            TextField {
                id: budgetField

                Layout.fillWidth: true
                Layout.preferredHeight: 34
                enabled: root.formEnabled
                placeholderText: "No cap"
                placeholderTextColor: root.theme.composerPlaceholder
                color: root.theme.appText
                selectionColor: root.theme.messageSelectionBg
                selectedTextColor: root.theme.messageSelectionText
                font.pixelSize: root.theme.typeLabel
                leftPadding: 10
                rightPadding: 10
                validator: RegularExpressionValidator { regularExpression: /^\d{0,5}(\.\d{0,2})?$/ }

                background: Rectangle {
                    color: budgetField.activeFocus ? "#211f1b" : root.theme.controlSurfaceBg
                    border.width: 1
                    border.color: budgetField.activeFocus ? "#5a4d8c" : root.theme.quietBorder
                    radius: 4
                }
            }
        }

        NumberRow {
            id: attemptsField

            label: "Attempts per task"
            from: 1
            to: 5
        }

        NumberRow {
            id: depthField

            visible: root.delegates
            label: "Levels its tasks may delegate further"
            from: 0
            to: 4
        }

        NumberRow {
            id: delegatedField

            visible: root.delegates
            label: "Sub-tasks per task"
            from: 0
            to: 16
        }

        Text {
            Layout.fillWidth: true
            visible: root.paid && root.paidProvider && budgetField.text.trim().length === 0
            text: "With no cap here, whoever assigns this Agent a task must set one, because its model bills for requests."
            color: root.theme.mutedText
            font.pixelSize: root.theme.textCaptionSize
            wrapMode: Text.Wrap
        }
    }
}
