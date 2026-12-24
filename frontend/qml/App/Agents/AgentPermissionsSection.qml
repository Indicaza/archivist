import QtQuick
import Archivist.Services 1.0
import "../Workbench/Studio"

// What the Agent may do and spend. These are the only gates the runtime
// uses (AgentPolicy): nothing written in the personality or instructions
// can add to them, and the conversation can't change them.
Column {
    id: root

    required property var theme
    required property var model
    property bool readOnly: false
    // In a swarm, who it gives work to is the swarm's; only its own
    // permissions and spending are set here.
    property bool showDelegation: true

    readonly property var policy: model && model.definition ? (model.definition.policy || ({})) : ({})
    readonly property var granted: policy.permissions || []
    readonly property var catalog: AgentStore.permissionCatalog()
    readonly property bool paid: granted.indexOf("models.paid") >= 0
    readonly property bool delegates: granted.indexOf("tasks.delegate") >= 0

    function toggled(id, on) {
        var next = []
        for (var index = 0; index < granted.length; index += 1) {
            if (String(granted[index]) !== id) {
                next.push(String(granted[index]))
            }
        }
        if (on) {
            next.push(id)
        }
        model.set("permissions", next)
    }

    function dollars(micros) {
        return micros === null || micros === undefined || micros === "" ? "" : (Number(micros) / 1000000).toFixed(2)
    }

    spacing: theme.px(10)

    Column {
        width: parent.width
        spacing: root.theme.px(1)

        Repeater {
            model: root.catalog

            delegate: StudioToggleRow {
                required property var modelData

                theme: root.theme
                width: root.width
                title: String(modelData.title || modelData.id)
                summary: String(modelData.summary || "")
                checked: root.granted.indexOf(String(modelData.id)) >= 0
                locked: root.readOnly
                onToggled: function(checked) { root.toggled(String(modelData.id), checked) }
            }
        }
    }

    Row {
        width: parent.width
        spacing: root.theme.px(12)

        StudioField {
            theme: root.theme
            width: (parent.width - parent.spacing) / 2
            visible: root.paid
            label: "Spending limit per task ($)"
            placeholder: "No limit"
            readOnly: root.readOnly
            value: root.dollars(root.policy.taskBudgetMicros)
            onCommitted: function(text) {
                var trimmed = text.trim()
                var amount = Number(trimmed)
                root.model.set("taskBudgetMicros", trimmed.length === 0 || !isFinite(amount) || amount < 0 ? null : Math.round(amount * 100) * 10000)
            }
        }
        StudioSelect {
            theme: root.theme
            width: (parent.width - parent.spacing) / 2
            label: "Attempts per task"
            options: [{ id: "1", label: "1" }, { id: "2", label: "2" }, { id: "3", label: "3" }]
            current: String(root.policy.maxAttempts || 2)
            enabled: !root.readOnly
            onChosen: function(id) { root.model.set("maxAttempts", Number(id)) }
        }
    }

    Row {
        width: parent.width
        spacing: root.theme.px(12)
        visible: root.showDelegation && root.delegates

        StudioSelect {
            theme: root.theme
            width: (parent.width - parent.spacing) / 2
            label: "Levels of hand-offs"
            options: [{ id: "1", label: "1" }, { id: "2", label: "2" }, { id: "3", label: "3" }]
            current: String(Math.max(1, Number(root.policy.maxDelegationDepth || 1)))
            enabled: !root.readOnly
            onChosen: function(id) { root.model.set("maxDelegationDepth", Number(id)) }
        }
        StudioSelect {
            theme: root.theme
            width: (parent.width - parent.spacing) / 2
            label: "Tasks it may hand off"
            options: [{ id: "1", label: "1" }, { id: "2", label: "2" }, { id: "4", label: "4" }, { id: "8", label: "8" }]
            current: String(Math.max(1, Number(root.policy.maxDelegatedTasks || 1)))
            enabled: !root.readOnly
            onChosen: function(id) { root.model.set("maxDelegatedTasks", Number(id)) }
        }
    }
}
