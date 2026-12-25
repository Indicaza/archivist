import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Archivist.Services 1.0
import "../Topbar"
import "../Dialogs"
import "AIProviders"
import "Account"
import "Search"
import "../Workbench/Dock"
import "../Tutorials"

// Settings: opened from the top bar's gear and the platform's settings
// shortcut (Cmd+, on macOS, Ctrl+, elsewhere). Sections are listed on the
// left; openSection("ai-providers") jumps straight to one.
AppDialog {
    id: root

    property string section: "appearance"

    readonly property var sections: [
        { id: "appearance", label: "Appearance", summary: "How code and the interface look." },
        { id: "ai-providers", label: "AI Providers", summary: "Connect OpenAI or a model server on this computer." },
        { id: "search", label: "Search", summary: "How Libraries are searched by meaning." },
        { id: "account", label: "Account", summary: "Sign in, or keep using Archivist locally. Switch local profiles." },
    ]
    readonly property var currentSection: {
        for (var index = 0; index < sections.length; ++index) {
            if (sections[index].id === section) {
                return sections[index]
            }
        }
        return sections[0]
    }

    // What lessons wait for: Settings is open, its AI page is showing.
    readonly property bool aiPageShowing: opened && section === "ai-providers"
    onOpenedChanged: Tutorials.setFlag("settings-open", opened)
    onAiPageShowingChanged: Tutorials.setFlag("settings-ai-providers", aiPageShowing)

    function openSection(name) {
        section = name
        open()
    }

    eyebrow: "Settings"
    title: currentSection.label
    subtitle: currentSection.summary
    preferredWidth: 780
    preferredHeight: 620

    // Closing drops a typed key and any check in flight; nothing unsaved is
    // kept. (The panel also does this itself when it is hidden.)
    onClosed: aiPanel.resetTransient()

    RowLayout {
        anchors.fill: parent
        spacing: 0

        // Section list.
        ColumnLayout {
            Layout.preferredWidth: 184
            Layout.fillHeight: true
            Layout.margins: 12
            spacing: 2

            Repeater {
                model: root.sections

                ItemDelegate {
                    id: sectionItem

                    required property var modelData

                    Layout.fillWidth: true
                    implicitHeight: 34
                    text: modelData.label
                    highlighted: root.section === modelData.id
                    Accessible.role: Accessible.PageTab
                    onClicked: root.section = modelData.id

                    // settings.section.<id>, such as settings.section.ai-providers.
                    TutorialTarget { targetId: "settings.section." + String(sectionItem.modelData.id) }

                    contentItem: Text {
                        leftPadding: 10
                        text: sectionItem.text
                        color: sectionItem.highlighted ? root.theme.appText : root.theme.mutedText
                        font.family: root.theme.bodyFontFamily
                        font.pixelSize: root.theme.typeLabel
                        font.weight: sectionItem.highlighted ? root.theme.textWeightEmphasis : root.theme.textWeightRegular
                        verticalAlignment: Text.AlignVCenter
                    }

                    background: Rectangle {
                        radius: root.theme.radiusSmall
                        color: sectionItem.highlighted ? root.theme.activeBg : sectionItem.hovered ? root.theme.hoverBg : "transparent"

                        Rectangle {
                            visible: sectionItem.highlighted
                            anchors.left: parent.left
                            anchors.verticalCenter: parent.verticalCenter
                            width: 2
                            height: parent.height - 14
                            radius: 1
                            color: root.theme.accentBright
                        }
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
                spacing: 12

                Item { Layout.preferredHeight: 8 }

                // Appearance.
                DialogSection {
                    Layout.leftMargin: 20
                    Layout.rightMargin: 20
                    visible: root.section === "appearance"
                    theme: root.theme
                    title: "Code theme"
                    description: "Colors code in chat and the editor. You can import themes from VS Code, Sublime Text or TextMate."

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10

                        Text {
                            Layout.fillWidth: true
                            text: CodeThemes.currentTheme && CodeThemes.currentTheme.name ? CodeThemes.currentTheme.name : "Archivist"
                            color: root.theme.appText
                            font.family: root.theme.bodyFontFamily
                            font.pixelSize: root.theme.typeLabel
                            elide: Text.ElideRight
                        }

                        DockDialogButton {
                            id: codeThemeButton

                            theme: root.theme
                            text: "Change…"
                            onClicked: codeThemePicker.opened ? codeThemePicker.close() : codeThemePicker.open()

                            CodeThemePicker {
                                id: codeThemePicker

                                theme: root.theme
                                x: codeThemeButton.width - width
                                y: codeThemeButton.height + 6
                            }
                        }
                    }
                }

                // Setup again: the welcome flow on Home.
                DialogSection {
                    Layout.leftMargin: 20
                    Layout.rightMargin: 20
                    visible: root.section === "appearance"
                    theme: root.theme
                    title: "Welcome and starting view"
                    description: "Run setup again to pick a different starting view or connect AI. Your projects and layouts are kept."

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
                    id: aiPanel

                    Layout.leftMargin: 20
                    Layout.rightMargin: 20
                    Layout.fillWidth: true
                    visible: root.section === "ai-providers"
                    theme: root.theme
                }

                // Search: the embedding model.
                EmbeddingSettingsPanel {
                    Layout.leftMargin: 20
                    Layout.rightMargin: 20
                    Layout.fillWidth: true
                    visible: root.section === "search"
                    theme: root.theme
                }

                // Account and local profiles.
                AccountPanel {
                    Layout.leftMargin: 20
                    Layout.rightMargin: 20
                    Layout.fillWidth: true
                    visible: root.section === "account"
                    theme: root.theme
                }

                Item { Layout.preferredHeight: 12 }
            }
        }
    }
}
