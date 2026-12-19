import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Archivist.Services 1.0
import ".."
import "../../Dock"
import "../../../Icons"
import "../../../Settings/AIProviders"

// The welcome on Home (onboarding milestone 1): how to begin, what the
// person wants to do, a starting view, and connecting AI. Every step can be
// skipped or gone back from, nothing is required, and the answers only
// shape suggestions. Onboarding (C++) remembers the outcome per profile.
//
// Steps: "start" → "interests" → "view" → "connect" → "done". "Start a
// conversation" goes straight to "connect" when AI isn't set up, then back
// to the composer with the draft untouched; nothing is sent automatically.
Item {
    id: root

    required property var theme
    // A project is open, so a starting view can be applied (and undone) now.
    property bool projectOpen: false
    property bool aiReady: false
    property bool tourAvailable: Tutorials.tourLessonId.length > 0

    property string step: "start"
    // Where "connect" returns to: "conversation" (the composer) or "done".
    property string afterConnect: "done"
    property var chosenInterests: Onboarding.interests.slice()
    property string chosenView: Onboarding.startingView.length > 0 ? Onboarding.startingView : Onboarding.suggestedStartingView
    // Set while a starting view has been applied and can still be undone.
    property string appliedViewName: ""

    signal addFolderRequested()
    signal composerRequested()
    signal tourRequested()
    // Skipped: Home hides the flow.
    signal closed()

    function progressText(page, configured, direct) {
        if (page === "connect") return direct ? "" : "Step 3 of 3"
        if (page !== "interests" && page !== "view") return ""
        return "Step " + (page === "interests" ? 1 : 2) + " of " + (configured ? 2 : 3)
    }

    function go(next) {
        step = next
        // Focus the step's first control for keyboard users.
        Qt.callLater(function() { stepStack.forceActiveFocus() })
    }

    function skip() {
        if (!Onboarding.finished) {
            Onboarding.dismiss()
        }
        root.closed()
    }

    // Opens one step directly (the composer's "Connect AI").
    function openConnect() {
        afterConnect = "conversation"
        step = "connect"
    }

    function startConversation() {
        if (root.aiReady) {
            Onboarding.complete()
            root.composerRequested()
        } else {
            afterConnect = "conversation"
            go("connect")
        }
    }

    function openFolder() {
        Onboarding.complete()
        root.addFolderRequested()
    }

    function toggleInterest(id) {
        var list = chosenInterests.slice()
        var at = list.indexOf(id)
        if (at >= 0) {
            list.splice(at, 1)
        } else {
            list.push(id)
        }
        chosenInterests = list
    }

    function finishInterests() {
        Onboarding.setInterests(chosenInterests)
        chosenView = Onboarding.suggestedStartingView
        go("view")
    }

    function viewName(id) {
        var views = Onboarding.startingViews
        for (var index = 0; index < views.length; ++index) {
            if (views[index].id === id) {
                return views[index].name
            }
        }
        return id
    }

    // Applies the chosen view to the open project (with undo), or keeps it
    // for the first project.
    function finishView() {
        var preset = Onboarding.chooseStartingView(chosenView, !projectOpen)
        appliedViewName = ""
        if (projectOpen && preset.length > 0 && Docking.applyPreset(preset)) {
            appliedViewName = viewName(chosenView)
        }
        afterConnect = "done"
        go(root.aiReady ? "done" : "connect")
    }

    function finishConnect() {
        if (afterConnect === "conversation") {
            Onboarding.complete()
            root.composerRequested()
        } else {
            go("done")
        }
    }

    implicitHeight: frame.implicitHeight

    Keys.onEscapePressed: root.skip()

    Rectangle {
        id: frame

        width: parent.width
        implicitHeight: body.implicitHeight + 44
        radius: root.theme.homeCardRadius
        color: root.theme.homeCardBg
        border.width: 1
        border.color: root.theme.homeCardBorder

        ColumnLayout {
            id: body

            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: 22
            spacing: 14

            Text {
                visible: text.length > 0
                text: root.progressText(root.step, root.aiReady, root.afterConnect === "conversation")
                color: root.theme.accentBright
                font.pixelSize: root.theme.textCaptionSize
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 10

                Text {
                    Layout.fillWidth: true
                    text: root.step === "start" ? "How would you like to begin?"
                        : root.step === "interests" ? "What would you like to do?"
                        : root.step === "view" ? "Choose a starting view"
                        : root.step === "connect" ? "Connect AI"
                        : "You're set"
                    color: root.theme.chatHeadingText
                    font.family: root.theme.titleFontFamily
                    font.pixelSize: root.theme.px(19)
                    wrapMode: Text.Wrap
                    Accessible.role: Accessible.Heading
                }

                Text {
                    visible: root.step !== "done"
                    text: "<a href=\"skip\">Skip setup</a>"
                    textFormat: Text.StyledText
                    linkColor: root.theme.mutedText
                    font.pixelSize: root.theme.textCaptionSize
                    Accessible.role: Accessible.Button
                    Accessible.name: "Skip setup"
                    onLinkActivated: root.skip()

                    HoverHandler { cursorShape: Qt.PointingHandCursor }
                }
            }

            Item {
                id: stepStack

                Layout.fillWidth: true
                implicitHeight: (root.step === "start" ? startStep
                    : root.step === "interests" ? interestsStep
                    : root.step === "view" ? viewStep
                    : root.step === "connect" ? connectStep
                    : doneStep).implicitHeight
                activeFocusOnTab: false

                // ---- start --------------------------------------------------
                GridLayout {
                    id: startStep

                    width: parent.width
                    visible: root.step === "start"
                    columns: width >= 660 ? 3 : 1
                    columnSpacing: 12
                    rowSpacing: 12

                    Repeater {
                        model: [
                            { id: "conversation", icon: "chat", title: "Start a conversation", body: "Ask, draft or think out loud. No folder needed." },
                            { id: "folder", icon: "folder-open", title: "Open a folder", body: "Explore your files and ask questions about them." },
                            { id: "setup", icon: "workspace", title: "Set up my workspace", body: "Choose a starting layout for your work." },
                        ]

                        delegate: HomeCard {
                            id: choice

                            required property var modelData
                            required property int index

                            Layout.fillWidth: true
                            Layout.preferredWidth: 1
                            Layout.preferredHeight: Math.max(128, choiceBody.y + choiceBody.implicitHeight + 16)
                            theme: root.theme
                            emphasized: index === 0
                            Accessible.name: modelData.title
                            Accessible.description: modelData.body
                            onClicked: {
                                if (modelData.id === "conversation") {
                                    root.startConversation()
                                } else if (modelData.id === "folder") {
                                    root.openFolder()
                                } else {
                                    root.go("interests")
                                }
                            }

                            contentItem: Item {
                                AppIcon {
                                    x: 18
                                    y: 18
                                    name: choice.modelData.icon
                                    tone: choice.lit ? "accent" : "muted"
                                    iconSize: 16
                                }

                                Text {
                                    id: choiceTitle
                                    x: 18
                                    y: 46
                                    width: parent.width - 36
                                    text: choice.modelData.title
                                    color: root.theme.chatHeadingText
                                    font.family: root.theme.titleFontFamily
                                    font.pixelSize: root.theme.px(16)
                                    wrapMode: Text.Wrap
                                }

                                Text {
                                    x: 18
                                    id: choiceBody
                                    y: choiceTitle.y + choiceTitle.implicitHeight + 6
                                    width: parent.width - 36
                                    text: choice.modelData.body
                                    color: root.theme.mutedText
                                    font.pixelSize: root.theme.textCaptionSize + 1
                                    wrapMode: Text.Wrap
                                }
                            }
                        }
                    }
                }

                // ---- interests ----------------------------------------------
                ColumnLayout {
                    id: interestsStep

                    width: parent.width
                    visible: root.step === "interests"
                    spacing: 14

                    Text {
                        Layout.fillWidth: true
                        text: "Choose any that fit. You can use every feature regardless of your choices."
                        color: root.theme.mutedText
                        font.pixelSize: root.theme.textCaptionSize + 1
                        wrapMode: Text.Wrap
                    }

                    Flow {
                        Layout.fillWidth: true
                        spacing: 8

                        Repeater {
                            model: Onboarding.interestOptions

                            HomeChip {
                                id: interestChip

                                required property var modelData

                                theme: root.theme
                                label: modelData.label
                                iconName: root.chosenInterests.indexOf(modelData.id) >= 0 ? "check" : ""
                                selected: root.chosenInterests.indexOf(modelData.id) >= 0
                                implicitHeight: 32
                                background: Rectangle {
                                    radius: height / 2
                                    color: interestChip.selected
                                        ? root.theme.accentSoft
                                        : interestChip.hovered ? root.theme.withAlpha(root.theme.appText, 0.06) : "transparent"
                                    border.width: 1
                                    border.color: interestChip.selected || interestChip.activeFocus ? root.theme.accent : root.theme.homeCardBorder
                                }
                                Accessible.role: Accessible.CheckBox
                                Accessible.checked: selected
                                onClicked: root.toggleInterest(modelData.id)
                            }
                        }
                    }

                    Row {
                        Layout.alignment: Qt.AlignRight
                        spacing: 8
                        DockDialogButton { theme: root.theme; text: "Back"; onClicked: root.go("start") }
                        DockDialogButton { theme: root.theme; primary: true; text: "Choose a view"; onClicked: root.finishInterests() }
                    }
                }

                // ---- starting view ------------------------------------------
                ColumnLayout {
                    id: viewStep

                    width: parent.width
                    visible: root.step === "view"
                    spacing: 14

                    Text {
                        Layout.fillWidth: true
                        text: (root.projectOpen
                                ? "Applying a view rearranges the panels of the open project. Nothing is closed, and you can restore your previous layout."
                                : "Your first project opens in this view. Any panel can be added or hidden later, one at a time.")
                        color: root.theme.mutedText
                        font.pixelSize: root.theme.textCaptionSize + 1
                        wrapMode: Text.Wrap
                    }

                    GridLayout {
                        Layout.fillWidth: true
                        columns: width >= 640 ? 4 : 2
                        columnSpacing: 10
                        rowSpacing: 10

                        Repeater {
                            model: Onboarding.startingViews

                            HomeCard {
                                id: viewCard

                                required property var modelData

                                readonly property bool chosen: root.chosenView === modelData.id
                                readonly property bool suggested: Onboarding.suggestedStartingView === modelData.id

                                Layout.fillWidth: true
                                Layout.preferredWidth: 1
                                Layout.preferredHeight: Math.max(196, viewDescription.y + viewDescription.implicitHeight + 14)
                                theme: root.theme
                                Accessible.role: Accessible.RadioButton
                                Accessible.name: modelData.name + (suggested ? ", suggested" : "")
                                Accessible.description: modelData.description
                                Accessible.checked: chosen
                                onClicked: root.chosenView = modelData.id

                                contentItem: Item {
                                    Rectangle {
                                        anchors.fill: parent
                                        radius: root.theme.homeCardRadius
                                        color: "transparent"
                                        border.width: viewCard.chosen ? 2 : 0
                                        border.color: root.theme.accent
                                    }

                                    WorkspacePreview {
                                        x: 12
                                        y: 12
                                        width: parent.width - 24
                                        height: 86
                                        theme: root.theme
                                        viewId: viewCard.modelData.id
                                        shows: viewCard.modelData.shows
                                    }

                                    Flow {
                                        id: viewHeading
                                        x: 12
                                        y: 108
                                        width: parent.width - 24
                                        spacing: 6

                                        Text {
                                            text: viewCard.modelData.name
                                            color: root.theme.chatHeadingText
                                            font.pixelSize: root.theme.textControlSize
                                            font.weight: root.theme.textWeightEmphasis
                                        }

                                        Rectangle {
                                            visible: viewCard.suggested
                                            width: suggestedLabel.implicitWidth + 10
                                            height: suggestedLabel.implicitHeight + 2
                                            radius: height / 2
                                            color: root.theme.accentSoft

                                            Text {
                                                id: suggestedLabel
                                                anchors.centerIn: parent
                                                text: "Suggested"
                                                color: root.theme.accentBright
                                                font.pixelSize: root.theme.textStatusSize
                                            }
                                        }
                                    }

                                    Text {
                                        id: viewDescription
                                        x: 12
                                        y: viewHeading.y + viewHeading.implicitHeight + 6
                                        width: parent.width - 24
                                        text: viewCard.modelData.description
                                        color: root.theme.mutedText
                                        font.pixelSize: root.theme.textCaptionSize
                                        wrapMode: Text.Wrap
                                    }
                                }
                            }
                        }
                    }

                    Row {
                        Layout.alignment: Qt.AlignRight
                        spacing: 8
                        DockDialogButton { theme: root.theme; text: "Back"; onClicked: root.go("interests") }
                        DockDialogButton {
                            theme: root.theme
                            primary: true
                            text: root.projectOpen && Onboarding.startingViews.length > 0 && root.chosenView !== "chat" && root.chosenView !== "custom"
                                ? "Apply " + root.viewName(root.chosenView)
                                : root.aiReady ? "Finish setup" : "Continue"
                            onClicked: root.finishView()
                        }
                    }
                }

                // ---- connect AI ---------------------------------------------
                ColumnLayout {
                    id: connectStep

                    width: parent.width
                    visible: root.step === "connect"
                    spacing: 14

                    Text {
                        Layout.fillWidth: true
                        text: "Use an OpenAI key or a local model server for chat and agents. "
                            + "Offline you can still open folders, read and edit files, search by keyword and arrange your workspace."
                            + (root.afterConnect === "conversation" ? " Anything you've typed stays in the composer." : "")
                        color: root.theme.mutedText
                        font.pixelSize: root.theme.textCaptionSize + 1
                        wrapMode: Text.Wrap
                    }

                    AIConnectionPanel {
                        Layout.fillWidth: true
                        theme: root.theme
                        showAdvanced: false
                    }

                    Row {
                        Layout.alignment: Qt.AlignRight
                        spacing: 8
                        DockDialogButton {
                            theme: root.theme
                            text: "Back"
                            onClicked: root.go(root.afterConnect === "conversation" ? "start" : "view")
                        }
                        DockDialogButton {
                            theme: root.theme
                            primary: root.aiReady
                            text: root.aiReady ? "Continue" : "Continue offline"
                            onClicked: root.finishConnect()
                        }
                    }
                }

                // ---- done ---------------------------------------------------
                ColumnLayout {
                    id: doneStep

                    width: parent.width
                    visible: root.step === "done"
                    spacing: 14

                    Text {
                        Layout.fillWidth: true
                        text: (root.appliedViewName.length > 0 ? "Applied the " + root.appliedViewName + " view. " : "")
                            + (root.aiReady ? "AI is configured. " : "You're working offline. Connect AI any time in Settings. ")
                            + "Setup is always available again from Settings."
                        color: root.theme.mutedText
                        font.pixelSize: root.theme.textCaptionSize + 1
                        wrapMode: Text.Wrap
                    }

                    Row {
                        Layout.alignment: Qt.AlignRight
                        spacing: 8

                        DockDialogButton {
                            theme: root.theme
                            visible: root.appliedViewName.length > 0 && Docking.canUndoLayout
                            text: "Restore previous layout"
                            onClicked: {
                                Docking.undoLayout()
                                root.appliedViewName = ""
                            }
                        }

                        DockDialogButton {
                            theme: root.theme
                            visible: root.tourAvailable
                            text: "Take a quick tour"
                            onClicked: {
                                Onboarding.complete()
                                root.tourRequested()
                            }
                        }

                        DockDialogButton {
                            theme: root.theme
                            primary: true
                            text: "Start working"
                            onClicked: {
                                Onboarding.complete()
                                root.composerRequested()
                            }
                        }
                    }
                }
            }
        }
    }
}
