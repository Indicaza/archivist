import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Archivist.Services 1.0
import "../Icons"
import "../Workbench/Dock"
import "../Settings"
import "../Tutorials"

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

    // Settings, from the gear or the platform's settings shortcut. Other
    // surfaces (Home, the Agent editor) open a section with openSettings().
    function openSettings(section) {
        settingsDialog.openSection(section || "appearance")
    }

    SettingsDialog {
        id: settingsDialog

        theme: root.theme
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

        Rectangle {
            Layout.preferredWidth: root.theme.topbarAvatarSize
            Layout.preferredHeight: root.theme.topbarAvatarSize
            radius: width / 2
            border.width: 1
            border.color: "#3c3656"
            gradient: Gradient {
                GradientStop { position: 0.0; color: "#9d8ae8" }
                GradientStop { position: 0.45; color: "#6f70ca" }
                GradientStop { position: 1.0; color: "#2b6f69" }
            }

            Rectangle {
                x: 6
                y: 4
                width: 7
                height: 5
                radius: 4
                color: "#70ffffff"
                rotation: -18
            }

            HoverHandler {
                id: avatarHover
            }

            scale: avatarHover.hovered ? 1.08 : 1.0

            Behavior on scale {
                NumberAnimation {
                    duration: 180
                    easing.type: Easing.OutCubic
                }
            }
        }
    }
}
