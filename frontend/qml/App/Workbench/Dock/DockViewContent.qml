import QtQuick
import QtQuick.Controls
import Archivist.Services 1.0
import "../../Files/FileIdentity.js" as FileIdentity
import "../../Files/FilePreview"
import "../IdeHost"
import "../Observatory"
import "../Lab"
import "../../Memory"
import "../../Toolbox"
import "../Studio"

// The content of one view, positioned over its Anchor's content area. It is
// keyed by view, so moving the view between Anchors in this window moves
// this item and keeps its state (scroll position, terminal page).
// Editors are not drawn here: they share their Anchor's Monaco page.
Item {
    id: root

    required property var theme
    required property var workspace
    required property string viewId
    required property string typeId
    required property string title
    required property string resourceKind
    required property string resourceId
    required property string collectionId
    required property string libraryId
    required property var details
    required property var viewState
    required property string anchorId
    required property string surfaceId
    property Item parking: null
    // The window that shows this view. Moving a view to another window
    // reparents this item, so its state (a terminal's page) goes along.
    readonly property var surfaceArea: root.workspace.surfaceAreas[root.surfaceId] || null
    readonly property bool animate: surfaceArea !== null && surfaceArea.animateLayout && !windowJump && panel === null
    property bool windowJump: false

    parent: surfaceArea || parking
    z: 1
    onSurfaceAreaChanged: {
        windowJump = true
        Qt.callLater(function() { root.windowJump = false })
    }
    required property bool isActive
    required property bool isHidden
    required property real rectX
    required property real rectY
    required property real rectWidth
    required property real rectHeight

    readonly property real headerHeight: root.theme.editorTabHeight
    readonly property bool shown: isActive && !isHidden && typeId !== "archivist.editor"
        && !(typeId === "archivist.chat" && root.workspace.liveChatViewId === root.viewId)
    property bool everShown: false
    onShownChanged: {
        if (shown) {
            everShown = true
        }
        settleTimer.restart()
    }
    Component.onCompleted: {
        everShown = shown
        settle()
    }

    // A terminal keeps a settled size: it follows the panel once a move or
    // resize comes to rest, not every frame of a spring or drag preview, so
    // the shell never rewraps its scrollback mid-move. Everything else
    // (previews, chats) follows the panel every frame, so it never lags
    // behind its panel and then jumps.
    readonly property bool holdsSize: typeId === "archivist.terminal"
    property real settledWidth: 0
    property real settledHeight: 0

    function settle() {
        if (!shown || width < 80 || height < 40 || Docking.dragActive) {
            return
        }
        settledWidth = width
        settledHeight = height
    }

    onWidthChanged: settleTimer.restart()
    onHeightChanged: settleTimer.restart()

    Timer {
        id: settleTimer

        interval: root.settledWidth > 0 ? 110 : 0
        onTriggered: root.settle()
    }

    Connections {
        target: Docking

        function onDragChanged() {
            if (!Docking.dragActive) {
                settleTimer.restart()
            }
        }
    }

    // Over its panel as the panel is drawn, frame by frame: it rides the
    // panel's own springs (and its ripple), so the two never drift apart.
    // A view with no panel shown (a background or minimized one) keeps its
    // last place.
    readonly property Item panel: {
        var item = isHidden ? null : root.workspace.anchorItems[anchorId]
        return item && item.parent === root.parent ? item : null
    }
    x: panel ? panel.x + 1 : rectX + 1
    y: panel ? panel.y + headerHeight : rectY + headerHeight
    width: Math.max(0, (panel ? panel.width : rectWidth) - 2)
    height: Math.max(0, (panel ? panel.height : rectHeight) - headerHeight - 1)
    visible: shown && width > 1 && height > 1
    // Carried away as a picture: not drawn in its old place meanwhile.
    // Or a Genie trip is drawing it, until it lands.
    opacity: root.workspace.liftedViewId === root.viewId || root.workspace.liftedAnchorId === root.anchorId
        || root.workspace.genieHidden["v:" + root.viewId] === true || root.workspace.genieHidden["a:" + root.anchorId] === true ? 0 : 1
    clip: true

    Behavior on x { enabled: root.animate; SpringAnimation { spring: root.theme.magnetReflowSpring; damping: root.theme.magnetReflowDamping; epsilon: 0.25 } }
    Behavior on y { enabled: root.animate; SpringAnimation { spring: root.theme.magnetReflowSpring; damping: root.theme.magnetReflowDamping; epsilon: 0.25 } }
    Behavior on width { enabled: root.animate; SpringAnimation { spring: root.theme.magnetReflowSpring; damping: root.theme.magnetReflowDamping; epsilon: 0.25 } }
    Behavior on height { enabled: root.animate; SpringAnimation { spring: root.theme.magnetReflowSpring; damping: root.theme.magnetReflowDamping; epsilon: 0.25 } }

    Rectangle {
        anchors.fill: parent
        color: root.theme.workspaceBg
    }

    Loader {
        id: content

        width: root.holdsSize && root.settledWidth > 0 ? root.settledWidth : parent.width
        height: root.holdsSize && root.settledHeight > 0 ? root.settledHeight : parent.height
        // Created on first show and kept, so switching tabs never reloads.
        active: root.everShown && root.typeId !== "archivist.editor"
        sourceComponent: {
            switch (root.typeId) {
            case "archivist.preview":
                return previewComponent
            case "archivist.terminal":
                return terminalComponent
            case "archivist.chat":
                return chatComponent
            case "archivist.observatory":
                return observatoryComponent
            case "archivist.lab":
                return labComponent
            case "archivist.memory":
                return memoryComponent
            case "archivist.toolbox":
                return toolboxComponent
            case "archivist.studio.graph":
                return studioGraphComponent
            case "archivist.studio.yaml":
                return studioYamlComponent
            case "archivist.studio.inspector":
                return studioInspectorComponent
            case "archivist.studio.runs":
                return studioRunsComponent
            default:
                return placeholderComponent
            }
        }
    }

    // Presses focus the Anchor without taking the press from the content.
    MouseArea {
        anchors.fill: parent
        z: 10
        acceptedButtons: Qt.LeftButton | Qt.RightButton | Qt.MiddleButton
        onPressed: function(mouse) {
            Docking.focusAnchor(root.anchorId)
            mouse.accepted = false
        }
    }

    Component {
        id: previewComponent

        FilePreview {
            id: preview

            readonly property bool textual: Boolean(root.details.textual)
            readonly property var snapshot: {
                Documents.revision
                return textual ? Documents.snapshot(root.resourceId) : ({})
            }
            readonly property var fileRecord: root.workspace.fileRecordFor(root.details)

            theme: root.theme
            collectionId: root.collectionId
            libraryId: root.libraryId
            libraryRootPath: root.workspace.libraryRootPath(root.libraryId)
            file: fileRecord
            preview: textual
                ? {
                    content: String(snapshot.text || ""),
                    lineCount: String(snapshot.text || "").split("\n").length,
                    file: fileRecord
                }
                : { file: fileRecord }
            loading: textual && !snapshot.loaded && String(snapshot.error || "").length === 0
            errorMessage: String(snapshot.error || "")
            leftObstruction: 0
            zoomShortcutsEnabled: false

            onViewModeChanged: {
                // "Edit source" turns this tab into the editor for the file.
                if (viewMode === "source") {
                    viewMode = "rendered"
                    Docking.setViewType(root.viewId, "archivist.editor")
                }
            }
        }
    }

    Component {
        id: terminalComponent

        IdeHost {
            theme: root.theme
            activeSurface: "terminal"
            terminalCollectionId: root.collectionId
            terminalLibraryId: root.libraryId
            terminalSessionId: String(root.details.sessionId || "primary")

            onTerminalStateReported: function(sessionId, state, title, cwd) {
                if (title.length > 0 && title !== root.title) {
                    Docking.setViewTitle(root.viewId, title)
                }
            }

            Component.onCompleted: root.workspace.registerTerminal(root.viewId, this)
            Component.onDestruction: root.workspace.unregisterTerminal(root.viewId, this)
        }
    }

    Component {
        id: labComponent

        LabView {
            theme: root.theme
        }
    }

    Component {
        id: memoryComponent

        MemoryView {
            theme: root.theme
        }
    }

    Component {
        id: toolboxComponent

        ToolboxView {
            theme: root.theme
        }
    }

    Component {
        id: observatoryComponent

        ObservatoryView {
            theme: root.theme
        }
    }

    // The Studio's four surfaces all show the one open draft (Studio).
    Component {
        id: studioGraphComponent

        StudioGraphView {
            theme: root.theme
            onInspectRequested: root.workspace.openStudioView("inspector")
            onTestRequested: function(target) { root.workspace.testInStudio(target) }
            onTalkRequested: function(agentId) { Studio.talkTo(agentId) }
            onObservatoryRequested: root.workspace.openObservatory("")
            onLeaveRequested: root.workspace.leaveStudio()
            onLayoutRequested: function(mode) { root.workspace.enterStudio(mode) }
            onSaveLayoutRequested: root.workspace.saveStudioLayout()
            onRestoreLayoutRequested: root.workspace.restoreStudioLayout()
            onLockLayoutRequested: function(locked) { root.workspace.setStudioLayoutLocked(locked) }
        }
    }

    Component {
        id: studioYamlComponent

        StudioYamlView {
            theme: root.theme
        }
    }

    Component {
        id: studioInspectorComponent

        StudioInspector {
            theme: root.theme
            onTalkRequested: function(agentId) { Studio.talkTo(agentId) }
        }
    }

    Component {
        id: studioRunsComponent

        StudioRunsView {
            theme: root.theme
            onObservatoryRequested: root.workspace.openObservatory("")
            Component.onCompleted: root.workspace.registerStudioRuns(this)
            Component.onDestruction: root.workspace.unregisterStudioRuns(this)
        }
    }

    Component {
        id: chatComponent

        // Shown when another view holds the live conversation.
        Item {
            Column {
                anchors.centerIn: parent
                width: Math.min(340, parent.width - 40)
                spacing: 8

                Text {
                    width: parent.width
                    text: root.title.length > 0 ? root.title : "Chat"
                    color: root.theme.appText
                    font.family: root.theme.titleFontFamily
                    font.pixelSize: root.theme.textPanelTitleSize
                    horizontalAlignment: Text.AlignHCenter
                    elide: Text.ElideRight
                }

                Text {
                    width: parent.width
                    text: "This conversation is shown in another panel."
                    color: root.theme.mutedText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.textCaptionSize
                    wrapMode: Text.Wrap
                    horizontalAlignment: Text.AlignHCenter
                }

                DockPillButton {
                    anchors.horizontalCenter: parent.horizontalCenter
                    theme: root.theme
                    text: "Show it here"
                    iconName: "chat"
                    onClicked: root.workspace.makeChatLive(root.viewId)
                }
            }
        }
    }

    Component {
        id: placeholderComponent

        Item {
            Column {
                anchors.centerIn: parent
                width: Math.min(360, parent.width - 40)
                spacing: 8

                Text {
                    width: parent.width
                    text: root.title.length > 0 ? root.title : "Unavailable view"
                    color: root.theme.appText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.textControlSize
                    font.weight: root.theme.textWeightEmphasis
                    horizontalAlignment: Text.AlignHCenter
                    elide: Text.ElideRight
                }

                Text {
                    width: parent.width
                    text: "This kind of view (" + root.typeId + ") is not available in this version of Archivist. "
                        + "The tab is kept so nothing is lost when it comes back."
                    color: root.theme.mutedText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.textCaptionSize
                    wrapMode: Text.Wrap
                    horizontalAlignment: Text.AlignHCenter
                }
            }
        }
    }
}
