import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Archivist.Services 1.0
import "../../Workbench/Dock"
import "../../Tutorials"

// Connects Archivist to an AI provider: shows where the key in use comes
// from, checks a new key before anything is kept, and replaces or removes
// the saved one. The same panel appears in Settings > AI Providers, on Home
// and in the Agent editor, so there is one way to connect wherever a person
// starts.
//
// A key is only ever typed here by the person. The panel never shows a key,
// and a candidate lives in AISettings' memory until it is accepted and
// saved (see AISettings).
ColumnLayout {
    id: root

    required property var theme
    // "openai" or "local". The Agent editor drives this from the agent's
    // provider; elsewhere the tabs at the top choose.
    property string provider: "openai"
    property bool showProviderTabs: true
    // Drop the explanatory lines when space is tight (the Agent editor).
    property bool compact: false

    readonly property bool isLocal: provider === "local"
    readonly property bool replacing: !AISettings.openAIKeyConfigured || entryOpen
    property bool entryOpen: false
    property bool confirmingRemove: false
    readonly property var activeSource: {
        var sources = AISettings.openAIKeySources
        for (var index = 0; index < sources.length; ++index) {
            if (sources[index].active) {
                return sources[index]
            }
        }
        return null
    }
    readonly property bool checking: AISettings.checkState === "checking"
    readonly property bool checkFailed: ["invalid-key", "restricted", "rate-limited", "offline", "unavailable", "storage-failed"]
        .indexOf(AISettings.checkState) >= 0
    readonly property bool retryable: ["restricted", "rate-limited", "offline", "unavailable"].indexOf(AISettings.checkState) >= 0
    readonly property var localHealth: {
        AISettings.modelRevision
        return AISettings.health("local")
    }

    // Opens the key field, ready to type or paste.
    function beginReplace() {
        confirmingRemove = false
        entryOpen = true
        keyField.forceActiveFocus()
    }

    function closeEntry() {
        AISettings.cancelCheck()
        keyField.text = ""
        entryOpen = false
    }

    function testEntry(confirmed) {
        if (keyField.text.trim().length > 0) {
            AISettings.testCandidateKey(keyField.text, confirmed === true)
        }
    }

    function save() {
        var saved = AISettings.persistentStorageAvailable ? AISettings.saveCandidateKey() : AISettings.useCandidateForSession()
        if (saved) {
            keyField.text = ""
            entryOpen = false
        }
    }

    function sourceDetail(source) {
        if (source.id === "environment") {
            return source.active
                ? "Set before Archivist started. To change it, unset OPENAI_API_KEY and restart Archivist."
                : "Not set."
        }
        if (source.id === "env-file") {
            return source.present
                ? source.location + (source.active ? ". Edit this file to change the key; Archivist reads it again without restarting and never changes it." : "")
                : "None at " + source.location + "."
        }
        if (AISettings.sessionOnlyKey) {
            return "Kept in memory until Archivist quits. Nothing is written to disk."
        }
        return source.present ? "In the " + source.location + "." : "Nothing saved yet."
    }

    // "OPENAI_API_KEY from the environment", for sentences.
    function sourcePhrase(source) {
        if (!source) {
            return "a key"
        }
        if (source.id === "environment") {
            return "OPENAI_API_KEY from the environment"
        }
        if (source.id === "env-file") {
            return "the key in " + source.location
        }
        return AISettings.sessionOnlyKey ? "a key for this session only" : "the key saved in the " + source.location
    }

    function sourceBadge(source) {
        if (source.active) {
            return "In use"
        }
        return source.present ? "Overridden" : ""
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

    onProviderChanged: {
        confirmingRemove = false
        closeEntry()
    }
    Component.onDestruction: AISettings.cancelCheck()

    // Provider tabs.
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

    // Connection summary: status, destination and last check.
    RowLayout {
        Layout.fillWidth: true
        visible: !root.isLocal
        spacing: 8

        Rectangle {
            Layout.alignment: Qt.AlignVCenter
            width: 8
            height: 8
            radius: 4
            color: root.checking
                ? root.theme.mutedText
                : AISettings.openAIKeyConfigured ? root.theme.success : root.theme.quietBorder
        }

        Text {
            Layout.fillWidth: true
            text: (AISettings.openAIKeyConfigured
                    ? "Connected using " + root.sourcePhrase(root.activeSource)
                    : "Not connected")
                + " · sends requests to " + AISettings.openAIHost
                + (AISettings.lastCheckedAt.length > 0 ? " · checked " + new Date(AISettings.lastCheckedAt).toLocaleTimeString(Qt.locale(), Locale.ShortFormat) : "")
            color: root.theme.appText
            font.pixelSize: root.theme.textCaptionSize
            wrapMode: Text.Wrap
        }
    }

    Text {
        Layout.fillWidth: true
        visible: !root.isLocal && AISettings.openAIHostIsCustom
        text: "OPENAI_BASE_URL sends OpenAI requests to " + AISettings.openAIHost + " instead of api.openai.com. Archivist asks before sending a key there."
        color: root.theme.warning
        font.pixelSize: root.theme.textCaptionSize
        wrapMode: Text.Wrap
    }

    // Where a key can come from, in the order Archivist looks. Only the
    // first one present is used; values are never shown.
    ColumnLayout {
        Layout.fillWidth: true
        visible: !root.isLocal && !root.compact
        spacing: 6

        Repeater {
            model: AISettings.openAIKeySources

            RowLayout {
                required property var modelData
                required property int index

                Layout.fillWidth: true
                spacing: 8

                Text {
                    Layout.preferredWidth: 18
                    text: (index + 1) + "."
                    color: root.theme.mutedText
                    font.pixelSize: root.theme.textCaptionSize
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 1

                    Text {
                        Layout.fillWidth: true
                        text: modelData.label
                        color: modelData.present ? root.theme.appText : root.theme.mutedText
                        font.pixelSize: root.theme.textCaptionSize
                        font.weight: modelData.active ? root.theme.textWeightEmphasis : root.theme.textWeightRegular
                    }

                    Text {
                        Layout.fillWidth: true
                        text: root.sourceDetail(modelData)
                        color: root.theme.mutedText
                        font.pixelSize: root.theme.textStatusSize
                        wrapMode: Text.WrapAnywhere
                    }
                }

                Rectangle {
                    visible: badge.text.length > 0
                    Layout.alignment: Qt.AlignTop
                    implicitWidth: badge.implicitWidth + 12
                    implicitHeight: badge.implicitHeight + 4
                    radius: height / 2
                    color: modelData.active ? root.theme.accentSoft : "transparent"
                    border.width: 1
                    border.color: modelData.active ? root.theme.accent : root.theme.quietBorder

                    Text {
                        id: badge

                        anchors.centerIn: parent
                        text: root.sourceBadge(modelData)
                        color: modelData.active ? root.theme.accentBright : root.theme.mutedText
                        font.pixelSize: root.theme.textStatusSize
                    }
                }
            }
        }
    }

    // Actions on the key in use.
    Row {
        visible: !root.isLocal && AISettings.openAIKeyConfigured && !root.entryOpen && !root.confirmingRemove
        spacing: 6

        DockDialogButton {
            theme: root.theme
            text: root.checking ? "Checking…" : "Test"
            enabled: !root.checking
            onClicked: AISettings.testActiveKey(false)
        }

        DockDialogButton {
            theme: root.theme
            text: "Replace"
            onClicked: root.beginReplace()

            TutorialTarget { targetId: "settings.ai.replace" }
        }

        DockDialogButton {
            theme: root.theme
            visible: AISettings.openAIKeySource === "app"
            destructive: true
            text: "Remove"
            onClicked: root.confirmingRemove = true
        }
    }

    // Removal asks first and says what takes over.
    ColumnLayout {
        Layout.fillWidth: true
        visible: !root.isLocal && root.confirmingRemove
        spacing: 8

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
                return "Remove the key saved in the " + AISettings.keyLocation + "? "
                    + (next ? "Archivist will then use " + root.sourcePhrase(next) + "."
                            : "OpenAI agents will stop working until you add a key again.")
            }
            color: root.theme.appText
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
                text: "Cancel"
                onClicked: root.confirmingRemove = false
            }
        }
    }

    // Entering a new or replacement key.
    ColumnLayout {
        Layout.fillWidth: true
        visible: !root.isLocal && root.replacing && !root.confirmingRemove
        spacing: 6

        Text {
            Layout.fillWidth: true
            visible: !root.compact
            text: "Archivist checks a key by asking " + AISettings.openAIHost + " for its list of models. No prompts or project files are sent. "
                + (AISettings.persistentStorageAvailable
                    ? "The key is saved to the " + AISettings.keyLocation + " only after the check passes and you press Save."
                    : "No system keyring is available, so after the check you can use the key until Archivist quits; it won't be saved in plain text.")
            color: root.theme.mutedText
            font.pixelSize: root.theme.textCaptionSize
            wrapMode: Text.Wrap
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 6

            TextField {
                id: keyField

                // Geometry only: lessons never read what's typed here.
                TutorialTarget { targetId: "settings.ai.keyField" }

                // The length before the latest edit, to tell a paste (many
                // characters at once) from typing.
                property int lastLength: 0

                Layout.fillWidth: true
                Layout.preferredHeight: 32
                echoMode: TextInput.Password
                passwordCharacter: "•"
                placeholderText: "Paste your OpenAI API key"
                placeholderTextColor: root.theme.composerPlaceholder
                color: root.theme.appText
                font.pixelSize: root.theme.typeLabel
                leftPadding: 10
                rightPadding: 10
                inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText | Qt.ImhNoAutoUppercase
                Accessible.name: "OpenAI API key"
                Accessible.description: "Masked. Press Enter to check the key."

                // Any change makes an earlier answer stale. A paste (many
                // characters at once) is checked right away; typing waits
                // for Enter or Test, so partial keys are never sent.
                onTextEdited: {
                    var grew = text.length - lastLength
                    lastLength = text.length
                    if (AISettings.checkState.length > 0) {
                        AISettings.cancelCheck()
                    }
                    if (grew >= 20 && text.trim().length >= 20) {
                        pasteTimer.restart()
                    } else {
                        pasteTimer.stop()
                    }
                }
                onAccepted: root.testEntry(false)
                Keys.onEscapePressed: root.closeEntry()

                background: Rectangle {
                    color: keyField.activeFocus ? "#211f1b" : root.theme.controlSurfaceBg
                    border.width: 1
                    border.color: keyField.activeFocus ? "#5a4d8c" : root.theme.quietBorder
                    radius: 4
                }

                Timer {
                    id: pasteTimer

                    interval: 120
                    onTriggered: root.testEntry(false)
                }
            }

            DockDialogButton {
                theme: root.theme
                visible: !AISettings.candidateReady
                text: root.checking ? "Checking…" : "Test"
                enabled: !root.checking && keyField.text.trim().length > 0
                onClicked: root.testEntry(false)
            }

            DockDialogButton {
                theme: root.theme
                visible: AISettings.candidateReady
                primary: true
                text: !AISettings.persistentStorageAvailable
                    ? "Use for this session"
                    : AISettings.openAIKeySource === "app" ? "Replace" : "Save"
                onClicked: root.save()
            }

            DockDialogButton {
                theme: root.theme
                visible: AISettings.openAIKeyConfigured || keyField.text.length > 0
                text: "Cancel"
                onClicked: root.closeEntry()
            }
        }

        Text {
            Layout.fillWidth: true
            visible: !root.compact && !AISettings.openAIKeyConfigured
            text: "<a href=\"https://platform.openai.com/api-keys\">Get an OpenAI API key</a>. OpenAI bills your account for what you use, separately from Archivist."
            textFormat: Text.StyledText
            linkColor: root.theme.accentBright
            color: root.theme.mutedText
            font.pixelSize: root.theme.textCaptionSize
            wrapMode: Text.Wrap
            onLinkActivated: function(link) { Qt.openUrlExternally(link) }

            HoverHandler {
                cursorShape: parent.hoveredLink.length > 0 ? Qt.PointingHandCursor : Qt.ArrowCursor
            }
        }
    }

    // The check: Checking, an outcome, or a destination to confirm.
    ColumnLayout {
        Layout.fillWidth: true
        visible: !root.isLocal && AISettings.checkMessage.length > 0
        spacing: 6

        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            BusyIndicator {
                Layout.preferredWidth: 16
                Layout.preferredHeight: 16
                visible: root.checking
                running: visible
            }

            Text {
                Layout.fillWidth: true
                text: AISettings.checkMessage
                color: root.statusColor(AISettings.checkState)
                font.pixelSize: root.theme.textCaptionSize
                wrapMode: Text.Wrap
                Accessible.role: Accessible.AlertMessage
                Accessible.name: text
            }
        }

        Row {
            spacing: 6
            visible: AISettings.checkState === "confirm-destination" || root.retryable || AISettings.checkState === "storage-failed"

            DockDialogButton {
                theme: root.theme
                visible: AISettings.checkState === "storage-failed" && AISettings.candidateReady
                primary: true
                text: "Use for this session only"
                onClicked: {
                    if (AISettings.useCandidateForSession()) {
                        keyField.text = ""
                        root.entryOpen = false
                    }
                }
            }

            DockDialogButton {
                theme: root.theme
                visible: AISettings.checkState === "confirm-destination"
                primary: true
                text: "Send to " + AISettings.openAIHost
                onClicked: root.replacing ? root.testEntry(true) : AISettings.testActiveKey(true)
            }

            DockDialogButton {
                theme: root.theme
                visible: root.retryable
                text: "Retry"
                onClicked: root.replacing ? root.testEntry(AISettings.openAIHostIsCustom) : AISettings.testActiveKey(AISettings.openAIHostIsCustom)
            }

            DockDialogButton {
                theme: root.theme
                text: "Cancel"
                onClicked: root.replacing ? root.closeEntry() : AISettings.cancelCheck()
            }
        }
    }

    // ---- Local model server -----------------------------------------------

    Text {
        Layout.fillWidth: true
        visible: root.isLocal && !root.compact
        text: "Any OpenAI-compatible server on this computer, such as Ollama, LM Studio or llama.cpp. It needs no key, and your OpenAI key is never sent to it."
        color: root.theme.mutedText
        font.pixelSize: root.theme.textCaptionSize
        wrapMode: Text.Wrap
    }

    RowLayout {
        Layout.fillWidth: true
        visible: root.isLocal
        spacing: 6

        TextField {
            id: localUrlField

            Layout.fillWidth: true
            Layout.preferredHeight: 32
            text: AISettings.localBaseUrl
            placeholderText: AISettings.defaultLocalBaseUrl
            placeholderTextColor: root.theme.composerPlaceholder
            color: root.theme.appText
            font.pixelSize: root.theme.typeLabel
            leftPadding: 10
            rightPadding: 10
            Accessible.name: "Local model server address"
            onAccepted: AISettings.setLocalBaseUrl(text)

            background: Rectangle {
                color: localUrlField.activeFocus ? "#211f1b" : root.theme.controlSurfaceBg
                border.width: 1
                border.color: localUrlField.activeFocus ? "#5a4d8c" : root.theme.quietBorder
                radius: 4
            }
        }

        DockDialogButton {
            theme: root.theme
            text: AISettings.busy ? "Checking…" : "Test connection"
            enabled: !AISettings.busy
            onClicked: AISettings.setLocalBaseUrl(localUrlField.text)
        }
    }

    Text {
        Layout.fillWidth: true
        visible: root.isLocal && root.localHealth.status !== undefined
        text: (root.localHealth.status === "connected" ? "Reachable" : "Not reachable")
            + (root.localHealth.checkedAt ? " · checked " + new Date(root.localHealth.checkedAt).toLocaleTimeString(Qt.locale(), Locale.ShortFormat) : "")
        color: root.localHealth.status === "connected" ? root.theme.success : root.theme.warning
        font.pixelSize: root.theme.textCaptionSize
    }

    // Model lists, saves and removals report here.
    Text {
        Layout.fillWidth: true
        visible: text.length > 0
        text: AISettings.errorMessage.length > 0 ? AISettings.errorMessage : AISettings.statusMessage
        color: AISettings.errorMessage.length > 0 ? root.theme.warning : root.theme.mutedText
        font.pixelSize: root.theme.textCaptionSize
        wrapMode: Text.Wrap
    }
}
