import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import Archivist.Services 1.0
import "../Icons"
import "../Agents"
import "../Workbench/Studio"

// The Hat editor: a calm, centered page. A Hat's face (picture or icon,
// name, one line), three short fields, then what Archivist learned and the
// rest under "More". It also edits the person's own preferences that apply
// in every Hat (kind "profile"). Nothing is saved until Save; closing with
// changes asks once.
Popup {
    id: root

    required property var theme
    property string kind: "hat"
    property string hatId: ""
    property string section: ""
    property string notice: ""
    property string confirming: "" // "close" | "delete" | "clear"
    // Appearance and settings while editing (text lives in the fields).
    property string draftIcon: ""
    property string draftImage: ""
    property string draftColor: ""
    property bool draftLearning: true
    property bool draftShare: false

    readonly property bool isProfile: kind === "profile"
    readonly property bool isNew: !isProfile && hatId.length === 0
    readonly property var hat: {
        void Hats.hats
        return hatId.length > 0 ? Hats.hatById(hatId) : ({})
    }
    readonly property var source: isProfile ? Hats.profile : hat
    readonly property var settings: source.settings || ({})
    readonly property bool archived: !isProfile && !isNew && hat.archivedAt !== undefined && hat.archivedAt !== null && String(hat.archivedAt).length > 0
    readonly property var limits: Hats.limits()
    readonly property int pageMargin: theme.px(36)
    readonly property string draftImageUrl: {
        if (draftImage.length === 0) return ""
        if (draftImage === String(hat.image || "")) return String(hat.imageUrl || "")
        return pendingPreview
    }

    readonly property bool dirty: {
        if (!visible) return false
        if (aboutField.text !== String(source.about || "")) return true
        if (workField.text !== String(source.workingStyle || "")) return true
        if (communicationField.text !== String(source.communication || "")) return true
        if (isProfile) return false
        // A new Hat has changes once something is typed or chosen.
        if (isNew) return nameField.text.trim().length + descriptionField.text.trim().length > 0
            || draftIcon.length > 0 || draftImage.length > 0
        if (nameField.text.trim() !== String(hat.name || "")) return true
        if (descriptionField.text.trim() !== String(hat.description || "")) return true
        if (draftIcon !== String(hat.icon || "") || draftColor !== String(hat.color || "")) return true
        if (draftImage !== String(hat.image || "")) return true
        if (draftLearning !== Boolean(settings.learning === undefined ? true : settings.learning)) return true
        return draftShare !== Boolean(settings.shareWithDelegates)
    }
    readonly property string problem: {
        if (!isProfile && nameField.text.trim().length === 0) return "Add a name."
        if (nameField.text.trim().length > limits.name) return "The name is too long."
        if (descriptionField.text.trim().length > limits.description) return "The description is too long."
        if (aboutField.text.length > limits.text || workField.text.length > limits.text || communicationField.text.length > limits.text)
            return "Keep each field under " + limits.text + " characters."
        return ""
    }

    // A new Hat doesn't complain about its missing name before anything is typed.
    readonly property bool showProblem: dirty && problem.length > 0 && !(isNew && nameField.text.length === 0)

    function openHat(id, focusSection) {
        kind = "hat"
        hatId = id || ""
        section = focusSection || ""
        reset()
    }
    function openProfile(focusSection) {
        kind = "profile"
        hatId = ""
        section = focusSection || ""
        reset()
    }
    function reset() {
        confirming = ""
        notice = ""
        Hats.clearError()
        draftIcon = String(hat.icon || "")
        draftImage = String(hat.image || "")
        pendingPreview = ""
        draftColor = isNew ? Hats.colorChoices()[Hats.hats.length % Hats.colorChoices().length] : String(hat.color || "")
        draftLearning = settings.learning === undefined ? true : Boolean(settings.learning)
        draftShare = Boolean(settings.shareWithDelegates)
        nameField.setText(isProfile ? "" : String(hat.name || ""))
        descriptionField.setText(String(hat.description || ""))
        aboutField.setText(String(source.about || ""))
        workField.setText(String(source.workingStyle || ""))
        communicationField.setText(String(source.communication || ""))
        knowledgeSection.expanded = section === "knowledge"
        memorySection.expanded = section === "memory"
        moreSection.expanded = section === "access"
        flick.contentY = 0
        // open() also cancels a close still animating, so reopening at once works.
        open()
        if (isNew) nameField.forceFocus()
        followSection = section.length > 0
        if (followSection) {
            followTimer.restart()
            Qt.callLater(scrollToSection)
        }
    }
    // While sections expand and the dialog grows, the page keeps changing height, so the
    // asked-for section is followed until that settles or the person scrolls themselves.
    property bool followSection: false
    Timer {
        id: followTimer
        interval: 700
        onTriggered: root.followSection = false
    }
    // Brings the section asked for into view once the page has laid out.
    function scrollToSection() {
        var target = section === "knowledge" ? knowledgeSection : section === "memory" ? memorySection : section === "access" ? moreSection : null
        if (!target) return
        flick.contentY = Math.max(0, Math.min(target.y + page.y - theme.px(12), flick.contentHeight - flick.height))
    }
    function save() {
        if (problem.length > 0 || !dirty) return
        var input = {
            about: aboutField.text.trim(),
            workingStyle: workField.text.trim(),
            communication: communicationField.text.trim(),
        }
        if (isProfile) {
            Hats.updateProfile(input)
            notice = "Saved."
            noticeTimer.restart()
            return
        }
        input.name = nameField.text.trim()
        input.description = descriptionField.text.trim()
        input.icon = draftIcon
        input.image = draftImage
        input.color = draftColor
        input.settings = { learning: draftLearning, shareWithDelegates: draftShare }
        if (isNew) Hats.createHat(input)
        else Hats.updateHat(hatId, input)
    }
    function requestClose() {
        if (dirty && confirming !== "close") {
            confirming = "close"
            return
        }
        confirming = ""
        close()
    }

    parent: Overlay.overlay
    z: 1000
    width: Math.min(parent ? parent.width - theme.px(64) : 560, theme.px(560))
    // As tall as the page needs, up to the window.
    height: Math.min(parent ? parent.height - theme.px(56) : 820, theme.px(860),
                     page.implicitHeight + theme.px(72) + footer.height)

    Behavior on height { NumberAnimation { duration: root.theme.reducedMotion ? 0 : root.theme.motionFast; easing.type: Easing.OutCubic } }
    x: parent ? Math.round((parent.width - width) / 2) : 0
    y: parent ? Math.round((parent.height - height) / 2) : 0
    padding: 0
    modal: true
    focus: true
    closePolicy: Popup.NoAutoClose

    enter: Transition {
        ParallelAnimation {
            NumberAnimation { property: "opacity"; from: 0.0; to: 1.0; duration: root.theme.reducedMotion ? 0 : root.theme.motionModalLaunch; easing.type: Easing.OutCubic }
            NumberAnimation { property: "scale"; from: root.theme.reducedMotion ? 1.0 : 0.96; to: 1.0; duration: root.theme.reducedMotion ? 0 : root.theme.motionModalLaunch; easing.type: Easing.OutCubic }
        }
    }
    exit: Transition {
        NumberAnimation { property: "opacity"; from: 1.0; to: 0.0; duration: root.theme.reducedMotion ? 0 : root.theme.motionModalClose; easing.type: Easing.InCubic }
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
        sequences: [StandardKey.Save]
        enabled: root.visible && root.dirty && root.problem.length === 0
        onActivated: root.save()
    }
    Shortcut {
        sequence: "Escape"
        enabled: root.visible && !appearance.opened
        onActivated: root.requestClose()
    }

    Connections {
        target: Hats

        function onHatCreated(hat) {
            if (!root.opened || !root.isNew) return
            root.hatId = String(hat.id)
            Hats.setActiveHat(String(hat.id))
            root.reset()
            root.notice = "Created. You're wearing it."
            noticeTimer.restart()
        }
        function onHatSaved(hat) {
            if (!root.opened || String(hat.id) !== root.hatId) return
            root.reset()
            root.notice = "Saved."
            noticeTimer.restart()
        }
        function onHatDeleted(hatId) {
            if (root.visible && hatId === root.hatId) root.close()
        }
        function onProfileChanged() {
            // Not while closing: reset() reopens, and a switch refreshes the profile.
            if (root.opened && root.isProfile && !root.dirty) root.reset()
        }
    }

    Timer {
        id: noticeTimer

        interval: 5000
        onTriggered: root.notice = ""
    }

    // Icon and colour, from the portrait.
    Popup {
        id: appearance

        parent: portrait
        y: portrait.height + root.theme.px(8)
        width: root.theme.px(244)
        padding: root.theme.px(10)
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

        background: Rectangle {
            radius: root.theme.px(12)
            color: root.theme.controlSurfaceBg
            border.width: 1
            border.color: root.theme.panelBorder
        }

        contentItem: Column {
            spacing: root.theme.px(10)

            Row {
                spacing: root.theme.px(6)

                StudioButton {
                    theme: root.theme
                    iconName: "image"
                    label: root.draftImage.length > 0 ? "Change picture" : "Choose a picture"
                    onClicked: {
                        appearance.close()
                        pictureDialog.open()
                    }
                }
                StudioButton {
                    theme: root.theme
                    visible: root.draftImage.length > 0
                    label: "Remove"
                    onClicked: root.draftImage = ""
                }
            }

            Grid {
                columns: 6
                spacing: root.theme.px(6)

                Repeater {
                    model: Hats.iconChoices()

                    delegate: Rectangle {
                        required property var modelData
                        readonly property bool chosen: String(modelData) === root.draftIcon

                        width: root.theme.px(32)
                        height: width
                        radius: width / 2
                        color: chosen ? root.theme.activeBg : iconHover.hovered ? root.theme.hoverBg : "transparent"
                        border.width: chosen && root.draftImage.length === 0 ? 1 : 0
                        border.color: root.theme.accent

                        Text {
                            anchors.centerIn: parent
                            visible: String(modelData).length === 0
                            text: String(nameField.text || "?").trim().charAt(0).toUpperCase() || "?"
                            color: root.theme.appText
                            font.family: root.theme.titleFontFamily
                            font.pixelSize: root.theme.typeLabel
                        }
                        AppIcon {
                            anchors.centerIn: parent
                            visible: String(modelData).length > 0
                            name: String(modelData).length > 0 ? String(modelData) : "file"
                            tone: parent.chosen ? "accent" : "muted"
                            iconSize: 14
                        }
                        HoverHandler { id: iconHover; cursorShape: Qt.PointingHandCursor }
                        TapHandler {
                            onTapped: {
                                root.draftIcon = String(modelData)
                                root.draftImage = ""
                            }
                        }
                    }
                }
            }
            Row {
                spacing: root.theme.px(8)

                Repeater {
                    model: Hats.colorChoices()

                    delegate: Rectangle {
                        required property var modelData

                        width: root.theme.px(22)
                        height: width
                        radius: width / 2
                        color: String(modelData)
                        border.width: String(modelData) === root.draftColor ? 2 : 0
                        border.color: root.theme.appText

                        HoverHandler { cursorShape: Qt.PointingHandCursor }
                        TapHandler { onTapped: root.draftColor = String(modelData) }
                    }
                }
            }
        }
    }

    // A picture just chosen shows from the original until it is saved.
    property string pendingPreview: ""

    FileDialog {
        id: pictureDialog

        title: "Choose a picture"
        fileMode: FileDialog.OpenFile
        nameFilters: ["Pictures (*.png *.jpg *.jpeg *.webp *.gif)"]
        onAccepted: {
            var name = Hats.importImage(selectedFile)
            if (name.length > 0) {
                var url = String(selectedFile)
                root.draftImage = name
                root.pendingPreview = url
            }
        }
    }

    contentItem: Item {
        Flickable {
            id: flick

            anchors.top: parent.top
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: footer.top
            contentHeight: page.implicitHeight + root.theme.px(36)
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            onContentHeightChanged: if (root.followSection) root.scrollToSection()
            onHeightChanged: if (root.followSection) root.scrollToSection()
            onMovementStarted: root.followSection = false
            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

            Column {
                id: page

                x: root.pageMargin
                y: root.theme.px(28)
                width: flick.width - root.pageMargin * 2
                spacing: root.theme.px(18)

                // ---- the Hat's face ----
                Row {
                    width: parent.width
                    spacing: root.theme.px(16)
                    visible: !root.isProfile

                    HatPortrait {
                        id: portrait

                        theme: root.theme
                        size: root.theme.px(56)
                        name: nameField.text
                        icon: root.draftIcon
                        image: root.draftImageUrl
                        colorKey: root.draftColor
                        editable: !root.archived
                        lift: !root.archived
                        onClicked: appearance.open()

                        ToolTip.visible: hovered && !appearance.opened
                        ToolTip.delay: 700
                        ToolTip.text: "Change picture"
                    }

                    Column {
                        width: parent.width - portrait.width - parent.spacing
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 0

                        StudioField {
                            id: nameField

                            theme: root.theme
                            width: parent.width
                            quiet: true
                            readOnly: root.archived
                            textSize: root.theme.typeDisplay - root.theme.px(10)
                            textFamily: root.theme.titleFontFamily
                            placeholder: "Name"
                        }
                        StudioField {
                            id: descriptionField

                            theme: root.theme
                            width: parent.width
                            quiet: true
                            readOnly: root.archived
                            textSize: root.theme.typeLabel
                            placeholder: "A line about it"
                        }
                    }
                }

                Column {
                    width: parent.width
                    visible: root.isProfile
                    spacing: root.theme.px(2)

                    Text {
                        text: "About you"
                        color: root.theme.appText
                        font.family: root.theme.titleFontFamily
                        font.pixelSize: root.theme.typeDisplay - root.theme.px(10)
                    }
                    Text {
                        width: parent.width
                        wrapMode: Text.WordWrap
                        text: "Used in every Hat."
                        color: root.theme.mutedText
                        font.family: root.theme.bodyFontFamily
                        font.pixelSize: root.theme.typeLabel
                    }
                }

                Rectangle {
                    width: parent.width
                    visible: root.archived
                    height: root.theme.px(36)
                    radius: root.theme.radiusSmall
                    color: root.theme.withAlpha(root.theme.warning, 0.08)
                    border.width: 1
                    border.color: root.theme.withAlpha(root.theme.warning, 0.35)

                    Text {
                        x: root.theme.px(12)
                        anchors.verticalCenter: parent.verticalCenter
                        text: "Archived"
                        color: root.theme.appText
                        font.family: root.theme.bodyFontFamily
                        font.pixelSize: root.theme.typeLabel
                    }
                    StudioButton {
                        anchors.right: parent.right
                        anchors.rightMargin: root.theme.px(6)
                        anchors.verticalCenter: parent.verticalCenter
                        theme: root.theme
                        label: "Restore"
                        onClicked: Hats.restoreHat(root.hatId)
                    }
                }

                // ---- what the person writes ----
                StudioField {
                    id: aboutField

                    theme: root.theme
                    width: parent.width
                    label: root.isProfile ? "Who you are" : "About you here"
                    multiline: true
                    minLines: 2
                    readOnly: root.archived
                    textSize: root.theme.typeLabel + root.theme.px(1)
                    placeholder: root.isProfile ? "What you do, what you know well" : "Your role and what you work on"
                }
                StudioField {
                    id: workField

                    theme: root.theme
                    width: parent.width
                    label: "How you work"
                    multiline: true
                    minLines: 2
                    readOnly: root.archived
                    textSize: root.theme.typeLabel + root.theme.px(1)
                    placeholder: "How you like to approach things"
                }
                StudioField {
                    id: communicationField

                    theme: root.theme
                    width: parent.width
                    label: "How replies should sound"
                    multiline: true
                    minLines: 2
                    readOnly: root.archived
                    textSize: root.theme.typeLabel + root.theme.px(1)
                    placeholder: "Length, tone, detail"
                }

                Column {
                    width: parent.width
                    spacing: root.theme.px(2)

                    // ---- what Archivist learned ----
                    AgentDisclosure {
                        id: knowledgeSection

                        theme: root.theme
                        width: parent.width
                        visible: !root.isNew
                        title: "Learned"
                        summary: knowledge.summary

                        HatKnowledge {
                            id: knowledge

                            theme: root.theme
                            width: knowledgeSection.width - root.theme.px(8)
                            hatId: root.isProfile ? "" : root.hatId
                            hatName: String(root.hat.name || "")
                        }
                    }

                    // ---- what Archivist remembers from conversations ----
                    AgentDisclosure {
                        id: memorySection

                        theme: root.theme
                        width: parent.width
                        visible: !root.isNew
                        title: "Remembered"
                        summary: memories.summary

                        HatMemories {
                            id: memories

                            theme: root.theme
                            width: memorySection.width - root.theme.px(8)
                            hatId: root.isProfile ? "" : root.hatId
                        }
                    }

                    // ---- the rest ----
                    AgentDisclosure {
                        id: moreSection

                        theme: root.theme
                        width: parent.width
                        title: "More"
                        summary: !Hats.learningEnabled ? "Learning off" : root.isProfile || root.draftLearning ? "Learning on" : "Learning off here"

                        StudioToggleRow {
                            theme: root.theme
                            width: moreSection.width - root.theme.px(8)
                            title: "Remember from conversations"
                            summary: "Facts, decisions and rules you state. Applies to every Hat."
                            checked: Memories.formationEnabled
                            onToggled: function(checked) { Memories.setFormationEnabled(checked) }
                        }
                        StudioToggleRow {
                            theme: root.theme
                            width: moreSection.width - root.theme.px(8)
                            title: "Learn from conversations"
                            summary: "Suggests notes for you to review. Applies to every Hat."
                            checked: Hats.learningEnabled
                            onToggled: function(checked) { Hats.setLearningEnabled(checked) }
                        }
                        StudioToggleRow {
                            theme: root.theme
                            width: moreSection.width - root.theme.px(8)
                            visible: !root.isProfile
                            locked: !Hats.learningEnabled
                            title: "Learn in this Hat"
                            checked: root.draftLearning
                            onToggled: function(checked) { root.draftLearning = checked }
                        }
                        StudioToggleRow {
                            theme: root.theme
                            width: moreSection.width - root.theme.px(8)
                            visible: !root.isProfile
                            title: "Share with delegated agents"
                            summary: "Only how you work and how replies should sound."
                            checked: root.draftShare
                            onToggled: function(checked) { root.draftShare = checked }
                        }

                        Flow {
                            width: moreSection.width - root.theme.px(8)
                            spacing: root.theme.px(6)
                            visible: !root.isNew

                            StudioButton {
                                theme: root.theme
                                tone: root.confirming === "clear" ? "danger" : "plain"
                                label: root.confirming === "clear" ? "Clear learned notes" : "Clear learned"
                                tip: "Notes you wrote stay"
                                onClicked: {
                                    if (root.confirming !== "clear") {
                                        root.confirming = "clear"
                                        return
                                    }
                                    root.confirming = ""
                                    Hats.clearLearned(root.isProfile ? "" : root.hatId)
                                    root.notice = "Cleared."
                                    noticeTimer.restart()
                                }
                            }
                            StudioButton {
                                theme: root.theme
                                visible: !root.isProfile && !root.archived
                                iconName: "copy"
                                label: "Duplicate"
                                onClicked: Hats.duplicateHat(root.hatId)
                            }
                            StudioButton {
                                theme: root.theme
                                visible: !root.isProfile && !root.archived && !Boolean(root.hat.isDefault)
                                iconName: "archive"
                                label: "Archive"
                                tip: "Hide it; its conversations keep it"
                                onClicked: {
                                    Hats.archiveHat(root.hatId)
                                    root.notice = "Archived. Restore it from About you."
                                    noticeTimer.restart()
                                }
                            }
                            StudioButton {
                                theme: root.theme
                                visible: !root.isProfile && !Boolean(root.hat.isDefault)
                                tone: "danger"
                                iconName: "trash"
                                label: "Delete"
                                onClicked: root.confirming = "delete"
                            }
                        }

                        // Archived Hats, on the About you page.
                        Repeater {
                            model: root.isProfile ? Hats.archivedHats : []

                            delegate: Item {
                                required property var modelData

                                width: moreSection.width - root.theme.px(8)
                                height: root.theme.px(40)

                                HatPortrait {
                                    id: archivedPortrait

                                    anchors.verticalCenter: parent.verticalCenter
                                    theme: root.theme
                                    size: root.theme.px(26)
                                    name: String(modelData.name)
                                    icon: String(modelData.icon || "")
                                    image: String(modelData.imageUrl || "")
                                    colorKey: String(modelData.color || "")
                                }
                                Text {
                                    anchors.left: archivedPortrait.right
                                    anchors.leftMargin: root.theme.px(12)
                                    anchors.right: archivedActions.left
                                    anchors.verticalCenter: parent.verticalCenter
                                    elide: Text.ElideRight
                                    text: String(modelData.name) + "  ·  archived"
                                    color: root.theme.mutedText
                                    font.family: root.theme.bodyFontFamily
                                    font.pixelSize: root.theme.textCaptionSize
                                }
                                Row {
                                    id: archivedActions

                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    spacing: root.theme.px(6)

                                    StudioButton {
                                        theme: root.theme
                                        label: "Open"
                                        onClicked: root.openHat(String(modelData.id), "")
                                    }
                                    StudioButton {
                                        theme: root.theme
                                        label: "Restore"
                                        onClicked: Hats.restoreHat(String(modelData.id))
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        // ---- footer ----
        Item {
            id: footer

            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: root.theme.px(56)

            Rectangle {
                width: parent.width
                height: 1
                color: root.theme.quietBorder
            }

            Text {
                anchors.left: parent.left
                anchors.leftMargin: root.theme.px(20)
                anchors.right: footerButtons.left
                anchors.rightMargin: root.theme.px(12)
                anchors.verticalCenter: parent.verticalCenter
                elide: Text.ElideRight
                maximumLineCount: 2
                wrapMode: Text.WordWrap
                text: Hats.errorMessage.length > 0 ? Hats.errorMessage
                    : root.confirming === "close" ? "Discard your changes?"
                    : root.confirming === "delete" ? "Delete this Hat? Its conversations stay."
                    : root.showProblem ? root.problem
                    : root.notice
                color: Hats.errorMessage.length > 0 || root.showProblem || root.confirming === "delete" ? root.theme.danger
                    : root.confirming === "close" ? root.theme.warning : root.theme.mutedText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.typeMicro
            }

            Row {
                id: footerButtons

                anchors.right: parent.right
                anchors.rightMargin: root.theme.px(16)
                anchors.verticalCenter: parent.verticalCenter
                spacing: root.theme.px(6)

                StudioButton {
                    theme: root.theme
                    label: root.confirming === "close" ? "Keep editing" : root.confirming === "delete" ? "Keep it" : root.dirty ? "Cancel" : "Close"
                    onClicked: {
                        if (root.confirming === "close" || root.confirming === "delete") root.confirming = ""
                        else root.requestClose()
                    }
                }
                StudioButton {
                    theme: root.theme
                    visible: root.confirming === "close"
                    tone: "danger"
                    label: "Discard"
                    onClicked: root.requestClose()
                }
                StudioButton {
                    theme: root.theme
                    visible: root.confirming === "delete"
                    tone: "danger"
                    label: "Delete"
                    onClicked: {
                        root.confirming = ""
                        Hats.deleteHat(root.hatId)
                    }
                }
                StudioButton {
                    theme: root.theme
                    visible: root.confirming === "" || root.confirming === "clear"
                    tone: "accent"
                    busy: Hats.busy
                    enabled: root.dirty && root.problem.length === 0 && !Hats.busy && !root.archived
                    label: root.isNew ? "Create" : "Save"
                    onClicked: root.save()
                }
            }
        }
    }
}
