import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "Format.js" as F

// The home page, in one of two layout directions (FORGE.md#layout-directions):
//   hero   Stable as a wide card on top; the other installations and the
//          selection's detail below it.
//   panes  three columns: every installation, the selection, and what's
//          happening (running work and recent results).
Item {
    id: page
    property string layoutDirection: "hero"
    signal newBuild()

    readonly property var stableInstallation: forge.stable
    readonly property bool hasStable: stableInstallation && stableInstallation.id !== undefined
    readonly property var others: forge.installations.filter(i => i.channel !== "stable")
    readonly property var everything: {
        const list = forge.installations.slice()
        const order = { stable: 0, preview: 1, experimental: 2 }
        list.sort((a, b) => (order[a.channel] - order[b.channel]) || (a.createdAt < b.createdAt ? 1 : -1))
        return list
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Theme.s6
        anchors.topMargin: Theme.s5
        spacing: Theme.s4

        // Header
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.s3
            ColumnLayout {
                spacing: 2
                TextLabel { role: "title"; text: "Installations" }
                TextLabel {
                    role: "secondary"
                    text: !forge.loaded ? "Reading Forge…"
                        : forge.installations.length === 0 ? "Nothing installed yet"
                        : forge.installations.length + (forge.installations.length === 1 ? " installation" : " installations")
                          + (forge.activeOperations.length > 0 ? "  ·  " + forge.activeOperations.length + " running" : "")
                }
            }
            Item { Layout.fillWidth: true }
            FButton { kind: "quiet"; iconName: "refresh"; tip: "Refresh"; onClicked: forge.refresh() }
            FButton { kind: "primary"; iconName: "plus"; text: "New build"; onClicked: page.newBuild() }
        }

        // Nothing yet: say what to do first.
        EmptyState {
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: forge.loaded && forge.installations.length === 0
            iconName: "flame"
            title: forge.status.environment && !forge.status.environment.repositoryOk ? "Choose your Archivist checkout" : "Build your first installation"
            message: forge.status.environment && !forge.status.environment.repositoryOk
                ? "Forge builds Archivist from your development checkout. Point it at the folder in Settings, then build main or any branch, pull request or worktree."
                : "Pick main, a branch, a pull request or a worktree. Forge builds it in its own folder, installs it beside your other builds with its own profile, and checks it before you use it."
            actionText: forge.status.environment && !forge.status.environment.repositoryOk ? "Open Settings" : "New build"
            onAction: forge.status.environment && !forge.status.environment.repositoryOk ? window.go("settings") : page.newBuild()
        }

        // Direction A: hero
        ColumnLayout {
            visible: page.layoutDirection !== "panes" && forge.installations.length > 0
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: Theme.s4

            StableHero {
                Layout.fillWidth: true
                installation: page.stableInstallation
                lastKnownGood: forge.status.lastKnownGood || ""
                selected: page.hasStable && forge.selectedId === page.stableInstallation.id
                onChosen: if (page.hasStable) forge.selectedId = page.stableInstallation.id
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: Theme.s4
                Panel {
                    Layout.preferredWidth: 340
                    Layout.fillHeight: true
                    InstallationList {
                        anchors.fill: parent
                        anchors.margins: 6
                        model: page.others.slice().sort((a, b) => a.channel === b.channel ? (a.createdAt < b.createdAt ? 1 : -1) : (a.channel === "preview" ? -1 : 1))
                        emptyText: "No preview or experimental builds. Builds you make appear here, each with its own profile."
                    }
                }
                Panel {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    InstallationDetail { anchors.fill: parent; installation: forge.selected }
                }
            }
        }

        // Direction B: panes
        RowLayout {
            visible: page.layoutDirection === "panes" && forge.installations.length > 0
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: Theme.s4
            Panel {
                Layout.preferredWidth: 300
                Layout.fillHeight: true
                InstallationList {
                    anchors.fill: parent
                    anchors.margins: 6
                    model: page.everything
                    grouped: true
                }
            }
            Panel {
                Layout.fillWidth: true
                Layout.fillHeight: true
                InstallationDetail { anchors.fill: parent; installation: forge.selected }
            }
            ActivityColumn {
                Layout.preferredWidth: 280
                Layout.fillWidth: false
                Layout.fillHeight: true
            }
        }
    }
}
