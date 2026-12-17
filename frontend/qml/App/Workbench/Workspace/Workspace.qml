import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Archivist.Services 1.0
import "../../Files/FileIdentity.js" as FileIdentity
import "../../Files/Renderers"
import "ChatSurface"
import "../../Files/FilePreview"
import "CodeEditor"
import "EditorTabs"

Rectangle {
    id: root

    // Found by the UI Lab's workspace scenarios, in both workspace modes.
    objectName: "workspace.chatSurface"

    required property var theme

    signal contextInspectionRequested(string messageId)
    signal revealInLibraryRequested(
        string libraryId,
        string fileId,
        string relativePath
    )
    property real leftObstruction: 0
    // Hosted by the docking workspace as the live chat view: no header, tab
    // strip or file surfaces, just the conversation filling this item.
    property bool dockedMode: false
    // Height of something floating over the bottom of this view (the
    // compact chat composer). The transcript runs underneath it and pads its
    // end so the last message can scroll clear.
    property real bottomOverlay: 0
    property real previewLeftObstruction: 0
    property string editorSafetyMode: ""
    property string editorSafetyTabKey: ""
    property string editorSafetyDocumentId: ""
    property string editorSafetyTitle: ""
    property string pendingCloseTabKey: ""
    property string pendingCloseDocumentId: ""
    property string pendingEditorTargetFileId: ""
    property string pendingEditorTargetPath: ""
    property int pendingEditorTargetLine: 1
    property int pendingEditorTargetColumn: 1

    function normalizedEditorPath(value) {
        return String(value || "")
            .replace(/\\/g, "/")
            .replace(/\/+$/, "")
    }

    function openEditorLocation(
        filePath,
        lineNumber,
        columnNumber
    ) {
        var libraryId = String(
            LibraryStore.activeFileLibraryId || ""
        )
        var libraryRoot = root.normalizedEditorPath(
            LibraryStore.activeFileLibrary.rootPath || ""
        )
        var targetPath = root.normalizedEditorPath(filePath)
        var prefix = libraryRoot.length > 0
            ? libraryRoot + "/"
            : ""

        if (
            libraryId.length === 0
            || prefix.length === 0
            || targetPath.indexOf(prefix) !== 0
        ) {
            return
        }

        var relativePath = targetPath.substring(prefix.length)
        pendingEditorTargetFileId = ""
        pendingEditorTargetPath = relativePath
        pendingEditorTargetLine = Math.max(
            1, Number(lineNumber || 1)
        )
        pendingEditorTargetColumn = Math.max(
            1, Number(columnNumber || 1)
        )

        if (
            root.normalizedEditorPath(
                LibraryStore.selectedFile.relativePath || ""
            ) === relativePath
            && String(LibraryStore.activeFileLibraryId || "")
                === libraryId
        ) {
            pendingEditorTargetFileId = String(
                LibraryStore.selectedFileId || ""
            )
            Qt.callLater(function() {
                root.revealPendingEditorLocation(
                    codeEditor.stableDocumentId
                )
            })
            return
        }

        if (
            String(LibraryStore.selectedLibraryId || "")
                === libraryId
        ) {
            var files = LibraryStore.files || []

            for (var index = 0; index < files.length; index += 1) {
                var file = files[index] || ({})

                if (
                    root.normalizedEditorPath(file.relativePath)
                        !== relativePath
                ) {
                    continue
                }

                pendingEditorTargetFileId = String(file.id || "")
                LibraryStore.previewFileFromLibrary(
                    libraryId,
                    pendingEditorTargetFileId,
                    file
                )
                return
            }
        }

        LibraryStore.previewFilePathFromLibrary(
            libraryId,
            relativePath
        )
    }

    function revealPendingEditorLocation(documentId) {
        var selectedPath = root.normalizedEditorPath(
            LibraryStore.selectedFile.relativePath || ""
        )
        var pathMatches = pendingEditorTargetPath.length > 0
            && selectedPath === pendingEditorTargetPath
        var fileMatches = pendingEditorTargetFileId.length > 0
            && String(LibraryStore.selectedFileId || "")
                === pendingEditorTargetFileId

        if (!pathMatches && !fileMatches) {
            return
        }

        var lineNumber = pendingEditorTargetLine
        var columnNumber = pendingEditorTargetColumn
        pendingEditorTargetFileId = ""
        pendingEditorTargetPath = ""
        pendingEditorTargetLine = 1
        pendingEditorTargetColumn = 1

        Qt.callLater(function() {
            codeEditor.revealLocation(
                documentId,
                lineNumber,
                columnNumber
            )
        })
    }

    function openDirtyCloseDialog(
        tabKey,
        documentId,
        title
    ) {
        editorSafetyMode = "dirtyClose"
        editorSafetyTabKey = String(tabKey || "")
        editorSafetyDocumentId = String(
            documentId || ""
        )
        editorSafetyTitle = String(title || "Untitled")
        editorSafetyDialog.open()
    }

    function resetEditorSafetyTarget() {
        editorSafetyMode = ""
        editorSafetyTabKey = ""
        editorSafetyDocumentId = ""
        editorSafetyTitle = ""
    }

    function cancelEditorSafety() {
        pendingCloseTabKey = ""
        pendingCloseDocumentId = ""
        editorSafetyDialog.close()
        resetEditorSafetyTarget()
    }

    function saveAndCloseTarget() {
        pendingCloseTabKey = editorSafetyTabKey
        pendingCloseDocumentId =
            editorSafetyDocumentId
        editorSafetyDialog.close()
        codeEditor.saveDocument(
            pendingCloseDocumentId
        )
        resetEditorSafetyTarget()
    }

    function discardAndCloseTarget() {
        var tabKey = editorSafetyTabKey
        var documentId = editorSafetyDocumentId

        editorSafetyDialog.close()
        resetEditorSafetyTarget()
        codeEditor.discardDocument(documentId)
        editorTabStrip.closeTabByKey(tabKey)
    }

    readonly property string selectedChatTitle: ChatStore.selectedChat.title || "No Chat Selected"
    readonly property bool hasSelectedChat: ChatStore.selectedChatId.length > 0
    readonly property bool previewActive: !root.dockedMode
        && LibraryStore.selectedFileId.length > 0
    readonly property bool fileTransitionActive: !root.dockedMode && (
        editorTabStrip.pendingFileId.length > 0
        || (
            editorTabStrip.activeTabKind === "file"
            && !root.previewActive
        )
    )
    readonly property bool fileSurfaceActive: root.previewActive
        || root.fileTransitionActive
    readonly property string previewPath: LibraryStore.selectedFile.relativePath
        ? String(LibraryStore.selectedFile.relativePath)
        : "Library file"
    readonly property string selectedLibraryName: LibraryStore.activeFileLibrary.name
        ? String(LibraryStore.activeFileLibrary.name)
        : "Library"
    readonly property var previewFileIdentity: FileIdentity.resolve({
        fileName: LibraryStore.selectedFile.name
            || LibraryStore.selectedFile.relativePath
            || "",
        extension: LibraryStore.selectedFile.extension || ""
    })
    readonly property bool codeEditorActive: root.previewActive
        && (
            root.previewFileIdentity.category === "code"
            || root.previewFileIdentity.category === "data"
        )
    readonly property bool markdownFileActive:
        root.previewActive
        && root.previewFileIdentity.preferredRendererId
            === "markdown"
    readonly property bool markdownEditMode:
        root.markdownFileActive
        && filePreview.viewMode === "source"
    readonly property bool editorSurfaceActive:
        root.codeEditorActive
        || root.markdownEditMode
    readonly property bool imagePreviewActive: root.previewActive
        && root.previewFileIdentity.preferredRendererId === "image"
    readonly property bool filePreviewStatusVisible: root.previewActive
    readonly property string filePreviewAccessLabel:
        filePreview.statusAccessLabel
    readonly property string filePreviewTypeLabel:
        filePreview.statusTypeLabel
    readonly property string filePreviewRendererLabel:
        filePreview.statusRendererLabel
    readonly property string filePreviewPath:
        filePreview.statusPath
    readonly property string filePreviewMetrics:
        filePreview.statusMetrics
    readonly property bool filePreviewAttached:
        filePreview.attachedToChat
    readonly property real previewViewportX: (
        root.previewActive || editorTabStrip.hasTabs
    ) ? root.previewLeftObstruction : 0

    gradient: Gradient {
        GradientStop {
            position: 0.0
            color: root.theme.workspaceBgTop
        }

        GradientStop {
            position: 1.0
            color: root.theme.workspaceBgBottom
        }
    }
    clip: true

    Rectangle {
        id: workspaceHeader

        anchors.top: parent.top
        x: root.previewViewportX
        width: Math.max(0, parent.width - root.previewViewportX)
        height: root.dockedMode
            ? 0
            : editorTabStrip.hasTabs
                ? root.theme.editorTabHeight
                : root.theme.workspaceHeaderHeight
        visible: !root.dockedMode
        color: theme.controlSurfaceBg
        z: 50

        Behavior on x {
            SpringAnimation {
                spring: root.theme.motionSpring
                damping: root.theme.motionDamping
                epsilon: 0.2
            }
        }

        Behavior on width {
            SpringAnimation {
                spring: root.theme.motionSpring
                damping: root.theme.motionDamping
                epsilon: 0.2
            }
        }

        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: 1
            visible: !editorTabStrip.hasTabs
            color: root.theme.quietBorder
        }

        RowLayout {
            anchors.fill: parent
            visible: !editorTabStrip.hasTabs
            anchors.leftMargin: root.previewActive
                ? 14
                : Math.max(14, root.leftObstruction + 14)
            anchors.rightMargin: 14
            spacing: 8

            Text {
                text: "Archivist"
                color: root.theme.mutedText
                font.pixelSize: root.theme.textCaptionSize
            }

            Text {
                text: "/"
                color: root.theme.mutedText
                font.pixelSize: root.theme.textCaptionSize
                opacity: 0.55
            }

            Text {
                Layout.fillWidth: true
                text: root.previewActive
                    ? root.selectedLibraryName + "  /  " + root.previewPath
                    : root.selectedChatTitle
                color: root.theme.appText
                font.pixelSize: root.theme.typeLabel
                font.weight: Font.DemiBold
                elide: Text.ElideMiddle
            }

            Text {
                text: root.previewActive
                    ? root.editorSurfaceActive
                        ? LibraryStore.savingFile
                            ? "Saving…"
                            : LibraryStore.fileSaveError.length > 0
                                ? "Save failed"
                                : LibraryStore.filePreviewError.length > 0
                                    ? "Refresh failed"
                                    : LibraryStore.loadingFilePreview
                                        ? codeEditor.initialDocumentLoaded
                                            ? "Refreshing…"
                                            : "Opening code editor"
                                        : codeEditor.dirty
                                            ? "Unsaved changes"
                                            : root.markdownEditMode
                                                ? "Markdown editor"
                                                : String(
                                                    root.previewFileIdentity
                                                        .displayLabel
                                                    || "Code"
                                                )
                                                    + " editor"
                        : root.markdownFileActive
                            ? "Markdown preview"
                            : root.imagePreviewActive
                            ? "Image preview"
                            : LibraryStore.loadingFilePreview
                            ? "Opening file"
                            : LibraryStore.filePreviewError.length > 0
                                ? "Preview unavailable"
                                : "Read-only preview"
                    : ChatStore.responding
                        ? ChatStore.runPhaseLabel
                        : ChatStore.lastModel.length > 0
                            ? ChatStore.lastProvider + "  ·  " + ChatStore.lastModel
                            : root.hasSelectedChat
                                ? "Ready"
                                : "Select a Chat"
                color: root.editorSurfaceActive
                    && (
                        LibraryStore.fileSaveError.length > 0
                        || LibraryStore.filePreviewError.length > 0
                    )
                    ? root.theme.danger
                    : root.previewActive
                    && !root.imagePreviewActive
                    && LibraryStore.filePreviewError.length > 0
                    ? root.theme.danger
                    : ChatStore.responding && !root.previewActive
                        ? root.theme.appText
                        : root.theme.mutedText
                font.pixelSize: root.theme.textCaptionSize
                opacity: ChatStore.responding && !root.previewActive ? 0.9 : 0.72
                elide: Text.ElideRight
            }

            Button {
                id: closePreviewButton

                Layout.preferredWidth: 28
                Layout.preferredHeight: 28
                visible: root.previewActive
                text: "×"
                hoverEnabled: true
                padding: 0
                ToolTip.visible: hovered
                ToolTip.text: "Close file preview"
                onClicked:
                    editorTabStrip.requestCloseActiveTab()
                scale: down
                    ? root.theme.pressedScale
                    : hovered
                        ? root.theme.hoverScale
                        : 1.0

                Behavior on scale {
                    enabled: !closePreviewButton.down

                    NumberAnimation {
                        duration: root.theme.motionHover
                        easing.type: Easing.OutCubic
                    }
                }

                contentItem: Text {
                    text: parent.text
                    color: parent.hovered
                        ? root.theme.appText
                        : root.theme.mutedText
                    font.pixelSize: root.theme.typeBody
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }

                background: Rectangle {
                    color: parent.hovered ? root.theme.hoverBg : "transparent"
                    radius: 4
                }
            }
        }

        EditorTabStrip {
            id: editorTabStrip

            anchors.fill: parent
            theme: root.theme
            suspended: root.dockedMode

            onDirtyCloseRequested: function(
                tabKey,
                documentId,
                title
            ) {
                root.openDirtyCloseDialog(
                    tabKey,
                    documentId,
                    title
                )
            }

            onRevealInLibraryRequested: function(
                libraryId,
                fileId,
                relativePath
            ) {
                root.revealInLibraryRequested(
                    libraryId,
                    fileId,
                    relativePath
                )
            }
        }
    }

    FilePreview {
        id: filePreview

        zoomShortcutsEnabled: !root.dockedMode
        anchors.top: workspaceHeader.bottom
        anchors.bottom: parent.bottom
        x: root.previewLeftObstruction
        width: Math.max(0, parent.width - root.previewLeftObstruction)
        visible: root.previewActive
            && !root.codeEditorActive
            && !root.markdownEditMode
        theme: root.theme
        file: LibraryStore.selectedFile
        preview: LibraryStore.filePreview
        loading: LibraryStore.loadingFilePreview
        errorMessage: LibraryStore.filePreviewError
        leftObstruction: 0

        Behavior on x {
            SpringAnimation {
                spring: root.theme.motionSpring
                damping: root.theme.motionDamping
                epsilon: 0.2
            }
        }

        Behavior on width {
            SpringAnimation {
                spring: root.theme.motionSpring
                damping: root.theme.motionDamping
                epsilon: 0.2
            }
        }
    }

    CodeEditor {
        id: codeEditor

        anchors.top: workspaceHeader.bottom
        anchors.bottom: parent.bottom
        x: root.previewLeftObstruction
        width: Math.max(
            0,
            parent.width - root.previewLeftObstruction
        )
        visible: root.editorSurfaceActive
        theme: root.theme
        active: root.editorSurfaceActive
        markdownDocument: root.markdownFileActive
        file: LibraryStore.selectedFile
        preview: LibraryStore.filePreview
        loading: LibraryStore.loadingFilePreview
        errorMessage: LibraryStore.filePreviewError

        onMarkdownPreviewRequested: {
            filePreview.viewMode = "rendered"
        }

        onFileLocationRequested: function(
            filePath,
            lineNumber,
            columnNumber
        ) {
            root.openEditorLocation(
                filePath,
                lineNumber,
                columnNumber
            )
        }

        onDocumentReady: function(documentId) {
            root.revealPendingEditorLocation(documentId)
        }

        onDirtyStateReported: function(documentId, dirty) {
            editorTabStrip.setDocumentDirty(
                documentId,
                dirty
            )

            // documentId is collectionId:libraryId:fileId. The worktree
            // selector counts unsaved editors per worktree, including tabs
            // of worktrees that are not on screen.
            var documentParts = String(documentId || "").split(":")
            WorktreeStore.setDocumentDirty(
                documentId,
                documentParts.length >= 3
                    ? documentParts[documentParts.length - 2]
                    : "",
                dirty
            )

            if (
                !dirty
                && documentId
                    === root.pendingCloseDocumentId
                && root.pendingCloseTabKey.length > 0
            ) {
                var tabKey = root.pendingCloseTabKey
                root.pendingCloseTabKey = ""
                root.pendingCloseDocumentId = ""
                editorTabStrip.closeTabByKey(tabKey)
            }
        }

        onSaveFailed: function(
            documentId,
            message
        ) {
            root.pendingCloseTabKey = ""
            root.pendingCloseDocumentId = ""
        }

        Behavior on x {
            SpringAnimation {
                spring: root.theme.motionSpring
                damping: root.theme.motionDamping
                epsilon: 0.2
            }
        }

        Behavior on width {
            SpringAnimation {
                spring: root.theme.motionSpring
                damping: root.theme.motionDamping
                epsilon: 0.2
            }
        }
    }

    Dialog {
        id: editorSafetyDialog

        parent: Overlay.overlay
        modal: true
        focus: true
        width: Math.min(
            460,
            Math.max(320, root.width - 48)
        )
        x: Math.round((parent.width - width) / 2)
        y: Math.round((parent.height - height) / 2)
        padding: 0
        closePolicy: Popup.CloseOnEscape

        onRejected: root.cancelEditorSafety()

        background: Rectangle {
            color: root.theme.controlSurfaceBg
            radius: 8
            border.width: 1
            border.color: root.theme.panelBorder
        }

        contentItem: ColumnLayout {
            spacing: 10

            Item {
                Layout.preferredHeight: 6
            }

            Text {
                Layout.fillWidth: true
                Layout.leftMargin: 20
                Layout.rightMargin: 20
                text: "Save changes to “"
                    + root.editorSafetyTitle
                    + "”?"
                color: root.theme.appText
                font.pixelSize: root.theme.typeBody
                font.weight: Font.DemiBold
                wrapMode: Text.Wrap
            }

            Text {
                Layout.fillWidth: true
                Layout.leftMargin: 20
                Layout.rightMargin: 20
                text: "Your changes will be lost if you don’t save them."
                color: root.theme.mutedText
                font.pixelSize: root.theme.typeLabel
                wrapMode: Text.Wrap
            }

            Item {
                Layout.preferredHeight: 4
            }
        }

        footer: Rectangle {
            implicitHeight: 58
            color: "transparent"

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                height: 1
                color: root.theme.quietBorder
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 12
                anchors.rightMargin: 12
                spacing: 8

                Button {
                    text: "Don’t Save"
                    onClicked: root.discardAndCloseTarget()
                }

                Item {
                    Layout.fillWidth: true
                }

                Button {
                    text: "Cancel"
                    onClicked: root.cancelEditorSafety()
                }

                Button {
                    text: "Save"
                    highlighted: true
                    enabled: !LibraryStore.savingFile
                    onClicked: root.saveAndCloseTarget()
                }
            }
        }
    }

    Connections {
        target: LibraryStore

        function onFileRenamed(
            fileId,
            relativePath,
            name
        ) {
            var documentId = String(
                CollectionStore.selectedCollectionId || ""
            )
                + ":"
                + String(
                    LibraryStore.selectedLibraryId || ""
                )
                + ":"
                + String(fileId || "")
            editorTabStrip.updateFileTab(
                documentId,
                name,
                relativePath
            )
        }
    }

    Rectangle {
        anchors.top: workspaceHeader.bottom
        anchors.bottom: parent.bottom
        x: root.previewLeftObstruction
        width: Math.max(0, parent.width - root.previewLeftObstruction)
        visible: root.fileTransitionActive && !root.previewActive
        color: root.theme.workspaceBgDeep
        z: 30
        clip: true

        DocumentLoadingState {
            anchors.centerIn: parent
            width: Math.min(460, parent.width - 56)
            theme: root.theme
            title: "Restoring file workspace"
            detail: "Opening the renderer and restoring your zoom and reading position."
            fileLabel: editorTabStrip.activeTabPath.length > 0
                ? editorTabStrip.activeTabPath
                : editorTabStrip.activeTabTitle
        }

        Behavior on x {
            SpringAnimation {
                spring: root.theme.motionSpring
                damping: root.theme.motionDamping
                epsilon: 0.2
            }
        }

        Behavior on width {
            SpringAnimation {
                spring: root.theme.motionSpring
                damping: root.theme.motionDamping
                epsilon: 0.2
            }
        }
    }

    // The conversation fills the view below the header. Workspace keeps the
    // header, tab strip and file surfaces; everything about the transcript
    // lives in ChatSurface.
    ChatSurface {
        id: chatSurface

        anchors.fill: parent
        theme: root.theme
        topInset: workspaceHeader.height
        leftObstruction: root.leftObstruction
        bottomOverlay: root.bottomOverlay
        covered: root.fileSurfaceActive
        onContextInspectionRequested: function(messageId) {
            root.contextInspectionRequested(messageId)
        }
    }
}
