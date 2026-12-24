import QtQuick
import QtQuick.Shapes

// A directed line between two nodes: a soft curve that leaves the side of
// one card facing the other and arrives with an arrowhead. It can be
// hovered, selected, dashed (for something sketched, not real), and can
// carry a pulse, which the owner turns on only while something real is
// travelling along it.
//
// Positions are node centres and sizes in world units; the edge works out
// its own ports. `lane` separates two lines between the same pair.
Item {
    id: root

    required property Item viewport
    required property var tokens
    property string edgeId: ""
    property real fromX: 0
    property real fromY: 0
    property real toX: 0
    property real toY: 0
    property real fromWidth: 26
    property real fromHeight: 12.5
    property real toWidth: 26
    property real toHeight: 12.5
    // Loose end for a line being drawn: the arrow stops at (toX, toY).
    property bool loose: false
    property int lane: 0
    property color color: tokens.delegates
    property bool dashed: false
    property bool selected: false
    property bool dimmed: false
    property bool pulsing: false
    property bool interactive: true
    property string label: ""

    readonly property bool hovered: interactive && hit.containsMouse
    readonly property real unit: viewport.unit

    // ---- geometry, in world-layer pixels ---------------------------------
    // Cards on different rows join top to bottom, like an org chart; only
    // neighbours on about the same row join side to side.
    readonly property bool horizontal: loose
        ? Math.abs(toX - fromX) * 0.62 >= Math.abs(toY - fromY)
        : Math.abs(toY - fromY) < (fromHeight + toHeight) / 2 + 4
    readonly property real directionX: toX >= fromX ? 1 : -1
    readonly property real directionY: toY >= fromY ? 1 : -1
    readonly property real laneShift: lane * 12
    readonly property real gap: 3
    readonly property real startX: horizontal ? (fromX + directionX * fromWidth / 2) * unit + directionX * gap : fromX * unit + laneShift
    readonly property real startY: horizontal ? fromY * unit + laneShift : (fromY + directionY * fromHeight / 2) * unit + directionY * gap
    readonly property real endX: loose ? toX * unit : horizontal ? (toX - directionX * toWidth / 2) * unit - directionX * (gap + 2) : toX * unit + laneShift
    readonly property real endY: loose ? toY * unit : horizontal ? toY * unit + laneShift : (toY - directionY * toHeight / 2) * unit - directionY * (gap + 2)
    readonly property real reach: Math.max(28, (horizontal ? Math.abs(endX - startX) : Math.abs(endY - startY)) * 0.46)
    readonly property real c1X: horizontal ? startX + directionX * reach : startX
    readonly property real c1Y: horizontal ? startY : startY + directionY * reach
    readonly property real c2X: loose ? endX : horizontal ? endX - directionX * reach : endX
    readonly property real c2Y: loose ? endY : horizontal ? endY : endY - directionY * reach
    // The arrow points along the curve's last stretch.
    readonly property real heading: Math.atan2(endY - (loose ? c1Y : c2Y), endX - (loose ? c1X : c2X))
    readonly property real arrow: tokens.arrowSize
    readonly property point middle: pointAt(0.5)

    signal clicked(int modifiers)
    signal doubleClicked()
    signal contextRequested()

    function pointAt(t) {
        var u = 1 - t
        return Qt.point(
            u * u * u * startX + 3 * u * u * t * c1X + 3 * u * t * t * c2X + t * t * t * endX,
            u * u * u * startY + 3 * u * u * t * c1Y + 3 * u * t * t * c2Y + t * t * t * endY)
    }

    opacity: dimmed ? 0.28 : 1
    z: selected ? 3 : hovered ? 2 : 0

    Behavior on opacity { NumberAnimation { duration: root.tokens.hoverDuration } }

    // A soft halo under a selected or hovered line.
    Shape {
        visible: root.selected || root.hovered
        preferredRendererType: Shape.CurveRenderer

        ShapePath {
            strokeColor: Qt.rgba(root.color.r, root.color.g, root.color.b, root.selected ? 0.26 : 0.14)
            strokeWidth: (root.selected ? 9 : 7) / Math.max(0.6, root.viewport.zoom)
            fillColor: "transparent"
            capStyle: ShapePath.RoundCap
            startX: root.startX
            startY: root.startY
            PathCubic { x: root.endX; y: root.endY; control1X: root.c1X; control1Y: root.c1Y; control2X: root.c2X; control2Y: root.c2Y }
        }
    }

    Shape {
        preferredRendererType: Shape.CurveRenderer

        ShapePath {
            strokeColor: Qt.rgba(root.color.r, root.color.g, root.color.b, root.selected || root.hovered ? 1 : root.tokens.edgeOpacity)
            strokeWidth: (root.selected || root.hovered ? root.tokens.edgeWidthHover : root.tokens.edgeWidth) / Math.max(0.7, Math.min(1.3, root.viewport.zoom))
            fillColor: "transparent"
            capStyle: ShapePath.RoundCap
            strokeStyle: root.dashed ? ShapePath.DashLine : ShapePath.SolidLine
            dashPattern: [4, 3.5]
            startX: root.startX
            startY: root.startY
            PathCubic { x: root.endX; y: root.endY; control1X: root.c1X; control1Y: root.c1Y; control2X: root.c2X; control2Y: root.c2Y }
        }

        // The arrowhead: open for a sketch, filled for something that runs.
        ShapePath {
            strokeColor: Qt.rgba(root.color.r, root.color.g, root.color.b, root.selected || root.hovered ? 1 : root.tokens.edgeOpacity + 0.15)
            strokeWidth: 1.4
            fillColor: root.dashed ? "transparent" : strokeColor
            joinStyle: ShapePath.RoundJoin
            capStyle: ShapePath.RoundCap
            startX: root.endX + Math.cos(root.heading) * 2
            startY: root.endY + Math.sin(root.heading) * 2
            PathLine {
                x: root.endX - Math.cos(root.heading - 0.42) * root.arrow
                y: root.endY - Math.sin(root.heading - 0.42) * root.arrow
            }
            PathLine {
                x: root.endX - Math.cos(root.heading + 0.42) * root.arrow
                y: root.endY - Math.sin(root.heading + 0.42) * root.arrow
            }
            PathLine {
                x: root.endX + Math.cos(root.heading) * 2
                y: root.endY + Math.sin(root.heading) * 2
            }
        }
    }

    // Where the line leaves its source: a small port.
    Rectangle {
        x: root.startX - width / 2
        y: root.startY - height / 2
        width: 5
        height: 5
        radius: 2.5
        color: Qt.rgba(root.color.r, root.color.g, root.color.b, 0.9)
    }

    // A pulse runs only while the owner says something is travelling.
    Item {
        id: pulse

        property real t: 0
        readonly property point at: root.pointAt(t)

        visible: root.pulsing
        x: at.x
        y: at.y

        Rectangle {
            anchors.centerIn: parent
            width: 16
            height: 16
            radius: 8
            color: Qt.rgba(root.color.r, root.color.g, root.color.b, 0.22)
        }
        Rectangle {
            anchors.centerIn: parent
            width: 7
            height: 7
            radius: 3.5
            color: Qt.lighter(root.color, 1.35)
        }

        NumberAnimation on t {
            running: root.pulsing && root.visible
            from: 0
            to: 1
            duration: root.tokens.pulseDuration
            loops: Animation.Infinite
            easing.type: Easing.InOutSine
        }
    }

    MouseArea {
        id: hit

        readonly property real pad: 12

        x: Math.min(root.startX, root.endX, root.c1X, root.c2X) - pad
        y: Math.min(root.startY, root.endY, root.c1Y, root.c2Y) - pad
        width: Math.max(root.startX, root.endX, root.c1X, root.c2X) - x + pad
        height: Math.max(root.startY, root.endY, root.c1Y, root.c2Y) - y + pad
        enabled: root.interactive
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        cursorShape: Qt.PointingHandCursor
        // Only a band around the curve takes the pointer, not the whole
        // rectangle the curve spans: what lies beside the line stays
        // reachable. The mask is an item, which every Qt 6 honours.
        containmentMask: band

        Shape {
            id: band

            // The curve sampled, widened by `reach` px on each side.
            readonly property real reach: 9 / Math.max(0.5, root.viewport.zoom)
            readonly property var outline: {
                var left = []
                var right = []
                var steps = 14
                for (var index = 0; index <= steps; index += 1) {
                    var at = root.pointAt(index / steps)
                    var ahead = root.pointAt(Math.min(1, (index + 0.5) / steps))
                    var behind = root.pointAt(Math.max(0, (index - 0.5) / steps))
                    var dx = ahead.x - behind.x
                    var dy = ahead.y - behind.y
                    var length = Math.max(0.001, Math.sqrt(dx * dx + dy * dy))
                    var nx = -dy / length * reach
                    var ny = dx / length * reach
                    left.push(Qt.point(at.x + nx - hit.x, at.y + ny - hit.y))
                    right.unshift(Qt.point(at.x - nx - hit.x, at.y - ny - hit.y))
                }
                var points = left.concat(right)
                points.push(left[0])
                return points
            }

            anchors.fill: parent
            containsMode: Shape.FillContains

            ShapePath {
                strokeColor: "transparent"
                fillColor: "transparent"

                PathPolyline { path: band.outline }
            }
        }
        onClicked: function(mouse) {
            root.viewport.forceActiveFocus()
            if (mouse.button === Qt.RightButton) {
                root.contextRequested()
            } else {
                root.clicked(mouse.modifiers)
            }
        }
        onDoubleClicked: root.doubleClicked()
    }

    // What the line means, shown on hover or selection.
    Rectangle {
        id: tag

        visible: opacity > 0.01
        opacity: (root.hovered || root.selected) && root.label.length > 0 ? 1 : 0
        x: root.middle.x - width / 2
        y: root.middle.y - height / 2
        width: tagText.implicitWidth + 16
        height: tagText.implicitHeight + 7
        radius: height / 2
        color: "#f01b1917"
        border.width: 1
        border.color: Qt.rgba(root.color.r, root.color.g, root.color.b, 0.6)
        scale: 1 / Math.max(0.75, Math.min(1.25, root.viewport.zoom))

        Behavior on opacity { NumberAnimation { duration: root.tokens.hoverDuration } }

        Text {
            id: tagText

            anchors.centerIn: parent
            text: root.label
            color: Qt.lighter(root.color, 1.2)
            font.family: root.tokens.theme.bodyFontFamily
            font.pixelSize: root.tokens.theme.textMetadataSize
            font.weight: root.tokens.theme.textWeightEmphasis
            font.letterSpacing: 0.3
        }
    }
}
