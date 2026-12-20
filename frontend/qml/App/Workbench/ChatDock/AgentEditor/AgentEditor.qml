import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import Archivist.Services 1.0
import "../../../Settings/AIProviders"
import "../../../Tutorials"

Popup {
    id: editorRoot

    required property var theme
    property bool editing: false
    property var editingAgent: ({})
    // Context Assembly v3 is opt-in per Agent; saved compilers stay as they are.
    readonly property string assemblyCompilerId: "context-assembly"
    readonly property int assemblyCompilerVersion: 3
    property bool originalAssembly: false
    property bool confirmingArchive: false
    property bool confirmingDelete: false
    // A short note in the footer (an export's file), cleared on the next open.
    property string noticeMessage: ""

    readonly property bool archived: editing
        && Boolean(editingAgent && editingAgent.archivedAt)
    readonly property bool builtIn: editing
        && Boolean(editingAgent && editingAgent.isBuiltIn)
    readonly property bool formEnabled: !AgentStore.mutating && !archived

    // Model section. The agent's generation provider and model; the
    // originals are kept so an unchanged model is not re-sent on update.
    property string generationProvider: "openai"
    property string generationModel: "gpt-6.1-terra"
    property string originalProvider: ""
    property string originalModel: ""
    readonly property bool isLocalProvider: generationProvider === "local"
    readonly property var providerModels: modelChoices(
        AISettings.modelRevision,
        generationProvider,
        generationModel
    )
    // Set when the provider has shut the chosen model down; the editor then
    // offers the provider's replacement.
    readonly property var modelRetirement: AISettings.modelRetirement(generationProvider, generationModel)
    readonly property bool modelRetired: Boolean(modelRetirement && modelRetirement.retired)

    // Models come and go, so the list is checked whenever it is shown.
    onAboutToShow: AISettings.refreshModelsIfStale(generationProvider, 60)

    parent: Overlay.overlay
    x: parent ? Math.round((parent.width - width) / 2) : 0
    y: parent ? Math.round((parent.height - height) / 2) : 0
    width: Math.min(820, parent ? parent.width - 48 : 820)
    height: Math.min(760, parent ? parent.height - 48 : 760)
    padding: 0
    modal: true
    focus: true
    closePolicy: AgentStore.mutating
        ? Popup.NoAutoClose
        : Popup.CloseOnEscape | Popup.CloseOnPressOutside

    enter: Transition {
        ParallelAnimation {
            NumberAnimation {
                property: "opacity"
                from: 0.0
                to: 1.0
                duration: editorRoot.theme.motionModalLaunch
                easing.type: Easing.OutCubic
            }

            SequentialAnimation {
                NumberAnimation {
                    property: "scale"
                    from: editorRoot.theme.modalSpawnScale
                    to: editorRoot.theme.modalOvershootScale
                    duration: editorRoot.theme.motionModalLaunch
                    easing.type: Easing.OutCubic
                }

                NumberAnimation {
                    property: "scale"
                    from: editorRoot.theme.modalOvershootScale
                    to: 1.0
                    duration: editorRoot.theme.motionModalSettle
                    easing.type: Easing.OutQuad
                }
            }
        }
    }

    exit: Transition {
        ParallelAnimation {
            NumberAnimation {
                property: "opacity"
                from: 1.0
                to: 0.0
                duration: editorRoot.theme.motionModalCloseKick
                    + editorRoot.theme.motionModalClose
                easing.type: Easing.InCubic
            }

            SequentialAnimation {
                NumberAnimation {
                    property: "scale"
                    from: 1.0
                    to: editorRoot.theme.modalOvershootScale
                    duration: editorRoot.theme.motionModalCloseKick
                    easing.type: Easing.OutQuad
                }

                NumberAnimation {
                    property: "scale"
                    from: editorRoot.theme.modalOvershootScale
                    to: editorRoot.theme.modalSpawnScale
                    duration: editorRoot.theme.motionModalClose
                    easing.type: Easing.InCubic
                }
            }
        }
    }

    Overlay.modal: Rectangle {
        color: "#aa090908"
        opacity: editorRoot.opacity
    }

    background: Rectangle {
        color: editorRoot.theme.surfaceBg
        border.width: 1
        border.color: editorRoot.theme.panelBorder
        radius: editorRoot.theme.radiusPanel
    }

    component EditorTextField: ColumnLayout {
        id: field

        required property var theme
        required property string label
        property alias text: control.text
        property alias echoMode: control.echoMode
        property string placeholderText: ""
        property int maximumLength: 32767

        function focusAndSelectAll() {
            control.forceActiveFocus()
            control.selectAll()
        }

        Layout.fillWidth: true
        spacing: 4

        Text {
            text: field.label
            color: field.theme.mutedText
            font.pixelSize: field.theme.textCaptionSize
            font.weight: Font.DemiBold
        }

        TextField {
            id: control

            Layout.fillWidth: true
            Layout.preferredHeight: 34
            enabled: field.enabled
            placeholderText: field.placeholderText
            placeholderTextColor: field.theme.composerPlaceholder
            color: field.theme.appText
            selectionColor: field.theme.messageSelectionBg
            selectedTextColor: field.theme.messageSelectionText
            font.pixelSize: field.theme.typeLabel
            leftPadding: 10
            rightPadding: 10
            maximumLength: field.maximumLength

            background: Rectangle {
                color: control.activeFocus ? "#211f1b" : field.theme.controlSurfaceBg
                border.width: 1
                border.color: control.activeFocus
                    ? "#5a4d8c"
                    : field.theme.quietBorder
                radius: 4
            }
        }
    }

    component EditorTextArea: ColumnLayout {
        id: field

        required property var theme
        required property string label
        property alias text: control.text
        property string placeholderText: ""
        property int editorHeight: 72

        Layout.fillWidth: true
        spacing: 4

        Text {
            text: field.label
            color: field.theme.mutedText
            font.pixelSize: field.theme.textCaptionSize
            font.weight: Font.DemiBold
        }

        TextArea {
            id: control

            Layout.fillWidth: true
            Layout.preferredHeight: field.editorHeight
            enabled: field.enabled
            placeholderText: field.placeholderText
            placeholderTextColor: field.theme.composerPlaceholder
            color: field.theme.appText
            selectionColor: field.theme.messageSelectionBg
            selectedTextColor: field.theme.messageSelectionText
            font.pixelSize: field.theme.typeLabel
            wrapMode: TextEdit.Wrap
            leftPadding: 10
            rightPadding: 10
            topPadding: 8
            bottomPadding: 8

            background: Rectangle {
                color: control.activeFocus ? "#211f1b" : field.theme.controlSurfaceBg
                border.width: 1
                border.color: control.activeFocus
                    ? "#5a4d8c"
                    : field.theme.quietBorder
                radius: 4
            }
        }
    }

    function stringValue(value) {
        return value === undefined || value === null ? "" : String(value)
    }

    function listText(value) {
        if (!value || value.length === undefined) {
            return ""
        }

        var items = []
        for (var index = 0; index < value.length; index += 1) {
            items.push(String(value[index]))
        }

        return items.join("\n")
    }

    function textList(value) {
        var lines = String(value || "").split("\n")
        var items = []

        for (var index = 0; index < lines.length; index += 1) {
            var item = lines[index].trim()
            if (item.length > 0) {
                items.push(item)
            }
        }

        return items
    }

    function nullableText(value) {
        var trimmed = String(value || "").trim()
        return trimmed.length > 0 ? trimmed : null
    }

    // The provider's discovered models, plus the agent's current model when
    // discovery has not seen it, so the picker always shows what is saved.
    function modelChoices(revision, provider, current) {
        var models = AISettings.models(provider)
        var choices = []
        var found = false

        for (var index = 0; index < models.length; index += 1) {
            var model = models[index]
            var id = String(model.modelId)
            found = found || id === current
            choices.push({
                modelId: id,
                label: model.displayName && String(model.displayName) !== id
                    ? String(model.displayName) + "  ·  " + id
                    : id
            })
        }

        if (!found && current.length > 0) {
            var retired = AISettings.modelRetirement(provider, current)
            choices.unshift({
                modelId: current,
                label: current + (retired && retired.retired ? "  ·  retired" : "  ·  not found")
            })
        }

        return choices
    }

    function modelIndex(choices, modelId) {
        for (var index = 0; index < choices.length; index += 1) {
            if (choices[index].modelId === modelId) {
                return index
            }
        }

        return -1
    }

    function providerIndex(provider) {
        var providers = AISettings.providers
        for (var index = 0; index < providers.length; index += 1) {
            if (String(providers[index].id) === provider) {
                return index
            }
        }

        return 0
    }

    function selectProvider(provider) {
        if (provider === generationProvider) {
            return
        }

        generationProvider = provider
        generationModel = provider === originalProvider ? originalModel : ""
        var models = AISettings.models(provider)

        if (generationModel.length === 0 && models.length > 0) {
            generationModel = String(models[0].modelId)
        }

        if (models.length === 0 || provider === "local") {
            AISettings.refreshModels(provider)
        }
    }

    function savedCompiler() {
        var context = editingAgent.context || ({})
        return context.compiler || ({})
    }

    function isAssembly(compiler) {
        return String(compiler.id || "") === assemblyCompilerId
            && Number(compiler.version || 0) === assemblyCompilerVersion
    }

    function classicCompilerLabel() {
        var compiler = savedCompiler()

        if (!editing || isAssembly(compiler) || String(compiler.id || "").length === 0) {
            return "Classic (Recent History v1)"
        }

        return "Classic (" + String(compiler.id) + " v" + String(compiler.version || 1) + ")"
    }

    function loadContext() {
        originalAssembly = editing && isAssembly(savedCompiler())
        contextVersionField.currentIndex = originalAssembly ? 1 : 0
    }

    // Only sent when the choice changed, so an Agent's saved compiler and
    // its settings are never rewritten by an ordinary edit.
    function contextPayload() {
        var saved = (editingAgent.context || ({})).config || ({})
        var config = {
            totalTokens: Number(saved.totalTokens || 32000),
            responseTokenReserve: Number(saved.responseTokenReserve || 4000)
        }

        if (contextVersionField.currentIndex === 1) {
            return {
                compiler: { id: assemblyCompilerId, version: assemblyCompilerVersion },
                config: config
            }
        }

        return {
            compiler: { id: "recent-history", version: 1 },
            config: config
        }
    }

    function loadGeneration(generation) {
        var value = generation || ({})
        generationProvider = stringValue(value.provider) || "openai"
        generationModel = stringValue(value.model) || (generationProvider === "openai" ? "gpt-6.1-terra" : "")
        originalProvider = editing ? generationProvider : ""
        originalModel = editing ? generationModel : ""
        if (agentConnectionPanel) {
            agentConnectionPanel.resetTransient()
        }
        AISettings.reload()
    }

    function generationPayload() {
        return {
            provider: generationProvider,
            model: generationModel
        }
    }

    function resetConfirmations() {
        confirmingArchive = false
        confirmingDelete = false
        noticeMessage = ""
    }

    function resetFields() {
        nameField.text = ""
        descriptionField.text = ""
        jobTitleField.text = ""
        personalityField.text = ""
        temperamentField.text = ""
        voiceField.text = ""
        backstoryField.text = ""
        missionField.text = ""
        doctrineField.text = ""
        expertiseField.text = ""
        responsibilitiesField.text = ""
        successCriteriaField.text = ""
        limitationsField.text = ""
        responseStyleField.text = ""
        verbosityField.currentIndex = 1
        formattingRulesField.text = ""
        codePreferencesField.text = ""
        citationField.text = ""
        followUpField.text = ""
        systemInstructionsField.text = ""
    }

    function openForCreate() {
        AgentStore.clearError()
        editing = false
        editingAgent = ({})
        resetConfirmations()
        resetFields()
        loadGeneration(null)
        loadContext()
        policySection.load(null)
        nameField.text = "New Agent"
        open()
        Qt.callLater(function() {
            nameField.focusAndSelectAll()
        })
    }

    // The editable fields from an Agent (or a draft shaped like one).
    function fillFields(agent) {
        var identity = agent.identity || ({})
        var profession = agent.profession || ({})
        var output = agent.outputContract || ({})

        nameField.text = stringValue(agent.name)
        descriptionField.text = stringValue(agent.description)
        jobTitleField.text = stringValue(profession.jobTitle)
        personalityField.text = stringValue(identity.personality)
        temperamentField.text = stringValue(identity.temperament)
        voiceField.text = stringValue(identity.voice)
        backstoryField.text = stringValue(identity.backstory)
        missionField.text = stringValue(profession.mission)
        doctrineField.text = stringValue(agent.doctrine)
        expertiseField.text = listText(profession.expertise)
        responsibilitiesField.text = listText(profession.responsibilities)
        successCriteriaField.text = listText(profession.successCriteria)
        limitationsField.text = listText(profession.limitations)
        responseStyleField.text = stringValue(output.responseStyle)

        var verbosity = stringValue(output.verbosity || "balanced")
        verbosityField.currentIndex = Math.max(
            0,
            ["concise", "balanced", "detailed"].indexOf(verbosity)
        )

        formattingRulesField.text = listText(output.formattingRules)
        codePreferencesField.text = listText(output.codeOutputPreferences)
        citationField.text = stringValue(output.citationRequirements)
        followUpField.text = stringValue(output.followUpBehavior)
        systemInstructionsField.text = stringValue(agent.systemInstructions)
        policySection.load(agent.policy)
    }

    function openForEdit(agent) {
        AgentStore.clearError()
        editing = true
        editingAgent = agent || ({})
        resetConfirmations()
        fillFields(editingAgent)
        loadGeneration(editingAgent.generation)
        loadContext()
        AgentStore.loadVersions(String(editingAgent.id || ""))

        open()
    }

    // An Agent Archivist drafted in chat: a new Agent, filled in, that
    // exists only once the person clicks Create Agent.
    function openForDraft(draft) {
        AgentStore.clearError()
        editing = false
        editingAgent = ({})
        resetConfirmations()
        resetFields()
        fillFields(draft || ({}))
        loadGeneration((draft || ({})).generation || null)
        loadContext()
        noticeMessage = "Drafted by Archivist. Nothing is saved until you click Create Agent."
        open()
    }

    function createPayload() {
        var input = {
            name: nameField.text.trim()
        }

        if (descriptionField.text.trim().length > 0) {
            input.description = descriptionField.text.trim()
        }

        var identity = ({})
        if (personalityField.text.trim().length > 0) {
            identity.personality = personalityField.text.trim()
        }
        if (temperamentField.text.trim().length > 0) {
            identity.temperament = temperamentField.text.trim()
        }
        if (voiceField.text.trim().length > 0) {
            identity.voice = voiceField.text.trim()
        }
        if (backstoryField.text.trim().length > 0) {
            identity.backstory = backstoryField.text.trim()
        }
        if (Object.keys(identity).length > 0) {
            input.identity = identity
        }

        var profession = ({})
        if (jobTitleField.text.trim().length > 0) {
            profession.jobTitle = jobTitleField.text.trim()
        }
        if (missionField.text.trim().length > 0) {
            profession.mission = missionField.text.trim()
        }

        var expertise = textList(expertiseField.text)
        var responsibilities = textList(responsibilitiesField.text)
        var successCriteria = textList(successCriteriaField.text)
        var limitations = textList(limitationsField.text)

        if (expertise.length > 0) {
            profession.expertise = expertise
        }
        if (responsibilities.length > 0) {
            profession.responsibilities = responsibilities
        }
        if (successCriteria.length > 0) {
            profession.successCriteria = successCriteria
        }
        if (limitations.length > 0) {
            profession.limitations = limitations
        }
        if (Object.keys(profession).length > 0) {
            input.profession = profession
        }

        if (doctrineField.text.trim().length > 0) {
            input.doctrine = doctrineField.text.trim()
        }

        var output = ({})
        if (responseStyleField.text.trim().length > 0) {
            output.responseStyle = responseStyleField.text.trim()
        }

        var selectedVerbosity = String(verbosityField.currentText || "balanced")
        if (selectedVerbosity !== "balanced") {
            output.verbosity = selectedVerbosity
        }

        var formattingRules = textList(formattingRulesField.text)
        var codePreferences = textList(codePreferencesField.text)

        if (formattingRules.length > 0) {
            output.formattingRules = formattingRules
        }
        if (codePreferences.length > 0) {
            output.codeOutputPreferences = codePreferences
        }
        if (citationField.text.trim().length > 0) {
            output.citationRequirements = citationField.text.trim()
        }
        if (followUpField.text.trim().length > 0) {
            output.followUpBehavior = followUpField.text.trim()
        }
        if (Object.keys(output).length > 0) {
            input.outputContract = output
        }

        if (systemInstructionsField.text.trim().length > 0) {
            input.systemInstructions = systemInstructionsField.text.trim()
        }

        input.generation = generationPayload()

        if (contextVersionField.currentIndex === 1) {
            input.context = contextPayload()
        }

        input.policy = policySection.payload()

        return input
    }

    function updatePayload() {
        var input = {
            name: nameField.text.trim(),
            description: nullableText(descriptionField.text),
            identity: {
                personality: nullableText(personalityField.text),
                temperament: nullableText(temperamentField.text),
                voice: nullableText(voiceField.text),
                backstory: nullableText(backstoryField.text)
            },
            profession: {
                jobTitle: nullableText(jobTitleField.text),
                mission: nullableText(missionField.text),
                expertise: textList(expertiseField.text),
                responsibilities: textList(responsibilitiesField.text),
                successCriteria: textList(successCriteriaField.text),
                limitations: textList(limitationsField.text)
            },
            doctrine: nullableText(doctrineField.text),
            outputContract: {
                responseStyle: nullableText(responseStyleField.text),
                verbosity: String(verbosityField.currentText || "balanced"),
                formattingRules: textList(formattingRulesField.text),
                codeOutputPreferences: textList(codePreferencesField.text),
                citationRequirements: nullableText(citationField.text),
                followUpBehavior: nullableText(followUpField.text)
            },
            systemInstructions: nullableText(systemInstructionsField.text),
            policy: policySection.payload()
        }

        if (generationProvider !== originalProvider || generationModel !== originalModel) {
            input.generation = generationPayload()
        }

        if ((contextVersionField.currentIndex === 1) !== originalAssembly) {
            input.context = contextPayload()
        }

        return input
    }

    function save() {
        if (
            AgentStore.mutating
            || archived
            || nameField.text.trim().length === 0
            || generationModel.length === 0
        ) {
            return
        }

        if (editing) {
            AgentStore.updateAgent(String(editingAgent.id), updatePayload())
            return
        }

        AgentStore.createAgent(createPayload())
    }

    function exportCurrent() {
        if (!editing || AgentStore.mutating) {
            return
        }

        resetConfirmations()
        var suggested = AgentStore.suggestedExportFile(String(editingAgent.name || ""))
        exportDialog.currentFolder = suggested.folder
        exportDialog.currentFile = suggested.file
        exportDialog.open()
    }

    function duplicateCurrent() {
        if (!editing || AgentStore.mutating) {
            return
        }

        resetConfirmations()
        AgentStore.duplicateAgent(String(editingAgent.id))
    }

    function archiveCurrent() {
        if (!editing || archived || builtIn || AgentStore.mutating) {
            return
        }

        if (!confirmingArchive) {
            confirmingArchive = true
            confirmingDelete = false
            return
        }

        AgentStore.archiveAgent(String(editingAgent.id))
    }

    function restoreCurrent() {
        if (!editing || !archived || AgentStore.mutating) {
            return
        }

        resetConfirmations()
        AgentStore.restoreAgent(String(editingAgent.id))
    }

    function deleteCurrent() {
        if (!editing || !archived || builtIn || AgentStore.mutating) {
            return
        }

        if (!confirmingDelete) {
            confirmingDelete = true
            confirmingArchive = false
            return
        }

        AgentStore.deleteAgent(String(editingAgent.id))
    }

    Connections {
        target: AISettings

        // A provider picked before its models were loaded gets the first one.
        function onModelsChanged() {
            if (editorRoot.visible && editorRoot.generationModel.length === 0) {
                var models = AISettings.models(editorRoot.generationProvider)
                if (models.length > 0) {
                    editorRoot.generationModel = String(models[0].modelId)
                }
            }
        }
    }

    Connections {
        target: AgentStore

        function onAgentCreated(agent) {
            if (editorRoot.visible && !editorRoot.editing) {
                editorRoot.close()
            }
        }

        function onAgentExported(agentId, path) {
            if (editorRoot.visible && String(agentId) === String(editorRoot.editingAgent.id)) {
                editorRoot.noticeMessage = "Exported to " + path
            }
        }

        function onAgentImported(agent) {
            if (editorRoot.visible && !editorRoot.editing) {
                editorRoot.openForEdit(agent)
            }
        }

        function onAgentUpdated(agent) {
            if (
                editorRoot.visible
                && editorRoot.editing
                && String(agent.id) === String(editorRoot.editingAgent.id)
            ) {
                editorRoot.close()
            }
        }

        function onAgentDuplicated(agent) {
            if (editorRoot.visible && editorRoot.editing) {
                editorRoot.openForEdit(agent)
            }
        }

        function onAgentArchived(agent) {
            if (
                editorRoot.visible
                && String(agent.id) === String(editorRoot.editingAgent.id)
            ) {
                editorRoot.close()
            }
        }

        function onAgentRestored(agent) {
            if (
                editorRoot.visible
                && String(agent.id) === String(editorRoot.editingAgent.id)
            ) {
                editorRoot.close()
            }
        }

        function onAgentDeleted(agentId, reassignedChatCount) {
            if (
                editorRoot.visible
                && String(agentId) === String(editorRoot.editingAgent.id)
            ) {
                editorRoot.close()
            }
        }
    }

    contentItem: ColumnLayout {
        spacing: 0

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 66
            color: "#1a1916"

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 1
                color: editorRoot.theme.quietBorder
            }

            Column {
                anchors.left: parent.left
                anchors.leftMargin: 18
                anchors.right: lifecycleActions.left
                anchors.rightMargin: 12
                anchors.verticalCenter: parent.verticalCenter
                spacing: 3

                Text {
                    text: editorRoot.archived
                        ? "ARCHIVED AGENT"
                        : editorRoot.editing
                            ? "EDIT AGENT"
                            : "CREATE AGENT"
                    color: editorRoot.archived
                        ? editorRoot.theme.warning
                        : editorRoot.theme.accentBright
                    font.pixelSize: editorRoot.theme.textCaptionSize
                    font.weight: Font.Bold
                    font.letterSpacing: 0.8
                }

                Text {
                    width: parent.width
                    text: editorRoot.editing
                        ? stringValue(editorRoot.editingAgent.name)
                        : "New Agent"
                    color: editorRoot.theme.appText
                    font.family: editorRoot.theme.titleFontFamily
                    font.pixelSize: editorRoot.theme.typeTitle
                    font.weight: Font.DemiBold
                    elide: Text.ElideRight
                }
            }

            Row {
                id: lifecycleActions

                anchors.right: closeButton.left
                anchors.rightMargin: 8
                anchors.verticalCenter: parent.verticalCenter
                spacing: 6

                Button {
                    width: 72
                    height: 30
                    visible: !editorRoot.editing
                    text: "Import…"
                    enabled: !AgentStore.mutating
                    hoverEnabled: true
                    onClicked: importDialog.open()

                    TutorialTarget { targetId: "agentEditor.import" }

                    ToolTip.visible: hovered
                    ToolTip.delay: 600
                    ToolTip.text: "Create an Agent from an exported file"

                    contentItem: Text {
                        text: parent.text
                        color: parent.enabled
                            ? editorRoot.theme.appText
                            : editorRoot.theme.mutedText
                        font.pixelSize: editorRoot.theme.textCaptionSize
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }

                    background: Rectangle {
                        color: parent.hovered
                            ? editorRoot.theme.hoverBg
                            : editorRoot.theme.controlSurfaceBg
                        border.width: 1
                        border.color: editorRoot.theme.quietBorder
                        radius: 4
                    }
                }

                Button {
                    width: 72
                    height: 30
                    visible: editorRoot.editing
                    text: "Export…"
                    enabled: !AgentStore.mutating
                    hoverEnabled: true
                    onClicked: editorRoot.exportCurrent()

                    TutorialTarget { targetId: "agentEditor.export" }

                    ToolTip.visible: hovered
                    ToolTip.delay: 600
                    ToolTip.text: "Save this Agent's definition to a file (no chats, keys or paths)"

                    contentItem: Text {
                        text: parent.text
                        color: parent.enabled
                            ? editorRoot.theme.appText
                            : editorRoot.theme.mutedText
                        font.pixelSize: editorRoot.theme.textCaptionSize
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }

                    background: Rectangle {
                        color: parent.hovered
                            ? editorRoot.theme.hoverBg
                            : editorRoot.theme.controlSurfaceBg
                        border.width: 1
                        border.color: editorRoot.theme.quietBorder
                        radius: 4
                    }
                }

                Button {
                    width: 72
                    height: 30
                    visible: editorRoot.editing && !editorRoot.archived
                    text: AgentStore.mutating ? "Working…" : "Duplicate"
                    enabled: !AgentStore.mutating
                    hoverEnabled: true
                    onClicked: editorRoot.duplicateCurrent()

                    contentItem: Text {
                        text: parent.text
                        color: parent.enabled
                            ? editorRoot.theme.appText
                            : editorRoot.theme.mutedText
                        font.pixelSize: editorRoot.theme.textCaptionSize
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }

                    background: Rectangle {
                        color: parent.hovered
                            ? editorRoot.theme.hoverBg
                            : editorRoot.theme.controlSurfaceBg
                        border.width: 1
                        border.color: editorRoot.theme.quietBorder
                        radius: 4
                    }
                }

                Button {
                    width: editorRoot.confirmingArchive ? 110 : 72
                    height: 30
                    visible: editorRoot.editing
                        && !editorRoot.archived
                        && !editorRoot.builtIn
                    text: AgentStore.mutating
                        ? "Working…"
                        : editorRoot.confirmingArchive
                            ? "Confirm Archive"
                            : "Archive"
                    enabled: !AgentStore.mutating
                    hoverEnabled: true
                    onClicked: editorRoot.archiveCurrent()

                    contentItem: Text {
                        text: parent.text
                        color: editorRoot.confirmingArchive
                            ? editorRoot.theme.warning
                            : editorRoot.theme.appText
                        font.pixelSize: editorRoot.theme.textCaptionSize
                        font.weight: editorRoot.confirmingArchive ? Font.DemiBold : Font.Normal
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }

                    background: Rectangle {
                        color: parent.hovered
                            ? editorRoot.theme.hoverBg
                            : editorRoot.theme.controlSurfaceBg
                        border.width: 1
                        border.color: editorRoot.confirmingArchive
                            ? editorRoot.theme.warning
                            : editorRoot.theme.quietBorder
                        radius: 4
                    }
                }

                Button {
                    width: 72
                    height: 30
                    visible: editorRoot.editing && editorRoot.archived
                    text: AgentStore.mutating ? "Working…" : "Restore"
                    enabled: !AgentStore.mutating
                    hoverEnabled: true
                    onClicked: editorRoot.restoreCurrent()

                    contentItem: Text {
                        text: parent.text
                        color: editorRoot.theme.appText
                        font.pixelSize: editorRoot.theme.textCaptionSize
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }

                    background: Rectangle {
                        color: parent.hovered
                            ? editorRoot.theme.hoverBg
                            : editorRoot.theme.controlSurfaceBg
                        border.width: 1
                        border.color: editorRoot.theme.quietBorder
                        radius: 4
                    }
                }

                Button {
                    width: editorRoot.confirmingDelete ? 104 : 66
                    height: 30
                    visible: editorRoot.editing
                        && editorRoot.archived
                        && !editorRoot.builtIn
                    text: AgentStore.mutating
                        ? "Working…"
                        : editorRoot.confirmingDelete
                            ? "Confirm Delete"
                            : "Delete"
                    enabled: !AgentStore.mutating
                    hoverEnabled: true
                    onClicked: editorRoot.deleteCurrent()

                    contentItem: Text {
                        text: parent.text
                        color: editorRoot.theme.danger
                        font.pixelSize: editorRoot.theme.textCaptionSize
                        font.weight: editorRoot.confirmingDelete ? Font.DemiBold : Font.Normal
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }

                    background: Rectangle {
                        color: parent.hovered
                            ? "#2b1b1b"
                            : editorRoot.theme.controlSurfaceBg
                        border.width: 1
                        border.color: editorRoot.confirmingDelete
                            ? editorRoot.theme.danger
                            : editorRoot.theme.quietBorder
                        radius: 4
                    }
                }
            }

            Button {
                id: closeButton

                anchors.right: parent.right
                anchors.rightMargin: 12
                anchors.verticalCenter: parent.verticalCenter
                width: 32
                height: 32
                text: "×"
                enabled: !AgentStore.mutating
                hoverEnabled: true
                padding: 0
                onClicked: editorRoot.close()

                contentItem: Text {
                    text: parent.text
                    color: parent.hovered
                        ? editorRoot.theme.appText
                        : editorRoot.theme.mutedText
                    font.pixelSize: editorRoot.theme.typeTitle
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }

                background: Rectangle {
                    color: parent.hovered ? editorRoot.theme.hoverBg : "transparent"
                    radius: 4
                }
            }
        }

        ScrollView {
            id: editorScroll

            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: availableWidth
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

            ColumnLayout {
                width: editorScroll.availableWidth
                spacing: 12

                Item {
                    Layout.preferredHeight: 4
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.leftMargin: 14
                    Layout.rightMargin: 14
                    implicitHeight: identitySection.implicitHeight + 24
                    color: editorRoot.theme.controlSurfaceBg
                    border.width: 1
                    border.color: editorRoot.theme.quietBorder
                    radius: 6

                    ColumnLayout {
                        id: identitySection

                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 12
                        spacing: 10

                        Text {
                            text: "IDENTITY"
                            color: editorRoot.theme.accentBright
                            font.pixelSize: editorRoot.theme.textCaptionSize
                            font.weight: Font.Bold
                            font.letterSpacing: 0.7
                        }

                        GridLayout {
                            Layout.fillWidth: true
                            columns: 2
                            columnSpacing: 12
                            rowSpacing: 10

                            EditorTextField {
                                id: nameField
                                theme: editorRoot.theme
                                label: "Name"
                                maximumLength: 120
                                enabled: editorRoot.formEnabled
                            }

                            EditorTextField {
                                id: jobTitleField
                                theme: editorRoot.theme
                                label: "Professional title"
                                enabled: editorRoot.formEnabled
                            }

                            EditorTextArea {
                                id: descriptionField
                                theme: editorRoot.theme
                                label: "Description"
                                enabled: editorRoot.formEnabled
                            }

                            EditorTextArea {
                                id: personalityField
                                theme: editorRoot.theme
                                label: "Personality"
                                enabled: editorRoot.formEnabled
                            }

                            EditorTextArea {
                                id: temperamentField
                                theme: editorRoot.theme
                                label: "Temperament"
                                enabled: editorRoot.formEnabled
                            }

                            EditorTextArea {
                                id: voiceField
                                theme: editorRoot.theme
                                label: "Voice"
                                enabled: editorRoot.formEnabled
                            }

                            EditorTextArea {
                                id: backstoryField
                                theme: editorRoot.theme
                                label: "Backstory"
                                editorHeight: 88
                                enabled: editorRoot.formEnabled
                            }
                        }
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.leftMargin: 14
                    Layout.rightMargin: 14
                    implicitHeight: professionSection.implicitHeight + 24
                    color: editorRoot.theme.controlSurfaceBg
                    border.width: 1
                    border.color: editorRoot.theme.quietBorder
                    radius: 6

                    ColumnLayout {
                        id: professionSection

                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 12
                        spacing: 10

                        Text {
                            text: "PROFESSION AND DOCTRINE"
                            color: editorRoot.theme.accentBright
                            font.pixelSize: editorRoot.theme.textCaptionSize
                            font.weight: Font.Bold
                            font.letterSpacing: 0.7
                        }

                        EditorTextArea {
                            id: missionField
                            theme: editorRoot.theme
                            label: "Mission"
                            editorHeight: 82
                            enabled: editorRoot.formEnabled
                        }

                        EditorTextArea {
                            id: doctrineField
                            theme: editorRoot.theme
                            label: "Working doctrine"
                            editorHeight: 110
                            enabled: editorRoot.formEnabled
                        }

                        GridLayout {
                            Layout.fillWidth: true
                            columns: 2
                            columnSpacing: 12
                            rowSpacing: 10

                            EditorTextArea {
                                id: expertiseField
                                theme: editorRoot.theme
                                label: "Expertise — one item per line"
                                editorHeight: 96
                                enabled: editorRoot.formEnabled
                            }

                            EditorTextArea {
                                id: responsibilitiesField
                                theme: editorRoot.theme
                                label: "Responsibilities — one item per line"
                                editorHeight: 96
                                enabled: editorRoot.formEnabled
                            }

                            EditorTextArea {
                                id: successCriteriaField
                                theme: editorRoot.theme
                                label: "Success criteria — one item per line"
                                editorHeight: 96
                                enabled: editorRoot.formEnabled
                            }

                            EditorTextArea {
                                id: limitationsField
                                theme: editorRoot.theme
                                label: "Limitations — one item per line"
                                editorHeight: 96
                                enabled: editorRoot.formEnabled
                            }
                        }
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.leftMargin: 14
                    Layout.rightMargin: 14
                    implicitHeight: outputSection.implicitHeight + 24
                    color: editorRoot.theme.controlSurfaceBg
                    border.width: 1
                    border.color: editorRoot.theme.quietBorder
                    radius: 6

                    ColumnLayout {
                        id: outputSection

                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 12
                        spacing: 10

                        Text {
                            text: "OUTPUT CONTRACT"
                            color: editorRoot.theme.accentBright
                            font.pixelSize: editorRoot.theme.textCaptionSize
                            font.weight: Font.Bold
                            font.letterSpacing: 0.7
                        }

                        GridLayout {
                            Layout.fillWidth: true
                            columns: 2
                            columnSpacing: 12
                            rowSpacing: 10

                            EditorTextArea {
                                id: responseStyleField
                                theme: editorRoot.theme
                                label: "Response style"
                                enabled: editorRoot.formEnabled
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 4

                                Text {
                                    text: "Verbosity"
                                    color: editorRoot.theme.mutedText
                                    font.pixelSize: editorRoot.theme.textCaptionSize
                                    font.weight: Font.DemiBold
                                }

                                ComboBox {
                                    id: verbosityField

                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 34
                                    enabled: editorRoot.formEnabled
                                    model: ["concise", "balanced", "detailed"]
                                    currentIndex: 1

                                    contentItem: Text {
                                        leftPadding: 10
                                        text: parent.displayText
                                        color: editorRoot.theme.appText
                                        font.pixelSize: editorRoot.theme.typeLabel
                                        verticalAlignment: Text.AlignVCenter
                                    }

                                    background: Rectangle {
                                        color: editorRoot.theme.controlSurfaceBg
                                        border.width: 1
                                        border.color: parent.activeFocus
                                            ? "#5a4d8c"
                                            : editorRoot.theme.quietBorder
                                        radius: 4
                                    }
                                }
                            }

                            EditorTextArea {
                                id: formattingRulesField
                                theme: editorRoot.theme
                                label: "Formatting rules — one item per line"
                                editorHeight: 96
                                enabled: editorRoot.formEnabled
                            }

                            EditorTextArea {
                                id: codePreferencesField
                                theme: editorRoot.theme
                                label: "Code preferences — one item per line"
                                editorHeight: 96
                                enabled: editorRoot.formEnabled
                            }

                            EditorTextArea {
                                id: citationField
                                theme: editorRoot.theme
                                label: "Citation requirements"
                                enabled: editorRoot.formEnabled
                            }

                            EditorTextArea {
                                id: followUpField
                                theme: editorRoot.theme
                                label: "Follow-up behavior"
                                enabled: editorRoot.formEnabled
                            }
                        }
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.leftMargin: 14
                    Layout.rightMargin: 14
                    implicitHeight: modelSection.implicitHeight + 24
                    color: editorRoot.theme.controlSurfaceBg
                    border.width: 1
                    border.color: editorRoot.theme.quietBorder
                    radius: 6

                    ColumnLayout {
                        id: modelSection

                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 12
                        spacing: 10

                        Text {
                            text: "MODEL"
                            color: editorRoot.theme.accentBright
                            font.pixelSize: editorRoot.theme.textCaptionSize
                            font.weight: Font.Bold
                            font.letterSpacing: 0.7
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 12

                            ColumnLayout {
                                Layout.preferredWidth: 200
                                spacing: 4

                                Text {
                                    text: "Provider"
                                    color: editorRoot.theme.mutedText
                                    font.pixelSize: editorRoot.theme.textCaptionSize
                                    font.weight: Font.DemiBold
                                }

                                ComboBox {
                                    id: providerField

                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 34
                                    enabled: editorRoot.formEnabled
                                    model: AISettings.providers
                                    textRole: "label"
                                    valueRole: "id"
                                    currentIndex: editorRoot.providerIndex(editorRoot.generationProvider)
                                    onActivated: function(index) {
                                        editorRoot.selectProvider(String(AISettings.providers[index].id))
                                        currentIndex = Qt.binding(function() {
                                            return editorRoot.providerIndex(editorRoot.generationProvider)
                                        })
                                    }

                                    contentItem: Text {
                                        leftPadding: 10
                                        text: parent.displayText
                                        color: editorRoot.theme.appText
                                        font.pixelSize: editorRoot.theme.typeLabel
                                        verticalAlignment: Text.AlignVCenter
                                        elide: Text.ElideRight
                                    }

                                    background: Rectangle {
                                        color: editorRoot.theme.controlSurfaceBg
                                        border.width: 1
                                        border.color: parent.activeFocus
                                            ? "#5a4d8c"
                                            : editorRoot.theme.quietBorder
                                        radius: 4
                                    }
                                }
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 4

                                Text {
                                    text: "Model"
                                    color: editorRoot.theme.mutedText
                                    font.pixelSize: editorRoot.theme.textCaptionSize
                                    font.weight: Font.DemiBold
                                }

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 8

                                    ComboBox {
                                        id: modelField

                                        Layout.fillWidth: true
                                        Layout.preferredHeight: 34
                                        enabled: editorRoot.formEnabled && editorRoot.providerModels.length > 0
                                        model: editorRoot.providerModels
                                        textRole: "label"
                                        displayText: editorRoot.providerModels.length > 0
                                            ? currentText
                                            : (AISettings.busy ? "Loading models…" : "No models found")
                                        currentIndex: editorRoot.modelIndex(editorRoot.providerModels, editorRoot.generationModel)
                                        onActivated: function(index) {
                                            editorRoot.generationModel = String(editorRoot.providerModels[index].modelId)
                                            currentIndex = Qt.binding(function() {
                                                return editorRoot.modelIndex(editorRoot.providerModels, editorRoot.generationModel)
                                            })
                                        }

                                        contentItem: Text {
                                            leftPadding: 10
                                            text: parent.displayText
                                            color: editorRoot.theme.appText
                                            font.pixelSize: editorRoot.theme.typeLabel
                                            verticalAlignment: Text.AlignVCenter
                                            elide: Text.ElideRight
                                        }

                                        background: Rectangle {
                                            color: editorRoot.theme.controlSurfaceBg
                                            border.width: 1
                                            border.color: parent.activeFocus
                                                ? "#5a4d8c"
                                                : editorRoot.theme.quietBorder
                                            radius: 4
                                        }
                                    }

                                    Button {
                                        Layout.preferredHeight: 34
                                        text: AISettings.busy ? "Loading…" : "Refresh"
                                        enabled: editorRoot.formEnabled && !AISettings.busy
                                        onClicked: AISettings.refreshModels(editorRoot.generationProvider)
                                    }

                                    Connections {
                                        target: modelField.popup

                                        function onAboutToShow() {
                                            AISettings.refreshModelsIfStale(editorRoot.generationProvider, 60)
                                        }
                                    }
                                }

                                // A retired model: say so, and offer the
                                // provider's replacement in one click.
                                RowLayout {
                                    objectName: "agentEditorRetiredModel"
                                    Layout.fillWidth: true
                                    Layout.topMargin: 2
                                    visible: editorRoot.modelRetired
                                    spacing: 8

                                    Text {
                                        Layout.fillWidth: true
                                        text: editorRoot.modelRetired ? String(editorRoot.modelRetirement.notice) : ""
                                        color: editorRoot.theme.warning
                                        font.pixelSize: editorRoot.theme.textCaptionSize
                                        wrapMode: Text.WordWrap
                                    }

                                    Button {
                                        objectName: "agentEditorUseReplacement"
                                        Layout.preferredHeight: 28
                                        text: editorRoot.modelRetired
                                            ? "Use " + String(editorRoot.modelRetirement.replacement)
                                            : ""
                                        enabled: editorRoot.formEnabled
                                        onClicked: editorRoot.generationModel = String(editorRoot.modelRetirement.replacement)
                                    }
                                }
                            }
                        }

                        // The connection for this agent's provider: the same panel
                        // as Settings > AI Providers, so a key is checked before it
                        // is kept wherever it is entered.
                        AIConnectionPanel {
                            id: agentConnectionPanel

                            Layout.fillWidth: true
                            theme: editorRoot.theme
                            provider: editorRoot.generationProvider
                            showProviderTabs: false
                            compact: true
                            enabled: editorRoot.formEnabled
                        }
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.leftMargin: 14
                    Layout.rightMargin: 14
                    implicitHeight: instructionSection.implicitHeight + 24
                    color: editorRoot.theme.controlSurfaceBg
                    border.width: 1
                    border.color: editorRoot.theme.quietBorder
                    radius: 6

                    ColumnLayout {
                        id: instructionSection

                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 12
                        spacing: 10

                        Text {
                            text: "SYSTEM INSTRUCTIONS"
                            color: editorRoot.theme.accentBright
                            font.pixelSize: editorRoot.theme.textCaptionSize
                            font.weight: Font.Bold
                            font.letterSpacing: 0.7
                        }

                        EditorTextArea {
                            id: systemInstructionsField
                            theme: editorRoot.theme
                            label: "Explicit instructions applied after the structured profile"
                            editorHeight: 150
                            enabled: editorRoot.formEnabled
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 4

                            Text {
                                text: "Context"
                                color: editorRoot.theme.mutedText
                                font.pixelSize: editorRoot.theme.typeCaption
                                font.weight: Font.DemiBold
                            }

                            ComboBox {
                                id: contextVersionField

                                Layout.fillWidth: true
                                Layout.preferredHeight: 34
                                enabled: editorRoot.formEnabled
                                model: [editorRoot.classicCompilerLabel(), "Context Assembly v3"]
                                currentIndex: 0

                                contentItem: Text {
                                    leftPadding: 10
                                    text: parent.displayText
                                    color: editorRoot.theme.appText
                                    font.pixelSize: editorRoot.theme.typeLabel
                                    verticalAlignment: Text.AlignVCenter
                                }

                                background: Rectangle {
                                    color: editorRoot.theme.controlSurfaceBg
                                    border.width: 1
                                    border.color: parent.activeFocus
                                        ? "#5a4d8c"
                                        : editorRoot.theme.quietBorder
                                    radius: 4
                                }
                            }
                        }

                        Text {
                            Layout.fillWidth: true
                            text: editorRoot.archived
                                ? "Archived Agent profiles are read-only until restored."
                                : contextVersionField.currentIndex === 1
                                    ? "Context Assembly v3 budgets the whole request and sends files and excerpts as quoted reference material."
                                    : editorRoot.editing
                                        ? "Context Compiler settings are preserved unchanged."
                                        : "New Agents use the default Context Compiler settings."
                            color: editorRoot.theme.mutedText
                            font.pixelSize: editorRoot.theme.textCaptionSize
                            wrapMode: Text.Wrap
                            opacity: 0.75
                        }
                    }
                }

                AgentPolicySection {
                    id: policySection

                    theme: editorRoot.theme
                    formEnabled: editorRoot.formEnabled
                    paidProvider: !editorRoot.isLocalProvider
                }

                AgentPlaygroundSection {
                    visible: editorRoot.editing && !editorRoot.archived
                    theme: editorRoot.theme
                    agentId: editorRoot.editing ? String(editorRoot.editingAgent.id || "") : ""
                    formEnabled: editorRoot.formEnabled
                }

                AgentVersionsSection {
                    visible: editorRoot.editing
                    theme: editorRoot.theme
                    agentId: editorRoot.editing ? String(editorRoot.editingAgent.id || "") : ""
                }

                Item {
                    Layout.preferredHeight: 4
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 58
            color: "#171613"

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                height: 1
                color: editorRoot.theme.quietBorder
            }

            Text {
                anchors.left: parent.left
                anchors.leftMargin: 16
                anchors.verticalCenter: parent.verticalCenter
                width: parent.width - 240
                visible: AgentStore.errorMessage.length > 0 || editorRoot.noticeMessage.length > 0
                text: AgentStore.errorMessage.length > 0 ? AgentStore.errorMessage : editorRoot.noticeMessage
                color: AgentStore.errorMessage.length > 0 ? editorRoot.theme.danger : editorRoot.theme.mutedText
                font.pixelSize: editorRoot.theme.textCaptionSize
                elide: Text.ElideRight
            }

            Row {
                anchors.right: parent.right
                anchors.rightMargin: 12
                anchors.verticalCenter: parent.verticalCenter
                spacing: 8

                Button {
                    width: 74
                    height: 32
                    text: "Cancel"
                    enabled: !AgentStore.mutating
                    hoverEnabled: true
                    onClicked: editorRoot.close()

                    contentItem: Text {
                        text: parent.text
                        color: editorRoot.theme.appText
                        font.pixelSize: editorRoot.theme.textCaptionSize
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }

                    background: Rectangle {
                        color: parent.hovered
                            ? editorRoot.theme.hoverBg
                            : editorRoot.theme.controlSurfaceBg
                        border.width: 1
                        border.color: editorRoot.theme.quietBorder
                        radius: 4
                    }
                }

                Button {
                    width: 94
                    height: 32
                    visible: !editorRoot.archived
                    text: AgentStore.mutating
                        ? "Saving…"
                        : editorRoot.editing
                            ? "Save Agent"
                            : "Create Agent"
                    enabled: editorRoot.formEnabled
                        && nameField.text.trim().length > 0
                    hoverEnabled: true
                    onClicked: editorRoot.save()

                    contentItem: Text {
                        text: parent.text
                        color: parent.enabled
                            ? editorRoot.theme.appText
                            : editorRoot.theme.mutedText
                        font.pixelSize: editorRoot.theme.textCaptionSize
                        font.weight: Font.DemiBold
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }

                    background: Rectangle {
                        color: parent.enabled
                            ? parent.hovered
                                ? "#554a7b"
                                : "#463d68"
                            : "#24211d"
                        border.width: 1
                        border.color: parent.enabled
                            ? "#6a5c99"
                            : editorRoot.theme.quietBorder
                        radius: 4
                    }
                }
            }
        }
    }

    FileDialog {
        id: exportDialog

        title: "Export Agent"
        fileMode: FileDialog.SaveFile
        defaultSuffix: "json"
        nameFilters: ["Archivist Agents (*.archivist-agent.json *.json)", "All files (*)"]
        onAccepted: AgentStore.exportAgent(String(editorRoot.editingAgent.id), String(selectedFile))
    }

    FileDialog {
        id: importDialog

        title: "Import Agent"
        fileMode: FileDialog.OpenFile
        nameFilters: ["Archivist Agents (*.archivist-agent.json *.json)", "All files (*)"]
        onAccepted: AgentStore.importAgent(String(selectedFile))
    }
}
