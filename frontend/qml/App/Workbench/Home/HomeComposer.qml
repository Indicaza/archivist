import QtQuick
import QtQuick.Dialogs as Native
import QtQuick.Controls
import QtQuick.Layouts
import Archivist.Services 1.0
import "../Dock"
import "../../Icons"
import "../../Hats"

// Home's composer: the centerpiece. A roomy field over a quiet toolbar
// (add, where the conversation starts, who answers) and one Send button.
// Sending starts a new conversation.
//
// The draft belongs to Home (Shell.homeDraft), not to this field: leaving
// Home, switching projects or restarting keeps it. It's cleared only once
// the conversation exists and the message went out.
FocusScope {
    id: root

    required property var theme
    // [{ id, name }] the conversation can be started in.
    property var libraries: []
    property string libraryId: ""
    // Libraries to offer with one click when the conversation reads none
    // (its project's). Choosing one is the person's choice (0005); nothing
    // is linked until they click it.
    property var suggestedLibraries: []
    property var dismissedSuggestions: ({})
    readonly property var suggestion: {
        if (libraryId.length > 0 || ChatStore.responding) return null
        for (var index = 0; index < suggestedLibraries.length; index += 1) {
            var candidate = suggestedLibraries[index]
            if (!dismissedSuggestions[hatChatId + ":" + String(candidate.id)]) return candidate
        }
        return null
    }
    property string libraryName: ""
    property string projectName: ""
    // [{ id, name, generation }] who can answer; empty hides the chip.
    property var agents: []
    property string agentId: ""
    // Why sending isn't possible right now; empty when it is.
    property string blockedReason: ""
    property string placeholder: "Ask Archivist anything"
    property bool sending: false
    // A reply is streaming somewhere: Send becomes Stop.
    property bool streaming: false
    // Home's own draft (Shell.homeDraft). Off when another owner keeps the
    // text, such as the workspace's compact chat composer (ChatDrafts).
    property bool syncHomeDraft: true
    // The "+" menu (add a folder, new project).
    property bool showAdd: true
    // An expand button beside Send: grow into the docked workbench.
    property bool showExpand: false
    // An options button beside Expand: where the composer sits.
    property bool showOptions: false
    property string optionsToolTip: "Options"
    // Floating over content (the workspace's compact chat): a raised,
    // slightly lighter bubble with a lit top edge. Its owner draws the
    // shadow underneath.
    property bool floating: false
    property string expandToolTip: "Expand"
    // The Hat replies use, above Send: the conversation's (hatChatId) or,
    // for a new one, the Hat being worn. Pressing it opens the Hat picker.
    property bool showHat: true
    property string hatChatId: ""
    readonly property var hat: {
        void Hats.revision
        var id = hatChatId.length > 0 ? Hats.chatHat(hatChatId) : ""
        return id.length > 0 ? Hats.hatById(id) : Hats.activeHat
    }

    readonly property alias input: field
    readonly property bool hasText: field.text.trim().length > 0
    readonly property bool canSend: blockedReason.length === 0 && !sending && hasText
    readonly property bool focused: field.activeFocus
    readonly property var agent: {
        for (var index = 0; index < agents.length; index += 1) {
            if (String(agents[index].id) === agentId) {
                return agents[index]
            }
        }
        return agents.length > 0 ? agents[0] : null
    }

    signal submitRequested(string text, var files)
    signal stopRequested()
    signal libraryChosen(string libraryId)
    signal agentChosen(string agentId)
    signal addFolderRequested()
    signal newProjectRequested()
    signal expandRequested()
    signal optionsRequested(Item source)

    function submit() {
        if (!canSend) {
            return
        }
        submitRequested(field.text.trim(), ChatDrafts.attachmentPaths(hatChatId))
    }

    // Files staged for this conversation's next message. They live in
    // ChatDrafts, shared with every other composer for the same chat, and
    // go with one message only.
    readonly property var files: {
        void ChatDrafts.attachmentRevision
        return ChatDrafts.attachments(hatChatId)
    }
    readonly property string sourceLabel: libraryName || String((libraries.find(item => String(item.id) === libraryId) || {}).name || "Library")
    // Why a file wasn't added, until dismissed or the chat changes.
    property string notice: ""
    onHatChatIdChanged: notice = ""

    function openAttachments() {
        plusMenu.popup(plusButton, 0, plusButton.height + 6)
    }

    function stage(urls) {
        notice = ChatDrafts.addAttachments(hatChatId, urls)
    }

    function sizeLabel(bytes) {
        var value = Number(bytes || 0)
        if (value >= 1024 * 1024) return (value / (1024 * 1024)).toFixed(1) + " MB"
        if (value >= 1024) return Math.round(value / 1024) + " KB"
        return value + " bytes"
    }

    Connections {
        target: ChatStore

        // The message came back (ChatDrafts restored it): say why here.
        function onSendFailed(chatId, content, files, error) {
            if (String(chatId) === root.hatChatId || (root.hatChatId.length === 0 && root.syncHomeDraft)) {
                root.notice = String(error || "")
            }
        }
    }

    Native.FileDialog {
        id: picker
        title: "Attach files to this message"
        fileMode: Native.FileDialog.OpenFiles
        nameFilters: ChatDrafts.fileFilters
        onAccepted: root.stage(selectedFiles)
    }

    function focusInput() {
        field.forceActiveFocus()
        field.cursorPosition = field.length
    }

    function setText(text) {
        field.text = text
        focusInput()
    }

    function agentLabel(entry) {
        if (!entry) {
            return ""
        }
        var name = String(entry.name || "Agent")
        var model = String((entry.generation || {}).model || "")
        return model.length > 0 ? name + " · " + model : name
    }

    readonly property real fieldHeight: Math.min(260, Math.max(field.implicitHeight, 28 + root.theme.textBodySize * 1.5))

    implicitHeight: card.height
    activeFocusOnTab: true

    // Soft shadow: two offset layers, no blur pass.
    Rectangle {
        visible: !root.floating
        x: 2
        y: 10
        width: card.width - 4
        height: card.height
        radius: card.radius
        color: root.theme.withAlpha(root.theme.homeShadow, root.focused ? 0.22 : 0.14)

        Behavior on color {
            enabled: !root.theme.reducedMotion
            ColorAnimation { duration: root.theme.motionHover }
        }
    }

    // Focus ring: a faint wash of the accent around the card.
    Rectangle {
        anchors.fill: card
        anchors.margins: -3
        radius: card.radius + 3
        color: "transparent"
        border.width: 3
        border.color: root.theme.withAlpha(root.theme.accent, 0.13)
        opacity: root.focused ? 1 : 0

        Behavior on opacity {
            enabled: !root.theme.reducedMotion
            NumberAnimation { duration: root.theme.motionHover }
        }
    }

    Rectangle {
        id: card

        width: parent.width
        height: Math.round(root.fieldHeight + toolbar.height + 18 + (sources.height > 0 ? sources.height + 4 : 0))
        radius: root.floating ? root.theme.compactComposerRadius : root.theme.homeComposerRadius
        color: {
            var base = root.floating ? root.theme.compactComposerBg : root.theme.homeComposerBg
            return root.focused ? Qt.lighter(base, 1.05) : base
        }
        border.width: 1
        border.color: root.focused
            ? root.theme.homeComposerFocusBorder
            : root.floating
                ? (hover.hovered ? root.theme.compactComposerBorderHover : root.theme.compactComposerBorder)
                : hover.hovered ? root.theme.homeCardBorderHover : root.theme.homeCardBorder

        // A lit top edge: the bubble catches light above the page.
        Rectangle {
            visible: root.floating
            anchors.fill: parent
            anchors.margins: 1
            radius: parent.radius - 1
            color: "transparent"
            border.width: 1
            border.color: root.theme.compactComposerHighlight
        }

        Behavior on height {
            enabled: !root.theme.reducedMotion
            NumberAnimation { duration: root.theme.motionFast; easing.type: Easing.OutCubic }
        }

        Behavior on border.color {
            enabled: !root.theme.reducedMotion
            ColorAnimation { duration: root.theme.motionHover }
        }

        Behavior on color {
            enabled: !root.theme.reducedMotion
            ColorAnimation { duration: root.theme.motionHover }
        }

        HoverHandler {
            id: hover
        }

        // A click anywhere on the card that isn't a control puts the caret
        // in the field.
        MouseArea {
            anchors.fill: parent
            cursorShape: Qt.IBeamCursor
            onClicked: root.focusInput()
        }

        DropArea {
            anchors.fill: parent
            onDropped: function(drop) {
                if (drop.hasUrls) {
                    root.stage(drop.urls)
                    drop.acceptProposedAction()
                }
            }
        }

        // What goes with the next message: the conversation's Library
        // (until removed) and files staged for this message only.
        Flickable {
            id: sources
            x: 12
            y: 10
            width: parent.width - 24
            height: root.files.length || root.libraryId || root.notice || root.suggestion ? 28 : 0
            clip: true
            contentWidth: chips.width
            contentHeight: height
            interactive: contentWidth > width
            boundsBehavior: Flickable.StopAtBounds
            Row {
                id: chips
                spacing: 6
                ComposerSourceChip {
                    visible: root.libraryId.length > 0
                    theme: root.theme
                    iconName: "library"
                    label: root.sourceLabel
                    removable: !ChatStore.responding && !ChatStore.mutating
                    removeLabel: "Stop using"
                    toolTipText: "This chat can read " + root.sourceLabel + " until you remove it."
                    onRemoveRequested: root.libraryChosen("")
                }
                ComposerSourceChip {
                    visible: root.suggestion !== null
                    theme: root.theme
                    suggestion: true
                    iconName: "library"
                    label: root.suggestion ? "Read " + String(root.suggestion.name || "this Library") : ""
                    removeLabel: "Not now"
                    toolTipText: root.suggestion
                        ? "Let this chat read " + String(root.suggestion.name || "the Library") + ", from this project. Nothing is linked until you click."
                        : ""
                    onActivated: if (root.suggestion) root.libraryChosen(String(root.suggestion.id))
                    onRemoveRequested: {
                        if (!root.suggestion) return
                        var next = Object.assign({}, root.dismissedSuggestions)
                        next[root.hatChatId + ":" + String(root.suggestion.id)] = true
                        root.dismissedSuggestions = next
                    }
                }
                Repeater {
                    model: root.files
                    delegate: ComposerSourceChip {
                        required property var modelData
                        theme: root.theme
                        iconName: "file-text"
                        label: String(modelData.name || "")
                        detail: root.sizeLabel(modelData.bytes)
                        toolTipText: String(modelData.path || "") + "\nGoes with this message only."
                        onRemoveRequested: ChatDrafts.removeAttachment(root.hatChatId, String(modelData.path))
                    }
                }
                ComposerSourceChip {
                    visible: root.notice.length > 0
                    theme: root.theme
                    warning: true
                    label: root.notice
                    removeLabel: "Dismiss"
                    toolTipText: root.notice
                    onRemoveRequested: root.notice = ""
                }
            }
        }

        ScrollView {
            id: fieldScroll

            x: 12
            y: 8 + (sources.height > 0 ? sources.height + 4 : 0)
            // Leaves the Hat its corner.
            width: parent.width - 24 - (hatButton.visible ? hatButton.width + 6 : 0)
            height: root.fieldHeight
            clip: true

            TextArea {
                id: field

                Component.onCompleted: {
                    if (root.syncHomeDraft) {
                        text = Shell.homeDraft
                    }
                }
                onTextChanged: {
                    if (root.syncHomeDraft && text !== Shell.homeDraft) {
                        Shell.homeDraft = text
                    }
                }
                enabled: !root.sending
                placeholderText: root.blockedReason.length > 0 ? root.blockedReason : root.placeholder
                placeholderTextColor: root.theme.composerPlaceholder
                color: root.theme.appText
                selectionColor: root.theme.messageSelectionBg
                selectedTextColor: root.theme.messageSelectionText
                font.family: root.theme.chatFontFamily
                font.pixelSize: root.theme.textBodySize + 1
                wrapMode: TextEdit.Wrap
                leftPadding: 8
                rightPadding: 8
                topPadding: 12
                bottomPadding: 8
                Accessible.name: "Message"
                Accessible.description: root.blockedReason

                Keys.onPressed: function(event) {
                    var returnPressed = event.key === Qt.Key_Return || event.key === Qt.Key_Enter
                    var shiftPressed = (event.modifiers & Qt.ShiftModifier) !== 0
                    if (returnPressed && !shiftPressed) {
                        root.submit()
                        event.accepted = true
                    }
                }

                background: Item {}

                // The draft changed elsewhere (sent, so cleared).
                Connections {
                    target: Shell
                    enabled: root.syncHomeDraft

                    function onHomeDraftChanged() {
                        if (field.text !== Shell.homeDraft) {
                            field.text = Shell.homeDraft
                        }
                    }
                }
            }
        }

        // Above Send, lined up with it.
        HatButton {
            id: hatButton

            visible: root.showHat && String(root.hat.id || "").length > 0
            theme: root.theme
            size: 22
            x: parent.width - 10 - sendButton.width / 2 - width / 2
            y: 14
            hat: root.hat
            tipPlacement: "above"
            tipAlign: "end"
            onClicked: Hats.openPicker(root.hatChatId)
        }

        RowLayout {
            id: toolbar

            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.leftMargin: 10
            anchors.rightMargin: 10
            anchors.bottomMargin: 10
            height: 36
            spacing: 4

            HomeChip {
                id: plusButton

                visible: root.showAdd
                theme: root.theme
                iconName: "add"
                round: true
                toolTipText: "Attach files or a Library"
                Accessible.name: "Add"
                onClicked: root.openAttachments()
            }

            HomeChip {
                id: agentButton

                visible: root.agent !== null
                theme: root.theme
                iconName: "agent"
                label: root.agentLabel(root.agent)
                menu: root.agents.length > 1
                enabled: !root.sending
                Layout.maximumWidth: Math.max(120, toolbar.width * 0.42)
                toolTipText: root.agents.length > 1 ? "Choose who answers" : "Answers with " + root.agentLabel(root.agent)
                Accessible.name: "Answered by " + root.agentLabel(root.agent)
                onClicked: {
                    if (root.agents.length > 1) {
                        agentMenu.popup(agentButton, 0, agentButton.height + 6)
                    }
                }
            }

            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true
            }

            Text {
                Layout.alignment: Qt.AlignVCenter
                Layout.rightMargin: 6
                text: root.streaming && !root.hasText ? "Archivist is answering" : "⏎ to send  ·  ⇧⏎ new line"
                color: root.theme.withAlpha(root.theme.mutedText, 0.8)
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.textCaptionSize
                opacity: (root.focused && root.hasText) || (root.streaming && !root.hasText) ? 1 : 0
                visible: opacity > 0 && toolbar.width > 460

                Behavior on opacity {
                    enabled: !root.theme.reducedMotion
                    NumberAnimation { duration: root.theme.motionHover }
                }
            }

            HomeChip {
                id: optionsButton

                objectName: "composer.options"
                visible: root.showOptions
                theme: root.theme
                iconName: "more"
                round: true
                toolTipText: root.optionsToolTip
                Accessible.name: root.optionsToolTip
                onClicked: root.optionsRequested(optionsButton)
            }

            HomeChip {
                id: expandButton

                visible: root.showExpand
                theme: root.theme
                objectName: "composer.expand"
                iconName: "expand"
                round: true
                toolTipText: root.expandToolTip
                Accessible.name: root.expandToolTip
                onClicked: root.expandRequested()
            }

            HomeSendButton {
                id: sendButton

                theme: root.theme
                mode: root.sending
                    ? "sending"
                    : root.streaming && !root.canSend
                        ? "stop"
                        : root.canSend ? "ready" : "idle"
                onSendRequested: root.submit()
                onStopRequested: root.stopRequested()
            }
        }
    }

    DockMenu {
        id: plusMenu

        theme: root.theme

        DockMenuItem {
            theme: root.theme
            text: "Attach files…"
            onTriggered: picker.open()
        }

        DockMenu {
            theme: root.theme
            title: "Read a Library"
            enabled: root.libraries.length > 0

            Repeater {
                model: root.libraries

                delegate: DockMenuItem {
                    required property var modelData

                    theme: root.theme

                    text: String(modelData.name || "Folder")
                    checkable: true
                    checked: String(modelData.id) === root.libraryId
                    onTriggered: root.libraryChosen(String(modelData.id) === root.libraryId ? "" : String(modelData.id))
                }
            }
        }

        DockMenuItem {
            theme: root.theme
            visible: root.syncHomeDraft && root.projectName.length > 0
            text: root.projectName.length > 0 ? "Add a folder to " + root.projectName : "Add a folder"
            enabled: root.projectName.length > 0
            onTriggered: root.addFolderRequested()
        }

        DockMenuItem {
            theme: root.theme
            visible: root.syncHomeDraft
            text: "New project…"
            onTriggered: root.newProjectRequested()
        }
    }

    DockMenu {
        id: agentMenu

        theme: root.theme

        Repeater {
            model: root.agents

            delegate: DockMenuItem {
                required property var modelData

                theme: root.theme

                text: root.agentLabel(modelData)
                checkable: true
                checked: root.agent && String(modelData.id) === String(root.agent.id)
                onTriggered: root.agentChosen(String(modelData.id))
            }
        }
    }
}
