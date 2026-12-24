import QtQuick
import Archivist.Services 1.0

// An agent built in the Studio, seen through the same interface as
// AgentDraftStore so the shared Agent editor can show it. Every change is
// a Studio command on the open draft (agent.set, agent.tune), so the
// canvas, the YAML and the conversation see it and it can be undone there.
QtObject {
    id: root

    property var agent: ({})
    readonly property string memberId: agent.id !== undefined ? String(agent.id) : ""
    property string problem: ""

    readonly property var definition: ({
        name: String(agent.name || ""),
        role: String(agent.role || ""),
        personality: { text: String(agent.personality || ""), extensions: agent.extensions || ({}) },
        instructions: String(agent.instructions || ""),
        generation: { provider: String((agent.engine || ({})).provider || agent.provider || ""), model: String((agent.engine || ({})).model || agent.model || "") },
        policy: { permissions: agent.permissions || [], taskBudgetMicros: agent.budgetMicros === undefined ? null : agent.budgetMicros, maxAttempts: agent.maxAttempts || 2 },
        context: ({})
    })

    // Editor field names to the Studio's.
    readonly property var fields: ({ taskBudgetMicros: "budgetMicros" })

    function report(result) {
        problem = result && result.ok === false ? String(result.message || "That change could not be made.") : ""
        return result
    }

    function studioCommand(command) {
        if (command.op === "agent.set") {
            return { op: "agent.set", id: memberId, field: fields[command.field] || command.field, value: command.value }
        }
        return { op: "agent.tune", id: memberId, commands: [command] }
    }

    function set(field, value) {
        return report(Studio.apply(studioCommand({ op: "agent.set", field: field, value: value })))
    }

    function applyAll(commands) {
        var mapped = []
        for (var index = 0; index < commands.length; index += 1) {
            mapped.push(studioCommand(commands[index]))
        }
        return report(Studio.applyAll(mapped, "person", -1))
    }

    function setTrait(extension, trait, value) {
        return report(Studio.apply(studioCommand({ op: "trait.set", extension: extension, trait: trait, value: value })))
    }

    function resetTraits(extension) {
        return report(Studio.apply(studioCommand({ op: "trait.reset", extension: extension })))
    }

    function enableExtension(extension, enabled) {
        return report(Studio.apply(studioCommand({ op: "extension.enable", extension: extension, enabled: enabled })))
    }

    function applyPreset(extension, preset) {
        return report(Studio.apply(studioCommand({ op: "preset.apply", extension: extension, preset: preset })))
    }
}
