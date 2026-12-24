import QtQuick

// The recessed surface every graph sits on: a dark floor that is a little
// brighter where the key light lands, subtle white minor lines, restrained
// red major lines, and bright red axes through the origin. Lines fade as
// they crowd together, so zooming out never turns the floor into noise.
//
// Drawn by a shader, so moving the camera or resizing the panel around it
// repaints nothing. The software renderer has no shaders and paints the same
// floor on a canvas.
Item {
    id: root

    required property var tokens
    // The camera, from GraphViewport.
    property real cameraX: 0
    property real cameraY: 0
    property real zoom: 1
    // World rectangle the canvas covers; outside it the floor falls away.
    property rect bounds: Qt.rect(-100, -100, 200, 200)

    readonly property real pixelsPerUnit: tokens.unit * zoom

    readonly property bool software: GraphicsInfo.api === GraphicsInfo.Software

    function fade(spacing) {
        var full = root.tokens.fadeFull
        var none = root.tokens.fadeNone
        return Math.max(0, Math.min(1, (spacing - none) / (full - none)))
    }

    ShaderEffect {
        id: floor

        objectName: "graph.grid.shader"

        readonly property real majorFade: root.fade(root.tokens.majorStep * root.pixelsPerUnit)
        function withAlpha(color, alpha) {
            return Qt.vector4d(color.r, color.g, color.b, alpha)
        }

        anchors.fill: parent
        visible: !root.software
        blending: false

        property real ppu: root.pixelsPerUnit
        property size extent: Qt.size(width, height)
        property point origin: Qt.point(root.cameraX - width / 2 / ppu, root.cameraY - height / 2 / ppu)
        property vector4d bounds: Qt.vector4d(root.bounds.x, root.bounds.y, root.bounds.x + root.bounds.width, root.bounds.y + root.bounds.height)
        property vector4d floorColor: withAlpha(root.tokens.surface, 1)
        property vector4d liftColor: withAlpha(root.tokens.surfaceLift, 1)
        property vector4d edgeColor: withAlpha(root.tokens.surfaceEdge, 1)
        property vector4d minorLine: withAlpha(root.tokens.minorLine, root.tokens.minorOpacity * root.fade(root.tokens.gridStep * ppu))
        property vector4d majorLine: withAlpha(root.tokens.majorLine, root.tokens.majorOpacity * majorFade)
        // Far out, a coarser red lattice keeps a sense of scale.
        property vector4d farLine: withAlpha(root.tokens.majorLine, majorFade < 0.5 ? root.tokens.majorOpacity * 1.2 * root.fade(root.tokens.majorStep * 4 * ppu) : 0)
        property vector4d axisLine: withAlpha(root.tokens.axisLine, root.tokens.axisOpacity)
        property vector4d steps: Qt.vector4d(root.tokens.gridStep, root.tokens.majorStep, root.tokens.majorStep * 4, root.tokens.axisWidth)

        fragmentShader: "shaders/grid.frag.qsb"
    }

    Canvas {
        id: canvas

        anchors.fill: parent
        antialiasing: false
        visible: root.software
        onVisibleChanged: if (visible) requestPaint()

        Connections {
            target: root
            enabled: root.software

            function onCameraXChanged() { canvas.requestPaint() }
            function onCameraYChanged() { canvas.requestPaint() }
            function onZoomChanged() { canvas.requestPaint() }
            function onBoundsChanged() { canvas.requestPaint() }
            function onWidthChanged() { canvas.requestPaint() }
            function onHeightChanged() { canvas.requestPaint() }
        }

        function lines(context, step, color, alpha, width, skipEvery) {
            var spacing = step * root.pixelsPerUnit
            var strength = alpha * root.fade(spacing)
            if (strength <= 0.004) {
                return
            }
            var left = root.cameraX - root.width / 2 / root.pixelsPerUnit
            var top = root.cameraY - root.height / 2 / root.pixelsPerUnit
            var right = left + root.width / root.pixelsPerUnit
            var bottom = top + root.height / root.pixelsPerUnit
            var minX = Math.max(left, root.bounds.x)
            var maxX = Math.min(right, root.bounds.x + root.bounds.width)
            var minY = Math.max(top, root.bounds.y)
            var maxY = Math.min(bottom, root.bounds.y + root.bounds.height)
            if (minX >= maxX || minY >= maxY) {
                return
            }
            var y0 = Math.round((minY - top) * root.pixelsPerUnit)
            var y1 = Math.round((maxY - top) * root.pixelsPerUnit)
            var x0 = Math.round((minX - left) * root.pixelsPerUnit)
            var x1 = Math.round((maxX - left) * root.pixelsPerUnit)
            context.beginPath()
            context.lineWidth = width
            context.strokeStyle = Qt.rgba(color.r, color.g, color.b, strength)
            var half = width % 2 === 1 ? 0.5 : 0
            for (var index = Math.ceil(minX / step); index * step <= maxX; index += 1) {
                if (skipEvery > 0 && index % skipEvery === 0) {
                    continue
                }
                var x = Math.round((index * step - left) * root.pixelsPerUnit) + half
                context.moveTo(x, y0)
                context.lineTo(x, y1)
            }
            for (var row = Math.ceil(minY / step); row * step <= maxY; row += 1) {
                if (skipEvery > 0 && row % skipEvery === 0) {
                    continue
                }
                var y = Math.round((row * step - top) * root.pixelsPerUnit) + half
                context.moveTo(x0, y)
                context.lineTo(x1, y)
            }
            context.stroke()
        }

        onPaint: {
            var context = getContext("2d")
            context.reset()
            var t = root.tokens
            var ppu = root.pixelsPerUnit
            var left = root.cameraX - width / 2 / ppu
            var top = root.cameraY - height / 2 / ppu

            // The floor: the canvas's own rectangle, lit from above its centre.
            var fx = (root.bounds.x - left) * ppu
            var fy = (root.bounds.y - top) * ppu
            var fw = root.bounds.width * ppu
            var fh = root.bounds.height * ppu
            context.fillStyle = t.surface
            context.fillRect(fx, fy, fw, fh)
            var glow = context.createRadialGradient(width * 0.42, height * 0.36, 0, width * 0.42, height * 0.36, Math.max(width, height) * 0.75)
            glow.addColorStop(0, Qt.rgba(t.surfaceLift.r, t.surfaceLift.g, t.surfaceLift.b, 1))
            glow.addColorStop(1, Qt.rgba(t.surface.r, t.surface.g, t.surface.b, 0))
            context.save()
            context.beginPath()
            context.rect(fx, fy, fw, fh)
            context.clip()
            context.fillStyle = glow
            context.fillRect(0, 0, width, height)
            context.restore()

            // Minor lines skip where a major line goes; major lines skip the axes.
            var ratio = Math.round(t.majorStep / t.gridStep)
            lines(context, t.gridStep, t.minorLine, t.minorOpacity, 1, ratio)
            lines(context, t.majorStep, t.majorLine, t.majorOpacity, 1, 0)
            // Far out, a coarser red lattice keeps a sense of scale.
            if (root.fade(t.majorStep * ppu) < 0.5) {
                lines(context, t.majorStep * 4, t.majorLine, t.majorOpacity * 1.2, 1, 0)
            }

            // The axes, through the origin.
            var ox = Math.round((0 - left) * ppu)
            var oy = Math.round((0 - top) * ppu)
            context.lineWidth = t.axisWidth
            context.strokeStyle = Qt.rgba(t.axisLine.r, t.axisLine.g, t.axisLine.b, t.axisOpacity)
            context.beginPath()
            if (ox >= fx && ox <= fx + fw) {
                context.moveTo(ox, Math.max(0, fy))
                context.lineTo(ox, Math.min(height, fy + fh))
            }
            if (oy >= fy && oy <= fy + fh) {
                context.moveTo(Math.max(0, fx), oy)
                context.lineTo(Math.min(width, fx + fw), oy)
            }
            context.stroke()
            // A small mark where they cross.
            context.fillStyle = Qt.rgba(t.axisLine.r, t.axisLine.g, t.axisLine.b, 0.95)
            context.beginPath()
            context.arc(ox, oy, 2.6, 0, Math.PI * 2)
            context.fill()

            // The rim of the recess: the floor's edge catches a hairline.
            context.lineWidth = 1
            context.strokeStyle = Qt.rgba(1, 1, 1, 0.07)
            context.strokeRect(Math.round(fx) + 0.5, Math.round(fy) + 0.5, Math.round(fw), Math.round(fh))
        }
    }

    // The recess: shadow gathered along the top and left, where the wall
    // blocks the key light. Four cheap gradients, no blur.
    Rectangle {
        width: parent.width
        height: 34
        gradient: Gradient {
            GradientStop { position: 0; color: "#70000000" }
            GradientStop { position: 1; color: "#00000000" }
        }
    }
    Rectangle {
        width: 26
        height: parent.height
        gradient: Gradient {
            orientation: Gradient.Horizontal
            GradientStop { position: 0; color: "#58000000" }
            GradientStop { position: 1; color: "#00000000" }
        }
    }
    Rectangle {
        anchors.bottom: parent.bottom
        width: parent.width
        height: 18
        gradient: Gradient {
            GradientStop { position: 0; color: "#00000000" }
            GradientStop { position: 1; color: "#30000000" }
        }
    }
    Rectangle {
        anchors.right: parent.right
        width: 16
        height: parent.height
        gradient: Gradient {
            orientation: Gradient.Horizontal
            GradientStop { position: 0; color: "#00000000" }
            GradientStop { position: 1; color: "#2a000000" }
        }
    }
}
