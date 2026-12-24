import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import Archivist.Services 1.0
import "../Tutorials"
import "../Workbench/Studio"

// The Workbench's Agent editor: a centered modal laid out like a page, with
// wide margins and the definition read top to bottom. It shows
// AgentDraftStore's draft; everything it changes goes through that store's
// commands, the same as the Studio inspector. Being modal, it keeps the
// conversation behind it out of reach while it is open. "Refine in chat"
// tucks it into a pill and keeps the draft open beside that chat, so the
// conversation can edit it (agents_edit), as in the Studio; the pill brings
// the editor back.
Popup {
    id: root

    required property var theme
    property bool trying: false
    // Tucked into the pill: the draft stays open, the chat is usable.
    property bool tucked: false
    property bool confirmingClose: false
    property bool confirmingArchive: false
    property string notice: ""
    // A new Agent's chosen photo, kept until it is created: {url, source}.
    property var pendingAvatar: ({})
    readonly property string avatarSource: String(pendingAvatar.url || "")

    readonly property bool wide: width >= theme.px(980)
    // The page's margins, like a document's.
    readonly property int pageMargin: theme.px(wide && !trying ? 64 : 44)
    readonly property var definition: AgentDraftStore.definition
    readonly property var lastChange: AgentDraftStore.lastChange

    function show() {
        tucked = false
        trying = false
        confirmingClose = false
        confirmingArchive = false
        notice = ""
        pendingAvatar = ({})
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

    function tuck() {
        tucked = true
        close()
    }

    function chooseAvatar() {
        avatarDialog.open()
    }

    function useAvatar(fileUrl) {
        if (AgentDraftStore.isNew) {
            var preview = AgentStore.previewAvatar(fileUrl)
            if (preview.ok === false) {
                notice = String(preview.message)
            } else {
                pendingAvatar = preview
                notice = "The photo is used once the Agent is created."
            }
            return
        }
        var result = AgentStore.setAvatar(AgentDraftStore.agentId, fileUrl)
        notice = result.ok === false ? String(result.message) : "Photo updated."
        noticeTimer.restart()
    }

    function removeAvatar() {
        if (AgentDraftStore.isNew) {
            pendingAvatar = ({})
        } else {
            AgentStore.clearAvatar(AgentDraftStore.agentId)
        }
    }

    readonly property bool hasAvatar: {
        void AgentStore.avatarRevision
        return AgentDraftStore.isNew ? avatarSource.length > 0 : AgentStore.avatarUrl(AgentDraftStore.agentId).length > 0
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

    // Centered over everything, the rest of the window dimmed behind it.
    parent: Overlay.overlay
    z: 1000
    width: Math.min(parent ? parent.width - theme.px(64) : 760, trying ? theme.px(1240) : theme.px(780))
    height: Math.min(parent ? parent.height - theme.px(56) : 860, theme.px(980))
    x: parent ? Math.round((parent.width - width) / 2) : 0
    y: parent ? Math.round((parent.height - height) / 2) : 0
    padding: 0
    modal: true
    focus: true
    // Unsaved edits must not vanish on a stray click outside.
    closePolicy: Popup.NoAutoClose

    Behavior on width { NumberAnimation { duration: root.theme.reducedMotion ? 0 : root.theme.motionPanel; easing.type: Easing.OutCubic } }

    enter: Transition {
        ParallelAnimation {
            NumberAnimation { property: "opacity"; from: 0.0; to: 1.0; duration: root.theme.reducedMotion ? 0 : root.theme.motionModalLaunch; easing.type: Easing.OutCubic }

            SequentialAnimation {
                NumberAnimation { property: "scale"; from: root.theme.reducedMotion ? 1.0 : 0.94; to: root.theme.reducedMotion ? 1.0 : root.theme.modalOvershootScale; duration: root.theme.reducedMotion ? 0 : root.theme.motionModalLaunch; easing.type: Easing.OutCubic }
                NumberAnimation { property: "scale"; to: 1.0; duration: root.theme.reducedMotion ? 0 : root.theme.motionModalSettle; easing.type: Easing.OutQuad }
            }
        }
    }
    exit: Transition {
        ParallelAnimation {
            NumberAnimation { property: "opacity"; from: 1.0; to: 0.0; duration: root.theme.reducedMotion ? 0 : root.theme.motionModalClose; easing.type: Easing.InCubic }
            NumberAnimation { property: "scale"; from: 1.0; to: root.theme.reducedMotion ? 1.0 : 0.96; duration: root.theme.reducedMotion ? 0 : root.theme.motionModalClose; easing.type: Easing.InCubic }
        }
    }

    Overlay.modal: Rectangle {
        color: "#b3090908"
        opacity: root.opacity
    }

    background: Rectangle {
        color: root.theme.surfaceBg
        radius: root.theme.radiusLarge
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
            if (!AgentDraftStore.isOpen) {
                root.tucked = false
                if (root.visible) {
                    root.close()
                }
            }
        }
        function onAgentSaved(agent, created) {
            root.confirmingClose = false
            if (created && root.pendingAvatar.source) {
                AgentStore.setAvatar(String(agent.id), String(root.pendingAvatar.source))
                root.pendingAvatar = ({})
            }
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
        id: avatarDialog

        fileMode: FileDialog.OpenFile
        nameFilters: ["Images (*.png *.jpg *.jpeg *.webp *.gif *.bmp)"]
        onAccepted: root.useAvatar(selectedFile.toString())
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

            x: root.theme.px(24)
            width: parent.width - root.theme.px(40)
            height: root.theme.px(56)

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
                    iconName: "chat"
                    label: "Refine in chat"
                    visible: AgentDraftStore.chatId.length > 0
                    tip: "Tuck the editor away and ask the chat to change this draft. You still save it."
                    onClicked: root.tuck()
                }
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
                            text: root.hasAvatar ? "Change photo…" : "Add photo…"
                            onTriggered: root.chooseAvatar()
                        }
                        MenuItem {
                            text: "Remove photo"
                            enabled: root.hasAvatar
                            onTriggered: root.removeAvatar()
                        }
                        MenuSeparator {}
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

            // The page: the definition with a document's margins, its
            // lines kept to a comfortable reading width.
            Flickable {
                id: scroll

                width: root.trying && root.wide ? Math.round(parent.width * 0.58) : parent.width
                height: parent.height
                visible: !root.trying || root.wide
                clip: true
                contentWidth: width
                contentHeight: page.implicitHeight + root.theme.px(48) + root.theme.px(64)
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                Column {
                    id: page

                    y: root.theme.px(44)
                    x: Math.max(root.pageMargin, Math.round((scroll.width - root.theme.px(640)) / 2))
                    width: scroll.width - 2 * x
                    spacing: root.theme.px(26)

                    // Starters, for a new Agent that hasn't been touched yet.
                    Column {
                        width: parent.width
                        spacing: root.theme.px(6)
                        visible: AgentDraftStore.isNew && !AgentDraftStore.canUndo

                        Text {
                            text: "START FROM A STARTER"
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
                        document: true
                        portraitEditable: true
                        portraitSource: root.avatarSource
                        onPortraitClicked: root.chooseAvatar()
                    }
                }
            }

            Rectangle {
                visible: root.trying && root.wide
                x: scroll.width
                width: 1
                height: parent.height
                color: root.theme.quietBorder
            }

            AgentTryPanel {
                theme: root.theme
                visible: root.trying
                x: root.wide ? scroll.width + root.theme.px(20) : root.theme.px(24)
                y: root.theme.px(20)
                width: root.wide ? parent.width - x - root.theme.px(20) : parent.width - root.theme.px(48)
                height: parent.height - root.theme.px(40)
            }
        }

        // ---- footer ----
        Item {
            id: footer

            anchors.bottom: parent.bottom
            x: root.theme.px(24)
            width: parent.width - root.theme.px(48)
            height: footerColumn.implicitHeight + root.theme.px(28)

            Rectangle {
                anchors.top: parent.top
                width: parent.width
                height: 1
                color: root.theme.quietBorder
            }

            Column {
                id: footerColumn

                y: root.theme.px(14)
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

    // The tucked editor: the draft's name, where its last change came from,
    // and the way back. Above the workspace, never over the composer.
    Popup {
        id: pill

        parent: Overlay.overlay
        visible: root.tucked && AgentDraftStore.isOpen && !root.visible
        modal: false
        focus: false
        closePolicy: Popup.NoAutoClose
        x: parent ? Math.round((parent.width - width) / 2) : 0
        y: root.theme.px(52)
        padding: 0
        z: 999

        background: Rectangle {
            radius: height / 2
            color: root.theme.surfaceBg
            border.width: 1
            border.color: pillHover.hovered ? root.theme.panelBorder : root.theme.quietBorder

            Behavior on border.color { ColorAnimation { duration: root.theme.motionFast } }
        }

        contentItem: Row {
            leftPadding: root.theme.px(6)
            rightPadding: root.theme.px(6)
            topPadding: root.theme.px(4)
            bottomPadding: root.theme.px(4)
            spacing: root.theme.px(8)

            HoverHandler { id: pillHover }

            AgentPortrait {
                anchors.verticalCenter: parent.verticalCenter
                theme: root.theme
                agentId: AgentDraftStore.agentId
                name: String(root.definition.name || "")
                size: root.theme.px(22)
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: "Editing " + String(root.definition.name || "an agent")
                    + (AgentDraftStore.dirty ? ", unsaved" : "")
                    + (String(root.lastChange.source) === "conversation" ? " · changed from the chat" : "")
                color: root.theme.appText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.typeLabel
            }
            StudioButton {
                anchors.verticalCenter: parent.verticalCenter
                theme: root.theme
                label: "Open editor"
                tip: "Bring the editor back"
                onClicked: root.show()
            }
        }
    }
}
