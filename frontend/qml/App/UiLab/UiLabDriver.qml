import QtQuick
import Archivist.Services 1.0

// Runs one Observatory UI Lab scenario inside the app and reports what each
// action cost. Loaded by App.qml only in a disposable test profile.
//
// Each step is dispatched (synthetic mouse input through the window, the
// QML function a button calls, or the store call a control makes), then
// timed three ways, all on UiLab's monotonic clock:
//   dispatchMs  the call or input returned
//   stateMs     the step's expected UI state was first seen (polled ~1 ms)
//   settledMs   the last frame the window swapped before rendering went
//               quiet (settleQuietMs without a frame); null if no frame
//               or if the step says "settle": false
// plus the frames swapped in between (count, longest interval). The step's
// method is recorded so input-driven steps are never confused with calls.
// When rendering never goes quiet, the step also lists the QML animations
// still running (runningAnimations), which is what keeps the window drawing.
//
// While a step runs, UiLab tags every operation the app reports (LiveEvents
// spans and markers) and every event-loop stall with the step's index; the
// whole list is written once, when the run finishes ("operations").
Item {
    id: root

    readonly property int driverVersion: 3
    property var window: null
    property var shell: null
    property var scenario: UiLab ? UiLab.scenario : ({})
    property var plan: []
    property int cursor: 0
    property var keys: ({})
    // Chat positions a step remembered by name (rememberChatPosition).
    property var marks: ({})
    // Where each opened view was docked (rememberLayout).
    property var layoutMark: null
    // Where a pressTab drag left the pointer.
    property point pointer: Qt.point(0, 0)
    property var actions: []
    property var report: ({})
    property double runStart: 0
    property string stage: "idle"
    property var current: null
    property bool finished: false

    readonly property int actionTimeoutMs: Number(scenario.actionTimeoutMs || 5000)
    readonly property int settleQuietMs: Number(scenario.settleQuietMs || 120)
    readonly property int settleTimeoutMs: Number(scenario.settleTimeoutMs || scenario.actionTimeoutMs || 5000)
    readonly property int timeoutMs: Number(scenario.timeoutMs || 180000)
    readonly property int readyTimeoutMs: Number(scenario.readyTimeoutMs || 30000)

    function start(win, shellItem) {
        window = win
        shell = shellItem
        UiLab.attachWindow(win)
        runStart = UiLab.nowMs()
        plan = buildPlan(scenario)
        report = {
            schema: "archivist.ui-lab.events",
            schemaVersion: 1,
            driverVersion: driverVersion,
            scenario: { id: String(scenario.id || ""), version: Number(scenario.version || 0) },
            status: "running",
            plannedActions: plan.length,
            clock: { source: "LiveEvents::nowNs", runStartMs: runStart },
            readyMs: null,
            isolation: null,
            error: null,
            actions: []
        }
        UiLab.log("scenario " + report.scenario.id + " v" + report.scenario.version + ", " + plan.length + " actions")
        save()
        stage = "ready"
        ticker.start()
    }

    // setup, warm-up and measured iterations of `steps`, teardown.
    function buildPlan(definition) {
        var list = []
        var add = function(phase, iteration, steps) {
            for (var index = 0; index < (steps || []).length; index += 1) {
                list.push({ phase: phase, iteration: iteration, stepIndex: index, step: steps[index] })
            }
        }
        add("setup", 0, definition.setup)
        var warmup = Number(definition.warmupIterations || 0)
        var iterations = Number(definition.iterations || 1)
        for (var w = 0; w < warmup; w += 1) {
            add("warmup", w + 1, definition.steps)
        }
        for (var i = 0; i < iterations; i += 1) {
            add("measured", i + 1, definition.steps)
        }
        add("teardown", 0, definition.teardown)
        return list
    }

    function save() {
        report.actions = actions
        UiLab.writeResult(report)
    }

    function finishRun(status, error) {
        if (finished) {
            return
        }
        finished = true
        ticker.stop()
        report.status = status
        report.error = error || null
        report.totalMs = UiLab.nowMs() - runStart
        UiLab.setAction(-1)
        report.operations = UiLab.operations()
        save()
        UiLab.log("finished: " + status + (error ? " (" + error + ")" : ""))
        UiLab.finish(status === "passed" ? 0 : status === "failed" ? 1 : 2)
    }

    function workspace() {
        return shell ? shell.workspaceItem : null
    }

    function ready() {
        var ws = workspace()
        return window && window.visible && ws && typeof ws.minimizeView === "function"
            && String(Docking.primarySurfaceId || "").length > 0
            && UiLab.lastFrameMs() >= 0
    }

    // Which part of ready() is still missing, for the timeout message.
    function notReadyReason() {
        var ws = workspace()
        var missing = []
        if (!window || !window.visible)
            missing.push("window not visible")
        if (!ws || typeof ws.minimizeView !== "function")
            missing.push("workspace not loaded")
        if (String(Docking.primarySurfaceId || "").length === 0)
            missing.push("no primary surface")
        if (UiLab.lastFrameMs() < 0)
            missing.push("no frame drawn")
        return missing.join(", ")
    }

    // The id of a seeded fixture chat ("big" -> its chat id), or "".
    function seededChat(key) {
        var chats = UiLab.seedStatus().chats || ({})
        var id = chats[String(key)]
        return id === undefined ? "" : String(id)
    }

    // A resource whose id is "seed:<key>" points at a seeded chat.
    function resolveResource(resource) {
        var copy = {}
        for (var field in (resource || {})) {
            copy[field] = resource[field]
        }
        if (typeof copy.id === "string" && copy.id.indexOf("seed:") === 0) {
            copy.id = seededChat(copy.id.slice(5))
        }
        return copy
    }

    function viewId(key) {
        var id = keys[String(key)]
        return id === undefined ? "" : String(id)
    }

    function wellEntryFor(id) {
        var wells = Docking.wells()
        for (var w = 0; w < wells.length; w += 1) {
            var entries = wells[w].entries || []
            for (var e = 0; e < entries.length; e += 1) {
                var minimized = entries[e].minimizedViewIds || []
                for (var m = 0; m < minimized.length; m += 1) {
                    if (String(minimized[m]) === id) {
                        return String(entries[e].entryId)
                    }
                }
            }
        }
        return ""
    }

    function sceneCenter(item) {
        return item.mapToItem(null, item.width / 2, item.height / 2)
    }

    function findShown(objectName) {
        var item = UiLab.findItem(String(objectName))
        if (!item) {
            return { error: "no item named " + objectName }
        }
        if (!item.visible || item.width <= 0 || item.height <= 0) {
            return { error: objectName + " is not shown" }
        }
        return { item: item }
    }

    // The chat transcript, when it is shown (either workspace mode).
    function transcript() {
        var found = findShown("workspace.transcript")
        return found.item || null
    }

    // Performs a step. Returns { ok, method, error }.
    function dispatch(step) {
        var ws = workspace()
        var id = ""
        switch (String(step.op)) {
        case "click": {
            var found = findShown(step.objectName)
            if (!found.item) {
                return { ok: false, method: "input", error: found.error }
            }
            var point = sceneCenter(found.item)
            UiLab.mouse("press", point.x, point.y)
            UiLab.mouse("release", point.x, point.y)
            return { ok: true, method: "input" }
        }
        case "dragSidebarEdge": {
            // Drags the side panel's edge so the panel is `width` wide.
            var handle = findShown("shell.explorerResizeHandle")
            if (!handle.item) {
                return { ok: false, method: "input", error: handle.error }
            }
            var from = sceneCenter(handle.item)
            var target = shell.mapToItem(null, shell.theme.activityRailWidth + Number(step.width), 0)
            var moves = Math.max(1, Number(step.moves || 8))
            UiLab.mouse("press", from.x, from.y)
            for (var n = 1; n <= moves; n += 1) {
                UiLab.mouse("move", from.x + (target.x - from.x) * n / moves, from.y)
            }
            UiLab.mouse("release", target.x, from.y)
            return { ok: true, method: "input" }
        }
        case "returnToWorkspace":
            Shell.returnToWorkspace()
            return { ok: true, method: "store-call" }
        case "setPanelOpen":
            Shell.setPanelOpen(step.open === true)
            return { ok: true, method: "store-call" }
        case "seedChats":
            // Deterministic fixture chats in the test profile's database.
            return UiLab.seedChats({ seed: Number(step.seed || 1), chats: step.chats || [], files: Number(step.files || 0), collection: String(step.collection || "") })
                ? { ok: true, method: "fixture" }
                : { ok: false, method: "fixture", error: String(UiLab.seedStatus().error || "seeding refused") }
        case "refreshLibraries":
            LibraryStore.refresh()
            return { ok: true, method: "store-call" }
        case "previewSeededFile": {
            // What picking a file in the side panel does.
            var seededLibrary = String(UiLab.seedStatus().libraryId || "")
            if (!seededLibrary) {
                return { ok: false, method: "store-call", error: "no seeded Library" }
            }
            LibraryStore.previewFilePathFromLibrary(seededLibrary, String(step.path))
            return { ok: true, method: "store-call" }
        }
        case "pressTab": {
            // Presses a view's tab and drags it `dx`, `dy` without letting go.
            var tab = UiLab.findShownItem("dock.tab", "viewId", viewId(step.key))
            if (!tab) {
                return { ok: false, method: "input", error: "no shown tab for " + step.key }
            }
            var start = sceneCenter(tab)
            var steps = Math.max(1, Number(step.moves || 8))
            UiLab.mouse("press", start.x, start.y)
            for (var m = 1; m <= steps; m += 1) {
                UiLab.mouse("move", start.x + Number(step.dx || 0) * m / steps, start.y + Number(step.dy || 0) * m / steps)
            }
            pointer = Qt.point(start.x + Number(step.dx || 0), start.y + Number(step.dy || 0))
            return { ok: true, method: "input" }
        }
        case "cancelDrag":
            // What Escape does during a drag (DockWorkspace's Escape
            // shortcut), then the button is let go where the pointer is.
            ws.cancelDrag()
            UiLab.mouse("release", pointer.x, pointer.y)
            return { ok: true, method: "ui-function" }
        case "rememberLayout": {
            var anchors = {}
            for (var lk in keys) {
                anchors[lk] = String(Docking.view(keys[lk]).anchorId || "")
            }
            layoutMark = { layoutId: String(Docking.currentLayoutId), anchors: anchors }
            return { ok: true, method: "none" }
        }
        case "refreshCollections":
            CollectionStore.refresh()
            return { ok: true, method: "store-call" }
        case "selectSeededCollection": {
            // What picking the seeded Collection in the side panel does.
            var collectionId = String(UiLab.seedStatus().collectionId || "")
            if (!collectionId) {
                return { ok: false, method: "store-call", error: "no seeded Collection" }
            }
            CollectionStore.selectCollection(collectionId)
            return { ok: true, method: "store-call" }
        }
        case "refreshChats":
            ChatStore.refresh()
            return { ok: true, method: "store-call" }
        case "selectChat":
            // What picking a conversation in the side panel does.
            id = seededChat(step.key)
            if (!id) {
                return { ok: false, method: "store-call", error: "no seeded chat " + step.key }
            }
            ChatStore.selectChat(id)
            return { ok: true, method: "store-call" }
        case "openView":
            id = String(Docking.openView(String(step.typeId), resolveResource(step.resource), String(step.title || ""), {}))
            if (id.length === 0) {
                return { ok: false, method: "store-call", error: "openView returned no view" }
            }
            keys[String(step.key)] = id
            return { ok: true, method: "store-call" }
        case "applyLayout":
            return Docking.applyLayout(String(step.layoutId))
                ? { ok: true, method: "store-call" }
                : { ok: false, method: "store-call", error: "applyLayout refused " + step.layoutId }
        case "activateView":
            id = viewId(step.key)
            return Docking.activateView(id)
                ? { ok: true, method: "store-call" }
                : { ok: false, method: "store-call", error: "activateView refused " + step.key }
        case "minimizeView":
            // The Gravity Well path a tab's minimize button takes (Genie included).
            id = viewId(step.key)
            if (!id) {
                return { ok: false, method: "ui-function", error: "unknown view " + step.key }
            }
            ws.minimizeView(id)
            return { ok: true, method: "ui-function" }
        case "restoreView": {
            // What clicking the view's sphere in the Well does.
            id = viewId(step.key)
            var entryId = wellEntryFor(id)
            if (!entryId) {
                return { ok: false, method: "ui-function", error: step.key + " is not in a Well" }
            }
            ws.restoreFromWell(entryId)
            return { ok: true, method: "ui-function" }
        }
        case "sendChatMessage":
            // What the composer's Send does in the selected conversation.
            // The scenario's provider is a local mock or the opt-in proxy;
            // the runner never lets the app reach a provider otherwise.
            if (!ChatStore.selectedChatId) {
                return { ok: false, method: "store-call", error: "no conversation selected" }
            }
            ChatStore.sendMessage(String(step.text || ""))
            return { ok: true, method: "store-call" }
        case "cancelChatRun":
            // What the Stop button does.
            ChatStore.cancelActiveRun()
            return { ok: true, method: "store-call" }
        case "scrollChat": {
            // Moves the transcript toward older messages by `pixels`, as a
            // scroll gesture leaves it. A direct contentY write: synthetic
            // wheel bursts are turned into flicks whose distance depends on
            // timing, so they can't give a repeatable position.
            var list = findShown("workspace.transcript")
            if (!list.item) {
                return { ok: false, method: "ui-function", error: list.error }
            }
            var flick = list.item
            var top = flick.originY - flick.topMargin
            flick.contentY = Math.max(top, flick.contentY - Number(step.pixels || 120))
            return { ok: true, method: "ui-function" }
        }
        case "wheelChat": {
            // A real wheel burst over the transcript (input): `notches`
            // events of 120 one every `intervalMs`; `direction` "up" goes
            // toward older messages. For frame gaps while scrolling fast,
            // not for a repeatable position (scrollChat is that).
            var shownList = findShown("workspace.transcript")
            if (!shownList.item) {
                return { ok: false, method: "input", error: shownList.error }
            }
            var at = sceneCenter(shownList.item)
            var sent = UiLab.wheelBurst(at.x, at.y, (String(step.direction || "up") === "up" ? 1 : -1) * 120,
                                        Number(step.notches || 30), Number(step.intervalMs || 8))
            return sent ? { ok: true, method: "input" } : { ok: false, method: "input", error: "no window" }
        }
        case "rememberChatPosition": {
            var shown = transcript()
            if (!shown) {
                return { ok: false, method: "none", error: "the transcript is not shown" }
            }
            marks[String(step.name)] = { fromEnd: shown.distanceFromEnd, contentY: shown.contentY }
            return { ok: true, method: "none" }
        }
        case "noop":
            return { ok: true, method: "none" }
        default:
            return { ok: false, method: "none", error: "unknown op " + step.op }
        }
    }

    // Whether every expectation of the step holds. Returns "" when met,
    // otherwise what is still unmet.
    function unmet(expect) {
        var ws = workspace()
        for (var name in expect) {
            var want = expect[name]
            var ok = true
            switch (name) {
            case "panelOpen":
                ok = Shell.panelOpen === want
                break
            case "panelId":
                ok = String(Shell.panelId) === String(want)
                break
            case "homeActive":
                ok = Shell.homeActive === want
                break
            case "sidebarSettled":
                ok = Math.abs(shell.explorerExtent - (Shell.panelOpen ? shell.clampedExplorerWidth : 0)) < 0.5
                break
            case "explorerWidth":
                ok = Math.abs(shell.explorerWidth - Number(want)) < 1
                break
            case "currentLayoutId":
                ok = String(Docking.currentLayoutId) === String(want)
                break
            case "focusedView":
                ok = String(Docking.focusedViewId) === viewId(want)
                break
            case "minimized":
                for (var key in want) {
                    ok = ok && viewId(key).length > 0 && Docking.isViewMinimized(viewId(key)) === want[key]
                }
                break
            case "viewsOpen":
                for (var v = 0; v < want.length; v += 1) {
                    var row = Docking.view(viewId(want[v]))
                    ok = ok && row.viewId !== undefined && row.minimized === false
                }
                break
            case "genieIdle":
                ok = !ws || !ws.genieActive
                break
            case "runStreaming":
                // The reply has started to show.
                ok = ChatStore.responding
                    && String(ChatStore.activeRunContent || "").length >= Number(want.minChars || 1)
                break
            case "runSettled": {
                // The run is over and its reply is in the conversation with
                // the expected status (complete, failed or cancelled).
                var thread = ChatStore.messages || []
                var last = thread.length ? thread[thread.length - 1] : null
                ok = !ChatStore.responding && last !== null
                    && String(last.role) === "assistant"
                    && String(last.status) === String(want.status || "complete")
                break
            }
            case "libraryListed": {
                var seededLib = String(UiLab.seedStatus().libraryId || "")
                ok = seededLib.length > 0 && LibraryStore.libraries.some(function(library) {
                    return String(library.id) === seededLib
                }) === (want === true)
                break
            }
            case "filePreviewShown": {
                // A shown preview of this Library-relative path, loaded.
                var preview = UiLab.findShownItem("workspace.filePreview")
                ok = preview !== null && !preview.loading
                    && String((preview.file || {}).relativePath || "") === String(want.path)
                    && String(preview.errorMessage || "").length === 0
                break
            }
            case "dragActive":
                ok = Docking.dragActive === (want === true)
                break
            case "layoutUnchanged": {
                ok = layoutMark !== null && String(Docking.currentLayoutId) === layoutMark.layoutId
                for (var ak in (layoutMark ? layoutMark.anchors : {})) {
                    ok = ok && String(Docking.view(keys[ak]).anchorId || "") === layoutMark.anchors[ak]
                }
                break
            }
            case "collectionListed": {
                var seededCollection = String(UiLab.seedStatus().collectionId || "")
                var collections = CollectionStore.collections || []
                var listedNow = false
                for (var ci = 0; ci < collections.length; ci += 1) {
                    listedNow = listedNow || String(collections[ci].id) === seededCollection
                }
                ok = seededCollection.length > 0 && listedNow === (want === true)
                break
            }
            case "collectionSelected":
                ok = (String(CollectionStore.selectedCollectionId || "").length > 0
                    && String(CollectionStore.selectedCollectionId) === String(UiLab.seedStatus().collectionId || "")) === (want === true)
                break
            case "workspaceMode":
                // Only the docking workspace remains (M1 8f retired the other).
                ok = String(want) === "dock"
                break
            case "chatSurfaceShown": {
                var surface = UiLab.findItem("workspace.chatSurface")
                var visibleNow = surface !== null && surface.visible && surface.width > 1 && surface.height > 1
                ok = visibleNow === (want === true)
                break
            }
            case "shown": {
                // { objectName: true | false } for items that must (not) show.
                for (var objectName in want) {
                    var named = UiLab.findItem(String(objectName))
                    var isShown = named !== null && named.visible && named.width > 0 && named.height > 0
                    ok = ok && isShown === (want[objectName] === true)
                }
                break
            }
            case "chatAtEnd": {
                // At the newest message, as the jump button judges it.
                var atEndList = transcript()
                ok = atEndList !== null && atEndList.nearEnd === (want === true)
                break
            }
            case "chatAwayFromEnd": {
                var awayList = transcript()
                ok = awayList !== null && awayList.distanceFromEnd >= Number(want.min || 1)
                break
            }
            case "chatPositionNear": {
                // Back where a step remembered it, within `tolerance` pixels,
                // measured from the end (default) or, while a reply grows
                // below, from the top ("from": "top").
                var nearList = transcript()
                var mark = marks[String(want.name)]
                var fromTop = String(want.from || "end") === "top"
                ok = nearList !== null && mark !== undefined
                    && Math.abs((fromTop ? nearList.contentY : nearList.distanceFromEnd)
                                - (fromTop ? mark.contentY : mark.fromEnd)) <= Number(want.tolerance || 8)
                break
            }
            case "profileFile":
                // A file a harness outside the app creates in the profile.
                ok = UiLab.profileFileExists(String(want))
                break
            case "seeded":
                var seed = UiLab.seedStatus()
                if (seed.state === "failed") {
                    return "unknown expectation: seeding failed: " + seed.error
                }
                ok = (seed.state === "done") === (want === true)
                break
            case "chatsListed": {
                var listed = {}
                var all = ChatStore.chats || []
                for (var c = 0; c < all.length; c += 1) {
                    listed[String(all[c].id)] = true
                }
                for (var k = 0; k < want.length; k += 1) {
                    ok = ok && listed[seededChat(want[k])] === true
                }
                break
            }
            case "chatShown":
                // The conversation is selected and its first page of messages
                // is in the store (the frames that follow are the settle time).
                ok = ChatStore.selectedChatId === seededChat(want.key)
                    && !ChatStore.loadingMessages
                    && (ChatStore.messages || []).length >= Number(want.minMessages || 1)
                break
            default:
                return "unknown expectation " + name
            }
            if (!ok) {
                // Where the transcript is, for chat expectations.
                if (name.indexOf("chat") === 0 && name !== "chatShown" && name !== "chatsListed") {
                    var list = transcript()
                    return list
                        ? name + " (" + Math.round(list.distanceFromEnd) + " px from the end, " + list.count + " rows)"
                        : name + " (transcript not shown)"
                }
                return name
            }
        }
        return ""
    }

    function beginAction(entry) {
        var step = entry.step
        UiLab.setAction(cursor)
        var t0 = UiLab.nowMs()
        var outcome = dispatch(step)
        var t1 = UiLab.nowMs()
        current = {
            index: cursor,
            phase: entry.phase,
            iteration: entry.iteration,
            step: entry.stepIndex,
            op: String(step.op),
            label: step.label ? String(step.label) : null,
            method: outcome.method,
            expectedTransition: (step.expect || ({})).sidebarSettled === true || (step.expect || ({})).genieIdle === true,
            t0: t0,
            dispatchMs: t1 - t0,
            stateAt: -1,
            ok: outcome.ok,
            error: outcome.error || null
        }
        if (!outcome.ok) {
            completeAction(null, false)
            return
        }
        stage = "state"
        checkState()
    }

    function checkState() {
        var missing = unmet(plan[cursor].step.expect || {})
        if (missing.indexOf("unknown expectation") === 0) {
            current.ok = false
            current.error = missing
            completeAction(null, false)
            return
        }
        var now = UiLab.nowMs()
        if (missing === "") {
            current.stateAt = now
            // "settle": false ends the step at its state: a reply that is
            // still streaming never lets the window go quiet, and the next
            // step (Stop) has to land while it streams.
            if (plan[cursor].step.settle === false)
                completeAction(null, false)
            else
                stage = "settle"
        } else if (now - current.t0 > actionTimeoutMs) {
            current.ok = false
            current.timedOut = true
            current.error = "timed out waiting for " + missing
            completeAction(null, false)
        }
    }

    function checkSettled() {
        var now = UiLab.nowMs()
        var last = UiLab.lastFrameMs()
        var quietSince = Math.max(last, current.stateAt)
        if (now - quietSince >= settleQuietMs) {
            completeAction(last > current.t0 ? last : null, false)
        } else if (now - current.stateAt > settleTimeoutMs) {
            // Rendering never went quiet (something keeps animating).
            completeAction(null, true)
        }
    }

    function completeAction(settledAt, settleTimedOut) {
        var end = UiLab.nowMs()
        UiLab.setAction(-1)
        var record = {
            index: current.index,
            phase: current.phase,
            iteration: current.iteration,
            step: current.step,
            op: current.op,
            label: current.label,
            method: current.method,
            expectedTransition: current.expectedTransition,
            ok: current.ok,
            error: current.error,
            timedOut: current.timedOut === true,
            startMs: current.t0 - runStart,
            endMs: end - runStart,
            dispatchMs: current.dispatchMs,
            stateMs: current.stateAt >= 0 ? current.stateAt - current.t0 : null,
            settledMs: settledAt !== null ? Math.max(settledAt, current.stateAt) - current.t0 : null,
            settleTimedOut: settleTimedOut,
            frames: UiLab.frames(current.t0, end)
        }
        // What kept the window drawing.
        if (settleTimedOut) {
            record.runningAnimations = UiLab.runningAnimations()
        }
        var list = actions
        list.push(record)
        actions = list
        save()
        cursor += 1
        current = null
        if (!record.ok && scenario.stopOnFailure !== false) {
            finishRun("failed", "action " + record.index + " (" + record.op + "): " + record.error)
            return
        }
        stage = "next"
    }

    function tick() {
        if (finished) {
            return
        }
        var now = UiLab.nowMs()
        if (now - runStart > timeoutMs) {
            finishRun("timeout", "scenario exceeded " + timeoutMs + " ms")
            return
        }
        switch (stage) {
        case "ready":
            if (ready()) {
                report.readyMs = now - runStart
                report.isolation = UiLab.isolation()
                if (!report.isolation.ok) {
                    finishRun("error", "storage is not isolated in the test profile")
                    return
                }
                stage = "next"
            } else if (now - runStart > readyTimeoutMs) {
                finishRun("timeout", "the app was not ready after " + readyTimeoutMs + " ms (" + notReadyReason() + ")")
            }
            break
        case "next":
            if (cursor >= plan.length) {
                var failures = actions.filter(function(action) { return !action.ok }).length
                finishRun(failures === 0 ? "passed" : "failed", failures ? failures + " action(s) failed" : "")
            } else {
                beginAction(plan[cursor])
            }
            break
        case "state":
            checkState()
            break
        case "settle":
            checkSettled()
            break
        }
    }

    Timer {
        id: ticker

        interval: 1
        repeat: true
        onTriggered: root.tick()
    }
}
