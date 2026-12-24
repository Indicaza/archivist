import QtQuick
import Archivist.Services 1.0

// Evaluates every state the capability registry names (capabilities.json),
// from the stores that own them, and reports them to Capabilities, so
// lessons, the AI's tools and anything else read one answer.
//
// The state ids here and in capabilities.json must match;
// scripts/check-tutorials.mjs fails the build when they don't.
Item {
    id: root

    function holds(id) {
        switch (id) {
        case "home-active":
            return Shell.homeActive
        case "workspace-active":
            return !Shell.homeActive
        case "folder-open":
            return LibraryStore.libraries.length > 0
        case "sidebar-open":
            return Shell.panelShown && Shell.panelId === "navigation.navigator"
        case "panels-split": {
            const surface = Docking.surface(Docking.primarySurfaceId)
            return Number(surface.anchorCount || 0) > 1
        }
        case "terminal-open":
            return Docking.viewIdsOfType("archivist.terminal").length > 0
        case "settings-open":
            return Tutorials.flag("settings-open")
        case "settings-ai-providers":
            return Tutorials.flag("settings-ai-providers")
        case "studio-open":
            return Docking.viewIdsOfType("archivist.studio.graph").length > 0
        case "ai-connected":
            return AISettings.connectionState === "connected" || AISettings.health("local").status === "connected"
        }
        return false
    }

    function report() {
        const states = {}
        const ids = Capabilities.stateIds
        for (let i = 0; i < ids.length; ++i) {
            states[ids[i]] = Boolean(holds(ids[i]))
        }
        Capabilities.reportState(states)
    }

    Component.onCompleted: report()

    // Some states come from calls rather than properties, so a binding
    // can't see every change: a cheap re-read twice a second keeps the
    // report current. The store only signals real changes.
    Timer {
        interval: 500
        repeat: true
        running: true
        onTriggered: root.report()
    }

    Connections {
        target: Shell
        function onNavigationChanged() { root.report() }
    }

    Connections {
        target: Docking
        function onRevisionChanged() { root.report() }
    }

    Connections {
        target: Tutorials
        function onFlagsChanged() { root.report() }
    }
}
