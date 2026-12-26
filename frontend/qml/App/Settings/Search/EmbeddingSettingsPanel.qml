import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Archivist.Services 1.0
import "../../Workbench/Dock"
import "../../Dialogs"

// Settings > Search: which model turns Library text into embeddings, so it
// can be found by meaning. Stored in the profile and applied when Archivist
// starts (Core/Domains/Retrieval/embedding_settings.h); a change re-indexes
// each Library that has semantic search on. Each Library still asks before
// its text goes anywhere, and conversation memories ask separately.
ColumnLayout {
    id: root

    required property var theme

    property var state: ({})
    property string provider: "openai"
    property string message: ""
    property bool messageIsError: false

    readonly property var running: state.running || ({})
    readonly property bool overridden: state.environmentOverrides === true

    function reload() {
        state = SemanticIndex.embeddingSettings()
        const stored = state.stored || {}
        provider = stored.provider === "local" ? "local" : "openai"
        urlField.text = stored.localUrl || ""
        modelField.text = stored.model || ""
        dimensionsField.text = stored.dimensions > 0 ? String(stored.dimensions) : ""
        message = ""
    }

    function save() {
        const result = SemanticIndex.saveEmbeddingSettings({
            provider: root.provider,
            localUrl: root.provider === "local" ? urlField.text.trim() : "",
            model: modelField.text.trim(),
            dimensions: dimensionsField.text.trim().length > 0 ? parseInt(dimensionsField.text.trim(), 10) : 0
        })
        if (!result.ok) {
            message = result.error
            messageIsError = true
            return
        }
        state = SemanticIndex.embeddingSettings()
        messageIsError = false
        message = state.pendingRestart
            ? "Saved. Restart Archivist to use " + result.model + "; Libraries with semantic search re-index then."
            : "Saved."
    }

    function runningText() {
        const where = running.destination === "local" ? "on this computer"
            : running.destination === "openai" ? "at OpenAI"
            : "at " + String(running.destination || "").split("@").pop()
        return running.model + " (" + running.dimensions + " dimensions) " + where
    }

    spacing: 12
    onVisibleChanged: if (visible) reload()
    Component.onCompleted: if (visible) reload()

    DialogSection {
        Layout.fillWidth: true
        theme: root.theme
        title: "Finding by meaning"
        description: "Libraries with semantic search turned on are embedded with this model. A model on this computer keeps their text here; OpenAI uses your OpenAI key."

        Row {
            spacing: 6

            DockDialogButton {
                theme: root.theme
                text: "OpenAI"
                primary: root.provider === "openai"
                enabled: !root.overridden
                Accessible.role: Accessible.RadioButton
                onClicked: root.provider = "openai"
            }

            DockDialogButton {
                theme: root.theme
                text: "Model server"
                primary: root.provider === "local"
                enabled: !root.overridden
                Accessible.role: Accessible.RadioButton
                onClicked: root.provider = "local"
            }
        }

        GridLayout {
            Layout.fillWidth: true
            columns: 2
            columnSpacing: 10
            rowSpacing: 8
            enabled: !root.overridden

            Text {
                visible: root.provider === "local"
                text: "Server"
                color: root.theme.mutedText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.typeLabel
            }

            SettingsField {
                id: urlField

                visible: root.provider === "local"
                theme: root.theme
                Layout.fillWidth: true
                placeholderText: "The model server in AI Providers"
                Accessible.name: "Embedding server address"
            }

            Text {
                text: "Model"
                color: root.theme.mutedText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.typeLabel
            }

            SettingsField {
                id: modelField

                theme: root.theme
                Layout.fillWidth: true
                placeholderText: root.provider === "local" ? "nomic-embed-text-v1.5" : "text-embedding-3-small"
                Accessible.name: "Embedding model"
            }

            Text {
                text: "Dimensions"
                color: root.theme.mutedText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.typeLabel
            }

            SettingsField {
                id: dimensionsField

                theme: root.theme
                Layout.preferredWidth: 120
                placeholderText: root.provider === "local" ? "768" : "1536"
                validator: IntValidator { bottom: 1; top: 8192 }
                Accessible.name: "Embedding dimensions"
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 10

            Text {
                Layout.fillWidth: true
                text: "In use: " + root.runningText()
                    + (root.running.prefixed ? ". Documents and questions get the prefixes this model expects." : ".")
                color: root.theme.mutedText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.textCaptionSize
                wrapMode: Text.Wrap
            }

            DockDialogButton {
                theme: root.theme
                primary: true
                text: "Save"
                enabled: !root.overridden
                onClicked: root.save()
            }
        }

        Text {
            Layout.fillWidth: true
            visible: root.overridden
            text: "ARCHIVIST_EMBEDDING_PROVIDER, _MODEL or _DIMENSIONS is set for this run, so it chooses the model instead."
            color: root.theme.warning
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.textCaptionSize
            wrapMode: Text.Wrap
        }

        Text {
            Layout.fillWidth: true
            visible: root.message.length > 0
            text: root.message
            color: root.messageIsError ? root.theme.warning : root.theme.mutedText
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.textCaptionSize
            wrapMode: Text.Wrap
        }
    }
}
