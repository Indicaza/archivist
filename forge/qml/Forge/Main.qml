import QtCore
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQuick.Shapes

ApplicationWindow {
    id: window
    width: 1320
    height: 820
    minimumWidth: 980
    minimumHeight: 620
    visible: true
    title: "Archivist Forge"
    color: Theme.base

    property int page: 0
    readonly property var pageNames: ["installations", "build", "activity", "storage", "approvals", "settings"]

    Settings {
        id: preferences
        category: "window"
        property string layout: "hero" // hero | panes (FORGE.md#layout-directions)
        property bool reduceMotion: false
    }
    Binding { target: Theme; property: "reduceMotion"; value: preferences.reduceMotion }

    function go(name) {
        const index = pageNames.indexOf(name)
        if (index >= 0) page = index
    }
    function notify(text, tone) { toasts.show(text, tone || "neutral") }
    function confirmPromote(installation) { promoteDialog.openFor(installation, "promote") }
    function confirmRollback(installation) { promoteDialog.openFor(installation, "rollback") }
    function confirmRemove(installation) { removeDialog.openFor(installation) }

    Component.onCompleted: {
        if (startupLayout.length > 0) preferences.layout = startupLayout
        if (startupPage.length > 0) go(startupPage)
        if (startupSelect.length > 0) forge.selectedId = startupSelect
        if (startupDialog.length > 0) dialogTimer.start()
    }
    // FORGE_DIALOG opens a dialog for the selected installation once it has
    // loaded, for screenshots (see FORGE.md#screenshots).
    Timer {
        id: dialogTimer
        interval: 1200
        onTriggered: {
            const selected = forge.selected
            if (!selected || selected.id === undefined) return
            if (startupDialog === "promote") confirmPromote(selected)
            else if (startupDialog === "rollback") confirmRollback(selected)
            else if (startupDialog === "remove") confirmRemove(selected)
        }
    }

    // A faint warm light from the upper left: the only decoration.
    Rectangle {
        anchors.fill: parent
        gradient: Gradient {
            orientation: Gradient.Vertical
            GradientStop { position: 0; color: "#141416" }
            GradientStop { position: 1; color: Theme.base }
        }
    }
    Shape {
        anchors.fill: parent
        preferredRendererType: Shape.CurveRenderer
        ShapePath {
            strokeColor: "transparent"
            fillGradient: RadialGradient {
                centerX: 0; centerY: 0; centerRadius: Math.max(window.width, window.height) * 0.75
                focalX: 0; focalY: 0
                GradientStop { position: 0; color: Qt.rgba(0.76, 0.45, 0.24, 0.055) }
                GradientStop { position: 1; color: Qt.rgba(0.76, 0.45, 0.24, 0) }
            }
            startX: 0; startY: 0
            PathLine { x: window.width; y: 0 }
            PathLine { x: window.width; y: window.height }
            PathLine { x: 0; y: window.height }
            PathLine { x: 0; y: 0 }
        }
    }

    RowLayout {
        anchors.fill: parent
        spacing: 0

        NavRail {
            Layout.fillHeight: true
            current: window.page
            approvals: forge.pendingApprovals.length
            running: forge.activeOperations.length
            onNavigate: index => window.page = index
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            RecoveryBanner {
                Layout.fillWidth: true
                Layout.margins: Theme.s4
                Layout.bottomMargin: 0
                visible: forge.recovery.length > 0
                item: forge.recovery.length > 0 ? forge.recovery[0] : ({})
            }
            EnvironmentBanner {
                Layout.fillWidth: true
                Layout.margins: Theme.s4
                Layout.bottomMargin: 0
                environment: forge.status.environment || ({})
                visible: forge.loaded && shouldShow
                onOpenSettings: window.go("settings")
            }

            StackLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                currentIndex: window.page
                InstallationsPage { layoutDirection: preferences.layout; onNewBuild: window.go("build") }
                BuildPage { active: window.page === 1; onStarted: window.go("activity") }
                ActivityPage { active: window.page === 2 }
                StoragePage { active: window.page === 3 }
                ApprovalsPage {}
                SettingsPage {
                    layoutDirection: preferences.layout
                    reduceMotion: preferences.reduceMotion
                    onLayoutChosen: name => preferences.layout = name
                    onReduceMotionChosen: value => preferences.reduceMotion = value
                }
            }
        }
    }

    Toasts { id: toasts }
    PromoteDialog { id: promoteDialog }
    RemoveDialog { id: removeDialog }

    // Every action reports here; errors become a toast with the hint.
    Connections {
        target: forge
        function onActionFinished(action, response) {
            if (!response.ok) {
                const e = response.error || {}
                notify((e.message || "That didn't work.") + (e.hint ? "  " + e.hint : ""), e.category === "approval-required" ? "warn" : "bad")
                return
            }
            const r = response.result || {}
            const messages = {
                build: "Build started" + (r.summary ? ": " + r.summary : ""),
                verify: "Verification started",
                launch: "Launched",
                stop: "Stopped",
                cancel: "Cancel requested",
                promote: "Promotion started. Forge backs up Stable first.",
                rollback: "Rollback started",
                recover: "Recovery started",
                decide: r.state === "rejected" ? "Request rejected" : "Approved and started",
                cleanup: "Cleaning up. Activity shows what was freed.",
                remove: "Removing",
                pin: "Updated",
                settings: "Settings saved",
                fetch: "Fetched the latest branches and pull requests"
            }
            if (messages[action]) notify(messages[action], action === "settings" ? "good" : "neutral")
        }
    }

    Shortcut { sequence: "Ctrl+1"; onActivated: window.page = 0 }
    Shortcut { sequence: "Ctrl+2"; onActivated: window.page = 1 }
    Shortcut { sequence: "Ctrl+3"; onActivated: window.page = 2 }
    Shortcut { sequence: "Ctrl+4"; onActivated: window.page = 3 }
    Shortcut { sequence: "Ctrl+5"; onActivated: window.page = 4 }
    Shortcut { sequences: [StandardKey.Preferences]; onActivated: window.page = 5 }
    Shortcut { sequence: "Ctrl+N"; onActivated: window.go("build") }
    Shortcut { sequences: [StandardKey.Refresh]; onActivated: forge.refresh() }
}
