import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import Archivist.Services 1.0
import "../Tutorials"
import "../Workbench/Studio"

// The Workbench's Agent editor: a sheet at the side of the window, not a
// modal, so the conversation stays usable and can refine the open draft
// (agents_edit). It shows AgentDraftStore's draft; everything it changes
// goes through that store's commands, the same as the Studio inspector.
Popup {
    id: root

    required property var theme
    property bool trying: false
    property bool confirmingClose: false
    property bool confirmingArchive: false
    property string notice: ""

    readonly property bool wide: width >= theme.px(900)
    readonly property var definition: AgentDraftStore.definition
    readonly property var lastChange: AgentDraftStore.lastChange

    function show() {
        trying = false
        confirmingClose = false
        confirmingArchive = false
        notice = ""
        if (!visible) {
            open()
        }
        for (var index = 0; index < AISettings.providers.length; index += 1) {
            AISettings.refreshModelsIfStale(String(AISettings.providers[index].id), 60)
        }
    }

    // Closing with unsaved edits asks once.
    function requestClose() {
        if (AgentDraftStore.dirty && !confirmingClose) {
            confirmingClose = true
            return
        }
        AgentDraftStore.close(true)
        close()
    }

    function openInStudio() {
        if (AgentDraftStore.isNew || AgentDraftStore.dirty) {
            notice = "Save it first; the Studio edits the saved Agent."
            return
        }
        if (Studio.openSavedAgent(AgentDraftStore.agentId).length > 0) {
            close()
        }
    }

    parent: Overlay.overlay
    width: Math.min(parent ? parent.width - theme.px(32) : 640, trying ? theme.px(1040) : theme.px(620))
    // Below the top bar, at the right, leaving the conversation in view.
    y: theme.topbarHeight + theme.px(8)
    height: parent ? parent.height - y - theme.px(12) : 720
    x: parent ? parent.width - width - theme.px(12) : 0
    padding: 0
    modal: false
    focus: true
    closePolicy: Popup.NoAutoClose

    Behavior on width { NumberAnimation { duration: root.theme.motionPanel; easing.type: Easing.OutCubic } }

    enter: Transition {
        NumberAnimation { property: "opacity"; from: 0; to: 1; duration: root.theme.motionPanel; easing.type: Easing.OutCubic }
    }
    exit: Transition {
        NumberAnimation { property: "opacity"; from: 1; to: 0; duration: root.theme.motionFast; easing.type: Easing.InCubic }
    }

    background: Rectangle {
        color: root.theme.surfaceBg
        radius: root.theme.radiusPanel
        border.width: 1
        border.color: root.theme.panelBorder
    }

    Shortcut {
        sequences: [StandardKey.Undo]
        enabled: root.visible && AgentDraftStore.canUndo
        onActivated: AgentDraftStore.undo()
    }
    Shortcut {
        sequences: [StandardKey.Redo]
        enabled: root.visible && AgentDraftStore.canRedo
        onActivated: AgentDraftStore.redo()
    }
    Shortcut {
        sequences: [StandardKey.Save]
        enabled: root.visible && AgentDraftStore.dirty
        onActivated: AgentDraftStore.save()
    }
    Shortcut {
        sequence: "Escape"
        enabled: root.visible
        onActivated: root.requestClose()
    }

    Connections {
        target: AgentDraftStore

        function onEditorRequested() { root.show() }
        function onOpenChanged() {
            if (!AgentDraftStore.isOpen && root.visible) {
                root.close()
            }
        }
        function onAgentSaved(agent, created) {
            root.confirmingClose = false
            root.notice = created ? "Created. It's in your Agents now." : "Saved as a new version."
            noticeTimer.restart()
        }
    }
    Connections {
        target: AgentStore

        function onAgentArchived(agent) {
            if (String(agent.id) === AgentDraftStore.agentId) {
                AgentDraftStore.close(true)
            }
        }
        function onAgentDuplicated(agent) {
            var result = AgentDraftStore.openAgent(String(agent.id), AgentDraftStore.chatId)
            root.notice = result.ok === false ? String(result.message) : "This is the copy. The original is unchanged."
        }
        function onAgentImported(agent) {
            AgentDraftStore.close(true)
            var result = AgentDraftStore.openAgent(String(agent.id), AgentDraftStore.chatId)
            root.notice = result.ok === false ? String(result.message) : "Imported as a new Agent."
        }
        function onAgentExported(agentId, path) {
            root.notice = "Exported to " + path
        }
    }

    Timer {
        id: noticeTimer

        interval: 5000
        onTriggered: root.notice = ""
    }

    FileDialog {
        id: exportDialog

        fileMode: FileDialog.SaveFile
        nameFilters: ["Archivist Agent (*.archivist-agent.json)"]
        onAccepted: AgentStore.exportAgent(AgentDraftStore.agentId, selectedFile.toString())
    }

    FileDialog {
        id: importDialog

        fileMode: FileDialog.OpenFile
        nameFilters: ["Archivist Agent (*.archivist-agent.json)", "JSON (*.json)"]
        onAccepted: AgentStore.importAgent(selectedFile.toString())
    }

    contentItem: Item {
        // ---- header ----
        Item {
            id: header

            x: root.theme.px(18)
            width: parent.width - root.theme.px(36)
            height: root.theme.px(52)

            Column {
                anchors.left: parent.left
                anchors.right: headerActions.left
                anchors.rightMargin: root.theme.px(10)
                anchors.verticalCenter: parent.verticalCenter
                spacing: 1

                Text {
                    text: AgentDraftStore.isNew ? "New agent" : AgentDraftStore.builtIn ? "Archivist's assistant" : "Agent"
                    color: root.theme.mutedText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeEyebrow
                    font.letterSpacing: root.theme.textTrackingCaps
                    font.capitalization: Font.AllUppercase
                }
                Text {
                    width: parent.width
                    elide: Text.ElideRight
                    text: {
                        if (root.lastChange.summary) {
                            return String(root.lastChange.summary) + (String(root.lastChange.source) === "conversation" ? " · from the conversation" : "")
                                + (AgentDraftStore.dirty ? " · not saved" : "")
                        }
                        return AgentDraftStore.dirty ? "Not saved yet" : "Saved"
                    }
                    color: String(root.lastChange.source) === "conversation" ? root.theme.accentBright : root.theme.mutedText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeMicro
                }
            }

            Row {
                id: headerActions

                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                spacing: root.theme.px(2)

                StudioButton {
                    theme: root.theme
                    iconName: "undo"
                    enabled: AgentDraftStore.canUndo
                    tip: AgentDraftStore.canUndo ? "Undo: " + AgentDraftStore.undoText : "Nothing to undo"
                    onClicked: AgentDraftStore.undo()
                }
                StudioButton {
                    theme: root.theme
                    iconName: "redo"
                    enabled: AgentDraftStore.canRedo
                    tip: AgentDraftStore.canRedo ? "Redo: " + AgentDraftStore.redoText : "Nothing to redo"
                    onClicked: AgentDraftStore.redo()
                }
                StudioButton {
                    id: moreButton

                    theme: root.theme
                    iconName: "more"
                    tip: "Duplicate, export or archive"
                    visible: !AgentDraftStore.isNew
                    onClicked: moreMenu.open()

                    TutorialTarget { targetId: "agentEditor.export" }

                    Menu {
                        id: moreMenu

                        y: moreButton.height

                        MenuItem {
                            text: "Duplicate"
                            enabled: !AgentDraftStore.dirty
                            onTriggered: AgentStore.duplicateAgent(AgentDraftStore.agentId)
                        }
                        MenuItem {
                            text: "Export…"
                            onTriggered: {
                                var suggested = AgentStore.suggestedExportFile(String(root.definition.name || ""))
                                exportDialog.currentFolder = suggested.folder
                                exportDialog.selectedFile = suggested.file
                                exportDialog.open()
                            }
                        }
                        MenuItem {
                            text: "Archive"
                            enabled: !AgentDraftStore.builtIn
                            onTriggered: root.confirmingArchive = true
                        }
                    }
                }
                StudioButton {
                    theme: root.theme
                    iconName: "close"
                    tip: "Close"
                    onClicked: root.requestClose()
                }
            }

            Rectangle {
                anchors.bottom: parent.bottom
                width: parent.width
                height: 1
                color: root.theme.quietBorder
            }
        }

        // ---- body ----
        Item {
            id: body

            anchors.top: header.bottom
            anchors.bottom: footer.top
            x: 0
            width: parent.width

            Flickable {
                id: scroll

                x: root.theme.px(18)
                y: root.theme.px(14)
                width: (root.trying && root.wide ? parent.width * 0.56 : parent.width) - root.theme.px(36)
                height: parent.height - root.theme.px(14)
                visible: !root.trying || root.wide
                clip: true
                contentWidth: width
                contentHeight: page.implicitHeight + root.theme.px(20)
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                Column {
                    id: page

                    width: scroll.width
                    spacing: root.theme.px(14)

                    // Starters, for a new Agent that hasn't been touched yet.
                    Column {
                        width: parent.width
                        spacing: root.theme.px(6)
                        visible: AgentDraftStore.isNew && !AgentDraftStore.canUndo

                        Text {
                            text: "START FROM"
                            color: root.theme.mutedText
                            font.family: root.theme.bodyFontFamily
                            font.pixelSize: root.theme.typeEyebrow
                            font.letterSpacing: root.theme.textTrackingCaps
                        }
                        Flow {
                            width: parent.width
                            spacing: root.theme.px(4)

                            Repeater {
                                model: AgentDraftStore.starters

                                delegate: StudioButton {
                                    required property var modelData

                                    theme: root.theme
                                    label: String(modelData.title)
                                    tip: String(modelData.summary)
                                    checked: AgentDraftStore.starterId === String(modelData.id)
                                    onClicked: {
                                        AgentDraftStore.close(true)
                                        AgentDraftStore.openNew(String(modelData.id), AgentDraftStore.chatId)
                                    }
                                }
                            }

                            StudioButton {
                                theme: root.theme
                                iconName: "attach"
                                label: "Import…"
                                tip: "Create a new Agent from an exported file"
                                onClicked: importDialog.open()

                                TutorialTarget { targetId: "agentEditor.import" }
                            }
                        }
                    }

                    AgentDefinitionEditor {
                        theme: root.theme
                        width: parent.width
                        model: AgentDraftStore
                        draftStore: true
                        agentId: AgentDraftStore.agentId
                        hueKey: AgentDraftStore.agentId.length > 0 ? AgentDraftStore.agentId : AgentDraftStore.draftId
                        legacy: AgentDraftStore.legacy
                        compiled: AgentDraftStore.compiled
                    }
                }
            }

            AgentTryPanel {
                theme: root.theme
                visible: root.trying
                x: root.wide ? scroll.x + scroll.width + root.theme.px(16) : root.theme.px(18)
                y: root.theme.px(14)
                width: root.wide ? parent.width - x - root.theme.px(18) : parent.width - root.theme.px(36)
                height: parent.height - root.theme.px(24)
            }
        }

        // ---- footer ----
        Item {
            id: footer

            anchors.bottom: parent.bottom
            x: root.theme.px(18)
            width: parent.width - root.theme.px(36)
            height: footerColumn.implicitHeight + root.theme.px(20)

            Rectangle {
                anchors.top: parent.top
                width: parent.width
                height: 1
                color: root.theme.quietBorder
            }

            Column {
                id: footerColumn

                y: root.theme.px(10)
                width: parent.width
                spacing: root.theme.px(8)

                // A newer saved version arrived while editing.
                Rectangle {
                    width: parent.width
                    visible: AgentDraftStore.conflict.message !== undefined
                    height: conflictRow.implicitHeight + root.theme.px(14)
                    radius: root.theme.radiusSmall
                    color: Qt.rgba(root.theme.warning.r, root.theme.warning.g, root.theme.warning.b, 0.08)
                    border.width: 1
                    border.color: Qt.rgba(root.theme.warning.r, root.theme.warning.g, root.theme.warning.b, 0.4)

                    Column {
                        id: conflictRow

                        x: root.theme.px(10)
                        y: root.theme.px(7)
                        width: parent.width - root.theme.px(20)
                        spacing: root.theme.px(6)

                        Text {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            text: "This Agent was saved somewhere else while you were editing"
                                + ((AgentDraftStore.conflict.changed || []).length > 0 ? " (" + AgentDraftStore.conflict.changed.join(", ") + ")" : "")
                                + ". Nothing was overwritten."
                            color: root.theme.appText
                            font.family: root.theme.bodyFontFamily
                            font.pixelSize: root.theme.typeMicro
                        }
                        Row {
                            spacing: root.theme.px(6)

                            StudioButton {
                                theme: root.theme
                                label: "Use the newer one"
                                tip: "Load what was saved and drop these edits"
                                onClicked: AgentDraftStore.reloadTheirs()
                            }
                            StudioButton {
                                theme: root.theme
                                label: "Save mine over it"
                                tip: "The newer one stays in the version history"
                                onClicked: AgentDraftStore.keepMine()
                            }
                        }
                    }
                }

                Text {
                    width: parent.width
                    visible: text.length > 0
                    wrapMode: Text.WordWrap
                    text: AgentDraftStore.errorMessage.length > 0 ? AgentDraftStore.errorMessage
                        : AgentDraftStore.problem.length > 0 ? AgentDraftStore.problem
                        : root.confirmingClose ? "Close without saving? Your changes will be lost."
                        : root.confirmingArchive ? "Archive this Agent? Its conversations and history are kept, and you can restore it."
                        : root.notice
                    color: AgentDraftStore.errorMessage.length > 0 || AgentDraftStore.problem.length > 0 ? root.theme.danger
                        : root.confirmingClose || root.confirmingArchive ? root.theme.warning : root.theme.mutedText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeMicro
                }

                Item {
                    width: parent.width
                    height: root.theme.px(28)

                    Row {
                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: root.theme.px(6)

                        StudioButton {
                            theme: root.theme
                            iconName: "play"
                            label: root.trying ? "Hide try" : "Try agent"
                            checked: root.trying
                            tip: "Talk to this draft as it is now, saved or not"
                            onClicked: root.trying = !root.trying

                            TutorialTarget { targetId: "agentEditor.playground" }
                        }
                        StudioButton {
                            theme: root.theme
                            iconName: "graph"
                            label: "Open in Studio"
                            tip: AgentDraftStore.isNew ? "Create it first, then shape it in the Studio" : "Shape and test it in the Agent Studio"
                            visible: !AgentDraftStore.builtIn
                            enabled: !AgentDraftStore.isNew
                            onClicked: root.openInStudio()
                        }
                    }

                    Row {
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: root.theme.px(6)

                        StudioButton {
                            theme: root.theme
                            label: root.confirmingClose ? "Keep editing" : root.confirmingArchive ? "Keep it" : "Cancel"
                            onClicked: {
                                if (root.confirmingClose || root.confirmingArchive) {
                                    root.confirmingClose = false
                                    root.confirmingArchive = false
                                } else {
                                    root.requestClose()
                                }
                            }
                        }
                        StudioButton {
                            theme: root.theme
                            visible: root.confirmingClose
                            tone: "danger"
                            label: "Discard"
                            onClicked: root.requestClose()
                        }
                        StudioButton {
                            theme: root.theme
                            visible: root.confirmingArchive
                            tone: "danger"
                            label: "Archive"
                            onClicked: {
                                root.confirmingArchive = false
                                AgentStore.archiveAgent(AgentDraftStore.agentId)
                            }
                        }
                        StudioButton {
                            theme: root.theme
                            visible: !root.confirmingClose && !root.confirmingArchive
                            tone: "accent"
                            busy: AgentDraftStore.saving
                            enabled: AgentDraftStore.dirty && AgentDraftStore.problem.length === 0 && !AgentDraftStore.saving
                            label: AgentDraftStore.saving ? "Saving…" : AgentDraftStore.isNew ? "Create agent" : "Save"
                            tip: AgentDraftStore.isNew ? "Create this Agent" : "Save a new version"
                            onClicked: AgentDraftStore.save()
                        }
                    }
                }
            }
        }
    }
}
