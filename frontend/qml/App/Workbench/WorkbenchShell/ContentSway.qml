import QtQuick

// The content of the main view (a conversation, its composer, Home) swept
// along as the space around it changes. It has weight: it trails the middle
// of its pane, whips after it, and carries a few pixels past before it sits
// (one follow-through, never a wobble). The pane's edges don't move with it.
// Bind `target` to the middle of the pane in window terms and draw the
// content `offset` to the side. Everything using it with the same target
// and `span` moves as one; parts further from the lead can add up to `lean`,
// so they arrive a beat later (overlapping action).
EdgeSpring {
    id: root

    // The pane's width: a narrow one has less room to trail in.
    property real span: 1200
    // The most it can trail, however far the pane moved.
    readonly property real reach: Math.max(1, Math.min(500 * theme.layoutBounce, span * 0.12))

    // Set from the changes rather than bound: settling writes value while
    // target is being read, which a binding would take for a loop.
    property real lag: 0
    readonly property real offset: lag / (1 + Math.abs(lag) / reach)

    // How far behind the furthest part is, from how fast this is moving.
    readonly property real late: -speed * 0.034 * Math.min(1, theme.layoutBounce / 0.3)
    readonly property real lean: late / (1 + Math.abs(late) / Math.max(1, span * 0.04))

    onValueChanged: lag = value - target
    onTargetChanged: lag = value - target

    ratio: 0.68
    omega: 15 / Math.max(0.25, theme.motionSpeed)
    rest: 0.15
}
