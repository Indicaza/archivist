import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Archivist.Services 1.0
import "../Icons"
import "../Workbench/Dock"
import "../BackgroundActivity"
import "../Settings"
import "../Tutorials"
import "../Hats"

Rectangle {
    id: root

    required property var theme

    height: theme.topbarHeight
    color: theme.topbarBg
    border.width: 0
    z: 100

    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 1
        color: root.theme.topbarBorder
    }

    // The layout switcher sits in the middle of the bar.
    Button {
        id: layoutButton

        anchors.centerIn: parent
        height: 28
        leftPadding: 10
        rightPadding: 8
        hoverEnabled: true
        focusPolicy: Qt.NoFocus
        z: 2
        ToolTip.visible: hovered && !layoutPicker.opened
        ToolTip.delay: 500
        ToolTip.text: "Layouts (Ctrl+Alt+L)"
        onClicked: layoutPicker.opened ? layoutPicker.close() : layoutPicker.open()

        TutorialTarget { targetId: "topbar.layouts" }

        contentItem: Row {
            spacing: 7

            AppIcon {
                anchors.verticalCenter: parent.verticalCenter
                name: "grid"
                tone: layoutButton.hovered || layoutPicker.opened ? "accent" : "muted"
                iconSize: 13
            }

            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: Docking.currentLayoutName.length > 0 ? Docking.currentLayoutName : "Custom layout"
                color: layoutButton.hovered || layoutPicker.opened ? root.theme.appText : root.theme.mutedText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.textCaptionSize
                font.weight: root.theme.textWeightEmphasis
            }

            AppIcon {
                anchors.verticalCenter: parent.verticalCenter
                name: "chevron-down"
                tone: "muted"
                iconSize: 10
                rotation: layoutPicker.opened ? 180 : 0
                Behavior on rotation { NumberAnimation { duration: 160; easing.type: Easing.OutCubic } }
            }
        }

        background: Rectangle {
            radius: height / 2
            color: layoutButton.down || layoutPicker.opened ? root.theme.activeBg : layoutButton.hovered ? root.theme.hoverBg : "transparent"
            border.width: 1
            border.color: layoutPicker.opened ? root.theme.accent : root.theme.quietBorder

            Behavior on color { ColorAnimation { duration: root.theme.motionFast } }
            Behavior on border.color { ColorAnimation { duration: root.theme.motionFast } }
        }

        DockLayoutPicker {
            id: layoutPicker

            parent: Overlay.overlay
            theme: root.theme
            x: Math.round((parent.width - width) / 2)
            y: root.height + 6
        }
    }

    // The Studio: where agents and swarms are designed. Entering arranges
    // the workspace for it; leaving puts the previous arrangement back.
    readonly property bool inStudio: {
        void Docking.revision
        return Docking.viewIdsOfType("archivist.studio.graph").length > 0
    }

    Button {
        id: studioButton

        anchors.verticalCenter: layoutButton.verticalCenter
        anchors.left: layoutButton.right
        anchors.leftMargin: 8
        height: 28
        leftPadding: 10
        rightPadding: 10
        hoverEnabled: true
        focusPolicy: Qt.NoFocus
        z: 2
        ToolTip.visible: hovered && !studioMenu.opened
        ToolTip.delay: 500
        ToolTip.text: "Studio (Ctrl+Alt+A)"
        onClicked: studioMenu.opened ? studioMenu.close() : studioMenu.open()

        TutorialTarget { targetId: "topbar.studio" }

        contentItem: Row {
            spacing: 7

            AppIcon {
                anchors.verticalCenter: parent.verticalCenter
                name: "graph"
                tone: root.inStudio || studioButton.hovered || studioMenu.opened ? "accent" : "muted"
                iconSize: 13
            }

            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: "Studio"
                color: root.inStudio || studioButton.hovered || studioMenu.opened ? root.theme.appText : root.theme.mutedText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.textCaptionSize
                font.weight: root.theme.textWeightEmphasis
            }
        }

        background: Rectangle {
            radius: height / 2
            color: studioButton.down || studioMenu.opened ? root.theme.activeBg : studioButton.hovered ? root.theme.hoverBg : "transparent"
            border.width: 1
            border.color: studioMenu.opened || root.inStudio ? root.theme.accent : root.theme.quietBorder

            Behavior on color { ColorAnimation { duration: root.theme.motionFast } }
            Behavior on border.color { ColorAnimation { duration: root.theme.motionFast } }
        }

        Popup {
            id: studioMenu

            parent: Overlay.overlay
            // Under its button, and never past the window's edges. The top
            // bar spans the window, so the button's x is the overlay's x.
            x: Math.round(Math.max(8, Math.min(root.width - width - 8, studioButton.x + studioButton.width / 2 - width / 2)))
            y: root.height + 6
            width: 320
            padding: 6
            closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

            background: Rectangle {
                radius: 12
                color: root.theme.controlSurfaceBg
                border.width: 1
                border.color: root.theme.panelBorder
            }

            contentItem: Column {
                spacing: 2

                Repeater {
                    model: {
                        var rows = [
                            { id: "swarm", icon: "graph", title: "Swarm Studio", detail: "A team of agents that share the work" },
                            { id: "agent", icon: "variants", title: "Agent Studio", detail: "One agent: its model and personality" },
                            { id: "lab", icon: "flask", title: "Intelligence Lab", detail: "Compare context, prompts and models" },
                            { id: "memory", icon: "context-memory", title: "Memory", detail: "What your Agents remember, and its controls" },
                            { id: "toolbox", icon: "tools", title: "Tools and Skills", detail: "What agents use, its health, and requests" },
                        ]
                        if (root.inStudio) {
                            rows.push({ id: "leave", icon: "workbench", title: "Leave the Studio", detail: "Put your workspace back as it was" })
                        }
                        return rows
                    }

                    delegate: Rectangle {
                        id: studioRow

                        required property var modelData

                        readonly property bool current: root.inStudio && Studio.open && Studio.kind === modelData.id

                        width: studioMenu.availableWidth
                        height: 46
                        radius: root.theme.radiusMedium
                        color: studioRowHover.hovered ? root.theme.hoverBg : "transparent"

                        AppIcon {
                            id: studioRowIcon

                            anchors.left: parent.left
                            anchors.leftMargin: 10
                            anchors.verticalCenter: parent.verticalCenter
                            name: studioRow.modelData.icon
                            tone: studioRow.current || studioRowHover.hovered ? "accent" : "muted"
                            iconSize: 14
                        }

                        Column {
                            anchors.left: studioRowIcon.right
                            anchors.leftMargin: 10
                            anchors.right: parent.right
                            anchors.rightMargin: 8
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: 1

                            Text {
                                width: parent.width
                                text: studioRow.modelData.title
                                color: root.theme.appText
                                elide: Text.ElideRight
                                font.family: root.theme.bodyFontFamily
                                font.pixelSize: root.theme.textCaptionSize
                                font.weight: root.theme.textWeightEmphasis
                            }

                            Text {
                                width: parent.width
                                text: studioRow.modelData.detail
                                color: root.theme.mutedText
                                elide: Text.ElideRight
                                font.family: root.theme.bodyFontFamily
                                font.pixelSize: root.theme.typeCaption
                            }
                        }

                        HoverHandler { id: studioRowHover }

                        TapHandler {
                            onTapped: {
                                studioMenu.close()
                                if (studioRow.modelData.id === "leave") {
                                    Studio.leave()
                                } else if (studioRow.modelData.id === "lab") {
                                    if (Shell.homeActive) {
                                        Shell.returnToWorkspace()
                                    }
                                    Docking.openView("archivist.lab", { kind: "lab", id: "lab" }, "Intelligence Lab", { anchorId: "", reveal: true })
                                } else if (studioRow.modelData.id === "memory") {
                                    if (Shell.homeActive) {
                                        Shell.returnToWorkspace()
                                    }
                                    Docking.openView("archivist.memory", { kind: "memory", id: "memory" }, "Memory", { anchorId: "", reveal: true })
                                } else if (studioRow.modelData.id === "toolbox") {
                                    if (Shell.homeActive) {
                                        Shell.returnToWorkspace()
                                    }
                                    Docking.openView("archivist.toolbox", { kind: "toolbox", id: "toolbox" }, "Tools and Skills", { anchorId: "", reveal: true })
                                } else {
                                    Studio.enter(studioRow.modelData.id)
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    Shortcut {
        // Enters the Swarm Studio, or leaves the Studio when it is showing.
        sequence: "Ctrl+Alt+A"
        context: Qt.ApplicationShortcut
        onActivated: root.inStudio ? Studio.leave() : Studio.enter("swarm")
    }

    // Settings, from the gear or the platform's settings shortcut. Other
    // surfaces (Home, the Agent editor) open a section with openSettings().
    function openSettings(section) {
        settingsDialog.openSection(section || "appearance")
    }

    SettingsDialog {
        id: settingsDialog

        theme: root.theme
    }

    // Background Activity: Library preparation, spending and its policy.
    BackgroundActivityDialog {
        id: backgroundActivity

        objectName: "backgroundActivity"
        theme: root.theme
        onSettingsRequested: function(section) { root.openSettings(section) }
    }

    Connections {
        target: Preparation

        function onActivityRequested(libraryId) {
            backgroundActivity.openFor(libraryId)
        }
    }

    Shortcut {
        // StandardKey.Preferences is Cmd+, on macOS and empty on some
        // desktops, so Ctrl+, is added for them.
        sequences: [StandardKey.Preferences, "Ctrl+,"]
        context: Qt.ApplicationShortcut
        onActivated: settingsDialog.opened ? settingsDialog.close() : settingsDialog.open()
    }

    // Help: lessons, the quick tour and setup. F1 everywhere.
    function openHelp() {
        helpPopup.open()
    }

    ProfileMenu {
        id: profileMenu

        parent: Overlay.overlay
        theme: root.theme
        // Under the portrait, right-aligned to the window's edge.
        x: Math.round(Math.max(8, root.width - width - root.theme.px(12)))
        y: root.height + 6
        onHatsRequested: hatPicker.openFor("")
        onAboutRequested: hatEditor.openProfile("")
        onSettingsRequested: function(section) { root.openSettings(section) }
    }

    // One Hat picker for the whole window: the profile menu and every
    // composer open it through Hats.openPicker(chatId).
    HatPicker {
        id: hatPicker

        theme: root.theme
        onEditRequested: function(kind, hatId, section) {
            if (kind === "profile") hatEditor.openProfile(section)
            else hatEditor.openHat(hatId, section)
        }
    }

    Connections {
        target: Hats

        function onPickerRequested(chatId) {
            hatPicker.openFor(chatId)
        }
    }

    HatEditor {
        id: hatEditor

        theme: root.theme
    }

    HelpPopup {
        id: helpPopup

        theme: root.theme
    }

    Shortcut {
        // F1, plus Ctrl+Alt+/ (Option-Cmd-/ on macOS, where F1 is often a media key).
        // Not Cmd+? / Cmd+= / Cmd+-: that key family belongs to UI scaling.
        sequences: ["F1", "Ctrl+Alt+/"]
        context: Qt.ApplicationShortcut
        onActivated: helpPopup.opened ? helpPopup.close() : helpPopup.open()
    }

    Shortcut {
        sequence: "Ctrl+Alt+L"
        context: Qt.ApplicationShortcut
        onActivated: layoutPicker.opened ? layoutPicker.close() : layoutPicker.open()
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 32
        anchors.rightMargin: 31
        spacing: 8

        Text {
            Layout.preferredWidth: 146
            text: "Archivist"
            color: root.theme.appText
            font.family: root.theme.titleFontFamily
            font.pixelSize: root.theme.textTopbarBrandSize
            font.weight: root.theme.textWeightEmphasis
            verticalAlignment: Text.AlignVCenter
        }

        Item {
            Layout.fillWidth: true
        }

        // Shown while the Observatory live recorder runs, wherever the
        // Observatory panel is. Click to stop. Deliberately static (no
        // pulsing): an animation here would add frames to the recording.
        Rectangle {
            id: liveRecording

            visible: LiveRecorder.recording
            Layout.preferredHeight: 24
            Layout.preferredWidth: liveRecordingRow.implicitWidth + 18
            radius: 12
            color: liveRecordingHover.hovered ? "#4a2328" : "#3a1d21"
            border.width: 1
            border.color: "#b8434d"

            Row {
                id: liveRecordingRow

                anchors.centerIn: parent
                spacing: 6

                Rectangle {
                    anchors.verticalCenter: parent.verticalCenter
                    width: 8
                    height: 8
                    radius: 4
                    color: "#ff5a64"
                }

                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    readonly property int elapsed: LiveRecorder.elapsedSeconds
                    readonly property int total: LiveRecorder.durationSeconds
                    text: "Recording " + Math.floor(elapsed / 60) + ":" + String(elapsed % 60).padStart(2, "0")
                        + " / " + Math.floor(total / 60) + ":" + String(total % 60).padStart(2, "0")
                    color: "#ffd9dc"
                    font.pixelSize: root.theme.typeCaption
                }
            }

            HoverHandler {
                id: liveRecordingHover
            }

            TapHandler {
                onTapped: LiveRecorder.stop("user")
            }

            ToolTip.visible: liveRecordingHover.hovered
            ToolTip.text: "Observatory is recording performance. Click to stop."
        }

        IconButton {
            id: helpButton

            Layout.preferredWidth: 30
            Layout.preferredHeight: 30
            theme: root.theme
            iconName: "info"
            iconSize: 14
            toolTipText: Qt.platform.os === "osx" ? "Help and tutorials (⌥⌘/ or F1)" : "Help and tutorials (F1 or Ctrl+Alt+/)"
            checked: helpPopup.opened
            onClicked: helpPopup.opened ? helpPopup.close() : helpPopup.open()

            TutorialTarget { targetId: "topbar.help" }
        }

        IconButton {
            id: settingsButton

            Layout.preferredWidth: 30
            Layout.preferredHeight: 30
            theme: root.theme
            iconName: "settings"
            iconSize: 14
            toolTipText: Qt.platform.os === "osx" ? "Settings (⌘,)" : "Settings (Ctrl+,)"
            checked: settingsDialog.opened
            onClicked: settingsDialog.opened ? settingsDialog.close() : settingsDialog.open()

            TutorialTarget { targetId: "topbar.settings" }
        }

        // The person, with the Hat they are wearing on the portrait's edge.
        ProfileButton {
            id: profileButton

            Layout.preferredWidth: implicitWidth
            Layout.preferredHeight: implicitHeight
            theme: root.theme
            menuOpen: profileMenu.opened
            onMenuRequested: profileMenu.opened ? profileMenu.close() : profileMenu.open()
            onPickerRequested: hatPicker.openFor("")
        }
    }
}
