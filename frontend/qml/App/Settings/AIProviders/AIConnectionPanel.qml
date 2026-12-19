import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Archivist.Services 1.0
import "../../Workbench/Dock"
import "../../Dialogs"
import "../../Tutorials"

// Connects Archivist to an AI provider: says whether it is connected and
// with which key, checks a new key before anything is kept, and replaces or
// removes the saved one. The same panel appears in Settings > AI Providers,
// on Home and in the Agent editor, so there is one way to connect wherever
// a person starts.
//
// A key is only ever typed here by the person. The panel never shows a key.
// Each panel owns its own check (AIKeyCheck): a candidate lives in that
// object's memory until its check passes and is dropped, with any check in
// flight, when the panel closes, hides or switches provider.
ColumnLayout {
    id: root

    required property var theme
    // "openai" or "local". The Agent editor drives this from the agent's
    // provider; elsewhere the tabs at the top choose.
    property string provider: "openai"
    property bool showProviderTabs: true
    // Fewer words and no cards when space is tight (the Agent editor).
    property bool compact: false
    // Key sources and the agent-model note are for people who manage keys
    // themselves; first-run setup leaves them to Settings unless another
    // source is actually in play.
    property bool showAdvanced: true

    readonly property bool isLocal: provider === "local"
    readonly property bool replacing: !AISettings.openAIKeyConfigured || entryOpen
    property bool entryOpen: false
    property bool confirmingRemove: false
    property bool sourcesOpen: false
    readonly property var activeSource: {
        var sources = AISettings.openAIKeySources
        for (var index = 0; index < sources.length; ++index) {
            if (sources[index].active) {
                return sources[index]
            }
        }
        return null
    }
    // A key outside Archivist is in play, so where keys come from matters.
    readonly property bool sourcesMatter: {
        var sources = AISettings.openAIKeySources
        for (var index = 0; index < sources.length; ++index) {
            if (sources[index].present && sources[index].id !== "app") {
                return true
            }
        }
        return false
    }
    // This panel's own key check, destroyed with the panel.
    readonly property var keyCheck: AISettings.createKeyCheck(root)
    readonly property bool checking: keyCheck.state === "checking"
    readonly property bool retryable: ["restricted", "rate-limited", "offline", "unavailable", "destination-changed"].indexOf(keyCheck.state) >= 0
    readonly property string connection: AISettings.connectionState
    readonly property string providerLabel: AISettings.openAIHostIsCustom ? AISettings.openAIHost : "OpenAI"
    readonly property var localHealth: {
        AISettings.modelRevision
        return AISettings.health("local")
    }

    // Opens the key field, ready to type or paste.
    function beginReplace() {
        keyCheck.cancel()
        confirmingRemove = false
        entryOpen = true
        keyField.forceActiveFocus()
    }

    function closeEntry() {
        pasteTimer.stop()
        keyCheck.cancel()
        keyField.text = ""
        keyField.lastLength = 0
        entryOpen = false
    }

    function connectEntry() {
        pasteTimer.stop()
        if (!checking && !keyCheck.candidateReady && keyField.text.trim().length > 0) {
            keyCheck.testCandidateKey(keyField.text)
        }
    }

    function save() {
        if (!keyCheck.candidateReady) {
            return
        }
        // Without a keyring the checked key is used for this session only,
        // never written in plain text.
        if (AISettings.persistentStorageAvailable ? keyCheck.save() : keyCheck.useForSession()) {
            keyField.text = ""
            keyField.lastLength = 0
            entryOpen = false
        }
    }

    // "the key saved in macOS Keychain", "OPENAI_API_KEY from the environment"
    function sourcePhrase(source) {
        if (!source) {
            return "a key"
        }
        if (source.id === "app" && AISettings.sessionOnlyKey) {
            return "a key kept for this session only"
        }
        if (source.id === "environment") {
            return "OPENAI_API_KEY from the environment"
        }
        if (source.id === "env-file") {
            return "the key in " + source.location
        }
        return "the key saved in the " + AISettings.keyLocation
    }

    function sourceDetail(source) {
        if (source.id === "environment") {
            return source.active
                ? "Set before Archivist started. To change it, unset OPENAI_API_KEY and restart."
                : "Not set."
        }
        if (source.id === "env-file") {
            return source.present
                ? source.location + (source.active ? ". Edit the file to change the key; Archivist never changes it." : "")
                : "No file at " + source.location + "."
        }
        if (AISettings.sessionOnlyKey) {
            return "Kept in memory until Archivist quits. Nothing is written to disk."
        }
        return source.present ? "In the " + source.location + "." : "Nothing saved yet."
    }

    function sourceBadge(source) {
        if (source.active) {
            return "In use"
        }
        return source.present ? "Overridden" : ""
    }

    function checkedAtText(value) {
        return value && value.length > 0
            ? "Checked " + new Date(value).toLocaleTimeString(Qt.locale(), Locale.ShortFormat)
            : ""
    }

    function statusColor(state) {
        if (state === "accepted") {
            return theme.success
        }
        if (state === "checking" || state === "confirm-destination" || state === "") {
            return theme.mutedText
        }
        return theme.warning
    }

    spacing: 12

    // Nothing typed here outlives the panel being shown for this provider:
    // the key, a pending paste and any check in flight are dropped.
    function resetTransient() {
        confirmingRemove = false
        closeEntry()
    }

    onProviderChanged: resetTransient()
    onVisibleChanged: if (!visible) resetTransient()
    Component.onDestruction: {
        pasteTimer.stop()
        keyCheck.cancel()
    }

    // Provider choice.
    Row {
        visible: root.showProviderTabs
        spacing: 6

        Repeater {
            model: AISettings.providers

            DockDialogButton {
                required property var modelData

                theme: root.theme
                text: modelData.label
                primary: root.provider === modelData.id
                Accessible.role: Accessible.PageTab
                onClicked: root.provider = modelData.id
            }
        }
    }

    // ---- OpenAI ------------------------------------------------------------

    DialogSection {
        visible: !root.isLocal
        theme: root.theme
        flat: root.compact

        // Status: connected or not, with which key, and actions on it.
        RowLayout {
            Layout.fillWidth: true
            spacing: 12

            Rectangle {
                Layout.alignment: Qt.AlignTop
                Layout.topMargin: 5
                width: 10
                height: 10
                radius: 5
                color: root.connection === "connected" ? root.theme.success
                    : ["invalid", "restricted", "unreachable"].indexOf(root.connection) >= 0 ? root.theme.warning
                    : root.connection === "none" ? root.theme.panelBorder
                    : root.theme.mutedText
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2

                Text {
                    Layout.fillWidth: true
                    text: ({
                        none: "Not connected",
                        configured: "Not checked yet",
                        checking: "Checking " + root.providerLabel + "…",
                        connected: "Connected to " + root.providerLabel,
                        invalid: root.providerLabel + " rejected this key",
                        restricted: "Key restricted by " + root.providerLabel,
                        unreachable: "Can't reach " + root.providerLabel
                    })[root.connection] || "Not connected"
                    color: root.theme.appText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeControl
                    font.weight: root.theme.textWeightEmphasis
                }

                Text {
                    Layout.fillWidth: true
                    text: {
                        if (!AISettings.openAIKeyConfigured) {
                            return "Add an OpenAI API key to chat with OpenAI models."
                        }
                        var using = "Using " + root.sourcePhrase(root.activeSource) + "."
                        if (root.connection === "connected") {
                            return using + (AISettings.lastCheckedAt.length > 0 ? " " + root.checkedAtText(AISettings.lastCheckedAt) + "." : "")
                        }
                        if (root.connection === "configured") {
                            return using + " Press Test to check it works."
                        }
                        if (root.connection === "checking") {
                            return using
                        }
                        return using + " " + AISettings.connectionMessage
                    }
                    color: root.theme.mutedText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.textCaptionSize
                    wrapMode: Text.Wrap
                }
            }

            Row {
                Layout.alignment: Qt.AlignTop
                visible: AISettings.openAIKeyConfigured && !root.entryOpen && !root.confirmingRemove
                spacing: 6

                DockDialogButton {
                    theme: root.theme
                    primary: root.connection === "configured"
                    text: root.checking ? "Checking…" : "Test"
                    enabled: !root.checking
                    implicitWidth: 64
                    onClicked: root.keyCheck.testActiveKey()
                }

                DockDialogButton {
                    theme: root.theme
                    text: "Replace…"
                    implicitWidth: 84
                    onClicked: root.beginReplace()
                    TutorialTarget { targetId: "settings.ai.replace" }
                }

                DockDialogButton {
                    theme: root.theme
                    // An overridden saved key is removed from its row in the
                    // key sources below (or here in compact mode).
                    visible: AISettings.savedKeyPresent && (AISettings.openAIKeySource === "app" || root.compact)
                    destructive: true
                    text: "Remove"
                    implicitWidth: 74
                    onClicked: root.confirmingRemove = true
                }
            }
        }

        Text {
            Layout.fillWidth: true
            // The confirmation below says the same thing while it is showing.
            visible: AISettings.openAIHostIsCustom && root.keyCheck.state !== "confirm-destination"
            text: "OPENAI_BASE_URL sends OpenAI requests to " + AISettings.openAIHost + " instead of api.openai.com. Archivist asks before sending a key there."
            color: root.theme.warning
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.textCaptionSize
            wrapMode: Text.Wrap
        }

        // Removal asks first and says what takes over.
        Rectangle {
            Layout.fillWidth: true
            visible: root.confirmingRemove
            implicitHeight: removeColumn.implicitHeight + 24
            radius: root.theme.radiusSmall
            color: "transparent"
            border.width: 1
            border.color: root.theme.panelBorder

            ColumnLayout {
                id: removeColumn

                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 12
                spacing: 10

                Text {
                    Layout.fillWidth: true
                    text: {
                        var next = null
                        var sources = AISettings.openAIKeySources
                        for (var index = 0; index < sources.length; ++index) {
                            if (sources[index].present && sources[index].id !== "app") {
                                next = sources[index]
                                break
                            }
                        }
                        var question = "Remove the key saved in the " + AISettings.keyLocation + "? "
                        if (AISettings.openAIKeySource !== "app" && next) {
                            return question + "It isn't the key in use: " + root.sourcePhrase(next)
                                + " is, and stays in use. Archivist can't change that one."
                        }
                        return question + (next ? "Archivist will use " + root.sourcePhrase(next) + " instead."
                                                : "OpenAI agents stop working until you add a key again.")
                    }
                    color: root.theme.appText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.textCaptionSize
                    wrapMode: Text.Wrap
                }

                Row {
                    spacing: 6

                    DockDialogButton {
                        theme: root.theme
                        destructive: true
                        text: "Remove key"
                        onClicked: {
                            root.confirmingRemove = false
                            AISettings.removeOpenAIKey()
                        }
                    }

                    DockDialogButton {
                        theme: root.theme
                        text: "Keep it"
                        onClicked: root.confirmingRemove = false
                    }
                }
            }
        }

        // Entering a new or replacement key.
        ColumnLayout {
            Layout.fillWidth: true
            Layout.topMargin: root.compact ? 0 : 4
            visible: root.replacing && !root.confirmingRemove
            spacing: 8

            Text {
                visible: !root.compact
                text: AISettings.openAIKeyConfigured ? "New API key" : "API key"
                color: root.theme.appText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.typeLabel
                font.weight: root.theme.textWeightEmphasis
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 6

                TextField {
                    id: keyField
                    TutorialTarget { targetId: "settings.ai.keyField" }

                    // The length before the latest edit, to tell a paste (many
                    // characters at once) from typing.
                    property int lastLength: 0

                    Layout.fillWidth: true
                    Layout.preferredHeight: 34
                    echoMode: TextInput.Password
                    passwordCharacter: "•"
                    placeholderText: "sk-…"
                    placeholderTextColor: root.theme.composerPlaceholder
                    color: root.theme.appText
                    font.pixelSize: root.theme.typeLabel
                    leftPadding: 12
                    rightPadding: 12
                    enabled: !root.checking
                    inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText | Qt.ImhNoAutoUppercase
                    Accessible.name: "OpenAI API key"
                    Accessible.description: "Masked. Paste a key, or type one and press Enter to test. Confirm separately to use it."

                    // Any change makes an earlier answer stale. A paste (many
                    // characters at once) starts a check. Typing waits
                    // for Enter or Test, so partial keys are never sent.
                    onTextEdited: {
                        var grew = text.length - lastLength
                        lastLength = text.length
                        if (root.keyCheck.state.length > 0) {
                            root.keyCheck.cancel()
                        }
                        if (grew >= 20 && text.trim().length >= 20) {
                            pasteTimer.restart()
                        } else {
                            pasteTimer.stop()
                        }
                    }
                    onAccepted: root.connectEntry()
                    Keys.onEscapePressed: function(event) {
                        if (AISettings.openAIKeyConfigured || text.length > 0) {
                            root.closeEntry()
                        } else {
                            event.accepted = false
                        }
                    }

                    background: Rectangle {
                        color: keyField.activeFocus ? "#211f1b" : root.theme.surfaceBg
                        border.width: 1
                        border.color: keyField.activeFocus ? "#5a4d8c" : root.theme.panelBorder
                        radius: root.theme.radiusSmall
                    }

                    Timer {
                        id: pasteTimer

                        interval: 120
                        onTriggered: root.connectEntry()
                    }
                }

                DockDialogButton {
                    theme: root.theme
                    primary: true
                    visible: !root.keyCheck.candidateReady
                    text: root.checking ? "Checking…" : "Test"
                    enabled: !root.checking && keyField.text.trim().length > 0
                    onClicked: root.connectEntry()
                }

                DockDialogButton {
                    theme: root.theme
                    visible: root.keyCheck.candidateReady
                    primary: true
                    text: !AISettings.persistentStorageAvailable ? "Use for this session"
                        : AISettings.savedKeyPresent ? "Replace key" : "Save key"
                    onClicked: root.save()
                }

                DockDialogButton {
                    theme: root.theme
                    visible: AISettings.openAIKeyConfigured || keyField.text.length > 0
                    text: "Cancel"
                    onClicked: root.closeEntry()
                }
            }

            // The check: Checking, an outcome, or a destination to confirm.
            RowLayout {
                Layout.fillWidth: true
                visible: !root.keyCheck.activeKey && root.keyCheck.message.length > 0
                spacing: 8

                BusyIndicator {
                    Layout.preferredWidth: 16
                    Layout.preferredHeight: 16
                    visible: root.checking
                    running: visible
                }

                Text {
                    Layout.fillWidth: true
                    text: root.keyCheck.state === "accepted" && root.keyCheck.candidateReady
                        ? (AISettings.persistentStorageAvailable
                            ? "The key works. " + (AISettings.savedKeyPresent ? "Replace" : "Save") + " it to start using it."
                            : "The key works. Use it for this session to start.")
                        : root.keyCheck.message
                    color: root.statusColor(root.keyCheck.state)
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.textCaptionSize
                    wrapMode: Text.Wrap
                    Accessible.role: Accessible.AlertMessage
                    Accessible.name: text
                }
            }

            Row {
                spacing: 6
                visible: !root.keyCheck.activeKey
                    && (root.keyCheck.state === "confirm-destination" || root.retryable || root.keyCheck.state === "storage-failed")

                // Saving failed (keyring locked or refused): the checked key
                // can still be used until Archivist quits.
                DockDialogButton {
                    theme: root.theme
                    visible: root.keyCheck.state === "storage-failed" && root.keyCheck.candidateReady
                    primary: true
                    text: "Use for this session only"
                    onClicked: {
                        if (root.keyCheck.useForSession()) {
                            keyField.text = ""
                            keyField.lastLength = 0
                            root.entryOpen = false
                        }
                    }
                }

                DockDialogButton {
                    theme: root.theme
                    visible: root.keyCheck.state === "confirm-destination"
                    primary: true
                    text: "Send to " + AISettings.openAIHost
                    onClicked: root.keyCheck.confirmDestination()
                }

                DockDialogButton {
                    theme: root.theme
                    visible: root.retryable
                    text: "Try again"
                    onClicked: root.keyCheck.retry()
                }
            }

            Text {
                Layout.fillWidth: true
                visible: !root.compact && root.keyCheck.message.length === 0
                text: AISettings.persistentStorageAvailable
                    ? "Pasting tests the key with " + AISettings.openAIHost + ". Confirm to save it to the "
                        + AISettings.keyLocation + ". Only the key is sent, never your files."
                    : "Pasting tests the key. Without a system keyring, you can use it until Archivist quits. "
                        + "Only the key is sent to " + AISettings.openAIHost + ", never your files."
                color: root.theme.mutedText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.textCaptionSize
                wrapMode: Text.Wrap
            }

            Text {
                Layout.fillWidth: true
                visible: !AISettings.openAIKeyConfigured
                text: "No key yet? <a href=\"https://platform.openai.com/api-keys\">Create one at OpenAI</a>. OpenAI bills you for use, separately from Archivist."
                textFormat: Text.StyledText
                linkColor: root.theme.accentBright
                color: root.theme.mutedText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.textCaptionSize
                wrapMode: Text.Wrap
                onLinkActivated: function(link) { Qt.openUrlExternally(link) }

                HoverHandler {
                    cursorShape: parent.hoveredLink.length > 0 ? Qt.PointingHandCursor : Qt.ArrowCursor
                }
            }
        }

        // The result of testing the key in use.
        RowLayout {
            Layout.fillWidth: true
            visible: !root.replacing && root.keyCheck.activeKey && root.keyCheck.message.length > 0
            spacing: 8

            BusyIndicator {
                Layout.preferredWidth: 16
                Layout.preferredHeight: 16
                visible: root.checking
                running: visible
            }

            Text {
                Layout.fillWidth: true
                text: root.keyCheck.message
                color: root.statusColor(root.keyCheck.state)
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.textCaptionSize
                wrapMode: Text.Wrap
                Accessible.role: Accessible.AlertMessage
                Accessible.name: text
            }

            DockDialogButton {
                theme: root.theme
                visible: root.keyCheck.state === "confirm-destination"
                primary: true
                text: "Send to " + AISettings.openAIHost
                onClicked: root.keyCheck.confirmDestination()
            }

            DockDialogButton {
                theme: root.theme
                visible: root.retryable
                text: "Try again"
                onClicked: root.keyCheck.retry()
            }
        }
    }

    // Where a key can come from, in the order Archivist looks. Only the
    // first one present is used; values are never shown. Folded away unless
    // a key outside Archivist is in play.
    DialogSection {
        visible: !root.isLocal && !root.compact && (root.showAdvanced || root.sourcesMatter)
        theme: root.theme

        Button {
            id: sourcesToggle

            readonly property bool open: root.sourcesOpen || root.sourcesMatter

            Layout.fillWidth: true
            padding: 0
            hoverEnabled: true
            focusPolicy: Qt.TabFocus
            Accessible.name: "Where Archivist looks for a key"
            onClicked: root.sourcesOpen = !open

            contentItem: RowLayout {
                spacing: 8

                Text {
                    Layout.fillWidth: true
                    text: "Where Archivist looks for a key"
                    color: root.theme.appText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeLabel
                    font.weight: root.theme.textWeightEmphasis
                }

                Text {
                    text: sourcesToggle.open ? "Hide" : "Show"
                    color: sourcesToggle.hovered ? root.theme.appText : root.theme.mutedText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.textCaptionSize
                }
            }

            background: Item {}
        }

        Text {
            Layout.fillWidth: true
            visible: sourcesToggle.open
            text: "Archivist uses the first key it finds, in this order. Keys are never shown."
            color: root.theme.mutedText
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.textCaptionSize
            wrapMode: Text.Wrap
        }

        Repeater {
            model: sourcesToggle.open ? AISettings.openAIKeySources : []

            RowLayout {
                required property var modelData
                required property int index

                Layout.fillWidth: true
                spacing: 10

                Text {
                    Layout.preferredWidth: 14
                    Layout.alignment: Qt.AlignTop
                    text: (index + 1) + "."
                    color: root.theme.mutedText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.textCaptionSize
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 1

                    Text {
                        Layout.fillWidth: true
                        text: modelData.label
                        color: modelData.present ? root.theme.appText : root.theme.mutedText
                        font.family: root.theme.bodyFontFamily
                        font.pixelSize: root.theme.textCaptionSize
                        font.weight: modelData.active ? root.theme.textWeightEmphasis : root.theme.textWeightRegular
                    }

                    Text {
                        Layout.fillWidth: true
                        text: root.sourceDetail(modelData)
                        color: root.theme.mutedText
                        font.family: root.theme.bodyFontFamily
                        font.pixelSize: root.theme.textStatusSize
                        wrapMode: Text.WrapAnywhere
                    }
                }

                // The saved key can go even while another source wins.
                DockDialogButton {
                    Layout.alignment: Qt.AlignVCenter
                    visible: modelData.id === "app" && modelData.present && !modelData.active
                    theme: root.theme
                    destructive: true
                    text: "Remove"
                    implicitWidth: 74
                    Accessible.name: "Remove the key saved in Archivist"
                    onClicked: root.confirmingRemove = true
                }

                Rectangle {
                    visible: badge.text.length > 0
                    Layout.alignment: Qt.AlignTop
                    implicitWidth: badge.implicitWidth + 14
                    implicitHeight: badge.implicitHeight + 6
                    radius: height / 2
                    color: modelData.active ? root.theme.accentSoft : "transparent"
                    border.width: 1
                    border.color: modelData.active ? root.theme.accent : root.theme.quietBorder

                    Text {
                        id: badge

                        anchors.centerIn: parent
                        text: root.sourceBadge(modelData)
                        color: modelData.active ? root.theme.accentBright : root.theme.mutedText
                        font.family: root.theme.bodyFontFamily
                        font.pixelSize: root.theme.textStatusSize
                    }
                }
            }
        }
    }

    // ---- Local model server -----------------------------------------------

    DialogSection {
        visible: root.isLocal
        theme: root.theme
        flat: root.compact
        title: root.compact ? "" : "Model server on this computer"
        description: root.compact ? "" : "Any OpenAI-compatible server, such as Ollama, LM Studio or llama.cpp. It needs no key, and your OpenAI key is never sent to it."

        RowLayout {
            Layout.fillWidth: true
            spacing: 6

            TextField {
                id: localUrlField

                Layout.fillWidth: true
                Layout.preferredHeight: 34
                text: AISettings.localBaseUrl
                placeholderText: AISettings.defaultLocalBaseUrl
                placeholderTextColor: root.theme.composerPlaceholder
                color: root.theme.appText
                font.pixelSize: root.theme.typeLabel
                leftPadding: 12
                rightPadding: 12
                Accessible.name: "Local model server address"
                onAccepted: AISettings.setLocalBaseUrl(text)

                background: Rectangle {
                    color: localUrlField.activeFocus ? "#211f1b" : root.theme.surfaceBg
                    border.width: 1
                    border.color: localUrlField.activeFocus ? "#5a4d8c" : root.theme.panelBorder
                    radius: root.theme.radiusSmall
                }
            }

            DockDialogButton {
                theme: root.theme
                primary: root.localHealth.status !== "connected"
                text: AISettings.busy ? "Checking…" : "Test connection"
                enabled: !AISettings.busy
                onClicked: AISettings.setLocalBaseUrl(localUrlField.text)
            }
        }

        RowLayout {
            Layout.fillWidth: true
            visible: root.localHealth.status !== undefined
            spacing: 8

            Rectangle {
                width: 8
                height: 8
                radius: 4
                color: root.localHealth.status === "connected" ? root.theme.success : root.theme.warning
            }

            Text {
                Layout.fillWidth: true
                text: (root.localHealth.status === "connected" ? "Reachable" : "Not reachable. Is the server running?")
                    + (root.localHealth.checkedAt ? " · " + root.checkedAtText(root.localHealth.checkedAt) : "")
                color: root.localHealth.status === "connected" ? root.theme.success : root.theme.warning
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.textCaptionSize
            }
        }
    }

    // Model lists, saves and removals report here.
    Text {
        Layout.fillWidth: true
        visible: text.length > 0
        text: AISettings.errorMessage.length > 0 ? AISettings.errorMessage : AISettings.statusMessage
        color: AISettings.errorMessage.length > 0 ? root.theme.warning : root.theme.mutedText
        font.family: root.theme.bodyFontFamily
        font.pixelSize: root.theme.textCaptionSize
        wrapMode: Text.Wrap
    }

    Text {
        Layout.fillWidth: true
        visible: !root.compact && root.showAdvanced
        text: "Each agent picks its own model in the Agent editor."
        color: root.theme.mutedText
        font.family: root.theme.bodyFontFamily
        font.pixelSize: root.theme.textStatusSize
        wrapMode: Text.Wrap
    }
}
