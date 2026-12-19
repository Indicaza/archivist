import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Archivist.Services 1.0
import "../Topbar"
import "AIProviders"
import "../Workbench/Dock"
import "../Tutorials"

// Settings: opened from the top bar's gear and the platform's settings
// shortcut (Cmd+, on macOS, Ctrl+, elsewhere). Each section is a page;
// open("ai-providers") jumps straight to one.
Popup {
    id: root

    required property var theme
    property string section: "appearance"

    readonly property var sections: [
        { id: "appearance", label: "Appearance" },
        { id: "ai-providers", label: "AI Providers" },
    ]

    // What lessons wait for: Settings is open, its AI page is showing.
    readonly property bool aiPageShowing: opened && section === "ai-providers"
    onOpenedChanged: Tutorials.setFlag("settings-open", opened)
    onAiPageShowingChanged: Tutorials.setFlag("settings-ai-providers", aiPageShowing)

    function openSection(name) {
        section = name
        open()
    }

    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(parent ? parent.width - 80 : 720, 720)
    height: Math.min(parent ? parent.height - 80 : 560, 560)
    modal: true
    focus: true
    padding: 0
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    // Closing drops any key check in flight; nothing unsaved is kept.
    onClosed: AISettings.cancelCheck()

    enter: Transition {
        NumberAnimation { property: "opacity"; from: 0.0; to: 1.0; duration: root.theme.motionFast; easing.type: Easing.OutCubic }
    }

    exit: Transition {
        NumberAnimation { property: "opacity"; from: 1.0; to: 0.0; duration: root.theme.motionFast; easing.type: Easing.InCubic }
    }

    background: Rectangle {
        color: root.theme.surfaceBg
        border.width: 1
        border.color: root.theme.panelBorder
        radius: root.theme.radiusPanel
    }

    RowLayout {
        anchors.fill: parent
        spacing: 0

        // Section list.
        ColumnLayout {
            Layout.preferredWidth: 168
            Layout.fillHeight: true
            Layout.margins: 10
            spacing: 2

            Text {
                Layout.leftMargin: 8
                Layout.bottomMargin: 8
                Layout.topMargin: 4
                text: "Settings"
                color: root.theme.appText
                font.family: root.theme.titleFontFamily
                font.pixelSize: root.theme.textControlSize + 2
                font.weight: root.theme.textWeightEmphasis
            }

            Repeater {
                model: root.sections

                ItemDelegate {
                    id: sectionItem

                    required property var modelData

                    Layout.fillWidth: true
                    implicitHeight: 30
                    text: modelData.label
                    highlighted: root.section === modelData.id
                    Accessible.role: Accessible.PageTab
                    onClicked: root.section = modelData.id

                    // settings.section.<id>, such as settings.section.ai-providers.
                    TutorialTarget { targetId: "settings.section." + String(sectionItem.modelData.id) }

                    contentItem: Text {
                        leftPadding: 8
                        text: sectionItem.text
                        color: sectionItem.highlighted ? root.theme.appText : root.theme.mutedText
                        font.pixelSize: root.theme.textCaptionSize + 1
                        font.weight: sectionItem.highlighted ? root.theme.textWeightEmphasis : root.theme.textWeightRegular
                        verticalAlignment: Text.AlignVCenter
                    }

                    background: Rectangle {
                        radius: root.theme.radiusSmall
                        color: sectionItem.highlighted ? root.theme.activeBg : sectionItem.hovered ? root.theme.hoverBg : "transparent"
                    }
                }
            }

            Item { Layout.fillHeight: true }
        }

        Rectangle {
            Layout.preferredWidth: 1
            Layout.fillHeight: true
            color: root.theme.quietBorder
        }

        ScrollView {
            id: pageScroll

            Layout.fillWidth: true
            Layout.fillHeight: true
            contentWidth: availableWidth
            clip: true

            ColumnLayout {
                width: pageScroll.availableWidth
                spacing: 14

                Item { Layout.preferredHeight: 6 }

                Text {
                    Layout.leftMargin: 22
                    Layout.rightMargin: 22
                    Layout.fillWidth: true
                    text: root.section === "ai-providers" ? "AI Providers" : "Appearance"
                    color: root.theme.appText
                    font.pixelSize: root.theme.textControlSize
                    font.weight: root.theme.textWeightStrong
                }

                // Appearance.
                ColumnLayout {
                    Layout.leftMargin: 22
                    Layout.rightMargin: 22
                    Layout.fillWidth: true
                    visible: root.section === "appearance"
                    spacing: 8

                    Text {
                        Layout.fillWidth: true
                        text: "Code theme"
                        color: root.theme.appText
                        font.pixelSize: root.theme.textCaptionSize + 1
                        font.weight: root.theme.textWeightEmphasis
                    }

                    Text {
                        Layout.fillWidth: true
                        text: "Colors code in chat and the editor. Import themes from VS Code, Sublime Text or TextMate."
                        color: root.theme.mutedText
                        font.pixelSize: root.theme.textCaptionSize
                        wrapMode: Text.Wrap
                    }

                    DockDialogButton {
                        id: codeThemeButton

                        theme: root.theme
                        text: (CodeThemes.currentTheme && CodeThemes.currentTheme.name ? CodeThemes.currentTheme.name : "Archivist") + " · Change…"
                        onClicked: codeThemePicker.opened ? codeThemePicker.close() : codeThemePicker.open()

                        CodeThemePicker {
                            id: codeThemePicker

                            theme: root.theme
                            x: 0
                            y: codeThemeButton.height + 6
                        }
                    }
                }

                // Setup again: the welcome flow on Home.
                ColumnLayout {
                    Layout.leftMargin: 22
                    Layout.rightMargin: 22
                    Layout.topMargin: 10
                    Layout.fillWidth: true
                    visible: root.section === "appearance"
                    spacing: 8

                    Text {
                        Layout.fillWidth: true
                        text: "Welcome and starting view"
                        color: root.theme.appText
                        font.pixelSize: root.theme.textCaptionSize + 1
                        font.weight: root.theme.textWeightEmphasis
                    }

                    Text {
                        Layout.fillWidth: true
                        text: "Run setup again to pick a different starting view or connect AI. Your projects and layouts are kept."
                        color: root.theme.mutedText
                        font.pixelSize: root.theme.textCaptionSize
                        wrapMode: Text.Wrap
                    }

                    DockDialogButton {
                        theme: root.theme
                        text: "Run setup again"
                        onClicked: {
                            root.close()
                            Onboarding.restart()
                        }
                    }
                }

                // AI Providers.
                AIConnectionPanel {
                    Layout.leftMargin: 22
                    Layout.rightMargin: 22
                    Layout.fillWidth: true
                    visible: root.section === "ai-providers"
                    theme: root.theme
                }

                Text {
                    Layout.leftMargin: 22
                    Layout.rightMargin: 22
                    Layout.fillWidth: true
                    visible: root.section === "ai-providers"
                    text: "Each agent picks its own model in the Agent editor."
                    color: root.theme.mutedText
                    font.pixelSize: root.theme.textStatusSize + 1
                    wrapMode: Text.Wrap
                }

                Item { Layout.preferredHeight: 12 }
            }
        }
    }
}
