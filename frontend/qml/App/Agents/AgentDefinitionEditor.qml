import QtQuick
import QtQuick.Controls
import Archivist.Services 1.0
import "../Tutorials"
import "../Workbench/Studio"

// The Agent editor's body, the same in the Workbench and in the Studio:
// who it is (name, role, model), its personality and its instructions,
// then the rarely needed parts folded away. Every field sends a command to
// `model` (the shared AgentDraftStore, or a Studio member adapter), which
// validates it; nothing here decides what is allowed.
//
// model: { definition, set(field, value), applyAll(commands),
//          setTrait, resetTraits, enableExtension, applyPreset }
Column {
    id: root

    required property var theme
    required property var model
    property bool readOnly: false
    // Which folded sections apply where it is shown.
    property bool showPermissions: true
    property bool showDelegation: true
    property bool showMemory: true
    property bool showAdvanced: true
    // Off where the surface already shows who this is (the Studio inspector).
    property bool showPortrait: true
    // Advanced reads the draft store (YAML, versions) only for its drafts.
    property bool draftStore: false
    property string agentId: ""
    property var legacy: ({})
    property var compiled: ({})
    property string hueKey: agentId.length > 0 ? agentId : String(definition.name || "")

    readonly property var definition: model ? (model.definition || ({})) : ({})
    readonly property var generation: definition.generation || ({})
    readonly property var personality: definition.personality || ({})
    readonly property var policy: definition.policy || ({})
    readonly property var catalog: AgentDraftStore.extensions

    function focusName() {
        nameField.forceFocus()
    }

    // Every model of every provider in one list, the provider beside each.
    readonly property var modelOptions: {
        void AISettings.modelRevision
        var out = []
        var current = String(generation.model || "")
        var currentProvider = String(generation.provider || "")
        var providers = AISettings.providers
        for (var p = 0; p < providers.length; p += 1) {
            var provider = String(providers[p].id)
            var models = AISettings.models(provider)
            var listed = provider !== currentProvider || current.length === 0
            for (var m = 0; m < models.length; m += 1) {
                var modelId = String(models[m].modelId)
                listed = listed || modelId === current
                out.push({ id: provider + "/" + modelId, label: String(models[m].displayName || modelId), group: String(providers[p].label), provider: provider, model: modelId })
            }
            if (!listed) {
                out.push({ id: provider + "/" + current, label: current + " (not listed)", group: String(providers[p].label), provider: provider, model: current })
            }
        }
        return out
    }

    function providerLabel(id) {
        for (var index = 0; index < AISettings.providers.length; index += 1) {
            if (String(AISettings.providers[index].id) === id) {
                return String(AISettings.providers[index].label)
            }
        }
        return id
    }

    function chooseModel(id) {
        for (var index = 0; index < modelOptions.length; index += 1) {
            var option = modelOptions[index]
            if (option.id === id) {
                var commands = []
                if (option.provider !== String(generation.provider || "")) {
                    commands.push({ op: "agent.set", field: "provider", value: option.provider })
                }
                if (option.model !== String(generation.model || "")) {
                    commands.push({ op: "agent.set", field: "model", value: option.model })
                }
                if (commands.length > 0) {
                    model.applyAll(commands)
                }
                return
            }
        }
    }

    readonly property string tuningSummary: {
        var extensions = personality.extensions || ({})
        var parts = []
        for (var index = 0; index < catalog.length; index += 1) {
            var entry = extensions[String(catalog[index].id)]
            if (!entry || entry.enabled !== true) {
                continue
            }
            var moved = 0
            var traits = entry.traits || ({})
            for (var key in traits) {
                moved += Math.abs(Number(traits[key]) - 0.5) >= 0.1 ? 1 : 0
            }
            parts.push(String(catalog[index].title) + (moved > 0 ? " · " + moved + " set" : " · neutral"))
        }
        return parts.length > 0 ? parts.join(", ") : "Off"
    }

    readonly property string permissionsSummary: {
        var count = (policy.permissions || []).length
        return count === 0 ? "Nothing beyond replying" : count === 1 ? "1 permission" : count + " permissions"
    }

    readonly property string memorySummary: {
        var context = definition.context || ({})
        var compiler = context.compiler || ({})
        var parts = [String(compiler.id || "") === "context-assembly" ? "Assembled context" : "Recent messages"]
        if ((policy.permissions || []).indexOf("library.read") >= 0) {
            parts.push("Library")
        }
        return parts.join(" · ")
    }

    spacing: theme.px(14)

    // ---- identity ----
    Row {
        width: parent.width
        spacing: root.theme.px(12)

        Rectangle {
            id: portrait

            readonly property color hue: root.theme.agentHue(root.hueKey)

            visible: root.showPortrait
            width: visible ? root.theme.px(44) : 0
            height: width
            radius: root.theme.px(12)
            color: Qt.rgba(hue.r, hue.g, hue.b, 0.2)
            border.width: 1
            border.color: Qt.rgba(hue.r, hue.g, hue.b, 0.5)

            Text {
                anchors.centerIn: parent
                text: String(root.definition.name || "?").trim().charAt(0).toUpperCase()
                color: Qt.lighter(portrait.hue, 1.45)
                font.family: root.theme.titleFontFamily
                font.pixelSize: root.theme.typeTitle
                font.weight: root.theme.textWeightStrong
            }
        }

        Column {
            width: parent.width - (portrait.visible ? portrait.width + parent.spacing : 0)
            spacing: root.theme.px(8)

            Row {
                width: parent.width
                spacing: root.theme.px(10)

                StudioField {
                    id: nameField

                    theme: root.theme
                    width: (parent.width - parent.spacing) * 0.52
                    label: "Name"
                    readOnly: root.readOnly
                    value: String(root.definition.name || "")
                    onCommitted: function(text) { root.model.set("name", text.trim()) }
                }
                StudioSelect {
                    theme: root.theme
                    width: (parent.width - parent.spacing) * 0.48
                    label: "Model"
                    enabled: !root.readOnly
                    options: root.modelOptions
                    current: String(root.generation.provider || "") + "/" + String(root.generation.model || "")
                    detail: root.providerLabel(String(root.generation.provider || ""))
                    emptyText: "No models found. Add a provider in Settings."
                    onAboutToOpen: {
                        for (var index = 0; index < AISettings.providers.length; index += 1) {
                            AISettings.refreshModelsIfStale(String(AISettings.providers[index].id), 60)
                        }
                    }
                    onChosen: function(id) { root.chooseModel(id) }
                }
            }
            StudioField {
                theme: root.theme
                width: parent.width
                label: "Role"
                readOnly: root.readOnly
                placeholder: "What it does, in a line"
                value: String(root.definition.role || "")
                onCommitted: function(text) { root.model.set("role", text.trim()) }
            }
        }
    }

    StudioField {
        theme: root.theme
        width: parent.width
        label: "Personality"
        hint: "Who it is: character, temperament, voice, background. Markdown is fine."
        multiline: true
        minLines: 4
        maxLines: 12
        readOnly: root.readOnly
        placeholder: "Leave empty for a neutral voice"
        value: String(root.personality.text || "")
        onCommitted: function(text) { root.model.set("personality", text) }
    }

    StudioField {
        theme: root.theme
        width: parent.width
        label: "Instructions"
        hint: "How it works: goals, steps, rules and the shape of its answers."
        multiline: true
        minLines: 5
        maxLines: 16
        readOnly: root.readOnly
        placeholder: "What it should always or never do"
        value: String(root.definition.instructions || "")
        onCommitted: function(text) { root.model.set("instructions", text) }
    }

    Column {
        width: parent.width
        spacing: root.theme.px(2)

        Rectangle {
            width: parent.width
            height: 1
            color: root.theme.quietBorder
        }

        AgentDisclosure {
            theme: root.theme
            width: parent.width
            title: "Personality tuning"
            summary: root.tuningSummary

            AgentTuningSection {
                theme: root.theme
                width: parent.width - root.theme.px(4)
                model: root.model
                readOnly: root.readOnly
                catalog: root.catalog
                inert: root.compiled.inertExtensions || []
            }
        }

        AgentDisclosure {
            theme: root.theme
            width: parent.width
            visible: root.showPermissions
            title: "Tools and permissions"
            summary: root.permissionsSummary

            TutorialTarget { targetId: "agentEditor.policy" }

            AgentPermissionsSection {
                theme: root.theme
                width: parent.width - root.theme.px(4)
                model: root.model
                readOnly: root.readOnly
                showDelegation: root.showDelegation
            }
        }

        AgentDisclosure {
            theme: root.theme
            width: parent.width
            visible: root.showMemory
            title: "Memory and knowledge"
            summary: root.memorySummary

            AgentMemorySection {
                theme: root.theme
                width: parent.width - root.theme.px(4)
                model: root.model
                readOnly: root.readOnly
            }
        }

        AgentDisclosure {
            theme: root.theme
            width: parent.width
            visible: root.showAdvanced
            title: "Advanced"
            summary: "About " + Number(root.compiled.estimatedTokens || 0) + " tokens"

            TutorialTarget { targetId: "agentEditor.versions" }

            AgentAdvancedSection {
                theme: root.theme
                width: parent.width - root.theme.px(4)
                model: root.model
                readOnly: root.readOnly
                compiled: root.compiled
                draftStore: root.draftStore
                agentId: root.agentId
                legacy: root.legacy
            }
        }
    }
}
