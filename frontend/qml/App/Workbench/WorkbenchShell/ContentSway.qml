import QtQuick

// The content of the main view (a conversation, its composer, Home) being
// pulled along as the space around it changes, as if on a big, slow rubber
// band: it trails the middle of its pane a little, drifts just past it and
// settles. The pane's edges never move with it, so nothing opens a gap.
// Bind `target` to the middle of the pane in window terms and draw the
// content `offset` to the side. Everything using it with the same target
// moves as one.
EdgeSpring {
    id: root

    // The furthest it can trail, however far the pane moved.
    property real reach: 26

    // Set from the changes rather than bound: settling writes value while
    // target is being read, which a binding would take for a loop.
    property real lag: 0
    readonly property real offset: lag / (1 + Math.abs(lag) / reach)

    onValueChanged: lag = value - target
    onTargetChanged: lag = value - target

    ratio: Math.max(0.35, 1 - 1.3 * theme.layoutBounce)
    omega: 11 / Math.max(0.25, theme.motionSpeed)
    rest: 0.15
}
