import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Archivist.Services 1.0
import "../Studio"
import "../../Files/FileIdentity.js" as FileIdentity
import "../Workspace/ChatSurface"
import "../WorkbenchShell"

// The docking workspace: Anchors (tab groups) in a split layout, filled with
// views of documents, chats and terminals. Layout lives in Docking, text in
// Documents; this item draws them and turns pointer and keyboard input into
// layout operations.
Item {
    id: root

    required property var theme
    property real leftInset: 0
    property real rightInset: 0
    // Something floats over the bottom of the workspace (the compact chat
    // composer): the conversation pads its end by this much when its pane
    // reaches the bottom, so the last message can scroll clear of it.
    property real bottomOverlay: 0
    // The floating composer, in the window's (overlayHost's) coordinates;
    // empty when it isn't showing. The Gravity Well keeps clear of it.
    property rect composerRect: Qt.rect(0, 0, 0, 0)
    // Where floating panels (and the picture a drag carries) are drawn: an
    // item over the whole window, so they sit above the sidebar and the
    // rest of the shell. Their geometry is in its coordinates, so they stay
    // put when the sidebar opens or closes. Without one, this item.
    property Item overlayHost: null
    // Where the live conversation sits, in this item's coordinates, or
    // null when no chat pane is showing. The compact composer centres on it.
    // Built from the main area's own position (it springs with the side
    // panel) plus the pane's place in it, so it follows both live. A chat
    // in a floating window has no frame here.
    readonly property var chatFrame: {
        if (!chatSurface.visible || !chatSurface.placed || chatSurface.surfaceArea !== area) {
            // In the Studio with no conversation yet, the composer still
            // belongs to the Chat panel, not over the canvas.
            var empty = root.inStudio ? root.studioChatPanel() : null
            return empty === null ? null : {
                x: area.x + empty.x + 1,
                y: area.y + empty.y + root.theme.editorTabHeight,
                width: Math.max(0, empty.width - 2),
                height: Math.max(0, empty.height - root.theme.editorTabHeight - 1)
            }
        }
        return {
            x: area.x + chatSurface.x,
            y: area.y + chatSurface.y,
            width: chatSurface.width,
            height: chatSurface.height
        }
    }

    // The anchor the compact composer is docked in ("" at the bottom).
    property string composerAnchorId: ""
    // Where that anchor shows its chat, in this item's coordinates, plus
    // which chat it is: the docked composer sits at its bottom and talks
    // to that conversation. Null when the anchor's active tab isn't a chat
    // here, so the composer goes back to the bottom until it is again.
    readonly property var composerAnchorFrame: {
        Docking.revision
        if (composerAnchorId.length === 0) {
            return null
        }
        var activeViewId = String(Docking.anchor(composerAnchorId).activeViewId || "")
        if (activeViewId.length === 0) {
            return null
        }
        var row = Docking.viewRow(activeViewId)
        if (row.typeId !== "archivist.chat" || row.isHidden || String(row.surfaceId || "") !== root.surfaceId) {
            return null
        }
        // The live chat springs with the layout: follow it exactly.
        var live = chatSurface.placed && chatSurface.row.viewId === activeViewId && chatSurface.surfaceArea === area
        return {
            x: area.x + (live ? chatSurface.x : row.rectX + 1),
            y: area.y + (live ? chatSurface.y : row.rectY + root.theme.editorTabHeight),
            width: live ? chatSurface.width : Math.max(0, row.rectWidth - 2),
            height: live ? chatSurface.height : Math.max(0, row.rectHeight - root.theme.editorTabHeight - 1),
            viewId: activeViewId,
            chatId: String(row.resourceId || "")
        }
    }

    signal contextInspectionRequested(string messageId)
    signal revealInLibraryRequested(string libraryId, string fileId, string relativePath)

    readonly property alias area: area
    // Set explicitly (not bound) so the per-surface models are fetched once
    // per window, not on every layout revision.
    property string surfaceId: ""
    readonly property bool animateLayout: area.animateLayout
    // Panels that appear after startup (a new layout, an agent's
    // arrangement) fade in, a few tens of milliseconds apart.
    property bool startupSettled: false
    property int arrivalCount: 0
    function nextArrivalDelay() {
        var delay = Math.min(arrivalCount, 4) * 45
        arrivalCount += 1
        arrivalReset.restart()
        return delay
    }
    Timer { interval: 1200; running: true; onTriggered: root.startupSettled = true }
    Timer { id: arrivalReset; interval: 400; onTriggered: root.arrivalCount = 0 }
    readonly property bool showFocus: area.showFocus
    readonly property int anchorCount: area.anchorCount

    // Each window's DockSurfaceArea, by surface id. View content (terminals,
    // previews, the live chat) lives in whichever window shows its view.
    property var surfaceAreas: ({})
    property string dragGhostTitle: ""
    property string dragGhostIcon: "file"
    property string dragSourceSurfaceId: ""

    function registerSurfaceArea(surfaceId, item) {
        if (surfaceId.length === 0) {
            return
        }
        var areas = Object.assign({}, surfaceAreas)
        areas[surfaceId] = item
        surfaceAreas = areas
    }

    function unregisterSurfaceArea(surfaceId, item) {
        if (surfaceAreas[surfaceId] === item) {
            var areas = Object.assign({}, surfaceAreas)
            delete areas[surfaceId]
            surfaceAreas = areas
        }
    }

    function surfaceAreaOfAnchor(anchorId) {
        var item = anchorItems[anchorId]
        return item ? (surfaceAreas[item.surfaceId] || null) : null
    }

    // What the status bar shows about the focused document.
    readonly property var focusedView: {
        Docking.revision
        return Docking.focusedViewId.length > 0 ? Docking.view(Docking.focusedViewId) : ({})
    }
    readonly property var focusedDetails: focusedView.resource && focusedView.resource.details
        ? focusedView.resource.details
        : ({})
    readonly property bool filePreviewStatusVisible: Boolean(focusedView.resource && focusedView.resource.kind === "document")
    readonly property string filePreviewAccessLabel: {
        Documents.revision
        if (!filePreviewStatusVisible) {
            return ""
        }
        if (focusedView.typeId !== "archivist.editor") {
            return "Preview"
        }
        return Documents.isDirty(focusedView.resource.id) ? "Edited" : "Editable"
    }
    readonly property string filePreviewTypeLabel: filePreviewStatusVisible
        ? String(fileIdentity(fileRecordFor(focusedDetails)).displayLabel || "")
        : ""
    readonly property string filePreviewPath: String(focusedDetails.path || "")
    readonly property string filePreviewMetrics: {
        var size = Number(focusedDetails.sizeBytes || 0)
        if (!filePreviewStatusVisible || size <= 0) {
            return ""
        }
        return size < 1024 ? size + " B" : size < 1048576 ? (size / 1024).toFixed(1) + " KB" : (size / 1048576).toFixed(1) + " MB"
    }
    readonly property bool filePreviewAttached: false

    property var anchorItems: ({})
    property bool quietLayout: false
    // Focus moved by keyboard: show a clear ring until the pointer is used.
    property bool keyboardFocusVisible: false
    property var terminalItems: ({})
    property string preferredChatViewId: ""
    property string lastSelectionKey: ""
    property var pendingLocation: null

    // ---- registry --------------------------------------------------------

    function registerAnchor(anchorId, item) {
        var items = anchorItems
        items[anchorId] = item
        anchorItems = items
    }

    function unregisterAnchor(anchorId, item) {
        if (anchorItems[anchorId] === item) {
            var items = anchorItems
            delete items[anchorId]
            anchorItems = items
        }
    }

    function registerTerminal(viewId, item) {
        terminalItems[viewId] = item
    }

    function unregisterTerminal(viewId, item) {
        if (terminalItems[viewId] === item) {
            delete terminalItems[viewId]
        }
    }

    // ---- focus -------------------------------------------------------------

    function noteKeyboardFocus() {
        root.keyboardFocusVisible = true
    }

    function notePointerFocus() {
        if (root.keyboardFocusVisible) {
            root.keyboardFocusVisible = false
        }
    }

    // ---- lookups ---------------------------------------------------------

    function libraryFor(libraryId) {
        var libraries = LibraryStore.libraries || []
        for (var index = 0; index < libraries.length; index += 1) {
            if (String(libraries[index].id || "") === String(libraryId || "")) {
                return libraries[index]
            }
        }
        return null
    }

    function libraryRootPath(libraryId) {
        var library = libraryFor(libraryId)
        return library ? String(library.rootPath || "") : ""
    }

    function worktreeLabel(resource) {
        if (!resource || !resource.libraryId) {
            return ""
        }
        var library = libraryFor(resource.libraryId)
        if (!library || String(library.worktreeOfLibraryId || "").length === 0) {
            return ""
        }
        return String(library.branch || library.worktreeBranch || library.name || "worktree")
    }

    function chatTitle(chatId) {
        var chats = ChatStore.chats || []
        for (var index = 0; index < chats.length; index += 1) {
            if (String(chats[index].id || "") === String(chatId || "")) {
                return String(chats[index].title || "Chat")
            }
        }
        return ""
    }

    function viewTitle(info) {
        if (!info || !info.viewId) {
            return ""
        }
        var resource = info.resource || ({})
        if (info.typeId === "archivist.chat") {
            var title = chatTitle(resource.id)
            return title.length > 0 ? title : String(info.title || "Chat")
        }
        if (String(info.title || "").length > 0) {
            return String(info.title)
        }
        var details = resource.details || ({})
        return String(details.name || details.path || "Untitled")
    }

    function viewIconName(info) {
        var typeId = String((info || {}).typeId || "")
        if (typeId === "archivist.chat") {
            return "chat"
        }
        if (typeId === "archivist.terminal") {
            return "terminal"
        }
        if (typeId === "archivist.diff") {
            return "git-branch"
        }
        if (typeId === "archivist.welcome") {
            return "workspace"
        }
        if (typeId === "archivist.observatory") {
            return "history"
        }
        if (typeId === "archivist.lab") {
            return "flask"
        }
        if (typeId === "archivist.memory") {
            return "context-memory"
        }
        if (typeId === "archivist.toolbox") {
            return "tools"
        }
        if (typeId.indexOf("archivist.studio.") === 0) {
            return ({ graph: "graph", yaml: "code", inspector: "sliders", runs: "play" })[typeId.slice(17)] || "graph"
        }
        var details = ((info || {}).resource || {}).details || ({})
        var identity = FileIdentity.resolve({
            fileName: String(details.name || details.path || info.title || ""),
            extension: String(details.extension || "")
        })
        return identity.category === "image" ? "file-image"
            : identity.preferredRendererId === "markdown" ? "file-markdown"
            : identity.preferredRendererId === "pdf" ? "file-pdf"
            : identity.category === "code" || identity.category === "data" ? "file-text"
            : "file"
    }

    function libraryLabel(libraryId) {
        var library = libraryFor(libraryId)
        if (!library) {
            return ""
        }
        var branch = String(library.branch || library.worktreeBranch || "")
        var name = String(library.name || "Library")
        return branch.length > 0 && branch !== name ? name + " · " + branch : name
    }

    // The Library a project falls back to: the main checkout of the selected
    // repository, else the first Library of the Collection.
    function defaultLibraryId() {
        var main = String(WorktreeStore.anchorLibraryId || "")
        if (main.length > 0 && libraryFor(main)) {
            return main
        }
        var libraries = LibraryStore.libraries || []
        return libraries.length > 0 ? String(libraries[0].id || "") : ""
    }

    function knownLibraryIds() {
        var libraries = LibraryStore.libraries || []
        var ids = []
        for (var index = 0; index < libraries.length; index += 1) {
            ids.push(String(libraries[index].id || ""))
        }
        return ids
    }

    // ---- shelves (switchable panels) -------------------------------------

    // Views elsewhere that could join `anchorId`'s shelf, one per resource.
    function shelfCandidates(anchorId) {
        var own = Docking.anchor(anchorId).views || []
        var held = ({})
        for (var index = 0; index < own.length; index += 1) {
            var mine = Docking.view(own[index])
            held[String(mine.typeId) + "|" + String((mine.resource || {}).kind) + "|" + String((mine.resource || {}).id)] = true
        }
        var result = []
        var anchors = Object.keys(anchorItems)
        for (var a = 0; a < anchors.length; a += 1) {
            if (anchors[a] === anchorId) {
                continue
            }
            var views = Docking.anchor(anchors[a]).views || []
            for (var v = 0; v < views.length; v += 1) {
                var info = Docking.view(views[v])
                var key = String(info.typeId) + "|" + String((info.resource || {}).kind) + "|" + String((info.resource || {}).id)
                if (held[key]) {
                    continue
                }
                held[key] = true
                result.push(info)
            }
        }
        return result
    }

    // Puts a view on a shelf. Documents and chats get a second view (the
    // original stays where it is, sharing the same buffer or conversation);
    // a terminal moves, since its session has one home.
    function addToShelf(anchorId, viewId) {
        var info = Docking.view(viewId)
        if (!info.viewId) {
            return ""
        }
        var type = Docking.viewType(info.typeId)
        if (info.typeId === "archivist.terminal" || type.allowsDuplicates === false) {
            Docking.moveView(viewId, anchorId, -1)
            Docking.activateView(viewId)
            return viewId
        }
        return Docking.openView(info.typeId, info.resource, String(info.title || ""), {
            anchorId: anchorId,
            duplicate: true,
            state: info.state || ({})
        })
    }

    function anchorTitle(anchorId) {
        var anchor = Docking.anchor(anchorId)
        var active = anchor.activeViewId ? Docking.view(anchor.activeViewId) : null
        var count = (anchor.views || []).length
        var title = active ? viewTitle(active) : "Empty panel"
        title = count > 1 ? title + "  +" + (count - 1) : title
        // A panel the person named is carried by its name.
        var name = String(anchor.name || "")
        return name.length > 0 ? name + " · " + title : title
    }

    function fileRecordFor(details) {
        details = details || ({})
        if (details.file && details.file.id) {
            return details.file
        }
        return {
            id: String(details.fileId || ""),
            name: String(details.name || ""),
            relativePath: String(details.path || ""),
            extension: String(details.extension || ""),
            mimeType: String(details.mimeType || ""),
            languageId: String(details.languageId || ""),
            sizeBytes: Number(details.sizeBytes || 0),
            status: "available"
        }
    }

    function fileIdentity(file) {
        return FileIdentity.resolve({
            fileName: String(file.name || file.relativePath || ""),
            extension: String(file.extension || ""),
            mimeType: String(file.mimeType || ""),
            languageId: String(file.languageId || "")
        })
    }

    function documentResource(libraryId, file) {
        var identity = fileIdentity(file)
        var collectionId = String(CollectionStore.selectedCollectionId || "")
        var textual = identity.category === "code"
            || identity.category === "data"
            || identity.category === "text"
            || identity.preferredRendererId === "markdown"
            || identity.preferredRendererId === "plain-text"
        return {
            kind: "document",
            id: collectionId + ":" + libraryId + ":" + String(file.id || ""),
            collectionId: collectionId,
            libraryId: String(libraryId || ""),
            details: {
                fileId: String(file.id || ""),
                name: String(file.name || ""),
                path: String(file.relativePath || ""),
                extension: String(file.extension || ""),
                mimeType: String(file.mimeType || ""),
                languageId: String(file.languageId || identity.languageId || ""),
                sizeBytes: Number(file.sizeBytes || 0),
                textual: textual,
                file: file
            }
        }
    }

    function viewTypeForFile(file) {
        var identity = fileIdentity(file)
        return identity.category === "code" || identity.category === "data"
            ? "archivist.editor"
            : "archivist.preview"
    }

    // ---- the live chat ---------------------------------------------------

    // The chat view that shows the live conversation (ChatStore has one
    // selected chat; other chat views show a card until Phase E).
    readonly property string liveChatViewId: {
        Docking.revision
        var chatId = String(ChatStore.selectedChatId || "")
        if (chatId.length === 0) {
            return ""
        }
        var candidates = Docking.viewsForResource("chat", chatId)
        var visible = []
        for (var index = 0; index < candidates.length; index += 1) {
            var row = Docking.viewRow(candidates[index])
            if (row.typeId === "archivist.chat" && row.isActive && !row.isHidden) {
                if (row.viewId === root.preferredChatViewId) {
                    return row.viewId
                }
                if (row.isFocused) {
                    visible.unshift(row.viewId)
                } else {
                    visible.push(row.viewId)
                }
            }
        }
        return visible.length > 0 ? visible[0] : ""
    }
    readonly property var liveChatRow: {
        Docking.revision
        return liveChatViewId.length > 0 ? Docking.viewRow(liveChatViewId) : ({})
    }

    function makeChatLive(viewId) {
        var view = Docking.view(viewId)
        var chatId = String((view.resource || {}).id || "")
        root.preferredChatViewId = viewId
        Docking.activateView(viewId)
        if (chatId.length > 0 && chatId !== ChatStore.selectedChatId) {
            ChatStore.selectChat(chatId)
        }
    }

    function openChat(anchorId) {
        var chatId = String(ChatStore.selectedChatId || "")
        if (chatId.length === 0) {
            var chats = ChatStore.chats || []
            if (chats.length === 0) {
                return
            }
            chatId = String(chats[0].id)
            ChatStore.selectChat(chatId)
        }
        var viewId = Docking.openView(
            "archivist.chat",
            { kind: "chat", id: chatId },
            chatTitle(chatId),
            { anchorId: anchorId || "", reveal: !anchorId }
        )
        root.preferredChatViewId = viewId
    }

    // Follows the chat picked in the side panel: reveal its view, or point
    // the chat panel at it (as before docking), or open one.
    function followSelectedChat() {
        var chatId = String(ChatStore.selectedChatId || "")
        // The Studio's new chat gets its own panel; it never takes over the
        // one showing the chat you were in.
        if (chatId.length === 0 || studioChatPending) {
            return
        }
        var existing = Docking.viewsForResource("chat", chatId)
        for (var index = 0; index < existing.length; index += 1) {
            if (Docking.view(existing[index]).typeId === "archivist.chat") {
                if (root.liveChatViewId !== existing[index]) {
                    root.preferredChatViewId = existing[index]
                    Docking.activateView(existing[index])
                }
                return
            }
        }
        // Point a chat view at the newly selected chat, as before docking.
        // This is automatic: a panel whose content is locked keeps its chat,
        // and the conversation opens somewhere else instead.
        var candidates = Docking.viewIdsOfType("archivist.chat")
        if (root.preferredChatViewId.length > 0) {
            candidates.unshift(root.preferredChatViewId)
        }
        for (var candidate = 0; candidate < candidates.length; candidate += 1) {
            var current = Docking.view(candidates[candidate])
            if (current.typeId !== "archivist.chat") {
                continue
            }
            if (Docking.setViewResource(current.viewId, { kind: "chat", id: chatId }, "automatic")) {
                Docking.setViewTitle(current.viewId, chatTitle(chatId))
                root.preferredChatViewId = current.viewId
                Docking.activateView(current.viewId)
                return
            }
        }
        openChat("")
    }

    // ---- files -----------------------------------------------------------

    // Follows a file picked in the side panel (or by go-to-definition).
    function followSelectedFile() {
        var fileId = String(LibraryStore.selectedFileId || "")
        var libraryId = String(LibraryStore.activeFileLibraryId || "")
        if (fileId.length === 0 || libraryId.length === 0) {
            return
        }
        var key = libraryId + ":" + fileId
        if (key === root.lastSelectionKey) {
            return
        }
        root.lastSelectionKey = key

        var file = LibraryStore.selectedFile || ({})
        if (!file.id) {
            file = { id: fileId }
        }
        var resource = documentResource(libraryId, file)
        var reveal = null

        if (root.pendingLocation
                && root.pendingLocation.libraryId === libraryId
                && String(file.relativePath || "") === root.pendingLocation.relativePath) {
            reveal = { line: root.pendingLocation.line, column: root.pendingLocation.column }
            root.pendingLocation = null
        }

        var existing = Docking.viewsForResource("document", resource.id)
        if (existing.length > 0) {
            var target = Docking.targetAnchorId
            var chosen = existing[0]
            for (var index = 0; index < existing.length; index += 1) {
                if (Docking.view(existing[index]).anchorId === target) {
                    chosen = existing[index]
                }
            }
            Docking.activateView(chosen)
            if (reveal) {
                if (Docking.view(chosen).typeId !== "archivist.editor") {
                    Docking.setViewType(chosen, "archivist.editor")
                }
                Docking.mergeViewState(chosen, { reveal: reveal })
                var anchorItem = anchorItems[Docking.view(chosen).anchorId]
                var host = anchorItem ? anchorItem.editorHost() : null
                if (host) {
                    host.openActive()
                }
            }
            return
        }

        Docking.openView(
            reveal ? "archivist.editor" : viewTypeForFile(file),
            resource,
            String(file.name || file.relativePath || "Untitled"),
            reveal ? { state: { reveal: reveal } } : ({})
        )
    }

    // Keeps the side panel's selection on the focused document and the
    // chat composer on the focused chat.
    function syncSelection(viewId) {
        var view = Docking.view(viewId)
        var resource = view.resource || ({})
        if (resource.kind === "document") {
            var details = resource.details || ({})
            var fileId = String(details.fileId || "")
            var key = String(resource.libraryId || "") + ":" + fileId
            if (fileId.length > 0
                    && (LibraryStore.activeFileLibraryId !== resource.libraryId || LibraryStore.selectedFileId !== fileId)
                    && root.libraryFor(resource.libraryId)) {
                root.lastSelectionKey = key
                LibraryStore.previewFileFromLibrary(resource.libraryId, fileId, details.file || ({}))
            }
        } else if (resource.kind === "chat" && view.typeId === "archivist.chat") {
            root.preferredChatViewId = viewId
            if (String(resource.id || "").length > 0 && resource.id !== ChatStore.selectedChatId) {
                ChatStore.selectChat(resource.id)
            }
        }
    }

    function openLocation(filePath, lineNumber, columnNumber) {
        var path = String(filePath || "").replace(/\\/g, "/")
        var libraries = LibraryStore.libraries || []
        var best = null
        for (var index = 0; index < libraries.length; index += 1) {
            var rootPath = String(libraries[index].rootPath || "").replace(/\\/g, "/").replace(/\/$/, "")
            if (rootPath.length > 0 && path.indexOf(rootPath + "/") === 0
                    && (!best || rootPath.length > best.rootPath.length)) {
                best = { id: String(libraries[index].id), rootPath: rootPath }
            }
        }
        if (!best) {
            return
        }
        root.pendingLocation = {
            libraryId: best.id,
            relativePath: path.slice(best.rootPath.length + 1),
            line: lineNumber,
            column: columnNumber
        }
        root.lastSelectionKey = ""
        LibraryStore.previewFilePathFromLibrary(best.id, root.pendingLocation.relativePath)
    }

    function revealView(viewId) {
        var resource = Docking.view(viewId).resource || ({})
        var details = resource.details || ({})
        root.revealInLibraryRequested(String(resource.libraryId || ""), String(details.fileId || ""), String(details.path || ""))
    }

    // ---- observatory -----------------------------------------------------

    // The Observatory dashboard (build and UI timing records). There is one:
    // opening it again brings that one forward.
    function openObservatory(anchorId) {
        Docking.openView(
            "archivist.observatory",
            { kind: "observatory", id: "observatory" },
            "Observatory",
            { anchorId: String(anchorId || ""), reveal: true }
        )
    }

    // The Intelligence Lab (experiments on context, prompts and models).
    // One, like the Observatory.
    function openLab(anchorId) {
        Docking.openView(
            "archivist.lab",
            { kind: "lab", id: "lab" },
            "Intelligence Lab",
            { anchorId: String(anchorId || ""), reveal: true }
        )
    }

    // Everything Archivist remembers. One, like the Lab.
    function openMemory(anchorId) {
        Docking.openView(
            "archivist.memory",
            { kind: "memory", id: "memory" },
            "Memory",
            { anchorId: String(anchorId || ""), reveal: true }
        )
    }

    // ---- studio ----------------------------------------------------------

    // The Agent and Swarm Studio is a workspace template, not a mode: going
    // in arranges the panels around the open draft as a temporary
    // arrangement, and leaving puts back exactly what was there. Locks,
    // preferences and undo apply as they do to any arrangement.
    property var studioRunsView: null
    property string studioPendingCompare: ""

    function registerStudioRuns(view) {
        studioRunsView = view
        if (studioPendingCompare.length > 0) {
            view.compare(studioPendingCompare)
            studioPendingCompare = ""
        }
    }

    function unregisterStudioRuns(view) {
        if (studioRunsView === view) {
            studioRunsView = null
        }
    }

    readonly property bool inStudio: {
        void Docking.revision
        return Docking.viewIdsOfType("archivist.studio.graph").length > 0
    }

    // The panel the Studio templates name "Chat", when it is on this surface.
    function studioChatPanel() {
        void Docking.revision
        for (var anchorId in root.anchorItems) {
            var item = root.anchorItems[anchorId]
            if (item && item.parent === area && Docking.anchorDisplayName(anchorId) === "Chat") {
                return item
            }
        }
        return null
    }

    // `fresh` when the person comes in from outside: the Studio then opens
    // with a new chat instead of whatever was used last. A change of layout,
    // or a conversation that asked for the Studio, keeps its chat.
    function enterStudio(mode, fresh) {
        var layout = mode === "immersive" ? "immersive" : "workbench"
        Studio.layoutMode = layout
        // The Studio lives in the workspace: leave Home for it.
        Shell.returnToWorkspace()
        studioFound = false
        if (fresh === true) {
            // Coming back to a Studio that stayed open behind Home counts
            // as coming in. A chat nobody wrote in yet is new enough.
            if (!root.inStudio) {
                studioReturnChatId = String(ChatStore.selectedChatId || "")
                startStudioChat()
                return
            }
            if (ChatStore.messages.length > 0 || ChatStore.loadingMessages) {
                startStudioChat()
                return
            }
        }
        arrangeStudio(String(ChatStore.selectedChatId || ""))
    }

    // The chat in the Studio's Chat panel is the one whose assistant may
    // edit the draft. Only the main window says so.
    Binding {
        target: Studio
        property: "chatId"
        when: root.surfaceId === Docking.primarySurfaceId
        value: root.inStudio && !root.studioChatPending ? String(ChatStore.selectedChatId || "") : ""
    }

    // The Studio was already there when this project's workspace came back
    // (the app was closed in it): it opens with a new chat too, once the
    // chats are loaded and no longer change the selection by themselves.
    property bool studioFound: false

    function refreshFoundStudio() {
        if (!studioFound || chatStoreBusy || ChatStore.loadingMessages) {
            return
        }
        studioFound = false
        if (!root.inStudio) {
            return
        }
        // Carry on with the draft that was open.
        if (!Studio.open && Studio.drafts.length > 0) {
            Studio.openDraft(String(Studio.drafts[0].id))
        }
        if (String(ChatStore.selectedChatId || "").length > 0 && ChatStore.messages.length === 0) {
            arrangeStudio(String(ChatStore.selectedChatId))
        } else {
            startStudioChat()
        }
    }

    property bool studioArranging: false
    property bool studioChatPending: false
    // The chat store was busy (a reply streaming, a file being attached, an
    // agent being changed), so the new chat waits for it to finish.
    property bool studioChatOwed: false
    readonly property bool chatStoreBusy: ChatStore.responding || ChatStore.mutating || ChatStore.mutatingAttachment
        || ChatStore.mutatingEditProposal || ChatStore.assigningAgent || ChatStore.loadingChats
    onChatStoreBusyChanged: Qt.callLater(root.settleStudioChat)

    function settleStudioChat() {
        if (chatStoreBusy) {
            return
        }
        if (studioChatOwed) {
            studioChatOwed = false
            if (root.inStudio) {
                startStudioChat()
                return
            }
        }
        refreshFoundStudio()
    }
    property string studioChatId: ""
    property string studioReturnChatId: ""
    // The last Studio chat, if it was left without a message: used again
    // rather than leaving a trail of empty ones.
    property var studioUnusedChat: null

    function arrangeStudio(chatId) {
        var arrived = !root.inStudio
        // The Studio's own header says where you are and how to leave, so
        // the "arranged the workspace" notice would only cover the work.
        studioArranging = true
        Docking.setArrangementLocked(false)
        var arranged = false
        if (hasStudioLayout(Studio.layoutMode)) {
            arranged = Docking.applyTemplate(studioLayoutId(Studio.layoutMode), chatId).ok === true && root.inStudio
        }
        if (!arranged) {
            arranged = Docking.applyTemplate("studio_" + Studio.layoutMode, chatId).ok === true
        }
        if (arranged) {
            // What was open steps aside to the shelf, out of the Studio's
            // panels. Leaving puts all of it back.
            if (arrived) {
                var keep = chatId.length > 0 ? Docking.viewsForResource("chat", chatId) : []
                var parts = ["graph", "inspector", "yaml", "runs"]
                for (var index = 0; index < parts.length; index += 1) {
                    keep = keep.concat(Docking.viewIdsOfType("archivist.studio." + parts[index]))
                }
                Docking.stepAside(keep)
            } else if (chatId.length > 0) {
                // The chat used here before this one isn't kept around.
                var talks = Docking.viewIdsOfType("archivist.chat")
                for (var talk = 0; talk < talks.length; talk += 1) {
                    var shown = Docking.view(talks[talk])
                    if (shown.minimized !== true && String(shown.resource ? shown.resource.id : "") !== chatId) {
                        Docking.closeView(talks[talk])
                    }
                }
            }
            showFirstStudioTab()
            // Nothing here closes or moves by accident; the layout menu
            // unlocks it.
            Docking.setArrangementLocked(true)
        }
        studioArranging = false
    }

    // The panel under the canvas starts on its first tab.
    function showFirstStudioTab() {
        var details = Docking.viewIdsOfType("archivist.studio.inspector")
        if (details.length > 0) {
            var beside = Docking.anchor(Docking.view(details[0]).anchorId).views || []
            if (beside.length > 0 && String(Docking.view(beside[0]).typeId).indexOf("archivist.studio.") === 0) {
                Docking.activateView(beside[0])
            }
        }
    }

    // The person's own arrangement of a Studio layout, kept as an ordinary
    // workspace template and used instead of the built-in one.
    readonly property var studioLayoutNames: ({ workbench: "My Studio layout", immersive: "My Studio large canvas" })

    function studioLayoutId(mode) {
        return mode === "immersive" ? "my_studio_large_canvas" : "my_studio_layout"
    }

    function hasStudioLayout(mode) {
        var saved = Docking.templates
        for (var index = 0; index < saved.length; index += 1) {
            if (saved[index].id === studioLayoutId(mode)) {
                return true
            }
        }
        return false
    }

    function saveStudioLayout() {
        var result = Docking.saveTemplate(studioLayoutNames[Studio.layoutMode], "How you arranged the Studio. It opens this way.", "user")
        if (result.ok !== true) {
            toast.show(String(result.error || "The layout couldn't be saved."))
            return
        }
        Docking.setArrangementLocked(true)
        toast.show("Saved and locked. The Studio opens this way from now on.")
    }

    // The dividers move while the layout is locked, and the Studio opens
    // with the sizes they were left at. Restore goes back to the original.
    Connections {
        target: area

        function onResizingSplitChanged() {
            if (!area.resizingSplit && root.inStudio && Docking.isArrangementLocked()) {
                Docking.saveTemplate(root.studioLayoutNames[Studio.layoutMode], "How you arranged the Studio. It opens this way.", "user")
            }
        }
    }

    function restoreStudioLayout() {
        Docking.deleteTemplate(studioLayoutId(Studio.layoutMode))
        arrangeStudio(String(ChatStore.selectedChatId || ""))
        toast.show("The original Studio layout is back.")
    }

    function setStudioLayoutLocked(locked) {
        Docking.setArrangementLocked(locked)
        toast.show(locked ? "Layout locked." : "Layout unlocked. Move things around, then save it as your layout.")
    }

    function startStudioChat() {
        studioChatOwed = false
        if (chatStoreBusy) {
            // Open now, chat after.
            studioChatOwed = true
            arrangeStudio("")
            return
        }
        var spare = studioUnusedChat
        studioUnusedChat = null
        if (spare !== null) {
            var chats = ChatStore.chats
            for (var index = 0; index < chats.length; index += 1) {
                if (String(chats[index].id) === spare.id && String(chats[index].updatedAt) === spare.updatedAt) {
                    studioChatPending = true
                    ChatStore.selectChat(spare.id)
                    studioChatPending = false
                    studioChatId = spare.id
                    arrangeStudio(spare.id)
                    return
                }
            }
        }
        studioChatPending = true
        ChatStore.createChat("", String(CollectionStore.scope.defaultAgentId || ""))
        if (!ChatStore.mutating) {
            // Refused outright: the Studio opens without one.
            studioChatPending = false
            arrangeStudio("")
        }
    }

    // Back outside: the chat that was in use before is in use again.
    function returnFromStudioChat() {
        if (root.inStudio) {
            return
        }
        studioChatOwed = false
        var back = studioReturnChatId
        studioReturnChatId = ""
        if (studioChatId.length === 0 || String(ChatStore.selectedChatId) !== studioChatId) {
            return
        }
        if (ChatStore.messages.length === 0) {
            studioUnusedChat = { id: studioChatId, updatedAt: String(ChatStore.selectedChat.updatedAt) }
        }
        if (back.length > 0 && !ChatStore.responding) {
            ChatStore.selectChat(back)
        }
    }

    onInStudioChanged: {
        if (!inStudio) {
            Qt.callLater(returnFromStudioChat)
        }
    }

    Connections {
        target: ChatStore
        enabled: root.surfaceId === Docking.primarySurfaceId

        function onChatCreated(chat) {
            if (root.studioChatPending) {
                root.studioChatPending = false
                root.studioChatId = String(chat.id)
                root.arrangeStudio(root.studioChatId)
            }
        }

        // It could not be created: the Studio opens without one.
        function onMutatingChanged() {
            if (root.studioChatPending && !ChatStore.mutating) {
                Qt.callLater(function() {
                    if (root.studioChatPending && !ChatStore.mutating) {
                        root.studioChatPending = false
                        root.arrangeStudio("")
                    }
                })
            }
        }

        function onLoadingMessagesChanged() { Qt.callLater(root.settleStudioChat) }
    }

    // The conversation asked for the Studio (a new team, a saved draft, or
    // a change of layout). Only the main window answers.
    // An agent's "go to the first error": opened like a click on the message.
    Connections {
        target: Docking
        enabled: root.surfaceId === Docking.primarySurfaceId

        function onLocationRequested(path, line, column) {
            root.openLocation(path, line, column)
        }
    }

    Connections {
        target: Studio
        enabled: root.surfaceId === Docking.primarySurfaceId

        function onStudioRequested(mode, fresh) {
            root.enterStudio(mode, fresh)
        }

        function onLeaveRequested() {
            if (root.inStudio) {
                root.leaveStudio()
            }
        }
    }

    function leaveStudio() {
        Studio.talkTo("")
        Docking.setArrangementLocked(false)
        Docking.putBackArrangement()
        if (!root.inStudio) {
            return
        }
        // Kept as this project's own layout, so what was put back is the
        // Studio again: close its panels, and the chat has the window.
        var parts = ["graph", "inspector", "yaml", "runs"]
        var emptied = []
        Docking.setArrangementLocked(false)
        for (var index = 0; index < parts.length; index += 1) {
            var left = Docking.viewIdsOfType("archivist.studio." + parts[index])
            for (var view = 0; view < left.length; view += 1) {
                var panel = String(Docking.view(left[view]).anchorId || "")
                Docking.closeView(left[view])
                if (emptied.indexOf(panel) < 0) {
                    emptied.push(panel)
                }
            }
        }
        for (var gone = 0; gone < emptied.length; gone += 1) {
            if ((Docking.anchor(emptied[gone]).views || []).length === 0) {
                Docking.closeAnchor(emptied[gone])
            }
        }
        Qt.callLater(root.openChat, "")
    }

    function openStudioView(part) {
        var titles = { graph: "Canvas", yaml: "YAML", inspector: "Selection", runs: "Test" }
        Docking.openView(
            "archivist.studio." + part,
            { kind: "studio", id: "studio-" + part },
            titles[part] || "Studio",
            { anchorId: "", reveal: true }
        )
    }

    function testInStudio(target) {
        if (studioRunsView !== null) {
            studioRunsView.compare(target)
        } else {
            studioPendingCompare = target
        }
        openStudioView("runs")
    }

    // ---- terminals -------------------------------------------------------

    // A new terminal's worktree comes from where it opens (see
    // WorkspaceModel::resolveLibrary): the panel's own default worktree, then
    // the worktree of the panel's active document, then the Explorer's
    // selection, then the project default. It is fixed from then on.
    function terminalLibraryFor(anchorId) {
        var destination = String(anchorId || "") || Docking.preferredAnchorFor("archivist.terminal")
        return Docking.resolveLibrary(
            destination,
            String(LibraryStore.selectedLibraryId || ""),
            defaultLibraryId(),
            knownLibraryIds()
        )
    }

    function openTerminal(anchorId) {
        var destination = String(anchorId || "") || Docking.preferredAnchorFor("archivist.terminal")
        var libraryId = String(terminalLibraryFor(destination).libraryId || "")
        var collectionId = String(CollectionStore.selectedCollectionId || "")
        if (libraryId.length === 0) {
            return
        }
        anchorId = destination
        var sessionId = "terminal-" + Date.now().toString(36) + "-" + Math.floor(Math.random() * 1296).toString(36)
        var library = libraryFor(libraryId)
        Docking.openView(
            "archivist.terminal",
            {
                kind: "terminal",
                id: libraryId + ":" + sessionId,
                collectionId: collectionId,
                libraryId: libraryId,
                details: { sessionId: sessionId }
            },
            library ? "Terminal · " + String(library.name || "") : "Terminal",
            { anchorId: anchorId || "", reveal: false }
        )
        // Say where it opened when that isn't what the Explorer shows.
        if (libraryId !== String(LibraryStore.selectedLibraryId || "")) {
            toast.show("Terminal opened in " + libraryLabel(libraryId))
        }
    }

    // A terminal's process ends with its last view.
    function killTerminalIfLast(viewId) {
        var view = Docking.view(viewId)
        if (view.typeId !== "archivist.terminal") {
            return
        }
        var resource = view.resource || ({})
        if (Docking.viewsForResource("terminal", resource.id).length > 1) {
            return
        }
        var host = terminalItems[viewId]
        if (host) {
            host.killTerminal(String((resource.details || {}).sessionId || ""))
        }
    }

    // ---- closing ---------------------------------------------------------

    function closeView(viewId) {
        killTerminalIfLast(viewId)
        var result = Docking.closeView(viewId, false)
        if (result.needsConfirmation) {
            closeDialog.ask("view", viewId, result.documents)
        }
    }

    // Puts a tab away in the Gravity Well (it keeps running).
    function minimizeView(viewId) {
        genieMinimize("view", viewId)
    }

    // Puts a whole panel away in the Gravity Well, as one icon.
    function minimizeAnchor(anchorId) {
        genieMinimize("anchor", anchorId)
    }

    // ---- The Genie: into and out of the Gravity Well ----
    //
    // Minimizing: a picture of the panel is taken on the GPU (a
    // ShaderEffectSource, once; no pixels come back to the CPU), and as soon
    // as it's ready the panel is put away through the store as usual. The
    // picture then funnels into the new sphere (DockGenie), which squashes
    // as it takes it in. The picture is kept for a while, so the trip back
    // out can show it.
    //
    // Restoring: the sphere dips at once, the store restores (its usual
    // single step), and the restored panel (or tab) is hidden while the
    // picture grows out of the sphere into exactly where the panel now is,
    // then shown under the picture as it ends. The panel is the real
    // workspace object throughout; the picture is only drawn.
    //
    // One trip per sphere at a time. Clicking a sphere while its panel is
    // still flying in brings it back out as soon as it lands; clicking one
    // that is already flying out does nothing more. Different spheres can
    // fly at once.
    property int genieTrips: 0
    readonly property bool genieActive: genieTrips > 0
    // What a trip stands in for, by "a:<anchorId>" / "v:<viewId>": hidden
    // until it lands.
    property var genieHidden: ({})
    property var genieBusy: ({})
    property var genieQueued: ({})
    // Pictures kept from minimizing, by Well entry, so every restore pours
    // the real panel out at once. Each is shrunk when it lands (at most
    // genieKeptSide px across, before the screen's scale), and all of them
    // stay within genieKeptBudget bytes of GPU memory: ~2-3 MB each, so a
    // Well of a dozen costs ~30 MB. Past the budget the oldest go (those
    // fly a card).
    property var genieSnapshots: ({})
    property var genieSnapshotOrder: []
    readonly property int genieKeptSide: 480
    readonly property real genieKeptBudget: 48 * 1024 * 1024
    readonly property real genieKeptBytes: {
        var total = 0
        for (var id in genieSnapshots) {
            total += genieSnapshots[id].bytes || 0
        }
        return total
    }

    function genieSetHidden(keys, hidden) {
        var next = Object.assign({}, root.genieHidden)
        for (var index = 0; index < keys.length; index += 1) {
            if (hidden) {
                next[keys[index]] = true
            } else {
                delete next[keys[index]]
            }
        }
        root.genieHidden = next
    }

    function genieSetBusy(key, busy) {
        var next = Object.assign({}, root.genieBusy)
        if (busy) {
            next[key] = true
        } else {
            delete next[key]
        }
        root.genieBusy = next
    }

    // `fit` says what the picture shows: "panel", "content" (one tab's
    // content) or "tab" (just the tab), so it's only reused for the same.
    function keepGenieSnapshot(entryId, picture, fit) {
        var kept = Object.assign({}, root.genieSnapshots)
        var order = root.genieSnapshotOrder.filter(function(id) { return id !== entryId })
        if (kept[entryId]) {
            kept[entryId].picture.destroy()
        }
        // The flight's picture is full size; keep a small copy of it.
        var small = shrinkGeniePicture(picture)
        if (!small) {
            picture.destroy()
            root.genieSnapshots = kept
            return
        }
        // Its `ready` turns true once the copy is rendered.
        small.fit = fit
        kept[entryId] = small
        order.push(entryId)
        // Forget pictures of entries no longer in any Well (closed, or
        // brought back some other way).
        var present = ({})
        var wells = Docking.wells()
        for (var w = 0; w < wells.length; w += 1) {
            var entries = wells[w].entries || []
            for (var e = 0; e < entries.length; e += 1) {
                present[String(entries[e].entryId)] = true
            }
        }
        var total = 0
        order = order.filter(function(id) {
            if (present[id]) {
                total += kept[id] ? kept[id].bytes : 0
                return true
            }
            if (kept[id]) {
                kept[id].picture.destroy()
                delete kept[id]
            }
            return false
        })
        while (order.length > 1 && total > root.genieKeptBudget) {
            var oldest = order.shift()
            if (kept[oldest]) {
                total -= kept[oldest].bytes
                kept[oldest].picture.destroy()
                delete kept[oldest]
            }
        }
        root.genieSnapshots = kept
        root.genieSnapshotOrder = order
    }

    // A small copy of a picture, rendered once on the GPU; the full-size
    // one is let go as soon as the copy is in. {picture, bytes, ready}.
    function shrinkGeniePicture(picture) {
        var size = picture.textureSize !== undefined && picture.textureSize.width > 0
            ? picture.textureSize
            : (picture.sourceSize !== undefined ? picture.sourceSize : Qt.size(0, 0))
        var shown = picture.sourceRect !== undefined && picture.sourceRect.width > 0
            ? Qt.size(picture.sourceRect.width, picture.sourceRect.height)
            : (picture.sourceClipRect !== undefined && picture.sourceClipRect.width > 0
                ? Qt.size(picture.sourceClipRect.width, picture.sourceClipRect.height) : size)
        if (shown.width <= 0 || shown.height <= 0) {
            return null
        }
        var scale = Math.min(1, root.genieKeptSide / Math.max(shown.width, shown.height)) * Math.min(2, Screen.devicePixelRatio || 1)
        var width = Math.max(1, Math.round(shown.width * scale))
        var height = Math.max(1, Math.round(shown.height * scale))
        var drawer = genieDrawerComponent.createObject(genieLayer, { source: picture, width: width, height: height })
        var copy = genieShrinkComponent.createObject(genieLayer, { sourceItem: drawer, drawer: drawer, textureSize: Qt.size(width, height) })
        var state = { picture: copy, bytes: width * height * 4, ready: false }
        var settle = function() {
            if (state.ready) {
                return
            }
            state.ready = true
            // The copy keeps its texture (it isn't live); the full-size
            // picture can go. (The drawer lets go of it by itself; setting
            // its source to null crashes Qt 6.4's ShaderEffect.)
            picture.destroy()
        }
        copy.scheduledUpdateCompleted.connect(settle)
        copy.scheduleUpdate()
        // As with a capture: never wait on a signal that doesn't come.
        genieTimeoutComponent.createObject(genieLayer, { interval: 300, run: settle })
        return state
    }

    function takeGenieSnapshot(entryId, fit) {
        var kept = root.genieSnapshots[entryId] || null
        if (!kept) {
            return null
        }
        var next = Object.assign({}, root.genieSnapshots)
        delete next[entryId]
        root.genieSnapshots = next
        root.genieSnapshotOrder = root.genieSnapshotOrder.filter(function(id) { return id !== entryId })
        // Not the same view of it, or not rendered yet: a plain card.
        if (kept.fit !== fit || !kept.ready) {
            kept.picture.destroy()
            return null
        }
        return kept.picture
    }

    // What to take a picture of: the panel, the tab's content, or (a tab
    // that isn't showing) the tab itself. Only in this window.
    function genieSource(kind, id) {
        var anchorId = kind === "anchor" ? id : String(Docking.view(id).anchorId || "")
        var item = anchorItems[anchorId] || null
        var area = item ? (surfaceAreas[item.surfaceId] || null) : null
        if (!item || !area || !item.visible || area.Window.window !== genieLayer.Window.window) {
            return null
        }
        var rect = Qt.rect(0, 0, item.width, item.height)
        var from = item
        var fit = "panel"
        if (kind === "view") {
            var anchor = Docking.anchor(anchorId)
            var views = anchor.views || []
            if (views.length > 1 && anchor.activeViewId === id) {
                rect = Qt.rect(0, item.headerHeight, item.width, Math.max(1, item.height - item.headerHeight))
                fit = "content"
            } else if (views.length > 1) {
                var tab = item.tabItem(id)
                if (!tab) {
                    return null
                }
                from = tab
                fit = "tab"
                rect = Qt.rect(0, 0, tab.width, tab.height)
            }
        }
        var inArea = from.mapToItem(area, rect.x, rect.y)
        var inLayer = from.mapToItem(genieLayer, rect.x, rect.y)
        return {
            area: area,
            fit: fit,
            rect: Qt.rect(inArea.x, inArea.y, rect.width, rect.height),
            layerRect: Qt.rect(inLayer.x, inLayer.y, rect.width, rect.height)
        }
    }

    function wellSphereRect(entryId) {
        for (var index = 0; index < wellRepeater.count; index += 1) {
            var well = wellRepeater.itemAt(index)
            if (well) {
                var rect = well.sphereRect(entryId, genieLayer)
                if (rect.width > 0) {
                    return rect
                }
            }
        }
        return Qt.rect(0, 0, 0, 0)
    }

    function wellReact(entryId, kind, duration) {
        for (var index = 0; index < wellRepeater.count; index += 1) {
            var well = wellRepeater.itemAt(index)
            if (well) {
                well.react(entryId, kind, duration)
            }
        }
    }

    function genieMinimize(kind, id) {
        var put = function() {
            var result = kind === "anchor" ? Docking.minimizeAnchor(id) : Docking.minimizeView(id)
            if (!result.ok && result.error) {
                toast.show(String(result.error))
            }
            return result
        }
        var key = kind + ":" + id
        var source = root.genieBusy[key] ? null : genieSource(kind, id)
        if (!source) {
            console.info(genieLog, "minimize", key, "without a Genie:", root.genieBusy[key] ? "already going" : "not in this window")
            put()
            return
        }
        root.genieSetBusy(key, true)
        var started = false
        var clock = Date.now()
        // Flies the picture, or (no picture in time) a card the panel's
        // size: putting something away always shows where it went.
        var go = function(picture) {
            if (started) {
                if (picture) {
                    picture.destroy()
                }
                return
            }
            started = true
            root.genieSetBusy(key, false)
            var result = put()
            var sphere = result.ok ? wellSphereRect(String(result.entryId || "")) : Qt.rect(0, 0, 0, 0)
            console.info(genieLog, "minimize", key, picture ? "picture" : "card", "after", Date.now() - clock, "ms; sphere", sphere.width > 0 ? "found" : "missing")
            if (!result.ok || sphere.width <= 0) {
                if (picture) {
                    picture.destroy()
                }
                return
            }
            startGenie("minimize", picture, source.layerRect, sphere, String(result.entryId), [], source.fit)
        }
        if (source.area === area) {
            // The main window's panels: a GPU picture of just this panel.
            // Sized so it's at most ~1100px across: sharp in flight, cheap
            // to keep.
            var factor = Math.min(1, 1100 / Math.max(1, Math.max(source.rect.width, source.rect.height))) * (Screen.devicePixelRatio || 1)
            var layer = genieSnapshotComponent.createObject(genieLayer, {
                sourceItem: source.area,
                sourceRect: source.rect,
                textureSize: Qt.size(Math.max(1, Math.round(source.rect.width * factor)), Math.max(1, Math.round(source.rect.height * factor)))
            })
            layer.scheduledUpdateCompleted.connect(function() { go(layer) })
            // In case the update itself isn't reported: three frames after
            // asking, it's in (each frame's sync waits for the last render).
            // Counted on the UI thread, asking for frames until then.
            var window = genieLayer.Window.window
            var frames = 0
            var counted = function() {
                frames += 1
                if (started) {
                    window.afterAnimating.disconnect(counted)
                } else if (frames >= 3) {
                    window.afterAnimating.disconnect(counted)
                    go(layer)
                } else {
                    window.update()
                }
            }
            if (window) {
                window.afterAnimating.connect(counted)
            }
            layer.scheduleUpdate()
            // Never wait on a picture that doesn't come: fly a card.
            genieTimeoutComponent.createObject(genieLayer, { run: function() {
                if (window) {
                    window.afterAnimating.disconnect(counted)
                }
                if (!started) {
                    go(null)
                    layer.destroy()
                }
            } })
        } else {
            // A floating panel's window goes away with its last panel, and
            // a GPU picture would go with it: grab one that stays.
            source.area.grabToImage(function(result) {
                go(genieImageComponent.createObject(genieLayer, { source: result.url, sourceClipRect: source.rect }))
            })
            genieTimeoutComponent.createObject(genieLayer, { interval: 250, run: function() { go(null) } })
        }
    }

    // A floating panel tucking itself away (focus went elsewhere): take its
    // picture while it's still there, then tuck it, then fly each of its
    // panels into its sphere. If the picture is late, it tucks anyway and
    // cards fly.
    function genieTuck(surfaceId) {
        var key = "tuck:" + surfaceId
        var area = surfaceAreas[surfaceId] || null
        if (root.genieBusy[key]) {
            return
        }
        if (!area || area.Window.window !== genieLayer.Window.window) {
            Docking.tuckAway(surfaceId)
            return
        }
        // Where each panel is now: in the picture, and on screen.
        var places = {}
        var anchorIds = Object.keys(anchorItems)
        for (var index = 0; index < anchorIds.length; index += 1) {
            var item = anchorItems[anchorIds[index]] || null
            if (item && item.surfaceId === surfaceId && item.visible) {
                var inArea = item.mapToItem(area, 0, 0)
                var inLayer = item.mapToItem(genieLayer, 0, 0)
                places[anchorIds[index]] = {
                    rect: Qt.rect(inArea.x, inArea.y, item.width, item.height),
                    layerRect: Qt.rect(inLayer.x, inLayer.y, item.width, item.height)
                }
            }
        }
        root.genieSetBusy(key, true)
        var done = false
        var go = function(url) {
            if (done) {
                return
            }
            done = true
            root.genieSetBusy(key, false)
            var tucked = Docking.tuckAway(surfaceId)
            console.info(genieLog, "tuck", surfaceId, url ? "picture" : "card", tucked.length, "panels")
            for (var t = 0; t < tucked.length; t += 1) {
                var place = places[String(tucked[t].anchorId)]
                var entryId = String(tucked[t].entryId || "")
                var sphere = wellSphereRect(entryId)
                if (!place || sphere.width <= 0) {
                    continue
                }
                var picture = url ? genieImageComponent.createObject(genieLayer, { source: url, sourceClipRect: place.rect }) : null
                startGenie("minimize", picture, place.layerRect, sphere, entryId, [], "panel")
            }
        }
        area.grabToImage(function(result) { go(result.url) })
        genieTimeoutComponent.createObject(genieLayer, { interval: 250, run: function() { go("") } })
    }

    Connections {
        target: Docking

        function onTuckRequested(surfaceId) {
            root.genieTuck(String(surfaceId))
        }
    }

    // A sphere was clicked (or Restore chosen from its menu).
    function restoreFromWell(entryId) {
        if (root.genieBusy["entry:" + entryId]) {
            if (root.genieBusy["in:" + entryId]) {
                var queued = Object.assign({}, root.genieQueued)
                queued[entryId] = true
                root.genieQueued = queued
            }
            return
        }
        var entry = null
        var wells = Docking.wells()
        for (var w = 0; w < wells.length && !entry; w += 1) {
            var entries = wells[w].entries || []
            for (var e = 0; e < entries.length; e += 1) {
                if (String(entries[e].entryId) === entryId) {
                    entry = entries[e]
                }
            }
        }
        var sphere = wellSphereRect(entryId)
        wellReact(entryId, "press")
        var anchorsBefore = Object.assign({}, root.anchorItems)
        var result = Docking.activateWellEntry(entryId)
        if (!result.ok) {
            if (result.error) {
                toast.show(String(result.error))
            }
            return
        }
        var how = String(result.how || "")
        // Already showing: brought forward, nothing flies.
        if (how === "revealed" || sphere.width <= 0) {
            return
        }
        var anchorId = String(result.anchorId || "")
        var viewId = String(result.viewId || "")
        var item = anchorItems[anchorId] || null
        if (!item || !item.parent || item.Window.window !== genieLayer.Window.window) {
            return
        }
        // A panel that came back (or was made) for it flies whole; a tab
        // that joined a panel already there flies into its content.
        var whole = (entry && entry.panel === true) || !anchorsBefore[anchorId]
        // Where it lands: the panel's settled place (not where its spring
        // is), followed while the layout settles.
        var last = Qt.rect(0, 0, 0, 0)
        var landing = function() {
            var now = anchorItems[anchorId] || null
            if (!now || !now.parent) {
                return last
            }
            var corner = now.parent.mapToItem(genieLayer, now.rectX, now.rectY)
            last = whole
                ? Qt.rect(corner.x, corner.y, now.rectWidth, now.rectHeight)
                : Qt.rect(corner.x, corner.y + now.headerHeight, now.rectWidth, Math.max(1, now.rectHeight - now.headerHeight))
            return last
        }
        var hidden = whole ? ["a:" + anchorId] : ["v:" + viewId]
        root.genieSetHidden(hidden, true)
        startGenie("restore", takeGenieSnapshot(entryId, whole ? "panel" : "content"), landing(), sphere, entryId, hidden, "", landing)
    }

    function startGenie(direction, picture, panelRect, sphereRect, entryId, hidden, fit, follow) {
        root.genieTrips += 1
        root.genieSetBusy("entry:" + entryId, true)
        if (direction === "minimize") {
            root.genieSetBusy("in:" + entryId, true)
        }
        var trip = genieComponent.createObject(genieLayer, {
            direction: direction,
            panel: panelRect,
            sphere: sphereRect,
            picture: picture,
            follow: follow || null,
            // Restoring: the panel fades in under the picture before it goes.
            linger: direction === "restore" ? root.theme.motionFast + 40 : 0
        })
        if (direction === "minimize") {
            wellReact(entryId, "approach", root.theme.reducedMotion ? root.theme.genieReducedDuration : root.theme.genieMinimizeDuration)
        }
        trip.finished.connect(function() {
            if (direction === "minimize") {
                wellReact(entryId, "arrive")
            } else {
                root.genieSetHidden(hidden, false)
            }
        })
        trip.gone.connect(function() {
            if (direction === "minimize" && picture) {
                keepGenieSnapshot(entryId, picture, fit)
            } else if (picture) {
                picture.destroy()
            }
            root.genieSetBusy("entry:" + entryId, false)
            root.genieSetBusy("in:" + entryId, false)
            root.genieTrips = Math.max(0, root.genieTrips - 1)
            trip.destroy()
            if (root.genieQueued[entryId]) {
                var queued = Object.assign({}, root.genieQueued)
                delete queued[entryId]
                root.genieQueued = queued
                root.restoreFromWell(entryId)
            }
        })
        trip.start()
    }

    function closeOtherViews(viewId) {
        var result = Docking.closeOtherViews(viewId, false)
        if (result.needsConfirmation) {
            closeDialog.ask("others", viewId, result.documents)
        }
    }

    function closeAnchor(anchorId) {
        var views = Docking.anchor(anchorId).views || []
        var result = Docking.closeAnchor(anchorId, false)
        if (result.needsConfirmation) {
            closeDialog.ask("anchor", anchorId, result.documents)
            return
        }
        for (var index = 0; index < views.length; index += 1) {
            delete terminalItems[views[index]]
        }
    }

    function finishClose(kind, id) {
        if (kind === "view") {
            Docking.closeView(id, true)
        } else if (kind === "others") {
            Docking.closeOtherViews(id, true)
        } else {
            Docking.closeAnchor(id, true)
        }
    }

    function splitAnchor(anchorId, edge) {
        var anchor = Docking.anchor(anchorId)
        if ((anchor.views || []).length >= 2) {
            Docking.splitView(anchor.activeViewId, anchorId, edge)
        } else {
            Docking.createAnchor(anchorId, edge)
        }
    }

    // ---- dragging --------------------------------------------------------

    // ---- carrying (Magnets) ----------------------------------------------
    //
    // While a tab or panel is dragged, a picture of the panel travels with
    // the pointer; the live content (editors, terminals, web views) stays
    // where it is and is never torn down for the drag. Each window's drop
    // overlay draws the picture from this state.
    QtObject {
        id: carryState

        // Bumps on every pickup, so overlays restart their pickup motion.
        property int token: 0
        property bool active: false
        property string kind: ""
        property string id: ""
        property string anchorId: ""
        property string surfaceId: ""
        property string title: ""
        property string icon: "file"
        // The panel's rect in its window, and that window's size (to cut
        // its picture from the window's grab).
        property rect sourceRect: Qt.rect(0, 0, 0, 0)
        // Where it was lifted from, in the floating panels' layer
        // (empty when it came from a window of its own).
        property rect startRect: Qt.rect(0, 0, 0, 0)
        // A floating panel moved by its bar: the panel itself moves, so no
        // picture is carried.
        property bool live: false
        property size areaSize: Qt.size(0, 0)
        // The whole window, grabbed once at pickup (empty until it arrives).
        property url image: ""
        // After the drop: "dropped" (it lands, the picture fades) or
        // "returning" (cancelled or refused: it flies back).
        property string ending: ""
        // The picture is the whole panel (a panel, or its only tab).
        property bool whole: false
        // Dropped and landing: the picture has reached its new place and the
        // real panel shows again under it (DockCarry sets it).
        property bool landed: false
    }
    readonly property alias carry: carryState

    // What is lifted out while its picture is carried: it is not drawn in
    // its old place (one of it, never two). It stays alive and keeps the
    // pointer; only its opacity changes. It shows again as the picture
    // lands, or once the picture has flown back.
    readonly property bool lifting: carryState.active && !carryState.live
        && (carryState.ending !== "dropped" || (carryLayer.landing && !carryState.landed))
    readonly property string liftedAnchorId: lifting && carryState.whole ? carryState.anchorId : ""
    readonly property string liftedViewId: lifting && carryState.kind === "view" ? carryState.id : ""

    function startCarry(kind, id, title, sourceItem) {
        carryState.token += 1
        carryState.ending = ""
        carryState.kind = kind
        carryState.id = id
        carryState.title = title
        carryState.icon = root.dragGhostIcon
        carryState.image = ""
        carryState.live = false
        carryState.startRect = Qt.rect(0, 0, 0, 0)
        carryState.whole = false
        carryState.landed = false
        carryState.active = true
        carryEndTimer.stop()
        if (!sourceItem) {
            carryState.anchorId = ""
            carryState.surfaceId = ""
            carryState.sourceRect = Qt.rect(0, 0, 0, 0)
            return
        }
        var area = surfaceAreas[sourceItem.surfaceId] || null
        carryState.whole = kind === "anchor" || (Docking.anchor(sourceItem.anchorId).views || []).length <= 1
        carryState.anchorId = sourceItem.anchorId
        carryState.surfaceId = sourceItem.surfaceId
        if (!area) {
            carryState.sourceRect = Qt.rect(0, 0, sourceItem.width, sourceItem.height)
            return
        }
        var corner = sourceItem.mapToItem(area, 0, 0)
        carryState.sourceRect = Qt.rect(corner.x, corner.y, sourceItem.width, sourceItem.height)
        if (sourceItem.Window.window === root.Window.window) {
            var start = sourceItem.mapToItem(carryLayer, 0, 0)
            carryState.startRect = Qt.rect(start.x, start.y, sourceItem.width, sourceItem.height)
        }
        carryState.areaSize = Qt.size(area.width, area.height)
        // One picture of the window, sized so the panel is at most ~900px
        // wide: enough to read, cheap to carry.
        var factor = Math.min(1, 900 / Math.max(1, sourceItem.width))
        var token = carryState.token
        area.grabToImage(function(result) {
            if (carryState.token === token && carryState.active) {
                carryState.image = result.url
            }
        }, Qt.size(Math.max(1, Math.round(area.width * factor)), Math.max(1, Math.round(area.height * factor))))
    }

    // The drag ended: let the picture land or fly back, then put it away.
    function endCarry(outcome) {
        if (!carryState.active) {
            return
        }
        carryState.ending = outcome === "committed" ? "dropped" : "returning"
        carryEndTimer.interval = theme.reducedMotion ? 0
            : outcome !== "committed" ? theme.magnetReturnDuration
            : carryLayer.landing ? theme.magnetReleaseDuration + 40
            : 160
        carryEndTimer.restart()
    }

    // Where a committed drop put the panel, in the carry layer: the
    // anchor's committed rect (not where its spring is right now), or the
    // floating frame. Empty when it landed in a window of its own.
    function landingRect(details) {
        var into = (details.target || {}).well
        if (into) {
            return wellLandingRect(String(into))
        }
        var surfaceId = String(details.surfaceId || "")
        if (surfaceId.length > 0 && Docking.surface(surfaceId).inMainWindow === true && root.floatFrame.width > 0) {
            return root.floatFrame
        }
        var item = anchorItems[String(details.landingAnchorId || "")]
        if (!item || !item.parent || item.Window.window !== carryLayer.Window.window) {
            return Qt.rect(0, 0, 0, 0)
        }
        var corner = item.parent.mapToItem(carryLayer, item.rectX, item.rectY)
        return Qt.rect(corner.x, corner.y, item.rectWidth, item.rectHeight)
    }

    // The picture springs into its place, then the panel there gives a
    // small nudge to say it took it.
    function landCarry(details) {
        if (!carryState.active) {
            return
        }
        var anchorId = String(details.landingAnchorId || "")
        // A panel moved by its bar is already where it went: only the nudge.
        if (!carryState.live) {
            carryLayer.landAt(landingRect(details))
        }
        var item = anchorItems[anchorId]
        if (item && item.receive) {
            item.receive(carryLayer.landing && !theme.reducedMotion ? Math.round(theme.magnetReleaseDuration * 0.55) : 0)
        }
    }

    Timer {
        id: carryEndTimer

        onTriggered: {
            carryState.active = false
            carryState.ending = ""
            carryState.image = ""
        }
    }

    Connections {
        target: Docking

        function onDragFinished(outcome, details) {
            if (outcome === "committed") {
                root.landCarry(details)
            }
            root.endCarry(outcome)
        }
    }

    function beginDrag(kind, id, title) {
        if (!Docking.beginDrag(kind, id)) {
            return false
        }
        root.dragGhostTitle = title
        var view = kind === "view" ? Docking.view(id) : Docking.view(String(Docking.anchor(id).activeViewId || ""))
        root.dragGhostIcon = !view || !view.typeId ? "grid"
            : view.typeId === "archivist.chat" ? "chat"
            : view.typeId === "archivist.terminal" ? "terminal"
            : "file-text"
        var sourceAnchor = kind === "view" ? String(view.anchorId || "") : id
        var sourceItem = anchorItems[sourceAnchor]
        root.dragSourceSurfaceId = sourceItem ? sourceItem.surfaceId : Docking.primarySurfaceId
        root.floatSize = floatSizeFor(kind, sourceItem)
        resetVelocity()
        startCarry(kind, id, title, sourceItem)
        root.forceActiveFocus()
        return true
    }

    // The surface under a global point: floating panels first, front to
    // back, then windows of their own (they sit above the main window), then
    // the main window. A panel being moved by its bar is not a target.
    // A surface whose only panel is being carried is not there while it is
    // carried (it is drawn at opacity 0 and still holds the pointer): what
    // lies under it is the target, never itself.
    readonly property string liftedSurfaceId: {
        Docking.revision
        return root.lifting && carryState.whole && carryState.surfaceId.length > 0
            && carryState.surfaceId !== Docking.primarySurfaceId
            && Number(Docking.surface(carryState.surfaceId).anchorCount || 0) === 1 ? carryState.surfaceId : ""
    }

    function surfaceAreaAt(globalPoint) {
        for (var p = panelOrder.length - 1; p >= 0; p -= 1) {
            if (panelOrder[p] === root.liveSurfaceId || panelOrder[p] === root.liftedSurfaceId) {
                continue
            }
            var panel = surfaceAreas[panelOrder[p]]
            if (panel && panel.containsGlobal(globalPoint)) {
                return panel
            }
        }
        var floating = Docking.floatingSurfaceIds
        for (var index = floating.length - 1; index >= 0; index -= 1) {
            if (floating[index] === root.liftedSurfaceId) {
                continue
            }
            var candidate = surfaceAreas[floating[index]]
            if (candidate && candidate.containsGlobal(globalPoint)) {
                return candidate
            }
        }
        var docked = Docking.sidebarSurfaceIds
        for (var s = 0; s < docked.length; s += 1) {
            if (docked[s] === root.liftedSurfaceId) {
                continue
            }
            var inSidebar = surfaceAreas[docked[s]]
            if (inSidebar && inSidebar.containsGlobal(globalPoint)) {
                return inSidebar
            }
        }
        return area.containsGlobal(globalPoint) ? area : null
    }

    // ---- the sidebar --------------------------------------------------------
    //
    // A sidebar tab (and the bottom of the sidebar) is a spot that holds one
    // surface. Empty, it is a drop zone: drop a tab or panel on it and it
    // docks there (DockSidebarSlot draws both).

    property var slotZones: ({})

    function registerSlotZone(slot, item) {
        var zones = Object.assign({}, slotZones)
        zones[slot] = item
        slotZones = zones
    }

    function unregisterSlotZone(slot, item) {
        if (slotZones[slot] === item) {
            var zones = Object.assign({}, slotZones)
            delete zones[slot]
            slotZones = zones
        }
    }

    // The empty sidebar spot under a global point, if any.
    function slotZoneAt(globalPoint) {
        for (var slot in slotZones) {
            var zone = slotZones[slot]
            if (zone && zone.acceptsDrop && zone.containsGlobal(globalPoint)) {
                return zone
            }
        }
        return null
    }

    function syncSidebarSlots() {
        Docking.setSidebarSlots(Shell.panelIds)
    }

    Connections {
        target: Shell

        function onRailItemsChanged() {
            root.syncSidebarSlots()
        }
    }

    function screenAt(globalPoint) {
        var screens = Qt.application.screens
        for (var index = 0; index < screens.length; index += 1) {
            var screen = screens[index]
            if (globalPoint.x >= screen.virtualX && globalPoint.x < screen.virtualX + screen.width
                && globalPoint.y >= screen.virtualY && globalPoint.y < screen.virtualY + screen.height) {
                return screen
            }
        }
        return null
    }

    // ---- floating by default ----------------------------------------------
    //
    // A drag that isn't aimed at a dock zone floats: let go and it becomes
    // a panel inside the main window, where the picture was. Never a new
    // window (those open from the tab menu).

    // The size a panel floats at: the size it had, but never most of the
    // window, and never less than a usable panel.
    property size floatSize: Qt.size(560, 380)
    // Where a drop would float it now, in the floating panels' layer.
    property rect floatFrame: Qt.rect(0, 0, 0, 0)
    // The floating panel being moved by its bar, if any.
    property string liveSurfaceId: ""
    property bool liveMoveCancelled: false
    // Floating panels, back to front.
    property var panelOrder: []

    function floatSizeFor(kind, sourceItem) {
        var surface = sourceItem ? Docking.surface(sourceItem.surfaceId) : ({})
        if (surface.inMainWindow && Number(surface.anchorCount || 0) === 1
            && (kind === "anchor" || Number(surface.viewCount || 0) === 1)) {
            // Moving a panel that floats on its own: it keeps its size.
            return Qt.size(Number(surface.width), Number(surface.height))
        }
        var width = sourceItem ? sourceItem.width : 560
        var height = sourceItem ? sourceItem.height : 380
        width = Math.max(320, Math.min(width, panelLayer.width * 0.6))
        height = Math.max(220, Math.min(height, panelLayer.height * 0.7))
        return Qt.size(Math.round(width), Math.round(height))
    }

    function updateFloatFrame(globalPoint) {
        var size = root.floatSize
        var width = Math.min(size.width, Math.max(240, panelLayer.width - 16))
        var height = Math.min(size.height, Math.max(160, panelLayer.height - 16))
        // Held by its top-left corner, wherever it was picked up, so the
        // pointer never hides what it points at.
        var local = panelLayer.mapFromGlobal(globalPoint.x, globalPoint.y)
        root.floatFrame = keepInReach(Qt.rect(local.x + theme.magnetHoldOffset, local.y + theme.magnetHoldOffset, width, height))
        Docking.updateDragFloat(root.floatFrame.x, root.floatFrame.y, width, height)
    }

    // A floating panel may hang off the window's sides and bottom, but
    // enough of it (and its header) stays in reach to grab it again.
    function keepInReach(frame) {
        var keep = Math.min(frame.width, theme.magnetKeepVisible)
        var x = Math.max(keep - frame.width, Math.min(frame.x, panelLayer.width - keep))
        var y = Math.max(0, Math.min(frame.y, panelLayer.height - theme.magnetKeepHeader))
        return Qt.rect(Math.round(x), Math.round(y), frame.width, frame.height)
    }

    // ---- momentum ----------------------------------------------------------
    //
    // How fast the pointer moves while dragging (px/ms, smoothed). What is
    // carried leans with it, and a flick on release glides the floating
    // panel on a little (into the committed frame, so what lands is what
    // is stored).
    property point dragVelocity: Qt.point(0, 0)
    property real lastMoveAt: 0
    property point lastMovePoint: Qt.point(0, 0)

    function resetVelocity() {
        root.dragVelocity = Qt.point(0, 0)
        root.lastMoveAt = 0
    }

    function noteVelocity(globalPoint) {
        var now = Date.now()
        if (root.lastMoveAt > 0 && now > root.lastMoveAt) {
            var dt = Math.max(8, now - root.lastMoveAt)
            var vx = (globalPoint.x - root.lastMovePoint.x) / dt
            var vy = (globalPoint.y - root.lastMovePoint.y) / dt
            root.dragVelocity = Qt.point(root.dragVelocity.x * 0.55 + vx * 0.45, root.dragVelocity.y * 0.55 + vy * 0.45)
        }
        root.lastMoveAt = now
        root.lastMovePoint = Qt.point(globalPoint.x, globalPoint.y)
    }

    // The pointer stopped: the lean settles.
    Timer {
        interval: 32
        repeat: true
        running: (Docking.dragActive || root.liveSurfaceId.length > 0) && (root.dragVelocity.x !== 0 || root.dragVelocity.y !== 0)
        onTriggered: {
            if (Date.now() - root.lastMoveAt < 48) {
                return
            }
            var v = root.dragVelocity
            root.dragVelocity = Math.abs(v.x) + Math.abs(v.y) < 0.02 ? Qt.point(0, 0) : Qt.point(v.x * 0.5, v.y * 0.5)
        }
    }

    // How far a flick carries a frame on release (none if the pointer had
    // stopped, or with reduced motion).
    function throwOffset() {
        if (theme.reducedMotion || Date.now() - root.lastMoveAt > 60) {
            return Qt.point(0, 0)
        }
        var limit = theme.magnetThrowMax
        var dx = Math.max(-limit, Math.min(limit, root.dragVelocity.x * theme.magnetThrowTime))
        var dy = Math.max(-limit, Math.min(limit, root.dragVelocity.y * theme.magnetThrowTime))
        return Math.abs(dx) < 3 && Math.abs(dy) < 3 ? Qt.point(0, 0) : Qt.point(dx, dy)
    }

    // A drop that floats: glide on by the flick before it commits.
    function throwFloat() {
        if (!Docking.dragActive || !Docking.dropFloats || root.floatFrame.width <= 0) {
            return
        }
        var glide = throwOffset()
        if (glide.x === 0 && glide.y === 0) {
            return
        }
        var f = root.floatFrame
        root.floatFrame = keepInReach(Qt.rect(f.x + glide.x, f.y + glide.y, f.width, f.height))
        Docking.updateDragFloat(root.floatFrame.x, root.floatFrame.y, root.floatFrame.width, root.floatFrame.height)
    }

    // The pointer during a drag (global), for the magnetic pull.
    property point dragPointer: Qt.point(-1, -1)

    function moveDrag(globalPoint) {
        root.dragPointer = Qt.point(globalPoint.x, globalPoint.y)
        noteVelocity(globalPoint)
        var target = surfaceAreaAt(globalPoint)
        for (var key in surfaceAreas) {
            surfaceAreas[key].dragHere = surfaceAreas[key] === target
        }
        carryLayer.pointer = carryLayer.mapFromGlobal(globalPoint.x, globalPoint.y)
        var inLayer = panelLayer.mapFromGlobal(globalPoint.x, globalPoint.y)
        carryLayer.pointerHere = inLayer.x >= 0 && inLayer.y >= 0 && inLayer.x <= panelLayer.width && inLayer.y <= panelLayer.height
        if (root.liveSurfaceId.length === 0) {
            updateFloatFrame(globalPoint)
        }

        // Over a Gravity Well: letting go puts it away there.
        var wellId = wellAt(globalPoint)
        if (wellId.length > 0) {
            clearDragHere()
            Docking.updateDragOverWell(wellId)
            return
        }

        if (!target || target === area) {
            var zone = slotZoneAt(globalPoint)
            if (zone) {
                Docking.updateDragOverSlot(zone.slot)
                return
            }
        }

        if (!target) {
            // Outside every window: it still floats, inside the main one.
            Docking.updateDrag("", 0, 0)
            return
        }

        var point = target.mapFromGlobal(globalPoint.x, globalPoint.y)
        var strip = Docking.tabStripAt(target.surfaceId, point.x, point.y, theme.editorTabHeight)
        if (strip.anchorId) {
            var item = anchorItems[strip.anchorId]
            Docking.updateDragOverTabs(target.surfaceId, strip.anchorId, item ? item.tabIndexAt(strip.localX) : -1)
            return
        }
        Docking.updateDrag(target.surfaceId, point.x, point.y)
    }

    function endDrag() {
        root.sourceOrphaned = false
        clearDragHere()
        if (root.liveSurfaceId.length === 0) {
            throwFloat()
        }
        Docking.finishDrag()
    }

    function cancelDrag() {
        root.sourceOrphaned = false
        clearDragHere()
        if (root.liveSurfaceId.length > 0) {
            root.liveMoveCancelled = true
        }
        Docking.cancelDrag()
    }

    // Puts a tab ("view") or panel ("anchor") back where it was before its
    // last drag. One undo step.
    function returnToPrevious(kind, id) {
        var result = Docking.returnToPrevious(kind, id)
        if (!result.ok) {
            toast.show(String(result.error || "Couldn't put it back"))
        }
    }

    // ---- floating panels ---------------------------------------------------

    function raisePanel(surfaceId) {
        var order = panelOrder.filter(function(id) { return id !== surfaceId })
        order.push(surfaceId)
        if (order.join("|") !== panelOrder.join("|")) {
            panelOrder = order
        }
    }

    function panelAnchors(surfaceId) {
        var ids = []
        for (var key in anchorItems) {
            if (anchorItems[key].surfaceId === surfaceId) {
                ids.push(key)
            }
        }
        return ids
    }

    // Moving a panel by its bar. A panel with one anchor is a magnet like
    // any other: held at a dock zone it docks there. Let go anywhere else
    // and it just stays where it was put.
    function beginPanelMove(surfaceId) {
        root.liveSurfaceId = surfaceId
        root.liveMoveCancelled = false
        resetVelocity()
        var anchors = panelAnchors(surfaceId)
        if (anchors.length !== 1 || !Docking.beginDrag("anchor", anchors[0])) {
            return
        }
        root.dragGhostTitle = anchorTitle(anchors[0])
        root.dragSourceSurfaceId = surfaceId
        resetVelocity()
        carryState.token += 1
        carryState.active = true
        carryState.live = true
        carryState.ending = ""
        carryState.landed = false
        carryState.kind = "anchor"
        carryState.id = anchors[0]
        carryState.anchorId = anchors[0]
        carryState.surfaceId = surfaceId
        carryState.image = ""
        carryState.startRect = Qt.rect(0, 0, 0, 0)
        carryEndTimer.stop()
    }

    function movePanel(surfaceId, globalPoint, frame) {
        if (surfaceId !== root.liveSurfaceId || root.liveMoveCancelled) {
            return
        }
        if (!Docking.dragActive) {
            // A group moved by its bar: no docking, but it swings and can be thrown.
            noteVelocity(globalPoint)
            return
        }
        root.floatFrame = frame
        Docking.updateDragFloat(frame.x, frame.y, frame.width, frame.height)
        moveDrag(globalPoint)
    }

    function endPanelMove(surfaceId, frame) {
        var cancelled = root.liveMoveCancelled
        root.liveSurfaceId = ""
        root.liveMoveCancelled = false
        if (cancelled) {
            return
        }
        // A flick glides it on (the panel springs there from where it was let go).
        var glide = !Docking.dragActive || Docking.dropFloats ? throwOffset() : Qt.point(0, 0)
        frame = keepInReach(Qt.rect(frame.x + glide.x, frame.y + glide.y, frame.width, frame.height))
        if (Docking.dragActive) {
            Docking.updateDragFloat(frame.x, frame.y, frame.width, frame.height)
            endDrag()
            return
        }
        Docking.setSurfaceGeometry(surfaceId, frame.x, frame.y, frame.width, frame.height, "", false)
    }

    function clearDragHere() {
        for (var key in surfaceAreas) {
            surfaceAreas[key].dragHere = false
        }
    }

    // ---- windows ---------------------------------------------------------

    // A frame for a new window, offset from the panel it comes from.
    function frameBeside(anchorId) {
        var item = anchorItems[anchorId]
        if (!item) {
            return { x: 120, y: 120, width: 720, height: 480 }
        }
        var origin = item.mapToGlobal(0, 0)
        return {
            x: origin.x + 36,
            y: origin.y + 36,
            width: Math.max(480, item.width),
            height: Math.max(320, item.height)
        }
    }

    function detachView(viewId) {
        var view = Docking.view(viewId)
        var frame = frameBeside(String(view.anchorId || ""))
        var screen = screenAt(Qt.point(frame.x, frame.y))
        if (Docking.detachView(viewId, frame.x, frame.y, frame.width, frame.height, screen ? screen.name : "").length > 0) {
            toast.show("Opened “" + viewTitle(view) + "” in a new window")
        }
    }

    function detachAnchor(anchorId) {
        var frame = frameBeside(anchorId)
        var screen = screenAt(Qt.point(frame.x, frame.y))
        Docking.detachAnchor(anchorId, frame.x, frame.y, frame.width, frame.height, screen ? screen.name : "")
    }

    // Floats a tab or a panel inside the main window, a little in from
    // where it was.
    function floatFrameBeside(anchorId) {
        var item = anchorItems[anchorId]
        var size = floatSizeFor("view", item || null)
        var corner = item && item.Window.window === root.Window.window ? item.mapToItem(panelLayer, 0, 0) : Qt.point(80, 80)
        var x = Math.max(8, Math.min(corner.x + 36, panelLayer.width - size.width - 8))
        var y = Math.max(8, Math.min(corner.y + 36, panelLayer.height - size.height - 8))
        return Qt.rect(Math.round(x), Math.round(y), size.width, size.height)
    }

    function floatView(viewId) {
        var frame = floatFrameBeside(String(Docking.view(viewId).anchorId || ""))
        Docking.floatView(viewId, frame.x, frame.y, frame.width, frame.height)
    }

    function floatAnchor(anchorId) {
        var frame = floatFrameBeside(anchorId)
        Docking.floatAnchor(anchorId, frame.x, frame.y, frame.width, frame.height)
    }

    // A panel in the main window to receive tabs: the focused or target one
    // when it is there, else any.
    function mainWindowAnchor() {
        var primary = Docking.primarySurfaceId
        var preferred = [Docking.targetAnchorId, Docking.focusedAnchorId]
        for (var index = 0; index < preferred.length; index += 1) {
            var item = anchorItems[preferred[index]]
            if (item && item.surfaceId === primary) {
                return preferred[index]
            }
        }
        for (var key in anchorItems) {
            if (anchorItems[key].surfaceId === primary) {
                return key
            }
        }
        return ""
    }

    function returnToMainWindow(kind, id) {
        var destination = mainWindowAnchor()
        if (destination.length === 0) {
            return
        }
        if (kind === "view") {
            Docking.moveView(id, destination, -1)
            Docking.activateView(id)
        } else {
            Docking.moveAnchor(id, destination, "right")
            Docking.focusAnchor(id)
        }
        root.Window.window.requestActivate()
    }

    function closeFloatingWindow(surfaceId) {
        var info = Docking.surface(surfaceId)
        var count = Number(info.viewCount || 0)
        if (Docking.closeSurface(surfaceId) && count > 0) {
            toast.show(count === 1 ? "Moved 1 tab back to the main window" : "Moved " + count + " tabs back to the main window")
        }
    }

    // ---- migration -------------------------------------------------------

    // First docking run for a Collection: bring over the old editor tabs and
    // the open chat so nobody loses their place.
    function migrateLegacyTabs(collectionId) {
        var scopes = [collectionId]
        var desk = String(WorkspaceState.value("workspace/collections/" + collectionId + "/activeDesk", "") || "")
        if (desk.length > 0) {
            scopes.push(collectionId + "/worktrees/" + desk)
        }
        var opened = 0
        for (var scopeIndex = 0; scopeIndex < scopes.length; scopeIndex += 1) {
            var raw = WorkspaceState.value("workspace/collections/" + scopes[scopeIndex] + "/editorTabs", "[]")
            var tabs = []
            try {
                tabs = JSON.parse(String(raw || "[]"))
            } catch (error) {
                tabs = []
            }
            if (!Array.isArray(tabs)) {
                continue
            }
            for (var index = 0; index < tabs.length && index < 100; index += 1) {
                var tab = tabs[index] || ({})
                if (String(tab.tabType) === "file" && tab.fileId && tab.libraryId) {
                    var file = {
                        id: String(tab.fileId),
                        name: String(tab.title || ""),
                        relativePath: String(tab.relativePath || ""),
                        extension: String(tab.extension || ""),
                        sizeBytes: Number(tab.sizeBytes || 0),
                        status: "available"
                    }
                    Docking.openView(
                        viewTypeForFile(file),
                        documentResource(String(tab.libraryId), file),
                        String(tab.title || file.relativePath || "Untitled"),
                        { focus: false }
                    )
                    opened += 1
                }
            }
        }
        if (String(ChatStore.selectedChatId || "").length > 0) {
            openChat("")
        }
        return opened
    }

    // Unsaved edits recovered after a crash always end up in front of the
    // person: files no view shows any more get a tab in the target panel.
    function surfaceRecoveredDocuments(collectionId) {
        var recovered = Documents.recoveredDocuments || []
        var reopened = 0
        var inCollection = 0
        for (var index = 0; index < recovered.length; index += 1) {
            var documentId = String(recovered[index])
            if (documentId.indexOf(collectionId + ":") !== 0) {
                continue
            }
            inCollection += 1
            Documents.reload(documentId)
            if (Documents.holders(documentId).length > 0) {
                continue
            }
            var snapshot = Documents.snapshot(documentId)
            var path = String(snapshot.path || "")
            var name = path.split("/").pop()
            var dot = name.lastIndexOf(".")
            var file = {
                id: String(snapshot.fileId || ""),
                name: name,
                relativePath: path,
                extension: dot > 0 ? name.slice(dot) : ""
            }
            var resource = root.documentResource(String(snapshot.libraryId || ""), file)
            resource.id = documentId
            Docking.openView("archivist.editor", resource, name)
            reopened += 1
        }
        if (inCollection > 0) {
            toast.show(inCollection === 1
                ? "Recovered unsaved edits in 1 file"
                : "Recovered unsaved edits in " + inCollection + " files")
        }
    }

    function restoreCollection() {
        var collectionId = String(CollectionStore.selectedCollectionId || "")
        if (collectionId.length > 0 && collectionId !== Docking.collectionId) {
            root.lastSelectionKey = ""
            root.preferredChatViewId = ""
            Docking.setCollection(collectionId)
        }
    }

    Component.onCompleted: {
        // Buffers recovered before this page existed: let the worktree
        // badges know they are unsaved.
        var dirty = Documents.dirtyDocuments || []
        for (var index = 0; index < dirty.length; index += 1) {
            WorktreeStore.setDocumentDirty(dirty[index], String(Documents.snapshot(dirty[index]).libraryId || ""), true)
        }
        root.surfaceId = Docking.primarySurfaceId
        // Floating panels tuck away with the Genie (see genieTuck).
        Docking.setTuckAnimated(true)
        // Which sidebar spots exist, before any project's layout comes in.
        syncSidebarSlots()
        restoreCollection()
    }
    Component.onDestruction: Docking.saveNow()

    Connections {
        target: CollectionStore

        function onSelectedCollectionIdChanged() {
            root.restoreCollection()
        }
    }

    Connections {
        target: Docking

        function onWorkspaceRestored(collectionId, fromSnapshot) {
            root.surfaceId = Docking.primarySurfaceId
            if (!fromSnapshot) {
                // A new collection starts with one editor area: Chat and
                // Terminal already live in the bottom panel. Layouts with
                // more panels are a choice in the layout picker.
                root.migrateLegacyTabs(collectionId)
            }
            var chats = Docking.viewIdsOfType("archivist.chat")
            root.preferredChatViewId = chats.length > 0 ? chats[0] : ""
            Qt.callLater(root.surfaceRecoveredDocuments, collectionId)
            root.studioFound = root.inStudio
            Qt.callLater(root.refreshFoundStudio)
        }

        function onRevisionChanged() {
            if (root.surfaceId !== Docking.primarySurfaceId) {
                root.surfaceId = Docking.primarySurfaceId
            }
        }

        function onViewFocused(viewId) {
            root.syncSelection(viewId)
        }

        function onOperationFailed(message) {
            toast.show(message)
        }

        // An agent rearranged things for the person: say what, and offer
        // the way back.
        function onAgentArranged(summary) {
            if (root.studioArranging) {
                return
            }
            toast.show(summary.length > 0 ? summary : "Rearranged the workspace", "Undo", function() {
                if (Docking.undoAgentChange()) {
                    toast.show("Put back")
                }
            })
        }

        function onAgentRestored(summary) {
            toast.show(summary)
        }

        function onLayoutApplied(layoutId, name) {
            if (root.quietLayout) {
                return
            }
            toast.show("Switched to " + (name.length > 0 ? name : "layout"), "Undo", function() {
                if (Docking.undoLayout()) {
                    toast.show("Layout restored")
                }
            })
        }
    }

    Connections {
        target: LibraryStore

        function onSelectedFileChanged() {
            root.followSelectedFile()
        }
    }

    Connections {
        target: ChatStore

        function onSelectedChatIdChanged() {
            root.followSelectedChat()
        }
    }

    Connections {
        target: Documents

        function onDirtyChanged(documentId, libraryId, dirty) {
            WorktreeStore.setDocumentDirty(documentId, libraryId, dirty)
        }
    }

    // ---- keyboard --------------------------------------------------------

    // Workspace shortcuts sleep while Home is in front, so Cmd+W there
    // never closes a tab nobody can see. Saving still works.
    readonly property bool keyboardActive: !Shell.homeActive


    Shortcut {
        sequence: "Escape"
        enabled: Docking.dragActive
        context: Qt.ApplicationShortcut
        onActivated: root.cancelDrag()
    }
    Shortcut {
        sequences: ["Ctrl+\\"]
        context: Qt.ApplicationShortcut
        enabled: root.keyboardActive
        onActivated: root.splitAnchor(Docking.focusedAnchorId, "right")
    }
    Shortcut {
        sequences: ["Ctrl+Shift+\\"]
        context: Qt.ApplicationShortcut
        enabled: root.keyboardActive
        onActivated: root.splitAnchor(Docking.focusedAnchorId, "bottom")
    }
    Shortcut {
        sequences: ["Ctrl+W"]
        context: Qt.ApplicationShortcut
        enabled: root.keyboardActive
        onActivated: {
            if (Docking.focusedViewId.length > 0) {
                root.closeView(Docking.focusedViewId)
            }
        }
    }
    Shortcut {
        sequences: ["Ctrl+Shift+Return"]
        context: Qt.ApplicationShortcut
        enabled: root.keyboardActive
        onActivated: Docking.toggleMaximize(Docking.focusedAnchorId)
    }
    Shortcut { sequences: ["Ctrl+Alt+Left"]; context: Qt.ApplicationShortcut; enabled: root.keyboardActive; onActivated: { root.noteKeyboardFocus(); Docking.focusNeighbor("left") } }
    Shortcut { sequences: ["Ctrl+Alt+Right"]; context: Qt.ApplicationShortcut; enabled: root.keyboardActive; onActivated: { root.noteKeyboardFocus(); Docking.focusNeighbor("right") } }
    Shortcut { sequences: ["Ctrl+Alt+Up"]; context: Qt.ApplicationShortcut; enabled: root.keyboardActive; onActivated: { root.noteKeyboardFocus(); Docking.focusNeighbor("top") } }
    Shortcut { sequences: ["Ctrl+Alt+Down"]; context: Qt.ApplicationShortcut; enabled: root.keyboardActive; onActivated: { root.noteKeyboardFocus(); Docking.focusNeighbor("bottom") } }
    Shortcut { sequences: ["Ctrl+Alt+]"]; context: Qt.ApplicationShortcut; enabled: root.keyboardActive; onActivated: { root.noteKeyboardFocus(); Docking.cycleFocus(1) } }
    Shortcut { sequences: ["Ctrl+Alt+["]; context: Qt.ApplicationShortcut; enabled: root.keyboardActive; onActivated: { root.noteKeyboardFocus(); Docking.cycleFocus(-1) } }
    // Next/previous tab, or next/previous item on a shelf.
    Shortcut { sequences: ["Ctrl+PgDown", "Ctrl+Alt+Shift+]"]; context: Qt.ApplicationShortcut; enabled: root.keyboardActive; onActivated: Docking.cycleView(1) }
    Shortcut { sequences: ["Ctrl+PgUp", "Ctrl+Alt+Shift+["]; context: Qt.ApplicationShortcut; enabled: root.keyboardActive; onActivated: Docking.cycleView(-1) }
    // Rename the focused panel.
    Shortcut {
        sequences: ["F2"]
        context: Qt.ApplicationShortcut
        enabled: root.keyboardActive
        onActivated: {
            var item = root.anchorItems[Docking.focusedAnchorId]
            if (item) {
                item.startRename()
            }
        }
    }
    // Open the focused shelf's picker.
    Shortcut {
        sequences: ["Ctrl+Alt+P"]
        context: Qt.ApplicationShortcut
        enabled: root.keyboardActive
        onActivated: {
            var item = root.anchorItems[Docking.focusedAnchorId]
            if (item && item.switchable) {
                item.openShelfPicker()
            }
        }
    }
    Shortcut {
        sequences: ["Ctrl+S"]
        context: Qt.ApplicationShortcut
        // A dialog in the overlay (the Hat or agent editor) owns Save while
        // it has focus; two enabled shortcuts on one key fire neither.
        enabled: !root.focusInOverlay(root.Window.activeFocusItem)
        onActivated: {
            var view = Docking.view(Docking.focusedViewId)
            if (view.resource && view.resource.kind === "document") {
                Documents.save(view.resource.id)
            }
        }
    }

    function focusInOverlay(item) {
        var overlay = root.Overlay.overlay
        for (var it = item; it; it = it.parent) {
            if (it === overlay) {
                return true
            }
        }
        return false
    }

    // ---- drawing ---------------------------------------------------------

    // An arrangement an agent prepared without applying it (the person
    // was busy, or the conversation was in the background).
    DockNoticeBar {
        id: agentSuggestionBar

        readonly property var suggestion: Docking.agentSuggestion

        x: root.leftInset
        y: 0
        width: Math.max(0, root.width - root.leftInset - root.rightInset)
        z: 5
        theme: root.theme
        open: suggestion.summary !== undefined
        text: "Suggested layout: " + String(suggestion.summary || "")
        shortText: "Suggested layout"
        primaryText: "Apply"
        secondaryText: "Dismiss"
        onPrimaryClicked: Docking.applyAgentSuggestion()
        onSecondaryClicked: Docking.dismissAgentSuggestion()
    }

    // While an agent's arrangement is in place, one quiet line offers the
    // way back, or to keep it as the normal layout.
    DockNoticeBar {
        id: temporaryArrangementBar

        readonly property var arrangement: Docking.temporaryArrangement

        x: root.leftInset
        y: agentSuggestionBar.height
        width: Math.max(0, root.width - root.leftInset - root.rightInset)
        z: 5
        theme: root.theme
        // A demonstration's practice arrangement is put back by the lesson
        // itself; the line returns for anything left afterwards.
        // The Studio has its own way out, and keeping it as the project's
        // everyday layout is never what someone building a team means.
        open: arrangement.since !== undefined && !root.inStudio && !agentSuggestionBar.open && Tutorials.mode !== "demonstrate"
        iconName: "workspace"
        text: "Arranged for this task" + (arrangement.summary ? ": " + String(arrangement.summary) : "")
        shortText: "Arranged for this task"
        primaryText: "Keep"
        secondaryText: "Put back"
        onPrimaryClicked: Docking.keepArrangement()
        onSecondaryClicked: Docking.putBackArrangement()
    }

    DockSurfaceArea {
        id: area

        readonly property real noticeHeight: agentSuggestionBar.height + temporaryArrangementBar.height

        x: root.leftInset
        y: noticeHeight
        width: Math.max(0, root.width - root.leftInset - root.rightInset)
        height: Math.max(0, root.height - noticeHeight)
        theme: root.theme
        workspace: root
        surfaceId: root.surfaceId
        // Glued to the sidebar's edge and the window's right edge: no
        // motion of its own. The sidebar's own animation is what moves it,
        // so both edges stay put on the frame they change.
    }

    // Gravity Wells over this window's layout (WorkspaceStore). The main
    // Well has no surface of its own: it belongs to the main window.
    readonly property var wellRows: {
        Docking.revision
        var all = Docking.wells()
        var here = []
        for (var index = 0; index < all.length; index += 1) {
            var surfaceId = String(all[index].surfaceId || "")
            if (surfaceId.length === 0 || surfaceId === root.surfaceId) {
                here.push(all[index])
            }
        }
        return here
    }

    // Over everything in the window (the layout, the sidebar, floating
    // panels), under what a drag carries: a tab or panel can be dropped on
    // a Well. Each Well places itself in a frame: a reactive one in the
    // free workspace (`wellReactiveFrame`), so it moves with the layout
    // frame by frame as the sidebar opens, closes or resizes and as the
    // chat dock comes and goes; a fixed one in the whole window.
    Item {
        id: wellLayer

        objectName: "dock.wellLayer"
        parent: root.overlayHost || root
        x: 0
        y: 0
        width: parent ? parent.width : 0
        height: parent ? parent.height : 0
        z: 5.5

        // The main layout's area, in this layer: from its left edge (the
        // sidebar's edge as drawn, every frame of its animation) to its
        // right edge.
        readonly property rect wellReactiveFrame: {
            area.x
            area.y
            area.height
            root.x
            root.y
            root.width
            root.height
            var corner = root.mapToItem(wellLayer, area.x, area.y)
            var right = root.mapToItem(wellLayer, root.width, 0).x
            return Qt.rect(corner.x, corner.y, Math.max(0, right - corner.x), area.height)
        }

        // Counted, not keyed: a Well's item stays while its entries change.
        Repeater {
            id: wellRepeater

            model: root.wellRows.length

            delegate: DockWell {
                required property int index

                theme: root.theme
                workspace: root
                well: root.wellRows[index] || ({})
                reactiveFrame: wellLayer.wellReactiveFrame
                windowFrame: Qt.rect(0, 0, wellLayer.width, wellLayer.height)
                obstacle: root.composerRect.width > 0
                    ? Qt.rect(root.composerRect.x - wellLayer.x, root.composerRect.y - wellLayer.y, root.composerRect.width, root.composerRect.height)
                    : Qt.rect(0, 0, 0, 0)
            }
        }
    }

    // The Well under a global point ("" if none), a little generous so a
    // quick drop near its edge still counts.
    function wellAt(globalPoint) {
        for (var index = 0; index < wellRepeater.count; index += 1) {
            var item = wellRepeater.itemAt(index)
            if (!item || !item.visible) {
                continue
            }
            var point = item.mapFromGlobal(globalPoint.x, globalPoint.y)
            var reach = theme.px(10)
            if (point.x >= -reach && point.y >= -reach && point.x <= item.width + reach && point.y <= item.height + reach) {
                return item.wellId
            }
        }
        return ""
    }

    // Where a drop into a Well lands, in the carry layer.
    function wellLandingRect(wellId) {
        for (var index = 0; index < wellRepeater.count; index += 1) {
            var item = wellRepeater.itemAt(index)
            if (item && item.wellId === wellId) {
                return item.landingRect(carryLayer)
            }
        }
        return Qt.rect(0, 0, 0, 0)
    }

    // ---- Editor pages ----
    // The Monaco pages panels show their editors in. A panel takes one when
    // it first needs an editor and gives it back when it goes (put in the
    // Well, closed, folded away). A couple are kept warm, so a panel coming
    // back from the Well, or a new split, opens without starting the editor
    // again. Pages belong to this item, not to a panel, so they outlive the
    // panel that showed them; a parked page is hidden and shows nothing.
    readonly property int editorPagesKept: 2
    property var parkedEditorPages: []
    // How many were ever made (a restore that takes a warm page makes none).
    property int editorPagesMade: 0

    Item {
        id: editorPark

        objectName: "dock.editorPark"
        visible: false
        width: 1
        height: 1
    }

    Component {
        id: editorPageComponent

        DockEditorHost {}
    }

    function takeEditorPage(slot, anchorId) {
        var parked = root.parkedEditorPages
        var page = null
        if (parked.length > 0) {
            // The one parked last: most likely the panel now coming back.
            page = parked.pop()
            root.parkedEditorPages = parked
        } else {
            page = editorPageComponent.createObject(editorPark, { theme: root.theme, anchorId: anchorId })
            root.editorPagesMade += 1
        }
        page.parent = slot
        page.anchors.fill = slot
        return page
    }

    function parkEditorPage(page) {
        if (!page) {
            return
        }
        // Plain values: the panel that bound them is going away.
        page.anchorId = String(page.anchorId)
        page.viewId = ""
        page.shown = false
        page.anchors.fill = undefined
        page.parent = editorPark
        var parked = root.parkedEditorPages
        parked.push(page)
        while (parked.length > root.editorPagesKept) {
            parked.shift().destroy()
        }
        root.parkedEditorPages = parked
        editorPageExpiry.restart()
    }

    // Warm pages that sit unused for a long while are let go.
    Timer {
        id: editorPageExpiry

        interval: 10 * 60 * 1000
        onTriggered: {
            var parked = root.parkedEditorPages
            root.parkedEditorPages = []
            for (var index = 0; index < parked.length; index += 1) {
                parked[index].destroy()
            }
        }
    }

    // Where view content waits while its window is being made.
    Item {
        id: viewParking

        visible: false
        width: 1
        height: 1

        // Not a Repeater: each item reparents itself into its window.
        Instantiator {
            model: Docking.views

            delegate: DockViewContent {
                theme: root.theme
                workspace: root
                parking: viewParking
            }
        }

            // The Studio's recipient bar and, while one is open, the private
            // conversation with a drafted agent, over the same chat view.
            StudioContextChips {
                id: studioChips

                // With no conversation yet, the bar and a private agent
                // conversation still belong to the Studio's Chat panel.
                readonly property Item emptyPanel: !chatSurface.visible && root.inStudio ? root.studioChatPanel() : null
                readonly property bool overChat: chatSurface.visible
                readonly property real frameX: overChat ? chatSurface.frameX : emptyPanel ? emptyPanel.x + 1 : 0
                readonly property real frameY: overChat ? chatSurface.frameY : emptyPanel ? emptyPanel.y + root.theme.editorTabHeight : 0
                readonly property real frameWidth: overChat ? chatSurface.width : emptyPanel ? Math.max(0, emptyPanel.width - 2) : 0
                readonly property real frameHeight: overChat ? chatSurface.frameHeight : emptyPanel ? Math.max(0, emptyPanel.height - root.theme.editorTabHeight - 1) : 0

                parent: overChat ? chatSurface.parent : area
                z: 3
                x: frameX
                y: frameY
                width: frameWidth
                theme: root.theme
                visible: Studio.open && root.inStudio && (overChat || emptyPanel !== null)
                opacity: overChat ? chatSurface.opacity : 1
            }

            StudioTalk {
                parent: studioChips.parent
                z: 2
                x: studioChips.frameX
                y: studioChips.frameY + studioChips.height
                width: studioChips.frameWidth
                height: Math.max(0, studioChips.frameHeight - studioChips.height)
                theme: root.theme
                visible: studioChips.visible && Studio.talkTarget.length > 0
                opacity: studioChips.opacity
            }

            // The live conversation, placed over its chat view.
            ChatSurface {
                id: chatSurface

                // Found by the UI Lab's workspace scenarios.
                objectName: "workspace.chatSurface"

                readonly property var row: root.liveChatRow
                readonly property bool placed: row.viewId !== undefined
                readonly property var surfaceArea: placed ? (root.surfaceAreas[String(row.surfaceId || "")] || null) : null

                parent: surfaceArea || viewParking
                z: 1

                // Over its panel as drawn, riding the panel's own springs, so
                // the two never drift apart while the layout moves.
                readonly property Item panel: {
                    var item = placed && !row.isHidden ? root.anchorItems[String(row.anchorId || "")] : null
                    return item && item.parent === surfaceArea ? item : null
                }
                // In the Studio a bar above the conversation says who it is
                // with and what rides along; the conversation sits under it.
                readonly property real studioBar: studioChips.visible ? studioChips.height : 0
                readonly property real frameX: panel ? panel.x + 1 : placed ? row.rectX + 1 : 0
                readonly property real frameY: panel ? panel.y + root.theme.editorTabHeight : placed ? row.rectY + root.theme.editorTabHeight : 0
                readonly property real frameHeight: Math.max(0, (panel ? panel.height : placed ? row.rectHeight : root.theme.editorTabHeight + 1) - root.theme.editorTabHeight - 1)
                x: frameX
                y: frameY + studioBar
                width: Math.max(0, (panel ? panel.width : placed ? row.rectWidth : 2) - 2)
                height: Math.max(0, frameHeight - studioBar)
                visible: surfaceArea !== null && width > 1 && height > 1
                // A Genie trip is drawing it: not shown until it lands.
                opacity: placed && (root.genieHidden["v:" + String(row.viewId)] === true || root.genieHidden["a:" + String(row.anchorId)] === true) ? 0 : 1
                clip: true
                theme: root.theme
                paintBackground: true
                leftObstruction: 0
                contentSway: chatSway.offset
                contentLean: chatSway.lean

                // The messages sweep together as their pane moves or resizes.
                // Another panel or tab starts at rest.
                ContentSway {
                    id: chatSway

                    readonly property string place: String(chatSurface.row.viewId || "") + "/" + String(chatSurface.row.anchorId || "")

                    theme: root.theme
                    target: (chatSurface.surfaceArea === area ? root.leftInset : 0) + chatSurface.x + chatSurface.width / 2
                    span: chatSurface.width
                    active: !root.theme.reducedMotion && root.startupSettled === true && chatSurface.visible
                    onPlaceChanged: Qt.callLater(settle)
                }
                // Clear of the compact composer when it floats over this
                // pane: at the bottom of the window, or docked in its anchor.
                bottomOverlay: placed && surfaceArea !== null
                    && (root.composerAnchorFrame !== null
                        ? row.anchorId === root.composerAnchorId
                        : y + height >= surfaceArea.height - 4)
                    ? root.bottomOverlay
                    : 0

                onContextInspectionRequested: function(messageId) {
                    root.contextInspectionRequested(messageId)
                }

                Behavior on x { enabled: chatSurface.panel === null && chatSurface.surfaceArea !== null && chatSurface.surfaceArea.animateLayout; SpringAnimation { spring: root.theme.motionSpring * 1.4; damping: root.theme.motionDamping + 0.12; epsilon: 0.25 } }
                Behavior on y { enabled: chatSurface.panel === null && chatSurface.surfaceArea !== null && chatSurface.surfaceArea.animateLayout; SpringAnimation { spring: root.theme.motionSpring * 1.4; damping: root.theme.motionDamping + 0.12; epsilon: 0.25 } }
                Behavior on width { enabled: chatSurface.panel === null && chatSurface.surfaceArea !== null && chatSurface.surfaceArea.animateLayout; SpringAnimation { spring: root.theme.motionSpring * 1.4; damping: root.theme.motionDamping + 0.12; epsilon: 0.25 } }
                Behavior on height { enabled: chatSurface.panel === null && chatSurface.surfaceArea !== null && chatSurface.surfaceArea.animateLayout; SpringAnimation { spring: root.theme.motionSpring * 1.4; damping: root.theme.motionDamping + 0.12; epsilon: 0.25 } }

                MouseArea {
                    anchors.fill: parent
                    z: 1000
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    onPressed: function(mouse) {
                        Docking.focusAnchor(chatSurface.row.anchorId)
                        mouse.accepted = false
                    }
                }
            }

    }

    // Windows and panels are kept by id: one opening or closing never
    // rebuilds the others (their editors and pages stay as they are).
    ListModel { id: windowModel }
    ListModel { id: panelModel }

    function syncIdModel(model, ids) {
        for (var index = model.count - 1; index >= 0; index -= 1) {
            if (ids.indexOf(model.get(index).sid) < 0) {
                model.remove(index)
            }
        }
        for (var next = 0; next < ids.length; next += 1) {
            var found = false
            for (var row = 0; row < model.count; row += 1) {
                if (model.get(row).sid === ids[next]) {
                    found = true
                    break
                }
            }
            if (!found) {
                model.append({ sid: ids[next] })
            }
        }
    }

    function syncSurfaceModels() {
        syncIdModel(windowModel, Docking.floatingSurfaceIds)
        syncIdModel(panelModel, Docking.panelSurfaceIds)
    }

    // Floating windows, one per surface besides the main window.
    Instantiator {
        model: windowModel

        delegate: DockFloatingWindow {
            required property string sid

            surfaceId: sid
            theme: root.theme
            workspace: root
            transientParent: root.Window.window
        }
    }

    // Floating panels, drawn over everything in the order last used.
    Item {
        id: panelLayer

        parent: root.overlayHost || root
        x: 0
        y: 0
        width: parent ? parent.width : 0
        height: parent ? parent.height : 0
        z: 5

        Component.onCompleted: {
            root.syncSurfaceModels()
            root.syncPanelOrder()
        }

        Repeater {
            model: panelModel

            delegate: DockFloatingPanel {
                required property string sid

                surfaceId: sid
                theme: root.theme
                workspace: root
                z: 1 + root.panelOrder.indexOf(sid)
            }
        }
    }

    // ---- keeping hold of the pointer ----------------------------------------
    //
    // The tab or panel being dragged holds the pointer. If it lets go before
    // the button is released (its row rebuilt, a parent stealing the grab),
    // the drag must not end, and nothing else under the pointer may pick it
    // up: this shield, above everything, takes the pointer over and carries
    // the same drag on to the release.
    property bool sourceOrphaned: false

    function sourceLost() {
        if (!Docking.dragActive || root.liveSurfaceId.length > 0) {
            cancelDrag()
            return
        }
        root.sourceOrphaned = true
        dragShield.watch()
    }

    DockDragShield {
        id: dragShield

        parent: root.overlayHost || root
        workspace: root
    }

    // New panels go to the front; gone ones leave the order.
    function syncPanelOrder() {
        var ids = Docking.panelSurfaceIds
        var order = root.panelOrder.filter(function(id) { return ids.indexOf(id) >= 0 })
        for (var index = 0; index < ids.length; index += 1) {
            if (order.indexOf(ids[index]) < 0) {
                order.push(ids[index])
            }
        }
        if (order.join("|") !== root.panelOrder.join("|")) {
            root.panelOrder = order
        }
    }

    Connections {
        target: Docking

        function onSurfacesChanged() {
            root.syncSurfaceModels()
            root.syncPanelOrder()
        }
    }

    // Genie trips fly here: over floating panels, just under the Well, so
    // a picture goes into its sphere rather than over it.
    Item {
        id: genieLayer

        objectName: "dock.genieLayer"
        parent: root.overlayHost || root
        x: 0
        y: 0
        width: parent ? parent.width : 0
        height: parent ? parent.height : 0
        z: 5.4
    }

    // The Genie's shaders, drawn once (two pixels, off the window) for the
    // first moments after start, so the GPU has them ready before the
    // first trip and it doesn't stutter.
    Item {
        parent: genieLayer
        visible: genieWarmTimer.running

        Rectangle {
            id: genieWarmPixel

            x: -6
            y: -6
            width: 1
            height: 1
            color: "#000000"
            // A texture for the shaders to sample.
            layer.enabled: true
        }

        Repeater {
            model: ["shaders/genie.frag.qsb", "shaders/genie_shadow.frag.qsb"]

            ShaderEffect {
                required property string modelData

                x: -4
                y: -4
                width: 2
                height: 2
                property rect from: Qt.rect(-4, -4, 2, 2)
                property vector4d sphere: Qt.vector4d(-3, -3, 1, 0)
                property real progress: 0.5
                property vector4d glow: Qt.vector4d(0, 0, 0, 0)
                property var picture: genieWarmPixel
                mesh: GridMesh { resolution: Qt.size(4, 48) }
                vertexShader: "shaders/genie.vert.qsb"
                fragmentShader: modelData
            }
        }

        Timer {
            id: genieWarmTimer

            interval: 1500
            running: true
        }
    }

    Component {
        id: genieComponent

        DockGenie {
            theme: root.theme
        }
    }

    // A panel's picture: rendered once on the GPU when asked, then kept.
    // DockGenie draws it; this item itself is one pixel just off the
    // window (it must be in the scene, not transparent, for the scene
    // graph to render it).
    Component {
        id: genieSnapshotComponent

        ShaderEffectSource {
            x: -2
            y: -2
            width: 1
            height: 1
            live: false
            hideSource: false
            recursive: false
        }
    }

    // A kept picture: a small copy of a flight's picture (see
    // shrinkGeniePicture). `drawer` draws the full-size picture at the
    // small size; the copy renders it once and keeps the result. (The
    // drawer can't be the copy's child: a layer can't contain itself.)
    Component {
        id: genieShrinkComponent

        ShaderEffectSource {
            property var drawer: null

            x: -2
            y: -2
            width: 1
            height: 1
            live: false
            hideSource: true
            recursive: false
            Component.onDestruction: {
                if (drawer) {
                    drawer.destroy()
                }
            }
        }
    }

    Component {
        id: genieDrawerComponent

        ShaderEffect {
            property var source: null

            x: -2
            y: -2
        }
    }

    // A floating panel's picture, grabbed once (see genieMinimize).
    Component {
        id: genieImageComponent

        Image {
            x: -2
            y: -2
            width: 1
            height: 1
            asynchronous: false
            cache: false
        }
    }

    // QT_LOGGING_RULES="archivist.wells.genie.info=true" says how each
    // trip went (picture or card, how long the picture took).
    LoggingCategory {
        id: genieLog

        name: "archivist.wells.genie"
        defaultLogLevel: LoggingCategory.Warning
    }

    Component {
        id: genieTimeoutComponent

        Timer {
            property var run: null

            interval: 200
            running: true
            onTriggered: {
                if (run) {
                    run()
                }
                destroy()
            }
        }
    }

    // What a drag carries: the panel's picture, over everything.
    DockCarry {
        id: carryLayer

        parent: root.overlayHost || root
        x: 0
        y: 0
        width: parent ? parent.width : 0
        height: parent ? parent.height : 0
        z: 6
        theme: root.theme
        carry: carryState
        floatFrame: root.floatFrame
        velocity: root.dragVelocity
        title: root.dragGhostTitle
        icon: root.dragGhostIcon
    }

    // Short confirmations, optionally with one action (Undo).
    Rectangle {
        id: toast

        property string message: ""
        property string actionText: ""
        property var action: null

        function show(text, actionLabel, actionCallback) {
            message = String(text || "")
            actionText = actionLabel ? String(actionLabel) : ""
            action = actionCallback || null
            opacity = 1
            y = area.y + area.height - height - 14
            toastTimer.interval = actionText.length > 0 ? 6000 : 2600
            toastTimer.restart()
        }

        onOpacityChanged: if (opacity === 0) y = area.y + area.height

        anchors.horizontalCenter: area.horizontalCenter
        y: area.y + area.height
        z: 200
        width: toastRow.implicitWidth + 28
        height: 32
        radius: 16
        color: root.theme.controlSurfaceBg
        border.width: 1
        border.color: root.theme.panelBorder
        opacity: 0
        visible: opacity > 0.01

        Behavior on opacity { NumberAnimation { duration: root.theme.motionPanel } }
        Behavior on y { enabled: !root.theme.reducedMotion; SpringAnimation { spring: 4; damping: 0.35; epsilon: 0.2 } }

        HoverHandler {
            id: toastHover
            onHoveredChanged: hovered ? toastTimer.stop() : toastTimer.restart()
        }

        Row {
            id: toastRow

            anchors.centerIn: parent
            spacing: 12

            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: toast.message
                color: root.theme.appText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.textCaptionSize
            }

            Text {
                id: toastAction

                anchors.verticalCenter: parent.verticalCenter
                visible: toast.actionText.length > 0
                text: toast.actionText
                color: toastActionArea.containsMouse ? root.theme.appText : root.theme.accentBright
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.textCaptionSize
                font.weight: root.theme.textWeightStrong

                MouseArea {
                    id: toastActionArea

                    anchors.fill: parent
                    anchors.margins: -6
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        var callback = toast.action
                        toast.opacity = 0
                        toast.action = null
                        if (callback) {
                            callback()
                        }
                    }
                }
            }
        }

        Timer {
            id: toastTimer
            interval: 2600
            onTriggered: toast.opacity = 0
        }
    }

    // Asks before closing the last view of a document with unsaved edits.
    Dialog {
        id: closeDialog

        property string closeKind: ""
        property string closeId: ""
        property var documents: []
        property var waiting: ({})

        function ask(kind, id, documentIds) {
            closeKind = kind
            closeId = id
            documents = documentIds || []
            waiting = ({})
            open()
        }

        function titleOf(documentId) {
            var snapshot = Documents.snapshot(documentId)
            var path = String(snapshot.path || "")
            return path.length > 0 ? path.split("/").pop() : documentId.split(":").pop()
        }

        readonly property bool saving: Object.keys(waiting).length > 0

        parent: Overlay.overlay
        anchors.centerIn: parent
        modal: true
        focus: true
        width: Math.min(440, root.width - 48)
        padding: 20
        topPadding: 18
        bottomPadding: 16
        closePolicy: Popup.CloseOnEscape

        enter: Transition {
            enabled: !root.theme.reducedMotion
            NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 140; easing.type: Easing.OutCubic }
            NumberAnimation { property: "scale"; from: 0.96; to: 1; duration: 180; easing.type: Easing.OutBack }
        }
        exit: Transition {
            enabled: !root.theme.reducedMotion
            NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 100 }
        }

        Overlay.modal: Rectangle {
            color: "#80000000"
        }

        background: Rectangle {
            color: root.theme.controlSurfaceBg
            radius: 10
            border.width: 1
            border.color: root.theme.panelBorder
        }

        contentItem: ColumnLayout {
            spacing: 8

            Text {
                Layout.fillWidth: true
                text: closeDialog.documents.length === 1
                    ? "Save changes to " + closeDialog.titleOf(closeDialog.documents[0]) + "?"
                    : "Save changes to " + closeDialog.documents.length + " files?"
                color: root.theme.appText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.textControlSize + 1
                font.weight: Font.DemiBold
                wrapMode: Text.Wrap
            }

            Text {
                Layout.fillWidth: true
                visible: closeDialog.documents.length > 1
                text: closeDialog.documents.map(closeDialog.titleOf).join(", ")
                color: root.theme.appText
                opacity: 0.8
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.textCaptionSize
                wrapMode: Text.Wrap
                maximumLineCount: 3
                elide: Text.ElideRight
            }

            Text {
                Layout.fillWidth: true
                text: "Your edits will be lost if you close without saving."
                wrapMode: Text.Wrap
                color: root.theme.mutedText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.textCaptionSize
            }

            Item { Layout.preferredHeight: 8 }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                DockDialogButton {
                    theme: root.theme
                    destructive: true
                    text: "Don't Save"
                    enabled: !closeDialog.saving
                    onClicked: {
                        for (var index = 0; index < closeDialog.documents.length; index += 1) {
                            Documents.discard(closeDialog.documents[index])
                        }
                        root.finishClose(closeDialog.closeKind, closeDialog.closeId)
                        closeDialog.close()
                    }
                }

                Item { Layout.fillWidth: true }

                DockDialogButton {
                    theme: root.theme
                    text: "Cancel"
                    onClicked: {
                        closeDialog.waiting = ({})
                        closeDialog.close()
                    }
                }

                DockDialogButton {
                    id: saveButton

                    theme: root.theme
                    primary: true
                    text: closeDialog.saving ? "Saving…" : "Save"
                    enabled: !closeDialog.saving
                    Keys.onReturnPressed: clicked()
                    Keys.onEnterPressed: clicked()
                    onClicked: {
                        var waiting = ({})
                        for (var index = 0; index < closeDialog.documents.length; index += 1) {
                            waiting[closeDialog.documents[index]] = true
                        }
                        closeDialog.waiting = waiting
                        for (index = 0; index < closeDialog.documents.length; index += 1) {
                            Documents.save(closeDialog.documents[index])
                        }
                    }
                }
            }
        }

        onOpened: saveButton.forceActiveFocus()
        onClosed: waiting = ({})

        Connections {
            target: Documents

            function onDocumentSaved(documentId) {
                if (!closeDialog.waiting[documentId]) {
                    return
                }
                var waiting = closeDialog.waiting
                delete waiting[documentId]
                closeDialog.waiting = waiting
                if (Object.keys(waiting).length === 0 && closeDialog.opened) {
                    root.finishClose(closeDialog.closeKind, closeDialog.closeId)
                    closeDialog.close()
                }
            }

            function onSaveFailed(documentId, message) {
                if (closeDialog.waiting[documentId]) {
                    closeDialog.waiting = ({})
                    toast.show("Could not save: " + message)
                }
            }
        }
    }
}
