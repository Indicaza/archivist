import QtQuick

// A pannable, zoomable 2.5D canvas. It knows about space (the camera, the
// grid, world and view coordinates, box selection) and nothing about what
// sits in it: nodes go in the default slot, lines in `edges`, and anything
// pinned to the view (palettes, popovers) in `overlay`.
//
// World coordinates are in grid units, y down; a node at world (x, y) is
// placed at (x * unit, y * unit) inside the world layer, which the camera
// moves and scales.
//
//   wheel / pinch          zoom about the pointer
//   two-finger scroll      pan
//   middle or right drag   pan (also Space + drag)
//   drag on empty space    box selection (when `boxSelect`)
//   click on empty space   emptyClicked
FocusScope {
    id: root

    required property var tokens

    // ---- camera (world units at the centre of the view) -----------------
    property real cameraX: 0
    property real cameraY: 0
    property real zoom: 1
    // The canvas. The camera's centre stays inside it.
    property rect bounds: Qt.rect(-100, -100, 200, 200)
    property bool snap: true
    // Drag on empty space selects; off for tools that use the drag.
    property bool boxSelect: true
    property bool interactive: true

    readonly property real unit: tokens.unit
    readonly property real pixelsPerUnit: unit * zoom
    readonly property bool panning: pan.active
    readonly property bool boxing: box.active
    // The live selection rectangle in world units (width 0 when idle).
    readonly property rect boxRect: box.worldRect
    // Where the pointer is, in world units, while it is over the canvas.
    readonly property point pointer: toWorld(hover.point.position.x, hover.point.position.y)
    readonly property bool pointerInside: hover.hovered

    default property alias nodes: nodeLayer.data
    property alias edges: edgeLayer.data
    property alias overlay: overlayLayer.data
    readonly property Item world: worldLayer

    signal emptyClicked(real worldX, real worldY, int modifiers)
    signal emptyDoubleClicked(real worldX, real worldY)
    signal boxSelected(rect worldRect, bool additive)
    signal cameraMoved()
    signal keyPressed(var event)

    function toWorld(viewX, viewY) {
        return Qt.point(cameraX + (viewX - width / 2) / pixelsPerUnit, cameraY + (viewY - height / 2) / pixelsPerUnit)
    }

    function toView(worldX, worldY) {
        return Qt.point(width / 2 + (worldX - cameraX) * pixelsPerUnit, height / 2 + (worldY - cameraY) * pixelsPerUnit)
    }

    function snapped(value) {
        return snap ? Math.round(value / tokens.gridStep) * tokens.gridStep : Math.round(value * 100) / 100
    }

    function clampZoom(value) {
        return Math.max(tokens.minZoom, Math.min(tokens.maxZoom, value))
    }

    function clampX(value) {
        return Math.max(bounds.x, Math.min(bounds.x + bounds.width, value))
    }

    function clampY(value) {
        return Math.max(bounds.y, Math.min(bounds.y + bounds.height, value))
    }

    function stopFlight() {
        flight.stop()
    }

    // Zoom so the world point under (viewX, viewY) stays under it.
    function zoomAbout(factor, viewX, viewY) {
        stopFlight()
        var before = toWorld(viewX, viewY)
        zoom = clampZoom(zoom * factor)
        cameraX = clampX(before.x - (viewX - width / 2) / pixelsPerUnit)
        cameraY = clampY(before.y - (viewY - height / 2) / pixelsPerUnit)
        cameraMoved()
    }

    function flyTo(worldX, worldY, targetZoom) {
        flight.stop()
        flightX.to = clampX(worldX)
        flightY.to = clampY(worldY)
        flightZoom.to = clampZoom(targetZoom > 0 ? targetZoom : zoom)
        flight.start()
    }

    function jumpTo(worldX, worldY, targetZoom) {
        flight.stop()
        zoom = clampZoom(targetZoom > 0 ? targetZoom : zoom)
        cameraX = clampX(worldX)
        cameraY = clampY(worldY)
    }

    // Pixels of the view covered by something floating over it (a palette,
    // a header, an inspector). Fitting keeps clear of them.
    property real insetLeft: 0
    property real insetTop: 0
    property real insetRight: 0
    property real insetBottom: 0

    // Shows a world rectangle with room around it (padding in px), inside
    // the part of the view the insets leave free.
    function fitRect(x, y, w, h, padding, animated) {
        var pad = padding === undefined ? 72 : padding
        var freeW = Math.max(160, width - insetLeft - insetRight)
        var freeH = Math.max(160, height - insetTop - insetBottom)
        var availableW = Math.max(120, freeW - pad * 2)
        var availableH = Math.max(120, freeH - pad * 2)
        var target = Math.min(availableW / Math.max(1, w * unit), availableH / Math.max(1, h * unit))
        // Fitting never zooms in past 1:1; a single card stays card-sized.
        target = clampZoom(Math.min(1, target))
        // The rectangle's centre lands in the middle of the free area.
        var shiftX = ((insetLeft + freeW / 2) - width / 2) / (unit * target)
        var shiftY = ((insetTop + freeH / 2) - height / 2) / (unit * target)
        if (animated === false) {
            jumpTo(x + w / 2 - shiftX, y + h / 2 - shiftY, target)
        } else {
            flyTo(x + w / 2 - shiftX, y + h / 2 - shiftY, target)
        }
    }

    // Pans just enough to bring a world rectangle into the free area.
    function reveal(x, y, w, h, margin) {
        var room = margin === undefined ? 16 : margin
        var ppu = pixelsPerUnit
        var left = width / 2 + (x - cameraX) * ppu
        var top = height / 2 + (y - cameraY) * ppu
        var right = left + w * ppu
        var bottom = top + h * ppu
        var dx = 0
        var dy = 0
        if (right > width - insetRight - room) {
            dx = right - (width - insetRight - room)
        }
        if (left - dx < insetLeft + room) {
            dx = left - (insetLeft + room)
        }
        if (bottom > height - insetBottom - room) {
            dy = bottom - (height - insetBottom - room)
        }
        if (top - dy < insetTop + room) {
            dy = top - (insetTop + room)
        }
        if (Math.abs(dx) > 0.5 || Math.abs(dy) > 0.5) {
            flyTo(cameraX + dx / ppu, cameraY + dy / ppu, zoom)
        }
    }

    function centerOnOrigin() {
        flyTo(0, 0, zoom)
    }

    clip: true
    activeFocusOnTab: true

    Keys.onPressed: function(event) { root.keyPressed(event) }

    ParallelAnimation {
        id: flight

        onFinished: root.cameraMoved()
        NumberAnimation { id: flightX; target: root; property: "cameraX"; duration: root.tokens.cameraDuration; easing.type: Easing.OutCubic }
        NumberAnimation { id: flightY; target: root; property: "cameraY"; duration: root.tokens.cameraDuration; easing.type: Easing.OutCubic }
        NumberAnimation { id: flightZoom; target: root; property: "zoom"; duration: root.tokens.cameraDuration; easing.type: Easing.OutCubic }
    }

    GraphGrid {
        anchors.fill: parent
        tokens: root.tokens
        cameraX: root.cameraX
        cameraY: root.cameraY
        zoom: root.zoom
        bounds: root.bounds
    }

    // Empty space: selection box, clicks, panning.
    MouseArea {
        id: ground

        property real pressX: 0
        property real pressY: 0
        property bool moved: false
        property bool spaceHeld: false

        anchors.fill: parent
        enabled: root.interactive
        acceptedButtons: Qt.LeftButton | Qt.MiddleButton | Qt.RightButton
        hoverEnabled: false
        cursorShape: pan.active ? Qt.ClosedHandCursor : ground.spaceHeld ? Qt.OpenHandCursor : Qt.ArrowCursor

        onPressed: function(mouse) {
            root.forceActiveFocus()
            pressX = mouse.x
            pressY = mouse.y
            moved = false
            if (mouse.button !== Qt.LeftButton || spaceHeld) {
                pan.begin(mouse.x, mouse.y)
            }
        }
        onPositionChanged: function(mouse) {
            if (pan.active) {
                pan.move(mouse.x, mouse.y)
                return
            }
            if (!moved && Math.abs(mouse.x - pressX) + Math.abs(mouse.y - pressY) > 5) {
                moved = true
                if (root.boxSelect) {
                    box.begin(pressX, pressY)
                }
            }
            if (box.active) {
                box.move(mouse.x, mouse.y)
            }
        }
        onReleased: function(mouse) {
            if (pan.active) {
                pan.end()
                return
            }
            if (box.active) {
                box.end((mouse.modifiers & (Qt.ShiftModifier | Qt.ControlModifier | Qt.MetaModifier)) !== 0)
                return
            }
            if (!moved && mouse.button === Qt.LeftButton) {
                var at = root.toWorld(mouse.x, mouse.y)
                root.emptyClicked(at.x, at.y, mouse.modifiers)
            }
        }
        onCanceled: {
            pan.end()
            box.cancel()
        }
        onDoubleClicked: function(mouse) {
            if (mouse.button === Qt.LeftButton) {
                var at = root.toWorld(mouse.x, mouse.y)
                root.emptyDoubleClicked(at.x, at.y)
            }
        }
        onWheel: function(wheel) {
            var precise = wheel.pixelDelta.x !== 0 || wheel.pixelDelta.y !== 0
            if (precise && !(wheel.modifiers & Qt.ControlModifier)) {
                // Two fingers on a trackpad move the canvas.
                root.stopFlight()
                root.cameraX = root.clampX(root.cameraX - wheel.pixelDelta.x / root.pixelsPerUnit)
                root.cameraY = root.clampY(root.cameraY - wheel.pixelDelta.y / root.pixelsPerUnit)
                root.cameraMoved()
                return
            }
            var steps = precise ? wheel.pixelDelta.y / 60 : wheel.angleDelta.y / 120
            if (steps !== 0) {
                zoomGlide.about(Math.pow(root.tokens.zoomStep, steps), wheel.x, wheel.y)
            }
        }
    }

    // Wheel zoom glides instead of stepping, holding the point under the
    // pointer still the whole way.
    QtObject {
        id: zoomGlide

        property real anchorWorldX: 0
        property real anchorWorldY: 0
        property real anchorViewX: 0
        property real anchorViewY: 0
        property real target: 1
        property real value: root.zoom

        function about(factor, viewX, viewY) {
            root.stopFlight()
            var at = root.toWorld(viewX, viewY)
            anchorWorldX = at.x
            anchorWorldY = at.y
            anchorViewX = viewX
            anchorViewY = viewY
            target = root.clampZoom((glide.running ? target : root.zoom) * factor)
            glide.from = root.zoom
            glide.to = target
            glide.restart()
        }

        property NumberAnimation glide: NumberAnimation {
            target: zoomGlide
            property: "value"
            duration: root.tokens.zoomDuration
            easing.type: Easing.OutCubic
            onFinished: root.cameraMoved()
        }

        onValueChanged: {
            if (!glide.running) {
                return
            }
            root.zoom = value
            root.cameraX = root.clampX(anchorWorldX - (anchorViewX - root.width / 2) / root.pixelsPerUnit)
            root.cameraY = root.clampY(anchorWorldY - (anchorViewY - root.height / 2) / root.pixelsPerUnit)
        }
    }

    PinchHandler {
        id: pinch

        property real startZoom: 1

        enabled: root.interactive
        target: null
        onActiveChanged: {
            if (active) {
                startZoom = root.zoom
            } else {
                root.cameraMoved()
            }
        }
        onActiveScaleChanged: {
            if (active) {
                root.zoomAbout(startZoom * activeScale / root.zoom, centroid.position.x, centroid.position.y)
            }
        }
    }

    HoverHandler {
        id: hover
    }

    QtObject {
        id: pan

        property bool active: false
        property real lastX: 0
        property real lastY: 0

        function begin(x, y) {
            root.stopFlight()
            active = true
            lastX = x
            lastY = y
        }
        function move(x, y) {
            root.cameraX = root.clampX(root.cameraX - (x - lastX) / root.pixelsPerUnit)
            root.cameraY = root.clampY(root.cameraY - (y - lastY) / root.pixelsPerUnit)
            lastX = x
            lastY = y
        }
        function end() {
            if (active) {
                active = false
                root.cameraMoved()
            }
        }
    }

    QtObject {
        id: box

        property bool active: false
        property real startX: 0
        property real startY: 0
        property real endX: 0
        property real endY: 0
        readonly property rect viewRect: Qt.rect(Math.min(startX, endX), Math.min(startY, endY), Math.abs(endX - startX), Math.abs(endY - startY))
        readonly property rect worldRect: {
            if (!active) {
                return Qt.rect(0, 0, 0, 0)
            }
            var a = root.toWorld(viewRect.x, viewRect.y)
            return Qt.rect(a.x, a.y, viewRect.width / root.pixelsPerUnit, viewRect.height / root.pixelsPerUnit)
        }

        function begin(x, y) {
            startX = x
            startY = y
            endX = x
            endY = y
            active = true
        }
        function move(x, y) {
            endX = x
            endY = y
        }
        function end(additive) {
            var rect = worldRect
            active = false
            root.boxSelected(rect, additive)
        }
        function cancel() {
            active = false
        }
    }

    // Space + drag pans, like every canvas tool.
    Keys.onSpacePressed: function(event) {
        ground.spaceHeld = true
        event.accepted = true
    }
    Keys.onReleased: function(event) {
        if (event.key === Qt.Key_Space && !event.isAutoRepeat) {
            ground.spaceHeld = false
        }
    }
    onActiveFocusChanged: {
        if (!activeFocus) {
            ground.spaceHeld = false
        }
    }

    Item {
        id: worldLayer

        x: Math.round(root.width / 2 - root.cameraX * root.pixelsPerUnit)
        y: Math.round(root.height / 2 - root.cameraY * root.pixelsPerUnit)
        scale: root.zoom
        transformOrigin: Item.TopLeft

        Item { id: edgeLayer }
        Item { id: nodeLayer }
    }

    Rectangle {
        visible: box.active
        x: box.viewRect.x
        y: box.viewRect.y
        width: box.viewRect.width
        height: box.viewRect.height
        radius: 3
        color: Qt.rgba(root.tokens.selected.r, root.tokens.selected.g, root.tokens.selected.b, 0.10)
        border.width: 1
        border.color: Qt.rgba(root.tokens.selected.r, root.tokens.selected.g, root.tokens.selected.b, 0.75)
    }

    Item {
        id: overlayLayer

        anchors.fill: parent
    }
}
