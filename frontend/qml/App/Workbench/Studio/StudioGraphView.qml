import QtQuick
import QtQuick.Controls
import Archivist.Services 1.0
import "../../Graph"
import "../../Icons"
import "../../Tutorials"
import "../Dock"

// The swarm on the canvas. This view only shows the Studio draft and turns
// gestures into the shared commands (Studio.apply); it keeps no copy of the
// graph. Where a card sits, the camera and the card's look are presentation
// and never change what an agent is or what would run.
Item {
    id: root

    required property var theme
    // The Immersive layout has no docked inspector: the canvas shows a
    // compact one beside the selection instead.
    readonly property bool immersive: Studio.layoutMode === "immersive"

    // A group drag in progress: every selected card follows the same offset.
    property var dragIds: []
    property real dragX: 0
    property real dragY: 0
    // A connection being drawn: from this agent to the pointer.
    property string connectFrom: ""
    property point connectTo: Qt.point(0, 0)
    property string connectTarget: ""
    // A new agent being dragged out of the palette.
    property bool placing: false
    property point placeAt: Qt.point(0, 0)
    property string notice: ""
    // Agents and relationships something just changed, for the flash.
    property var flashed: ({})

    readonly property bool layoutLocked: {
        void Docking.revision
        return Docking.isArrangementLocked()
    }
    readonly property bool hasGraph: Studio.open && Studio.nodes.count > 0

    signal inspectRequested()
    signal talkRequested(string agentId)
    signal testRequested(string target)
    signal observatoryRequested()
    signal leaveRequested()
    signal layoutRequested(string mode)
    signal saveLayoutRequested()
    signal restoreLayoutRequested()
    signal lockLayoutRequested(bool locked)

    function reference(id) {
        return "@" + id
    }

    function isSelected(id) {
        return Studio.selection.indexOf(reference(id)) >= 0
    }

    function selectedAgentIds() {
        var out = []
        for (var index = 0; index < Studio.selection.length; index += 1) {
            var id = String(Studio.selection[index]).slice(1)
            if (id.indexOf("->") < 0 && id.indexOf(".") < 0) {
                out.push(id)
            }
        }
        return out
    }

    function say(result) {
        if (result && result.ok === false) {
            root.notice = String(result.message || "That change could not be made.")
            noticeTimer.restart()
        }
        return result
    }

    function nodeAt(worldX, worldY, except) {
        var halfW = spatial.cardWidth / 2
        var halfH = spatial.cardHeight / 2
        for (var index = Studio.nodes.count - 1; index >= 0; index -= 1) {
            var node = Studio.nodes.get(index)
            if (node.id !== except && Math.abs(worldX - node.x) <= halfW && Math.abs(worldY - node.y) <= halfH) {
                return String(node.id)
            }
        }
        return ""
    }

    function addAgentAt(worldX, worldY) {
        var result = say(Studio.apply({
            op: "agent.add",
            name: "New agent",
            x: canvas.snapped(worldX),
            y: canvas.snapped(worldY)
        }))
        if (result.ok && result.touched && result.touched.length > 0) {
            Studio.select(String(result.touched[0]))
        }
        return result
    }

    function connect(from, to) {
        if (from.length === 0 || to.length === 0 || from === to) {
            return
        }
        var result = say(Studio.apply({ op: "connection.add", from: from, to: to, kind: "delegates" }))
        if (result.ok) {
            Studio.select(reference(from + "->" + to + ":delegates"))
        }
    }

    function removeSelection() {
        var commands = []
        var agents = []
        var index
        for (index = 0; index < Studio.selection.length; index += 1) {
            var id = String(Studio.selection[index]).slice(1)
            if (id.indexOf("->") < 0 && id.indexOf(".") < 0) {
                agents.push(id)
            }
        }
        for (index = 0; index < Studio.selection.length; index += 1) {
            var edge = String(Studio.selection[index]).slice(1)
            if (edge.indexOf("->") < 0) {
                continue
            }
            // An agent's relationships go with it.
            var from = edge.slice(0, edge.indexOf("->"))
            var to = edge.slice(edge.indexOf("->") + 2).split(":")[0]
            if (agents.indexOf(from) < 0 && agents.indexOf(to) < 0) {
                commands.push({ op: "connection.remove", connection: edge })
            }
        }
        for (index = 0; index < agents.length; index += 1) {
            commands.push({ op: "agent.remove", id: agents[index] })
        }
        if (commands.length > 0) {
            say(Studio.applyAll(commands, "person", -1))
        }
    }

    function graphRect(ids) {
        var minX = Infinity, minY = Infinity, maxX = -Infinity, maxY = -Infinity
        for (var index = 0; index < Studio.nodes.count; index += 1) {
            var node = Studio.nodes.get(index)
            if (ids && ids.indexOf(String(node.id)) < 0) {
                continue
            }
            minX = Math.min(minX, node.x - spatial.cardWidth / 2)
            maxX = Math.max(maxX, node.x + spatial.cardWidth / 2)
            minY = Math.min(minY, node.y - spatial.cardHeight / 2)
            maxY = Math.max(maxY, node.y + spatial.cardHeight / 2)
        }
        return minX === Infinity ? null : Qt.rect(minX, minY, maxX - minX, maxY - minY)
    }

    // True while the camera is where a whole-graph fit left it: then the
    // graph is framed again when something floating appears or goes, and
    // left alone once you have moved the camera yourself.
    property bool autoFramed: false
    property bool framing: false

    Timer {
        id: framingDone

        interval: spatial.cameraDuration + 80
        onTriggered: root.framing = false
    }

    function frame(rect, animated, whole) {
        framing = true
        framingDone.restart()
        canvas.fitRect(rect.x, rect.y, rect.width, rect.height, Math.min(56, Math.min(canvas.width, canvas.height) * 0.09), animated)
        autoFramed = whole
        rememberCamera.restart()
    }

    // Fits the selection when there is one, else the whole graph.
    function fit(animated) {
        var chosen = selectedAgentIds()
        var rect = graphRect(chosen.length > 0 ? chosen : null)
        if (rect === null) {
            canvas.centerOnOrigin()
            return
        }
        frame(rect, animated, chosen.length === 0)
    }

    // The zoom a whole-graph fit would land on, in the room now free.
    function framedZoom() {
        var rect = graphRect(null)
        if (rect === null) {
            return 1
        }
        var pad = Math.min(56, Math.min(canvas.width, canvas.height) * 0.09)
        var freeW = Math.max(120, canvas.width - canvas.insetLeft - canvas.insetRight - pad * 2)
        var freeH = Math.max(120, canvas.height - canvas.insetTop - canvas.insetBottom - pad * 2)
        return Math.min(1, freeW / Math.max(1, rect.width * spatial.unit), freeH / Math.max(1, rect.height * spatial.unit))
    }

    function fitAll(animated) {
        var rect = graphRect(null)
        if (rect !== null) {
            frame(rect, animated, true)
        }
    }

    function nudge(dx, dy) {
        var ids = selectedAgentIds()
        if (ids.length === 0) {
            return
        }
        var step = canvas.snap ? spatial.gridStep : 0.5
        var positions = {}
        for (var index = 0; index < ids.length; index += 1) {
            var node = Studio.nodes.byId(ids[index])
            positions[ids[index]] = { x: node.x + dx * step, y: node.y + dy * step }
        }
        say(Studio.apply({ op: "layout.move", positions: positions }))
    }

    function useTool(id) {
        switch (id) {
        case "select":
        case "place":
        case "connect":
        case "delete":
            Studio.tool = id
            root.connectFrom = ""
            break
        case "fit":
            fit(true)
            break
        case "origin":
            canvas.centerOnOrigin()
            rememberCamera.restart()
            break
        case "recenter":
            if (say(Studio.apply({ op: "layout.recenter" })).ok) {
                fit(true)
            }
            break
        case "arrange":
            if (say(Studio.apply({ op: "layout.arrange" })).ok) {
                fit(true)
            }
            break
        case "snap":
            Studio.apply({ op: "layout.view", snap: !Studio.snap })
            break
        case "undo":
            Studio.undo()
            break
        case "redo":
            Studio.redo()
            break
        case "zoom-in":
            canvas.zoomAbout(spatial.zoomStep, canvas.width / 2, canvas.height / 2)
            break
        case "zoom-out":
            canvas.zoomAbout(1 / spatial.zoomStep, canvas.width / 2, canvas.height / 2)
            break
        }
    }

    function restoreCamera() {
        var camera = Studio.camera
        if (camera.set === true) {
            pendingFit = false
            canvas.jumpTo(Number(camera.x), Number(camera.y), Number(camera.zoom))
        } else {
            // The panel may still be growing into place: fit once it rests.
            pendingFit = true
            settle.restart()
        }
    }

    property bool pendingFit: false

    // A framed graph stays framed when its panel changes size.
    onWidthChanged: if (pendingFit || autoFramed) settle.restart()
    onHeightChanged: if (pendingFit || autoFramed) settle.restart()

    Timer {
        id: settle

        interval: 240
        onTriggered: {
            if (root.pendingFit && root.width > 40 && root.height > 40) {
                root.pendingFit = false
                root.fitAll(false)
                if (!root.autoFramed) {
                    root.fit(false)
                }
            } else if (root.autoFramed && !canvas.panning) {
                root.fitAll(true)
            }
        }
    }

    SpatialTokens {
        id: spatial

        theme: root.theme
    }

    Timer {
        id: noticeTimer

        interval: 4200
        onTriggered: root.notice = ""
    }

    // The camera is remembered with the draft, a moment after it settles.
    Timer {
        id: rememberCamera

        interval: 420
        onTriggered: {
            if (Studio.open) {
                Studio.apply({ op: "layout.view", camera: { x: canvas.cameraX, y: canvas.cameraY, zoom: canvas.zoom } })
            }
        }
    }

    Timer {
        id: flashTimer

        interval: 900
        onTriggered: root.flashed = ({})
    }

    Connections {
        target: Studio

        function onDraftChanged() {
            root.connectFrom = ""
            root.dragIds = []
            Qt.callLater(root.restoreCamera)
        }

        // Changes made elsewhere (the conversation, the YAML, the
        // inspector) flash on the canvas so it is clear what they touched.
        function onTouched(references, origin) {
            var next = {}
            for (var index = 0; index < references.length; index += 1) {
                var id = String(references[index]).replace(/^@/, "").split(".")[0]
                next[id] = true
            }
            root.flashed = next
            flashTimer.restart()
            // The conversation laid the team out again: show all of it.
            if (origin === "assistant") {
                Qt.callLater(root.fitAll, true)
            }
        }
    }

    Component.onCompleted: Qt.callLater(root.restoreCamera)

    GraphViewport {
        id: canvas

        anchors.fill: parent
        tokens: spatial
        snap: Studio.snap
        bounds: Qt.rect(Number(Studio.bounds.x || -100), Number(Studio.bounds.y || -100), Number(Studio.bounds.width || 200), Number(Studio.bounds.height || 200))
        boxSelect: Studio.tool === "select"
        interactive: Studio.open
        // What floats over the canvas; fitting keeps the graph clear of it.
        insetLeft: palette.visible ? palette.x + palette.width : 0
        insetTop: header.visible ? header.y + header.height : 0
        insetRight: floating.shown ? root.width - floating.x : 0
        insetBottom: root.theme.px(8)

        onCameraMoved: {
            if (!root.framing) {
                root.autoFramed = false
            }
            rememberCamera.restart()
        }
        onPanningChanged: {
            if (panning) {
                root.autoFramed = false
            } else {
                rememberCamera.restart()
            }
        }

        onEmptyClicked: function(worldX, worldY, modifiers) {
            if (Studio.tool === "place") {
                root.addAgentAt(worldX, worldY)
                return
            }
            if (root.connectFrom.length > 0) {
                root.connectFrom = ""
                return
            }
            if (!(modifiers & (Qt.ShiftModifier | Qt.ControlModifier | Qt.MetaModifier))) {
                Studio.clearSelection()
            }
        }
        onEmptyDoubleClicked: function(worldX, worldY) {
            if (Studio.tool === "select") {
                root.addAgentAt(worldX, worldY)
            }
        }
        onBoxSelected: function(worldRect, additive) {
            var found = []
            for (var index = 0; index < Studio.nodes.count; index += 1) {
                var node = Studio.nodes.get(index)
                if (node.x + spatial.cardWidth / 2 >= worldRect.x && node.x - spatial.cardWidth / 2 <= worldRect.x + worldRect.width
                        && node.y + spatial.cardHeight / 2 >= worldRect.y && node.y - spatial.cardHeight / 2 <= worldRect.y + worldRect.height) {
                    found.push(root.reference(node.id))
                }
            }
            Studio.selectMany(found, additive)
        }
        onKeyPressed: function(event) {
            var command = (event.modifiers & (Qt.ControlModifier | Qt.MetaModifier)) !== 0
            event.accepted = true
            if (event.key === Qt.Key_Escape) {
                if (root.connectFrom.length > 0) {
                    root.connectFrom = ""
                } else if (Studio.tool !== "select") {
                    Studio.tool = "select"
                } else {
                    Studio.clearSelection()
                }
            } else if (event.key === Qt.Key_Delete || event.key === Qt.Key_Backspace) {
                root.removeSelection()
            } else if (command && event.key === Qt.Key_Z) {
                if (event.modifiers & Qt.ShiftModifier) {
                    Studio.redo()
                } else {
                    Studio.undo()
                }
            } else if (command && event.key === Qt.Key_Y) {
                Studio.redo()
            } else if (command && event.key === Qt.Key_A) {
                var all = []
                for (var index = 0; index < Studio.nodes.count; index += 1) {
                    all.push(root.reference(Studio.nodes.get(index).id))
                }
                Studio.selectMany(all, false)
            } else if (command) {
                event.accepted = false
            } else if (event.key === Qt.Key_V) {
                root.useTool("select")
            } else if (event.key === Qt.Key_A) {
                root.useTool("place")
            } else if (event.key === Qt.Key_C) {
                root.useTool("connect")
            } else if (event.key === Qt.Key_X) {
                root.useTool("delete")
            } else if (event.key === Qt.Key_F) {
                root.fit(true)
            } else if (event.key === Qt.Key_0) {
                root.useTool("origin")
            } else if (event.key === Qt.Key_G) {
                root.useTool("snap")
            } else if (event.key === Qt.Key_Plus || event.key === Qt.Key_Equal) {
                root.useTool("zoom-in")
            } else if (event.key === Qt.Key_Minus) {
                root.useTool("zoom-out")
            } else if (event.key === Qt.Key_Left) {
                root.nudge(-1, 0)
            } else if (event.key === Qt.Key_Right) {
                root.nudge(1, 0)
            } else if (event.key === Qt.Key_Up) {
                root.nudge(0, -1)
            } else if (event.key === Qt.Key_Down) {
                root.nudge(0, 1)
            } else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                root.inspectRequested()
            } else {
                event.accepted = false
            }
        }

        edges: [
            Repeater {
                model: Studio.edges

                delegate: GraphEdge {
                    id: edge

                    required property string itemId
                    required property var item

                    readonly property var a: { Studio.revision; return Studio.nodes.byId(String(item.from)) }
                    readonly property var b: { Studio.revision; return Studio.nodes.byId(String(item.to)) }
                    readonly property bool aDragged: root.dragIds.indexOf(String(item.from)) >= 0
                    readonly property bool bDragged: root.dragIds.indexOf(String(item.to)) >= 0
                    readonly property bool sketch: item.executable !== true

                    viewport: canvas
                    tokens: spatial
                    edgeId: itemId
                    fromX: Number(a.x || 0) + (aDragged ? root.dragX : 0)
                    fromY: Number(a.y || 0) + (aDragged ? root.dragY : 0)
                    toX: Number(b.x || 0) + (bDragged ? root.dragX : 0)
                    toY: Number(b.y || 0) + (bDragged ? root.dragY : 0)
                    fromWidth: spatial.cardWidth
                    fromHeight: spatial.cardHeight
                    toWidth: spatial.cardWidth
                    toHeight: spatial.cardHeight
                    // A review runs back along the delegation it checks:
                    // give it its own lane so the two never overlap.
                    lane: item.kind === "reviews" ? 1 : item.kind === "informs" ? -1 : 0
                    color: String(item.severity || "") === "error" ? spatial.invalid
                        : sketch ? spatial.sketch : spatial.relationshipColor(String(item.kind))
                    dashed: sketch || item.kind === "informs"
                    selected: root.isSelected(itemId)
                    dimmed: root.connectFrom.length > 0
                    // Only a real run moves anything along a line.
                    pulsing: Studio.traffic[itemId] === true
                    label: sketch ? "note only" : item.kind === "delegates" ? "gives work to" : String(item.kind)

                    onClicked: function(modifiers) {
                        canvas.forceActiveFocus()
                        if (Studio.tool === "delete") {
                            root.say(Studio.apply({ op: "connection.remove", connection: itemId }))
                            return
                        }
                        Studio.select(root.reference(itemId), (modifiers & (Qt.ShiftModifier | Qt.ControlModifier | Qt.MetaModifier)) !== 0)
                    }
                    onDoubleClicked: root.inspectRequested()
                }
            },
            // The line being drawn.
            GraphEdge {
                readonly property var a: { Studio.revision; return Studio.nodes.byId(root.connectFrom) }

                visible: root.connectFrom.length > 0
                viewport: canvas
                tokens: spatial
                interactive: false
                loose: root.connectTarget.length === 0
                fromX: Number(a.x || 0)
                fromY: Number(a.y || 0)
                toX: root.connectTarget.length > 0 ? Number(Studio.nodes.byId(root.connectTarget).x || 0) : root.connectTo.x
                toY: root.connectTarget.length > 0 ? Number(Studio.nodes.byId(root.connectTarget).y || 0) : root.connectTo.y
                fromWidth: spatial.cardWidth
                fromHeight: spatial.cardHeight
                toWidth: spatial.cardWidth
                toHeight: spatial.cardHeight
                color: spatial.selected
            }
        ]

        Repeater {
            model: Studio.nodes

            delegate: GraphNode {
                id: node

                required property string itemId
                required property var item

                readonly property bool grouped: root.dragIds.indexOf(itemId) >= 0

                viewport: canvas
                nodeId: itemId
                worldX: Number(item.x || 0)
                worldY: Number(item.y || 0)
                offsetX: grouped ? root.dragX : 0
                offsetY: grouped ? root.dragY : 0
                width: spatial.cardWidth * spatial.unit
                height: spatial.cardHeight * spatial.unit
                selected: root.isSelected(itemId)
                draggable: Studio.tool === "select"
                passive: Studio.tool === "connect"

                onPressedAt: function(worldX, worldY, modifiers) {
                    if (Studio.tool !== "select") {
                        return
                    }
                    var additive = (modifiers & (Qt.ShiftModifier | Qt.ControlModifier | Qt.MetaModifier)) !== 0
                    // Pressing an unselected card selects it, so a drag
                    // moves what is under the hand.
                    if (!node.selected && !additive) {
                        Studio.select(root.reference(itemId), false)
                    }
                }
                onClicked: function(modifiers) {
                    var additive = (modifiers & (Qt.ShiftModifier | Qt.ControlModifier | Qt.MetaModifier)) !== 0
                    if (Studio.tool === "delete") {
                        root.say(Studio.apply({ op: "agent.remove", id: itemId }))
                    } else if (Studio.tool === "connect" || root.connectFrom.length > 0) {
                        if (root.connectFrom.length === 0) {
                            root.connectFrom = itemId
                            root.connectTo = Qt.point(node.worldX, node.worldY)
                        } else {
                            root.connect(root.connectFrom, itemId)
                            root.connectFrom = ""
                        }
                    } else if (additive) {
                        Studio.select(root.reference(itemId), true)
                    } else {
                        Studio.select(root.reference(itemId), false)
                    }
                }
                onDoubleClicked: {
                    if (Studio.tool === "select") {
                        root.inspectRequested()
                    }
                }
                onDragStarted: {
                    if (Studio.tool === "connect") {
                        root.connectFrom = itemId
                        return
                    }
                    var ids = root.selectedAgentIds()
                    root.dragX = 0
                    root.dragY = 0
                    root.dragIds = ids.indexOf(itemId) >= 0 ? ids : [itemId]
                }
                onDragMoved: function(deltaX, deltaY) {
                    if (Studio.tool === "connect") {
                        root.connectTo = Qt.point(node.worldX + deltaX, node.worldY + deltaY)
                        root.connectTarget = root.nodeAt(root.connectTo.x, root.connectTo.y, root.connectFrom)
                        return
                    }
                    // The pressed card lands on the grid; the rest keep
                    // their places relative to it.
                    root.dragX = canvas.snapped(node.worldX + deltaX) - node.worldX
                    root.dragY = canvas.snapped(node.worldY + deltaY) - node.worldY
                }
                onDragEnded: function(cancelled) {
                    if (Studio.tool === "connect") {
                        if (!cancelled && root.connectTarget.length > 0) {
                            root.connect(root.connectFrom, root.connectTarget)
                        }
                        root.connectFrom = ""
                        root.connectTarget = ""
                        return
                    }
                    var ids = root.dragIds
                    var dx = root.dragX
                    var dy = root.dragY
                    if (!cancelled && (dx !== 0 || dy !== 0)) {
                        var positions = {}
                        for (var index = 0; index < ids.length; index += 1) {
                            var moved = Studio.nodes.byId(ids[index])
                            positions[ids[index]] = { x: Number(moved.x) + dx, y: Number(moved.y) + dy }
                        }
                        root.say(Studio.apply({ op: "layout.move", positions: positions }))
                    }
                    root.dragIds = []
                    root.dragX = 0
                    root.dragY = 0
                }

                AgentCard {
                    theme: root.theme
                    tokens: spatial
                    agent: node.item
                    selected: node.selected
                    hovered: node.hovered
                    pressed: node.pressed
                    dragging: node.grouped
                    pointerX: node.pointerX
                    pointerY: node.pointerY
                    activity: String(Studio.activity[node.itemId] || "")
                    showLead: Studio.agentCount > 1
                    targeted: root.connectTarget === node.itemId
                        || (root.connectFrom.length > 0 && root.connectFrom !== node.itemId && node.hovered)
                    dimmed: root.connectFrom.length > 0 && root.connectFrom !== node.itemId && !targeted
                    touched: root.flashed[node.itemId] === true
                }

                // Drag from here to another agent to connect them.
                GraphPort {
                    x: node.width - width / 2 - 1
                    y: (node.height - height) / 2
                    viewport: canvas
                    color: spatial.delegates
                    shown: Studio.tool === "select" && (node.hovered || node.selected) && root.dragIds.length === 0
                    toolTip: "Drag to another agent to connect"

                    onDragStarted: {
                        root.connectFrom = node.itemId
                        root.connectTarget = ""
                    }
                    onDragMoved: function(viewX, viewY) {
                        root.connectTo = canvas.toWorld(viewX, viewY)
                        root.connectTarget = root.nodeAt(root.connectTo.x, root.connectTo.y, root.connectFrom)
                    }
                    onDragEnded: function(viewX, viewY, cancelled) {
                        if (!cancelled && root.connectTarget.length > 0) {
                            root.connect(root.connectFrom, root.connectTarget)
                        }
                        root.connectFrom = ""
                        root.connectTarget = ""
                    }
                }
            }
        }

        // The agent being dragged out of the palette.
        GraphNode {
            visible: root.placing
            viewport: canvas
            worldX: canvas.snapped(root.placeAt.x)
            worldY: canvas.snapped(root.placeAt.y)
            width: spatial.cardWidth * spatial.unit
            height: spatial.cardHeight * spatial.unit
            draggable: false
            enabled: false
            opacity: 0.7
            z: 40

            AgentCard {
                theme: root.theme
                tokens: spatial
                agent: ({ id: "new", name: "New agent", role: "Drop to place" })
                dragging: true
            }
        }
    }

    // In the connect tool the line follows the pointer between clicks.
    Connections {
        target: canvas
        enabled: Studio.tool === "connect" && root.connectFrom.length > 0

        function onPointerChanged() {
            root.connectTo = canvas.pointer
            root.connectTarget = root.nodeAt(canvas.pointer.x, canvas.pointer.y, root.connectFrom)
        }
    }

    // ---- the tools ---------------------------------------------------------
    GraphToolPalette {
        id: palette

        x: root.theme.px(12)
        y: root.theme.px(12)
        theme: root.theme
        tokens: spatial
        visible: Studio.open
        groups: [
            [
                { id: "select", icon: "cursor", tip: "Select and move", shortcut: "V", checked: Studio.tool === "select" },
                { id: "place", icon: "agent", tip: "Add an agent: click the canvas, or drag this onto it", shortcut: "A", checked: Studio.tool === "place", draggable: true },
                { id: "connect", icon: "connect", tip: "Connect two agents", shortcut: "C", checked: Studio.tool === "connect" },
                { id: "delete", icon: "trash", tip: "Remove what you click", shortcut: "X", checked: Studio.tool === "delete" }
            ],
            [
                { id: "fit", icon: "fit", tip: Studio.selection.length > 0 ? "Show the selection" : "Show everything", shortcut: "F", enabled: root.hasGraph },
                { id: "origin", icon: "origin", tip: "Centre the view", shortcut: "0" },
                { id: "recenter", icon: "recenter", tip: "Move everything to the middle of the grid", enabled: root.hasGraph },
                { id: "arrange", icon: "graph", tip: "Tidy up", enabled: root.hasGraph }
            ],
            [
                { id: "snap", icon: "magnet", tip: Studio.snap ? "Snapping to the grid" : "Moving freely", shortcut: "G", checked: Studio.snap }
            ],
            [
                { id: "undo", icon: "undo", tip: Studio.canUndo ? "Undo " + Studio.undoText : "Nothing to undo", enabled: Studio.canUndo },
                { id: "redo", icon: "redo", tip: Studio.canRedo ? "Redo " + Studio.redoText : "Nothing to redo", enabled: Studio.canRedo }
            ]
        ]

        onTriggered: function(toolId) {
            canvas.forceActiveFocus()
            root.useTool(toolId)
        }
        onDragStarted: function(toolId) {
            root.placing = toolId === "place"
        }
        onDragMoved: function(toolId, sceneX, sceneY) {
            if (root.placing) {
                var at = canvas.mapFromItem(null, sceneX, sceneY)
                root.placeAt = canvas.toWorld(at.x, at.y)
            }
        }
        onDragEnded: function(toolId, sceneX, sceneY, cancelled) {
            if (!root.placing) {
                return
            }
            root.placing = false
            var at = canvas.mapFromItem(null, sceneX, sceneY)
            var overPalette = at.x >= palette.x && at.x <= palette.x + palette.width && at.y >= palette.y && at.y <= palette.y + palette.height
            if (!cancelled && !overPalette && at.x >= 0 && at.y >= 0 && at.x <= canvas.width && at.y <= canvas.height) {
                var world = canvas.toWorld(at.x, at.y)
                root.addAgentAt(world.x, world.y)
            }
        }
    }

    // ---- where you are ------------------------------------------------------
    Rectangle {
        id: readout

        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.margins: root.theme.px(12)
        visible: Studio.open
        width: readoutRow.implicitWidth + root.theme.px(16)
        height: root.theme.px(24)
        radius: height / 2
        color: Qt.rgba(spatial.glassBottom.r, spatial.glassBottom.g, spatial.glassBottom.b, 0.88)
        border.width: 1
        border.color: spatial.glassBorder

        Row {
            id: readoutRow

            anchors.centerIn: parent
            spacing: root.theme.px(8)

            Text {
                text: Math.round(canvas.zoom * 100) + "%"
                color: root.theme.mutedText
                font.family: root.theme.monospaceFontFamily
                font.pixelSize: root.theme.typeMicro
            }
            Text {
                visible: canvas.pointerInside
                text: canvas.snapped(canvas.pointer.x).toFixed(1) + ", " + canvas.snapped(canvas.pointer.y).toFixed(1)
                color: Qt.rgba(root.theme.mutedText.r, root.theme.mutedText.g, root.theme.mutedText.b, 0.7)
                font.family: root.theme.monospaceFontFamily
                font.pixelSize: root.theme.typeMicro
            }
        }
    }

    // What the current tool expects next, said once and quietly.
    Rectangle {
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: root.theme.px(12)
        visible: hintText.text.length > 0
        width: hintText.implicitWidth + root.theme.px(22)
        height: root.theme.px(26)
        radius: height / 2
        color: root.notice.length > 0 ? Qt.rgba(0.2, 0.11, 0.1, 0.94) : Qt.rgba(spatial.glassBottom.r, spatial.glassBottom.g, spatial.glassBottom.b, 0.9)
        border.width: 1
        border.color: root.notice.length > 0 ? Qt.rgba(spatial.invalid.r, spatial.invalid.g, spatial.invalid.b, 0.6) : spatial.glassBorder

        Text {
            id: hintText

            anchors.centerIn: parent
            text: root.notice.length > 0 ? root.notice
                : !Studio.open ? ""
                : root.connectFrom.length > 0 ? "Choose the agent this one hands work to. Esc cancels."
                : Studio.tool === "connect" ? "Click an agent, then the agent it hands work to."
                : Studio.tool === "place" ? "Click the canvas to add an agent."
                : Studio.tool === "delete" ? "Click an agent or a line to remove it."
                : ""
            color: root.notice.length > 0 ? "#e8c1bc" : root.theme.mutedText
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.textCaptionSize
        }
    }

    // ---- the draft, and the way around the Studio ---------------------------
    Rectangle {
        id: header

        anchors.top: parent.top
        anchors.topMargin: root.theme.px(12)
        anchors.horizontalCenter: parent.horizontalCenter
        visible: Studio.open
        width: Math.min(headerRow.implicitWidth + root.theme.px(14), root.width - palette.width * 2 - root.theme.px(56))
        height: root.theme.px(34)
        radius: root.theme.radiusMedium
        gradient: Gradient {
            GradientStop { position: 0; color: Qt.rgba(spatial.glassTop.r, spatial.glassTop.g, spatial.glassTop.b, 0.95) }
            GradientStop { position: 1; color: Qt.rgba(spatial.glassBottom.r, spatial.glassBottom.g, spatial.glassBottom.b, 0.95) }
        }
        border.width: 1
        border.color: spatial.glassBorder
        clip: true

        Rectangle {
            x: parent.radius
            y: 1
            width: parent.width - parent.radius * 2
            height: 1
            color: Qt.rgba(1, 1, 1, spatial.bevelLightOpacity)
        }

        Row {
            id: headerRow

            x: root.theme.px(7)
            anchors.verticalCenter: parent.verticalCenter
            spacing: root.theme.px(4)

            StudioButton {
                theme: root.theme
                iconName: "chevron-down"
                label: Studio.title
                tip: "Open another, or start a new one"
                onClicked: start.shown = !start.shown
            }

            Rectangle {
                anchors.verticalCenter: parent.verticalCenter
                width: stateLabel.implicitWidth + root.theme.px(14)
                height: root.theme.px(18)
                radius: height / 2
                color: Qt.rgba(stateLabel.color.r, stateLabel.color.g, stateLabel.color.b, 0.13)
                border.width: 1
                border.color: Qt.rgba(stateLabel.color.r, stateLabel.color.g, stateLabel.color.b, 0.45)

                Text {
                    id: stateLabel

                    anchors.centerIn: parent
                    text: Studio.activeRunCount > 0 ? "Running" : Studio.executable ? "Ready to test" : "Needs a fix"
                    color: Studio.activeRunCount > 0 ? spatial.active : Studio.executable ? root.theme.success : root.theme.warning
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeMicro
                    font.weight: root.theme.textWeightEmphasis
                }

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        Studio.clearSelection()
                        root.inspectRequested()
                    }
                }
            }

            Text {
                anchors.verticalCenter: parent.verticalCenter
                visible: Studio.savedVersion > 0
                leftPadding: root.theme.px(4)
                rightPadding: root.theme.px(4)
                text: Studio.savedVersion > 0 ? "v" + Studio.savedVersion + (Studio.dirty ? " · edited" : "") : ""
                color: root.theme.mutedText
                font.family: root.theme.monospaceFontFamily
                font.pixelSize: root.theme.typeMicro
            }

            Rectangle {
                anchors.verticalCenter: parent.verticalCenter
                width: 1
                height: root.theme.px(16)
                color: spatial.glassBorder
            }

            StudioButton {
                id: layoutButton

                theme: root.theme
                iconName: root.immersive ? "immersive" : "workbench"
                label: "Layout"
                checked: layoutMenu.visible
                tip: layoutMenu.visible ? "" : "Arrange, lock, save or restore the Studio"
                onClicked: layoutMenu.visible ? layoutMenu.close() : layoutMenu.open()

                TutorialTarget { targetId: "studio.layout" }

                DockMenu {
                    id: layoutMenu

                    // Right edges line up, so it never leaves the window.
                    x: layoutButton.width - width
                    y: layoutButton.height + root.theme.px(6)
                    theme: root.theme

                    DockMenuItem {
                        theme: root.theme
                        text: "Canvas and details"
                        checkable: true
                        checked: !root.immersive
                        onTriggered: root.layoutRequested("workbench")
                    }
                    DockMenuItem {
                        theme: root.theme
                        text: "Large canvas"
                        checkable: true
                        checked: root.immersive
                        onTriggered: root.layoutRequested("immersive")
                    }
                    DockMenuSeparator { theme: root.theme }
                    DockMenuItem {
                        theme: root.theme
                        text: root.layoutLocked ? "Unlock layout" : "Lock layout"
                        onTriggered: root.lockLayoutRequested(!root.layoutLocked)
                    }
                    DockMenuItem {
                        theme: root.theme
                        text: "Save as my layout"
                        onTriggered: root.saveLayoutRequested()
                    }
                    DockMenuItem {
                        theme: root.theme
                        text: "Restore original layout"
                        onTriggered: root.restoreLayoutRequested()
                    }
                }
            }
            StudioButton {
                theme: root.theme
                iconName: "play"
                tip: "Test"
                onClicked: root.testRequested("")

                TutorialTarget { targetId: "studio.test" }
            }
            StudioButton {
                theme: root.theme
                iconName: "close"
                tip: "Leave the Studio and put the workspace back"
                onClicked: root.leaveRequested()

                TutorialTarget { targetId: "studio.leave" }
            }
        }
    }

    // What the last change was and who made it, shown briefly.
    Rectangle {
        id: changeNote

        property string shown: ""

        anchors.top: header.bottom
        anchors.topMargin: root.theme.px(6)
        anchors.horizontalCenter: parent.horizontalCenter
        width: Math.min(changeText.implicitWidth + root.theme.px(20), root.width - root.theme.px(120))
        height: root.theme.px(22)
        radius: height / 2
        color: Qt.rgba(spatial.glassBottom.r, spatial.glassBottom.g, spatial.glassBottom.b, 0.9)
        border.width: 1
        border.color: spatial.glassBorder
        opacity: 0
        visible: opacity > 0.01

        Text {
            id: changeText

            anchors.centerIn: parent
            width: Math.min(implicitWidth, parent.width - root.theme.px(16))
            elide: Text.ElideRight
            text: changeNote.shown
            color: root.theme.mutedText
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.typeEyebrow
        }

        SequentialAnimation {
            id: changeFade

            NumberAnimation { target: changeNote; property: "opacity"; to: 1; duration: 140 }
            PauseAnimation { duration: 2600 }
            NumberAnimation { target: changeNote; property: "opacity"; to: 0; duration: 500 }
        }

        Connections {
            target: Studio

            function onLastChangeChanged() {
                var change = Studio.lastChange
                var origin = String(change.origin || "")
                // Your own edits on the canvas need no announcement.
                if (String(change.summary || "").length === 0 || origin === "person") {
                    return
                }
                changeNote.shown = (origin === "assistant" ? "Designer: " : origin === "yaml" ? "From the YAML: " : "") + String(change.summary)
                changeFade.restart()
            }
        }
    }

    // ---- the Immersive layout's inspector: beside the selection -------------
    Rectangle {
        id: floating

        readonly property bool wanted: root.immersive && Studio.open && Studio.selection.length === 1 && root.dragIds.length === 0
        property bool dismissed: false
        readonly property bool shown: wanted && !dismissed

        // The card it describes is never left underneath it.
        onShownChanged: {
            if (shown || root.autoFramed) {
                revealSelection.restart()
            }
        }

        Timer {
            id: revealSelection

            interval: 30
            onTriggered: {
                if (root.autoFramed && root.framedZoom() >= 0.34) {
                    root.fitAll(true)
                    return
                }
                if (!floating.shown) {
                    return
                }
                var room = root.theme.px(20)
                var ids = root.selectedAgentIds()
                var rect = ids.length > 0 ? root.graphRect(ids) : null
                // The whole graph when it fits beside the panel, else the
                // card being inspected.
                var all = root.graphRect(null)
                var ppu = canvas.pixelsPerUnit
                if (all !== null
                        && all.width * ppu <= canvas.width - canvas.insetLeft - canvas.insetRight - room * 2
                        && all.height * ppu <= canvas.height - canvas.insetTop - canvas.insetBottom - room * 2) {
                    rect = all
                }
                if (rect !== null) {
                    canvas.reveal(rect.x, rect.y, rect.width, rect.height, room)
                }
            }
        }

        anchors.top: parent.top
        anchors.right: parent.right
        anchors.margins: root.theme.px(12)
        anchors.topMargin: root.theme.px(54)
        // Clear of the shelf handle on the window's edge.
        anchors.rightMargin: root.theme.px(38)
        width: Math.min(root.theme.px(340), root.width * 0.44)
        // As tall as what it shows, up to the room above the readout.
        height: Math.max(root.theme.px(120), Math.min(readout.y - y - root.theme.px(12),
            (floatingLoader.item ? floatingLoader.item.pageHeight : root.theme.px(300)) + root.theme.px(28)))
        visible: opacity > 0.01
        opacity: shown ? 1 : 0
        radius: root.theme.radiusLarge
        color: Qt.rgba(spatial.glassBottom.r, spatial.glassBottom.g, spatial.glassBottom.b, 0.97)
        border.width: 1
        border.color: spatial.glassBorder

        Behavior on opacity { NumberAnimation { duration: root.theme.motionFast } }

        Connections {
            target: Studio

            function onSelectionChanged() {
                floating.dismissed = false
            }
        }

        // Presses on the panel never reach the canvas under it.
        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.AllButtons
            onWheel: function(wheel) { wheel.accepted = true }
        }

        Loader {
            id: floatingLoader

            anchors.fill: parent
            anchors.margins: 1
            anchors.topMargin: root.theme.px(26)
            active: floating.wanted

            sourceComponent: StudioInspector {
                theme: root.theme
                compact: true
                onTalkRequested: function(agentId) { root.talkRequested(agentId) }
            }
        }

        Text {
            x: root.theme.px(13)
            y: root.theme.px(9)
            text: "SELECTION"
            color: root.theme.mutedText
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.typeEyebrow
            font.letterSpacing: 0.8
        }

        StudioButton {
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: root.theme.px(4)
            theme: root.theme
            width: root.theme.px(22)
            height: root.theme.px(22)
            iconName: "close"
            tip: "Hide"
            onClicked: floating.dismissed = true
            z: 2
        }
    }

    // ---- no draft open, or choosing another ---------------------------------
    StudioStart {
        id: start

        property bool shown: false

        anchors.fill: parent
        theme: root.theme
        tokens: spatial
        visible: !Studio.open || shown
        dismissible: Studio.open
        onDismissed: shown = false
        onChosen: shown = false
        onLeaveRequested: root.leaveRequested()
    }

    // ---- nothing here yet ---------------------------------------------------
    Column {
        anchors.centerIn: parent
        visible: Studio.open && Studio.nodes.count === 0 && !root.placing
        spacing: root.theme.px(8)

        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: "Add your first agent"
            color: root.theme.appText
            font.family: root.theme.titleFontFamily
            font.pixelSize: root.theme.typeTitle
        }
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            horizontalAlignment: Text.AlignHCenter
            width: Math.min(root.width - 80, root.theme.px(360))
            wrapMode: Text.WordWrap
            lineHeight: root.theme.textLineHeightCompact
            text: "Double-click anywhere, or tell the chat what you want."
            color: root.theme.mutedText
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.textCaptionSize
        }
    }
}
