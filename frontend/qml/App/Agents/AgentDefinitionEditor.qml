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

    // Laid out as a page (the Agent editor) rather than a compact form.
    property bool document: false
    // A portrait image to show instead of the saved one (a new Agent's).
    property string portraitSource: ""
    property bool portraitEditable: false
    signal portraitClicked()

    readonly property string currentModel: String(generation.provider || "") + "/" + String(generation.model || "")

    function focusName() {
        if (document) {
            pageName.forceFocus()
        } else {
            nameField.forceFocus()
        }
    }

    function refreshModels() {
        for (var index = 0; index < AISettings.providers.length; index += 1) {
            AISettings.refreshModelsIfStale(String(AISettings.providers[index].id), 60)
        }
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

    readonly property string skillsSummary: {
        var skills = definition.skills || ({})
        var count = (skills.assigned || []).length
        var mode = String(skills.mode || "auto")
        if (mode === "off") {
            return "Off"
        }
        var chosen = count === 1 ? "1 chosen" : count + " chosen"
        return mode === "assigned" ? (count === 0 ? "None chosen" : chosen) : (count === 0 ? "When they fit" : "When they fit, " + chosen)
    }

    readonly property string memorySummary: {
        var context = definition.context || ({})
        var compiler = context.compiler || ({})
        var assembly = String(compiler.id || "") === "context-assembly"
        var config = context.config || ({})
        var parts = [assembly ? "Assembled context" : "Recent messages"]
        // As the reply decides (ContextCompilers::readsMemories).
        if (assembly && String(config.memoryRetrieval || "auto") !== "off" && Number(config.memoryTokens === undefined ? 400 : config.memoryTokens) > 0) {
            parts.push("memories")
        }
        if ((policy.permissions || []).indexOf("library.read") >= 0) {
            parts.push("Library")
        }
        return parts.join(" · ")
    }

    spacing: document ? theme.px(22) : theme.px(14)

    // ---- identity: a compact form (the Studio inspector) ----
    Row {
        width: parent.width
        spacing: root.theme.px(12)
        visible: !root.document

        AgentPortrait {
            id: portrait

            theme: root.theme
            visible: root.showPortrait
            size: root.theme.px(44)
            agentId: root.agentId
            hueKey: root.hueKey
            name: String(root.definition.name || "")
            source: root.portraitSource
            editable: root.portraitEditable && !root.readOnly
            onClicked: root.portraitClicked()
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
                    current: root.currentModel
                    detail: root.providerLabel(String(root.generation.provider || ""))
                    emptyText: "No models found. Add a provider in Settings."
                    onAboutToOpen: root.refreshModels()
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

    // ---- identity: a page heading (the Agent editor) ----
    Row {
        width: parent.width
        spacing: root.theme.px(20)
        visible: root.document

        AgentPortrait {
            id: pagePortrait

            theme: root.theme
            size: root.theme.px(84)
            agentId: root.agentId
            hueKey: root.hueKey
            name: String(root.definition.name || "")
            source: root.portraitSource
            editable: root.portraitEditable && !root.readOnly
            onClicked: root.portraitClicked()
        }

        Column {
            width: parent.width - pagePortrait.width - parent.spacing
            anchors.verticalCenter: parent.verticalCenter
            spacing: root.theme.px(2)

            StudioField {
                id: pageName

                theme: root.theme
                width: parent.width
                quiet: true
                readOnly: root.readOnly
                textSize: root.theme.typeDisplay - root.theme.px(6)
                textFamily: root.theme.titleFontFamily
                placeholder: "Name your Agent"
                value: String(root.definition.name || "")
                onCommitted: function(text) { root.model.set("name", text.trim()) }
            }
            StudioField {
                theme: root.theme
                width: parent.width
                quiet: true
                readOnly: root.readOnly
                textSize: root.theme.typeControl + root.theme.px(1)
                placeholder: "What it does, in a line"
                value: String(root.definition.role || "")
                onCommitted: function(text) { root.model.set("role", text.trim()) }
            }

            Item { width: 1; height: root.theme.px(4) }

            // The model, under the role: one list, the provider beside each.
            Row {
                spacing: root.theme.px(10)
                leftPadding: root.theme.px(8)

                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: "Runs on"
                    color: root.theme.mutedText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeLabel
                }
                StudioSelect {
                    theme: root.theme
                    width: Math.min(root.theme.px(320), pageName.width - root.theme.px(80))
                    enabled: !root.readOnly
                    options: root.modelOptions
                    current: root.currentModel
                    detail: root.providerLabel(String(root.generation.provider || ""))
                    emptyText: "No models found. Add a provider in Settings."
                    onAboutToOpen: root.refreshModels()
                    onChosen: function(id) { root.chooseModel(id) }
                }
            }

        }
    }

    // ---- the two documents a person writes ----
    Column {
        width: parent.width
        spacing: root.theme.px(6)

        AgentSectionHeading {
            theme: root.theme
            visible: root.document
            width: parent.width
            title: "Personality"
            hint: "Who it is: character, temperament, voice, background. Markdown is fine."
        }
        StudioField {
            theme: root.theme
            width: parent.width
            label: root.document ? "" : "Personality"
            hint: root.document ? "" : "Who it is: character, temperament, voice, background. Markdown is fine."
            multiline: true
            minLines: root.document ? 5 : 4
            maxLines: root.document ? 18 : 12
            textSize: root.document ? root.theme.typeControl : root.theme.textCaptionSize
            readOnly: root.readOnly
            placeholder: "Leave empty for a neutral voice"
            value: String(root.personality.text || "")
            onCommitted: function(text) { root.model.set("personality", text) }
        }
    }

    Column {
        width: parent.width
        spacing: root.theme.px(6)

        AgentSectionHeading {
            theme: root.theme
            visible: root.document
            width: parent.width
            title: "Instructions"
            hint: "How it works: goals, steps, rules and the shape of its answers."
        }
        StudioField {
            theme: root.theme
            width: parent.width
            label: root.document ? "" : "Instructions"
            hint: root.document ? "" : "How it works: goals, steps, rules and the shape of its answers."
            multiline: true
            minLines: root.document ? 6 : 5
            maxLines: root.document ? 22 : 16
            textSize: root.document ? root.theme.typeControl : root.theme.textCaptionSize
            readOnly: root.readOnly
            placeholder: "What it should always or never do"
            value: String(root.definition.instructions || "")
            onCommitted: function(text) { root.model.set("instructions", text) }
        }
    }

    Column {
        width: parent.width
        spacing: root.document ? 0 : root.theme.px(2)

        Rectangle {
            width: parent.width
            height: 1
            color: root.theme.quietBorder
        }

        AgentDisclosure {
            theme: root.theme
            width: parent.width
            large: root.document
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
            large: root.document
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
            large: root.document
            visible: root.showPermissions
            title: "Skills"
            summary: root.skillsSummary

            AgentSkillsSection {
                theme: root.theme
                width: parent.width - root.theme.px(4)
                model: root.model
                readOnly: root.readOnly
            }
        }

        AgentDisclosure {
            theme: root.theme
            width: parent.width
            large: root.document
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
            large: root.document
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
