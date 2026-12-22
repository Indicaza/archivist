import QtQuick
import QtQuick.Controls
import "App/Theme"
import "App/Topbar"
import "App/Capabilities"
import "App/Tutorials"
import "App/Workbench/WorkbenchShell"

ApplicationWindow {
    id: window

    width: 1280
    height: 840
    minimumWidth: 960
    minimumHeight: 640
    flags: ArchivistDiagnostics.uiLabBackground === true ? (Qt.Window | Qt.WindowDoesNotAcceptFocus) : Qt.Window
    visible: true
    title: ArchivistDiagnostics.uiLab === true ? "Archivist — Observatory Test" : "Archivist"
    color: theme.appBg
    // The native title bar on Windows takes this colour, so it runs straight
    // into the top bar (see App/Services/windows_frame.h).
    property color frameColor: theme.topbarBg

    Theme {
        id: theme
    }

    Topbar {
        id: topbar

        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        theme: theme
    }

    WorkbenchShell {
        id: shell

        anchors.top: topbar.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        theme: theme
    }

    // The app's live state, for lessons and the AI's tools.
    CapabilityState {
        id: capabilityState
    }

    // Lessons draw here, above everything, dialogs included.
    TutorialOverlay {
        theme: theme
        capabilityState: capabilityState
    }

    // The Observatory UI Lab's scenario driver; only in a test profile
    // started with ARCHIVIST_UI_LAB_SCENARIO (see src/App/Services/ui_lab.h).
    Loader {
        active: ArchivistDiagnostics.uiLab === true
        source: "App/UiLab/UiLabDriver.qml"
        onLoaded: item.start(window, shell)
    }
}
