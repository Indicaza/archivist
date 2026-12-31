import QtQuick

// A sidebar or dock edge in motion: `value` chases `target`, keeping its
// speed from frame to frame (so a change of mind mid-move flows on instead
// of starting over). It gathers speed, eases into its mark and never passes
// it: the workspace is laid out against this edge, so any wobble here would
// shake everything beside it. The life is in the content (ContentSway).
// Not active (startup, reduced motion, a drag), it sits on its target.
Item {
    id: root

    required property var theme
    property real target: 0
    property bool active: true

    property real value: 0
    property real speed: 0
    property bool moving: false

    visible: false

    // 1 lands without passing the mark; less carries past it.
    property real ratio: 1
    // Stiffness: higher gets there sooner.
    property real omega: 4.4 / Math.max(0.05, theme.layoutMotionDuration / 1000)
    // Close enough to stop.
    property real rest: 0.3

    function settle() {
        moving = false
        speed = 0
        value = target
    }
    onTargetChanged: {
        if (!active) {
            settle()
            return
        }
        moving = true
    }
    onActiveChanged: if (!active) settle()
    Component.onCompleted: settle()

    FrameAnimation {
        running: root.moving
        onTriggered: {
            // A long frame (a stall, the window hidden) doesn't fling it.
            var dt = Math.min(0.05, frameTime)
            var stiffness = root.omega * root.omega
            var damping = 2 * root.ratio * root.omega
            var at = root.value
            var speed = root.speed
            var steps = Math.max(1, Math.ceil(dt / 0.008))
            var h = dt / steps
            for (var i = 0; i < steps; i += 1) {
                speed += (stiffness * (root.target - at) - damping * speed) * h
                at += speed * h
            }
            if (Math.abs(root.target - at) < root.rest && Math.abs(speed) < root.rest * 16) {
                root.settle()
            } else {
                root.value = at
                root.speed = speed
            }
        }
    }
}
