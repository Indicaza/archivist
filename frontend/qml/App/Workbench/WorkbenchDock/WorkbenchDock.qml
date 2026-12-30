import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Archivist.Services 1.0
import "../ChatDock"
import "../TerminalDock"
import "../../Icons"

Rectangle {
    id: root

    required property var theme
    required property string collectionId
    property string activeView: "chat"
    property string stateScopeId: ""
    property bool stateRestored: false
    // Folded down to its tab strip.
    property bool collapsed: false

    required property var sourceComposer
    signal attachmentsRequested(var urls)
    signal compactRequested()
    // Right-click on the tab strip: the composer's mode and place.
    signal optionsRequested(Item source, real x, real y)
    signal collapseToggleRequested()
    signal expandRequested()
    signal messageSubmitted(string message)

    function stateKey(scopeId) {
        return "workspace/collections/"
            + String(scopeId || "")
            + "/workbench/activeView"
    }

    function validView(value) {
        var candidate = String(value || "")

        return candidate === "chat"
            || candidate === "terminal"
            || candidate === "problems"
    }

    function persistActiveView(syncNow) {
        if (
            !stateRestored
            || stateScopeId.length === 0
        ) {
            return
        }

        WorkspaceState.setValue(
            stateKey(stateScopeId),
            activeView
        )

        if (Boolean(syncNow)) {
            WorkspaceState.sync()
        }
    }

    function switchStateScope() {
        var nextScopeId = String(collectionId || "")

        if (nextScopeId === stateScopeId) {
            return
        }

        persistActiveView(true)
        workbenchStateSaveTimer.stop()
        stateRestored = false
        stateScopeId = nextScopeId

        if (nextScopeId.length === 0) {
            activeView = "chat"
            return
        }

        var restoredView = String(
            WorkspaceState.value(
                stateKey(nextScopeId),
                "chat"
            )
        )
        activeView = validView(restoredView)
            ? restoredView
            : "chat"
        stateRestored = true
    }

    Component.onCompleted: switchStateScope()

    Component.onDestruction: {
        workbenchStateSaveTimer.stop()
        persistActiveView(true)
    }

    onCollectionIdChanged:
        Qt.callLater(switchStateScope)
    onActiveViewChanged: {
        if (stateRestored) {
            workbenchStateSaveTimer.restart()
        }
    }

    Timer {
        id: workbenchStateSaveTimer

        interval: 180
        repeat: false
        onTriggered: {
            root.persistActiveView(false)
            WorkspaceState.sync()
        }
    }

    color: theme.surfaceBg
    clip: true

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        Rectangle {
            id: tabStrip

            Layout.fillWidth: true
            Layout.preferredHeight: root.theme.workbenchTabHeight
            color: root.theme.controlSurfaceBg

            TapHandler {
                acceptedButtons: Qt.RightButton
                onTapped: function(eventPoint) {
                    root.optionsRequested(tabStrip, eventPoint.position.x, eventPoint.position.y)
                }
            }

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 1
                color: root.theme.quietBorder
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 8
                anchors.rightMargin: 5
                spacing: 2

                Repeater {
                    model: [
                        { key: "chat", label: "CHAT" },
                        { key: "terminal", label: "TERMINAL" },
                        { key: "problems", label: "PROBLEMS" }
                    ]

                    delegate: Button {
                        required property var modelData

                        Layout.preferredWidth:
                            tabLabel.implicitWidth + 18
                        Layout.fillHeight: true
                        padding: 0
                        hoverEnabled: true
                        onClicked: {
                            root.activeView = modelData.key
                            if (root.collapsed) {
                                root.expandRequested()
                            }
                        }

                        contentItem: Text {
                            id: tabLabel

                            text: modelData.label
                            color:
                                root.activeView
                                    === modelData.key
                                    ? root.theme.appText
                                    : parent.hovered
                                        ? root.theme.appText
                                        : root.theme.mutedText
                            font.family:
                                root.theme.bodyFontFamily
                            font.pixelSize:
                                root.theme.textMetadataSize
                            font.weight:
                                root.activeView
                                    === modelData.key
                                    ? root.theme
                                        .textWeightStrong
                                    : root.theme
                                        .textWeightEmphasis
                            font.letterSpacing:
                                root.theme.textTrackingCaps
                            horizontalAlignment:
                                Text.AlignHCenter
                            verticalAlignment:
                                Text.AlignVCenter
                        }

                        background: Item {
                            Rectangle {
                                anchors.fill: parent
                                color: parent.hovered
                                    ? root.theme.hoverBg
                                    : "transparent"
                            }

                            Rectangle {
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.bottom: parent.bottom
                                height: 1
                                visible:
                                    root.activeView
                                        === modelData.key
                                color: root.theme.accentBright
                            }
                        }
                    }
                }

                Item {
                    Layout.fillWidth: true
                }

                IconButton {
                    Layout.preferredWidth: 22
                    Layout.preferredHeight: 22
                    Layout.alignment: Qt.AlignVCenter
                    theme: root.theme
                    iconName: root.collapsed ? "chevron-up" : "chevron-down"
                    iconSize: 11
                    toolTipText: root.collapsed ? "Show panel" : "Hide panel"
                    onClicked: root.collapseToggleRequested()
                }
            }
        }

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: !root.collapsed

            ChatDock {
                anchors.fill: parent
                visible: root.activeView === "chat"
                theme: root.theme
                sourceComposer: root.sourceComposer
                onAttachmentsRequested: function(urls) { root.attachmentsRequested(urls) }
                onCompactRequested: root.compactRequested()
                onMessageSubmitted: function(message) {
                    root.messageSubmitted(message)
                }
            }

            TerminalDock {
                anchors.fill: parent
                visible: root.activeView === "terminal"
                theme: root.theme
                collectionId:
                    CollectionStore.selectedCollectionId
                libraryId:
                    LibraryStore.selectedLibraryId
            }

            Item {
                anchors.fill: parent
                visible: root.activeView === "problems"

                Text {
                    anchors.centerIn: parent
                    text: "No problems yet"
                    color: root.theme.mutedText
                    font.family:
                        root.theme.bodyFontFamily
                    font.pixelSize:
                        root.theme.textControlSize
                }
            }
        }
    }
}
