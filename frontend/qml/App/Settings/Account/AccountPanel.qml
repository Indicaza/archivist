pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Archivist.Services 1.0
import "../../Workbench/Dock"
import "../../Dialogs"

// Settings > Account: who is signed in, the local profile this window uses,
// and switching between profiles. Archivist works without an account; an
// account only joins a profile when the person picks "Use this profile".
// Switching profiles restarts Archivist so two profiles' data never share a
// window. Every decision lives in the Account store; this panel only shows
// its state and forwards clicks.
ColumnLayout {
    id: root

    required property var theme

    readonly property string accountState: Account.state
    readonly property var account: Account.account
    readonly property var pending: Account.pendingAccount
    property bool creatingProfile: false

    function accountLine(identity) {
        if (!identity || !identity.accountId) {
            return ""
        }
        var who = identity.email || identity.name || "Your account"
        return identity.provider ? who + " · " + identity.provider : who
    }

    spacing: 12

    component Line: Text {
        Layout.fillWidth: true
        color: root.theme.mutedText
        font.family: root.theme.bodyFontFamily
        font.pixelSize: root.theme.textCaptionSize
        wrapMode: Text.Wrap
    }

    component Strong: Text {
        Layout.fillWidth: true
        color: root.theme.appText
        font.family: root.theme.bodyFontFamily
        font.pixelSize: root.theme.typeLabel
        font.weight: root.theme.textWeightEmphasis
        elide: Text.ElideRight
    }

    DialogSection {
        theme: root.theme
        title: root.accountState === "signed-in" ? "Signed in"
             : root.accountState === "signed-out" ? "Signed out"
             : root.accountState === "signing-in" ? "Finish signing in in your browser"
             : root.accountState === "linking" ? "Linking a sign-in method"
             : root.accountState === "choose" ? "Where should this account live?"
             : root.accountState === "elsewhere" ? "This account has its own profile"
             : "Using Archivist locally"
        description: root.accountState === "local"
            ? "Your work stays on this computer. Sign in with Google, GitHub or email to give this profile an Archivist account; nothing is uploaded."
            : root.accountState === "choose"
              ? (Account.canUseThisProfile
                 ? "Use this profile with the account, keeping everything in it, or start a fresh profile for the account."
                 : "This profile belongs to another account, so the new account gets a profile of its own.")
              : root.accountState === "elsewhere"
                ? "Switch to that profile to use this account. Archivist restarts to open it."
                : ""

        Strong {
            visible: text.length > 0
            text: root.accountState === "choose" || root.accountState === "elsewhere" ? root.accountLine(root.pending) : root.accountLine(root.account)
        }

        Line {
            visible: Account.simulated
            text: "Development build: sign-in is simulated with synthetic users (dev-identity.json)."
        }

        Line {
            visible: !Account.configured && !Account.simulated
            text: "Sign-in isn't set up in this build. Everything works locally."
        }

        Line {
            visible: Account.message.length > 0
            text: Account.message
            color: root.theme.appText
        }

        Flow {
            Layout.fillWidth: true
            spacing: 8

            DockDialogButton {
                theme: root.theme
                primary: true
                visible: root.accountState === "local" || root.accountState === "signed-out"
                enabled: Account.configured
                text: root.accountState === "signed-out" ? "Sign in again" : "Sign in"
                onClicked: Account.signIn()
            }
            DockDialogButton {
                theme: root.theme
                visible: root.accountState === "signing-in" || root.accountState === "linking"
                text: "Cancel"
                onClicked: Account.cancel()
            }
            DockDialogButton {
                theme: root.theme
                primary: true
                visible: root.accountState === "choose" && Account.canUseThisProfile
                text: "Use this profile"
                onClicked: Account.useThisProfile()
            }
            DockDialogButton {
                theme: root.theme
                primary: root.accountState === "choose" && !Account.canUseThisProfile
                visible: root.accountState === "choose"
                text: "Start a new profile"
                onClicked: Account.startNewProfile()
            }
            DockDialogButton {
                theme: root.theme
                primary: true
                visible: root.accountState === "elsewhere"
                text: "Switch to " + (Account.pendingProfile.name || "that profile")
                onClicked: Account.switchToPendingProfile()
            }
            DockDialogButton {
                theme: root.theme
                visible: root.accountState === "choose" || root.accountState === "elsewhere"
                text: "Not now"
                onClicked: Account.cancel()
            }
            DockDialogButton {
                theme: root.theme
                visible: root.accountState === "signed-in" || root.accountState === "signed-out"
                enabled: Account.configured
                text: "Use another account"
                onClicked: Account.signInAsSomeoneElse()
            }
            DockDialogButton {
                theme: root.theme
                destructive: true
                visible: root.accountState === "signed-in"
                text: "Sign out"
                onClicked: Account.signOut()
            }
        }
    }

    DialogSection {
        theme: root.theme
        visible: root.accountState === "signed-in"
        title: "Sign-in methods"
        description: "Link another way to sign in to the same Archivist account. You'll sign in again as yourself, then with the new method, so both are proven yours. Signing in with GitHub doesn't give Archivist access to your repositories."

        Flow {
            Layout.fillWidth: true
            spacing: 8

            Repeater {
                model: [
                    { id: "google", provider: "Google", label: "Link Google" },
                    { id: "github", provider: "GitHub", label: "Link GitHub" },
                    { id: "email", provider: "Email", label: "Link email" },
                ]

                DockDialogButton {
                    id: methodButton

                    required property var modelData

                    theme: root.theme
                    text: methodButton.modelData.label
                    visible: root.account.provider !== methodButton.modelData.provider
                    onClicked: Account.linkMethod(methodButton.modelData.id)
                }
            }
        }
    }

    DialogSection {
        theme: root.theme
        title: "Local profiles"
        description: "Each profile keeps its own projects, chats, settings and keys on this computer. Switching restarts Archivist."

        Repeater {
            model: Account.profiles

            RowLayout {
                id: profileRow

                required property var modelData

                Layout.fillWidth: true
                spacing: 10

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 1

                    Strong {
                        text: profileRow.modelData.name + (profileRow.modelData.current ? "  (this window)" : "")
                        font.weight: profileRow.modelData.current ? root.theme.textWeightEmphasis : root.theme.textWeightRegular
                    }
                    Line {
                        text: profileRow.modelData.hasAccount ? "Has an account" : "Local only"
                    }
                }

                DockDialogButton {
                    theme: root.theme
                    visible: !profileRow.modelData.current
                    text: "Switch"
                    onClicked: Account.switchProfile(profileRow.modelData.id)
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            visible: root.creatingProfile

            TextField {
                id: profileName

                Layout.fillWidth: true
                Layout.preferredHeight: 34
                placeholderText: "Profile name"
                placeholderTextColor: root.theme.composerPlaceholder
                color: root.theme.appText
                font.pixelSize: root.theme.typeLabel
                leftPadding: 12
                rightPadding: 12
                Accessible.name: "New profile name"
                onAccepted: createButton.clicked()

                background: Rectangle {
                    color: root.theme.surfaceBg
                    border.width: 1
                    border.color: profileName.activeFocus ? root.theme.accentBright : root.theme.panelBorder
                    radius: root.theme.radiusSmall
                }
            }
            DockDialogButton {
                id: createButton

                theme: root.theme
                primary: true
                text: "Create and switch"
                onClicked: {
                    root.creatingProfile = false
                    Account.createLocalProfile(profileName.text)
                }
            }
        }

        DockDialogButton {
            theme: root.theme
            visible: !root.creatingProfile
            text: "New local profile…"
            onClicked: {
                profileName.text = ""
                root.creatingProfile = true
                profileName.forceActiveFocus()
            }
        }
    }
}
