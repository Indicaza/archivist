import QtQuick
import QtQuick.Controls
import Archivist.Services 1.0
import "../Icons"
import "../Agents"
import "../Workbench/Studio"

// The Hat editor: a centered page like the Agent editor, compact and read
// top to bottom. It edits one Hat (kind "hat"; hatId "" for a new one) or
// the person's own preferences that apply in every Hat (kind "profile").
// Text is kept here until Save; closing with changes asks once.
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
    readonly property int pageMargin: theme.px(width >= theme.px(700) ? 52 : 32)

    readonly property bool dirty: {
        if (!visible) return false
        if (aboutField.text !== String(source.about || "")) return true
        if (workField.text !== String(source.workingStyle || "")) return true
        if (communicationField.text !== String(source.communication || "")) return true
        if (isProfile) return false
        if (nameField.text.trim() !== String(hat.name || "")) return true
        if (descriptionField.text.trim() !== String(hat.description || "")) return true
        if (draftIcon !== String(hat.icon || "") || draftColor !== String(hat.color || "")) return true
        if (draftLearning !== Boolean(settings.learning === undefined ? true : settings.learning)) return true
        return draftShare !== Boolean(settings.shareWithDelegates)
    }
    readonly property string problem: {
        if (!isProfile && nameField.text.trim().length === 0) return "Give the Hat a name."
        if (nameField.text.trim().length > limits.name) return "The name is too long."
        if (descriptionField.text.trim().length > limits.description) return "The description is too long."
        if (aboutField.text.length > limits.text || workField.text.length > limits.text || communicationField.text.length > limits.text)
            return "Keep each section under " + limits.text + " characters."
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
        draftColor = isNew ? Hats.colorChoices()[Hats.hats.length % Hats.colorChoices().length] : String(hat.color || "")
        draftLearning = settings.learning === undefined ? true : Boolean(settings.learning)
        draftShare = Boolean(settings.shareWithDelegates)
        nameField.setText(isProfile ? "" : String(hat.name || ""))
        descriptionField.setText(String(hat.description || ""))
        aboutField.setText(String(source.about || ""))
        workField.setText(String(source.workingStyle || ""))
        communicationField.setText(String(source.communication || ""))
        var empty = String(source.about || "").length + String(source.workingStyle || "").length + String(source.communication || "").length === 0
        aboutSection.expanded = empty || section === "about"
        workSection.expanded = empty || section === "work"
        communicationSection.expanded = empty || section === "communication"
        knowledgeSection.expanded = section === "knowledge" || (!isNew && Hats.pendingSuggestions > 0 && Hats.activeHatId === hatId)
        accessSection.expanded = section === "access"
        archivedSection.expanded = false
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
        var target = section === "knowledge" ? knowledgeSection : section === "access" ? accessSection
            : section === "work" ? workSection : section === "communication" ? communicationSection : null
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
            notice = "Saved. Every Hat uses this from your next message."
            noticeTimer.restart()
            return
        }
        input.name = nameField.text.trim()
        input.description = descriptionField.text.trim()
        input.icon = draftIcon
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
    width: Math.min(parent ? parent.width - theme.px(64) : 720, theme.px(720))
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
            root.notice = "Created. You're wearing it now; new conversations use it."
            noticeTimer.restart()
        }
        function onHatSaved(hat) {
            if (!root.opened || String(hat.id) !== root.hatId) return
            root.reset()
            root.notice = "Saved. Replies use it from your next message."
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
                        border.width: chosen ? 1 : 0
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
                        TapHandler { onTapped: root.draftIcon = String(modelData) }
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

    contentItem: Item {
        Flickable {
            id: flick

            anchors.top: parent.top
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: footer.top
            contentHeight: page.implicitHeight + root.theme.px(40)
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            onContentHeightChanged: if (root.followSection) root.scrollToSection()
            onHeightChanged: if (root.followSection) root.scrollToSection()
            onMovementStarted: root.followSection = false
            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

            Column {
                id: page

                x: root.pageMargin
                y: root.theme.px(32)
                width: flick.width - root.pageMargin * 2
                spacing: root.theme.px(14)

                // ---- identity ----
                Row {
                    width: parent.width
                    spacing: root.theme.px(18)
                    visible: !root.isProfile

                    HatPortrait {
                        id: portrait

                        theme: root.theme
                        size: root.theme.px(68)
                        name: nameField.text
                        icon: root.draftIcon
                        colorKey: root.draftColor
                        editable: !root.archived
                        onClicked: appearance.open()

                        ToolTip.visible: hovered
                        ToolTip.delay: 600
                        ToolTip.text: "Icon and colour"
                    }

                    Column {
                        width: parent.width - portrait.width - parent.spacing
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: root.theme.px(2)

                        StudioField {
                            id: nameField

                            theme: root.theme
                            width: parent.width
                            quiet: true
                            readOnly: root.archived
                            textSize: root.theme.typeDisplay - root.theme.px(8)
                            textFamily: root.theme.titleFontFamily
                            placeholder: "Name this Hat"
                            problem: root.isNew || nameField.text.trim().length > 0 ? "" : "Give the Hat a name."
                        }
                        StudioField {
                            id: descriptionField

                            theme: root.theme
                            width: parent.width
                            quiet: true
                            readOnly: root.archived
                            textSize: root.theme.typeControl
                            placeholder: "When you wear it, in a line"
                        }
                    }
                }

                Column {
                    width: parent.width
                    visible: root.isProfile
                    spacing: root.theme.px(4)

                    Text {
                        text: "About me"
                        color: root.theme.appText
                        font.family: root.theme.titleFontFamily
                        font.pixelSize: root.theme.typeDisplay - root.theme.px(8)
                    }
                    Text {
                        width: parent.width
                        wrapMode: Text.WordWrap
                        text: "This applies in every Hat. Each Hat can refine it."
                        color: root.theme.mutedText
                        font.family: root.theme.bodyFontFamily
                        font.pixelSize: root.theme.typeLabel
                    }
                }

                Rectangle {
                    width: parent.width
                    visible: root.archived
                    height: archivedRow.implicitHeight + root.theme.px(14)
                    radius: root.theme.radiusSmall
                    color: Qt.rgba(root.theme.warning.r, root.theme.warning.g, root.theme.warning.b, 0.08)
                    border.width: 1
                    border.color: Qt.rgba(root.theme.warning.r, root.theme.warning.g, root.theme.warning.b, 0.4)

                    Row {
                        id: archivedRow

                        x: root.theme.px(10)
                        y: root.theme.px(7)
                        spacing: root.theme.px(10)

                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            text: "Archived. Its conversations keep it; restore it to wear it again."
                            color: root.theme.appText
                            font.family: root.theme.bodyFontFamily
                            font.pixelSize: root.theme.typeMicro
                        }
                        StudioButton {
                            theme: root.theme
                            label: "Restore"
                            onClicked: Hats.restoreHat(root.hatId)
                        }
                    }
                }

                Item { width: 1; height: root.theme.px(4) }

                // ---- what the person writes ----
                AgentDisclosure {
                    id: aboutSection

                    theme: root.theme
                    width: parent.width
                    large: true
                    title: "About me"
                    summary: aboutField.text.trim().length > 0 ? aboutField.text.trim().split("\n")[0] : "Not written yet"

                    StudioField {
                        id: aboutField

                        theme: root.theme
                        width: aboutSection.width - root.theme.px(8)
                        multiline: true
                        minLines: 3
                        readOnly: root.archived
                        textSize: root.theme.typeLabel + root.theme.px(1)
                        placeholder: root.isProfile ? "Who you are and what you work on, in your words"
                                                    : "Who you are in this role: what you work on, what you know well"
                    }
                }
                AgentDisclosure {
                    id: workSection

                    theme: root.theme
                    width: parent.width
                    large: true
                    title: "How I like to work"
                    summary: workField.text.trim().length > 0 ? workField.text.trim().split("\n")[0] : "Not written yet"

                    StudioField {
                        id: workField

                        theme: root.theme
                        width: workSection.width - root.theme.px(8)
                        multiline: true
                        minLines: 3
                        readOnly: root.archived
                        textSize: root.theme.typeLabel + root.theme.px(1)
                        placeholder: "How you approach problems, what you're aiming for, how you like to collaborate"
                    }
                }
                AgentDisclosure {
                    id: communicationSection

                    theme: root.theme
                    width: parent.width
                    large: true
                    title: "How I like AI to communicate"
                    summary: communicationField.text.trim().length > 0 ? communicationField.text.trim().split("\n")[0] : "Not written yet"

                    StudioField {
                        id: communicationField

                        theme: root.theme
                        width: communicationSection.width - root.theme.px(8)
                        multiline: true
                        minLines: 3
                        readOnly: root.archived
                        textSize: root.theme.typeLabel + root.theme.px(1)
                        placeholder: "Length, tone, structure, how much detail, what to avoid"
                    }
                }

                // ---- what Archivist learned ----
                AgentDisclosure {
                    id: knowledgeSection

                    theme: root.theme
                    width: parent.width
                    large: true
                    visible: !root.isNew
                    title: root.isProfile ? "What Archivist knows everywhere" : "What Archivist has learned"
                    summary: knowledge.summary

                    HatKnowledge {
                        id: knowledge

                        theme: root.theme
                        width: knowledgeSection.width - root.theme.px(8)
                        hatId: root.isProfile ? "" : root.hatId
                        hatName: String(root.hat.name || "")
                    }
                }

                // ---- memory and access ----
                AgentDisclosure {
                    id: accessSection

                    theme: root.theme
                    width: parent.width
                    large: true
                    title: "Memory and access"
                    summary: !Hats.learningEnabled ? "Learning off" : root.isProfile ? "Learning on" : root.draftLearning ? "Learning on" : "Learning off in this Hat"

                    StudioToggleRow {
                        theme: root.theme
                        width: accessSection.width - root.theme.px(8)
                        title: "Learn how I work"
                        summary: "Every few conversations, Archivist suggests notes for you to review. Applies to every Hat; nothing is kept until you keep it."
                        checked: Hats.learningEnabled
                        onToggled: function(checked) { Hats.setLearningEnabled(checked) }
                    }
                    StudioToggleRow {
                        theme: root.theme
                        width: accessSection.width - root.theme.px(8)
                        visible: !root.isProfile
                        locked: !Hats.learningEnabled
                        title: "Learn from this Hat's conversations"
                        summary: "What it learns stays in this Hat unless you choose otherwise."
                        checked: root.draftLearning
                        onToggled: function(checked) { root.draftLearning = checked }
                    }
                    StudioToggleRow {
                        theme: root.theme
                        width: accessSection.width - root.theme.px(8)
                        visible: !root.isProfile
                        title: "Share how I work with delegated agents"
                        summary: "Agents given tasks from these conversations see how you like to work and communicate, never About me or learned notes."
                        checked: root.draftShare
                        onToggled: function(checked) { root.draftShare = checked }
                    }
                    Row {
                        spacing: root.theme.px(8)
                        visible: !root.isNew

                        StudioButton {
                            theme: root.theme
                            tone: root.confirming === "clear" ? "danger" : "plain"
                            iconName: "trash"
                            label: root.confirming === "clear" ? "Clear them" : root.isProfile ? "Clear everything Archivist learned" : "Clear what Archivist learned here"
                            tip: "Notes you wrote yourself stay"
                            onClicked: {
                                if (root.confirming !== "clear") {
                                    root.confirming = "clear"
                                    return
                                }
                                root.confirming = ""
                                Hats.clearLearned(root.isProfile ? "" : root.hatId)
                                root.notice = "Cleared what Archivist learned."
                                noticeTimer.restart()
                            }
                        }
                        StudioButton {
                            theme: root.theme
                            visible: root.confirming === "clear"
                            label: "Keep them"
                            onClicked: root.confirming = ""
                        }
                    }
                }

                // ---- archived Hats (profile page) ----
                AgentDisclosure {
                    id: archivedSection

                    theme: root.theme
                    width: parent.width
                    large: true
                    visible: root.isProfile && Hats.archivedHats.length > 0
                    title: "Archived Hats"
                    summary: Hats.archivedHats.length + (Hats.archivedHats.length === 1 ? " Hat" : " Hats")

                    Repeater {
                        model: Hats.archivedHats

                        delegate: Item {
                            required property var modelData

                            width: archivedSection.width - root.theme.px(8)
                            height: root.theme.px(40)

                            HatPortrait {
                                id: archivedPortrait

                                anchors.verticalCenter: parent.verticalCenter
                                theme: root.theme
                                size: root.theme.px(26)
                                name: String(modelData.name)
                                icon: String(modelData.icon || "")
                                colorKey: String(modelData.color || "")
                            }
                            Text {
                                anchors.left: archivedPortrait.right
                                anchors.leftMargin: root.theme.px(12)
                                anchors.right: archivedActions.left
                                anchors.verticalCenter: parent.verticalCenter
                                elide: Text.ElideRight
                                text: String(modelData.name)
                                color: root.theme.appText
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

        // ---- footer ----
        Rectangle {
            id: footer

            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: footerColumn.implicitHeight + root.theme.px(24)
            color: "transparent"

            Rectangle {
                width: parent.width
                height: 1
                color: root.theme.quietBorder
            }

            Column {
                id: footerColumn

                x: root.theme.px(20)
                y: root.theme.px(12)
                width: parent.width - root.theme.px(40)
                spacing: root.theme.px(8)

                Text {
                    width: parent.width
                    visible: text.length > 0
                    wrapMode: Text.WordWrap
                    text: Hats.errorMessage.length > 0 ? Hats.errorMessage
                        : root.confirming === "close" ? "Close without saving? Your changes will be lost."
                        : root.confirming === "delete" ? "Delete this Hat and what Archivist learned in it? Its conversations are kept, without a Hat."
                        : root.showProblem ? root.problem
                        : root.notice
                    color: Hats.errorMessage.length > 0 || root.showProblem || root.confirming === "delete" ? root.theme.danger
                        : root.confirming === "close" ? root.theme.warning : root.theme.mutedText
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
                        visible: !root.isProfile && !root.isNew && root.confirming === ""

                        StudioButton {
                            theme: root.theme
                            iconName: "copy"
                            label: "Duplicate"
                            tip: "A new Hat with the same text and settings"
                            onClicked: Hats.duplicateHat(root.hatId)
                        }
                        StudioButton {
                            theme: root.theme
                            visible: !root.archived && !Boolean(root.hat.isDefault)
                            iconName: "archive"
                            label: "Archive"
                            tip: "Hide it from the menu; its conversations keep it"
                            onClicked: {
                                Hats.archiveHat(root.hatId)
                                root.notice = "Archived. You can restore it from About me."
                                noticeTimer.restart()
                            }
                        }
                        StudioButton {
                            theme: root.theme
                            visible: !Boolean(root.hat.isDefault)
                            iconName: "trash"
                            tip: "Delete this Hat"
                            onClicked: root.confirming = "delete"
                        }
                    }

                    Row {
                        anchors.right: parent.right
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
                            label: root.isNew ? "Create Hat" : "Save"
                            onClicked: root.save()
                        }
                    }
                }
            }
        }
    }
}
