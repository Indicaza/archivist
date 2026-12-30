import QtQuick
import QtQuick.Dialogs as Native
import Qt.labs.folderlistmodel
import QtQuick.Controls
import QtQuick.Layouts
import Archivist.Services 1.0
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
        var text = field.text.trim()
        if (!files.length && manage(text)) return
        if (files.length) {
            propose("Send files", "Send " + files.length + " file(s) once to " + modelLabel + "? The reply may retain excerpts.", function() {
                root.submitRequested(text, root.files.slice())
            })
        } else submitRequested(text, [])
    }

    property var staged: ({})
    readonly property var files: staged[hatChatId] || []
    readonly property string modelLabel: String((agent && agent.generation || {}).model || "the configured model")
    readonly property string sourceLabel: libraryName || String((libraries.find(item => String(item.id) === libraryId) || {}).name || "Library")
    property var pendingAction: null
    property string actionChat: ""
    property string actionAgent: ""
    property string notice: ""
    onHatChatIdChanged: notice = ""

    function openAttachments() {
        plusMenu.popup(plusButton, 0, plusButton.height + 6)
    }

    function setFiles(list) {
        var next = Object.assign({}, staged)
        next[hatChatId] = list
        staged = next
    }

    function clearFiles() {
        setFiles([])
    }

    function stage(urls) {
        var list = files.slice()
        for (var url of urls) {
            var path = String(url)
            if (!path.startsWith("file:///")) {
                notice = "Choose local files only."
                return
            }
            if (list.indexOf(path) < 0) list.push(path)
        }
        if (list.length > 8) {
            notice = "Choose at most eight text files."
            return
        }
        notice = ""
        setFiles(list)
    }

    function propose(title, detail, action) {
        actionChat = hatChatId
        actionAgent = agentId
        pendingAction = action
        confirm.title = title
        explanation.text = detail
        confirm.open()
    }

    function choose(item, command) {
        propose("Attach Library", "Use “" + item.name + "” for this chat until removed? Relevant content may go to " + modelLabel + ". Edits still require approval.", function() {
            root.libraryChosen(String(item.id))
            if (command) field.clear()
        })
    }

    function manage(text) {
        if (/^(?:start (?:a )?new (?:conversation|chat)|new chat)[.!]?$/i.test(text)) {
            field.clear()
            Shell.goHome()
            return true
        }
        var attach = /^(?:bring in|attach|use)\s+(?:my |the )?(.+?)\s+library[.!]?$/i.exec(text) || /^@library:(.+)$/i.exec(text)
        var move = /^(?:save|move)\s+(?:this )?(?:chat|conversation)\s+(?:under|to|in)\s+(.+?)[.!]?$/i.exec(text)
        var create = /^create (?:a )?(?:new )?project (?:called |named |for )?(.+?)[.!]?$/i.exec(text)
        if (attach || move) {
            var key = (attach || move)[1].trim().toLowerCase()
            var matches = (attach ? libraries : CollectionStore.collections).filter(item => String(item.name).toLowerCase() === key)
            if (matches.length !== 1 || (move && !hatChatId)) {
                notice = move && !hatChatId ? "Start the chat before moving it." : "Use one exact, unique name."
            } else if (attach) {
                choose(matches[0], true)
            } else {
                propose("Move chat", "Move to “" + matches[0].name + "”? Sources stay unchanged.", function() {
                    ChatStore.updateChat(root.hatChatId, {projectId: String(matches[0].id)})
                    field.clear()
                })
            }
            return true
        }
        if (create) {
            propose("New project", "Create “" + create[1] + "” without adding resources?", function() {
                CollectionStore.createCollection(create[1], "", [], [], [], "")
                field.clear()
            })
            return true
        }
        if (/^(?:remove|detach) (?:that |the |this )?library(?: from this (?:conversation|chat))?[.!]?$/i.test(text)) {
            if (!libraryId) notice = "No Library is attached."
            else propose("Remove Library", "Stop using " + sourceLabel + " for future turns? Earlier messages remain.", function() {
                root.libraryChosen("")
                field.clear()
            })
            return true
        }
        return false
    }

    Native.FolderDialog {
        id: directoryPicker
        title: "Review text files in a folder"
        onAccepted: {
            directoryReview.open()
        }
    }

    Loader {
        id: folderLoader
        active: directoryReview.visible
        sourceComponent: FolderListModel {
            folder: directoryPicker.selectedFolder
            showDirs: false
            showHidden: false
            showOnlyReadable: true
            nameFilters: ["*.md", "*.txt", "*.csv", "*.rst", "*.js", "*.ts", "*.cpp", "*.h", "*.qml", "*.py"]
        }
    }

    Dialog {
        id: directoryReview
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(440, parent.width - 32)
        modal: true
        title: "Review folder"
        standardButtons: Dialog.Cancel
        contentItem: ColumnLayout {
            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                text: "Choose up to eight text files (32 KiB total). Subfolders, hidden files and unsupported types are omitted."
            }
            ListView {
                Layout.fillWidth: true
                Layout.preferredHeight: 240
                clip: true
                model: folderLoader.item
                delegate: CheckDelegate {
                    required property url fileUrl
                    required property string fileName
                    required property int fileSize
                    width: ListView.view.width
                    text: fileName + "   ·   " + Math.ceil(fileSize / 1024) + " KiB"
                    enabled: fileSize <= 32768
                    checked: root.files.indexOf(String(fileUrl)) >= 0
                    onClicked: {
                        if (root.files.indexOf(String(fileUrl)) >= 0) {
                            root.setFiles(root.files.filter(file => file !== String(fileUrl)))
                        } else root.stage([fileUrl])
                    }
                }
            }
            Button {
                text: "Done"
                onClicked: directoryReview.accept()
            }
        }
        property var original: []
        property string originalChat
        onAboutToShow: {
            originalChat = root.hatChatId
            original = root.files.slice()
        }
        onRejected: if (originalChat === root.hatChatId) root.setFiles(original)
    }

    Native.FileDialog {
        id: picker
        title: "Attach UTF-8 text files · 32 KiB total"
        fileMode: Native.FileDialog.OpenFiles
        onAccepted: root.stage(selectedFiles)
    }

    Dialog {
        id: confirm
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(410, parent.width - 24)
        modal: true
        standardButtons: Dialog.Ok | Dialog.Cancel
        contentItem: Label {
            id: explanation
            wrapMode: Text.Wrap
            textFormat: Text.PlainText
        }
        onAccepted: {
            if (root.actionChat === root.hatChatId && root.actionAgent === root.agentId && root.pendingAction && !root.sending && !ChatStore.mutating && !ChatStore.responding) {
                root.notice = ""
                root.pendingAction()
            } else root.notice = "Chat changed or busy. Try again."
        }
        onClosed: root.pendingAction = null
    }

    Connections {
        target: ChatStore
        function onChatUpdated(chat) {
            if (String(chat.id) === root.hatChatId) root.notice = "Chat updated"
        }
        function onErrorMessageChanged() {
            if (ChatStore.errorMessage && (root.syncHomeDraft === Shell.homeActive)) root.notice = ChatStore.errorMessage
        }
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
        height: Math.round(root.fieldHeight + toolbar.height + 18 + sources.height)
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

        Flickable {
            id: sources
            x: 12
            y: 6
            width: parent.width - 62
            height: root.files.length || root.libraryId || root.notice ? 36 : 0
            clip: true
            contentWidth: chips.width
            contentHeight: height
            boundsBehavior: Flickable.StopAtBounds
            Row {
                id: chips
                spacing: 4
                HomeChip {
                    visible: root.notice.length > 0
                    theme: root.theme
                    width: Math.min(implicitWidth, sources.width)
                    label: root.notice + "  ×"
                    toolTipText: root.notice
                    onClicked: root.notice = ""
                }
                HomeChip {
                    visible: root.libraryId.length > 0
                    theme: root.theme
                    iconName: "folder"
                    label: root.sourceLabel + "  ×"
                    enabled: !ChatStore.responding && !ChatStore.mutating
                    toolTipText: "Library · until removed · click to detach"
                    onClicked: root.libraryChosen("")
                }
                Repeater {
                    model: root.files
                    delegate: HomeChip {
                        required property string modelData
                        required property int index
                        theme: root.theme
                        iconName: "file-text"
                        label: modelData.split("/").pop() + "  ×"
                        toolTipText: modelData + "\nOnly this message · click to remove"
                        onClicked: root.setFiles(root.files.filter((item, i) => i !== index))
                    }
                }
            }
        }

        ScrollView {
            id: fieldScroll

            x: 12
            y: 8 + sources.height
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

    Menu {
        id: plusMenu

        MenuItem {
            text: "Attach text files…"
            onTriggered: picker.open()
        }
        MenuItem {
            text: "Choose from folder…"
            onTriggered: directoryPicker.open()
        }
        MenuItem {
            text: "Attach Library…"
            enabled: root.libraries.length > 0
            onTriggered: libraryMenu.popup()
        }
        MenuItem {
            text: "Inspect sources…"
            onTriggered: root.propose("Sources", (root.libraryId ? root.sourceLabel + " · until removed" : "No Library") +
                "\n" + root.files.join("\n") + "\nFiles go only with this turn. Replies may keep excerpts.\nModel: " + root.modelLabel, function() {})
        }

        MenuItem {
            visible: root.syncHomeDraft && root.projectName.length > 0
            text: root.projectName.length > 0 ? "Add a folder to " + root.projectName : "Add a folder"
            enabled: root.projectName.length > 0
            onTriggered: root.addFolderRequested()
        }

        MenuItem {
            visible: root.syncHomeDraft
            text: "New project…"
            onTriggered: root.newProjectRequested()
        }
    }

    Menu {
        id: libraryMenu

        Repeater {
            model: root.libraries

            delegate: MenuItem {
                required property var modelData

                text: String(modelData.name || "Folder")
                checkable: true
                checked: String(modelData.id) === root.libraryId
                onTriggered: root.choose(modelData, false)
            }
        }
    }

    Menu {
        id: agentMenu

        Repeater {
            model: root.agents

            delegate: MenuItem {
                required property var modelData

                text: root.agentLabel(modelData)
                checkable: true
                checked: root.agent && String(modelData.id) === String(root.agent.id)
                onTriggered: root.agentChosen(String(modelData.id))
            }
        }
    }
}
