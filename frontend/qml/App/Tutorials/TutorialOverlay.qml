import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Archivist.Services 1.0
import "../Workbench/Dock"

// The one overlay every lesson uses: a light dim with a gap around the
// control a step points at, a ring on that control, and an instruction
// card beside it.
//
// It never blocks the app. The dim and ring take no input, so the
// highlighted control (and everything else) stays usable, and a lesson
// can be left at any time with Exit or paused for later. A step waiting
// for the person moves on by itself once its condition holds; a step whose
// condition already holds is skipped. When the control isn't on screen
// the card says so, shows the step's fallback and offers Continue, so a
// lesson can't get stuck on a missing control.
//
// Lives in Overlay.overlay so it can point into dialogs such as Settings.
Item {
    id: root

    required property var theme

    readonly property bool running: Tutorials.active
    readonly property var step: Tutorials.step
    readonly property string targetId: String(step.target || "")
    readonly property string doneWhen: String(step.doneWhen || "always")
    readonly property bool waiting: doneWhen !== "always"
    readonly property bool isLast: Tutorials.stepIndex === Tutorials.stepCount - 1

    // The control the step points at, and its rectangle in this item.
    property Item target: null
    property rect hole: Qt.rect(0, 0, 0, 0)
    property bool satisfied: false
    // What had focus before the lesson started, to give it back.
    property Item focusBefore: null

    readonly property bool targetMissing: targetId.length > 0 && target === null

    parent: Overlay.overlay
    anchors.fill: parent
    z: 10000
    visible: running

    // Every condition a lesson step can wait for. Tutorials::conditionIds()
    // lists the same ids; scripts/check-tutorials.mjs keeps them in step.
    function conditionMet(id) {
        switch (id) {
        case "always":
            return false
        case "home-active":
            return Shell.homeActive
        case "workspace-active":
            return !Shell.homeActive
        case "folder-open":
            return LibraryStore.libraries.length > 0
        case "sidebar-open":
            return Shell.panelShown && Shell.panelId === "navigation.navigator"
        case "panels-split": {
            const surface = Docking.surface(Docking.primarySurfaceId)
            return Number(surface.anchorCount || 0) > 1
        }
        case "terminal-open":
            return Docking.viewIdsOfType("archivist.terminal").length > 0
        case "settings-open":
            return Tutorials.flag("settings-open")
        case "settings-ai-providers":
            return Tutorials.flag("settings-ai-providers")
        case "ai-connected":
            return AISettings.connectionState === "connected" || AISettings.health("local").status === "connected"
        }
        return false
    }

    function findTarget() {
        if (targetId.length === 0) {
            return null
        }
        // Newest first: after a split, the new empty half is the one meant.
        const candidates = Tutorials.targets(targetId)
        for (let i = candidates.length - 1; i >= 0; --i) {
            const item = candidates[i]
            if (item && item.visible && item.width > 0 && item.height > 0 && item.Window.window === root.Window.window) {
                const r = item.mapToItem(root, 0, 0, item.width, item.height)
                if (r.x + r.width > 0 && r.y + r.height > 0 && r.x < root.width && r.y < root.height) {
                    return item
                }
            }
        }
        return null
    }

    // Targets move (panels resize, popups animate), so while a lesson runs
    // the target, its rectangle and the condition are re-read a few times
    // a second. Nothing runs when no lesson is active.
    function refresh() {
        if (!running) {
            return
        }
        target = findTarget()
        if (target) {
            const r = target.mapToItem(root, 0, 0, target.width, target.height)
            hole = Qt.rect(Math.round(r.x) - 4, Math.round(r.y) - 4, Math.round(r.width) + 8, Math.round(r.height) + 8)
        }
        const met = waiting && conditionMet(doneWhen)
        if (met && !satisfied) {
            satisfied = true
            advanceTimer.restart()
        } else if (!met && satisfied) {
            satisfied = false
            advanceTimer.stop()
        }
    }

    function enterStep() {
        advanceTimer.stop()
        satisfied = false
        target = findTarget()
        refresh()
        // Already done (the sidebar was open, a key is connected): skip,
        // but only when moving forward, so Back can revisit the step.
        if (running && waiting && Tutorials.enteredForward && conditionMet(doneWhen)) {
            advanceTimer.stop()
            Qt.callLater(Tutorials.next)
        }
    }

    onStepChanged: Qt.callLater(enterStep)
    onRunningChanged: {
        if (running) {
            focusBefore = root.Window.window ? root.Window.window.activeFocusItem : null
            card.forceActiveFocus()
        } else {
            advanceTimer.stop()
            target = null
            if (focusBefore) {
                focusBefore.forceActiveFocus()
            }
            focusBefore = null
        }
    }

    Connections {
        target: Tutorials
        function onTargetsChanged() { root.refresh() }
        function onFlagsChanged() { root.refresh() }
    }

    Timer {
        interval: 150
        repeat: true
        running: root.running
        onTriggered: root.refresh()
    }

    // A moment to see the step was done before the next one appears.
    Timer {
        id: advanceTimer

        interval: root.theme.reducedMotion ? 250 : 700
        onTriggered: if (root.running && root.satisfied) Tutorials.next()
    }

    // ---- Dim, with a gap for the target -----------------------------------

    readonly property color dimColor: "#5c0a0910"
    readonly property bool hasHole: target !== null

    Rectangle {
        x: 0; y: 0
        width: parent.width
        height: root.hasHole ? Math.max(0, root.hole.y) : parent.height
        color: root.dimColor
    }
    Rectangle {
        visible: root.hasHole
        x: 0; y: root.hole.y
        width: Math.max(0, root.hole.x)
        height: root.hole.height
        color: root.dimColor
    }
    Rectangle {
        visible: root.hasHole
        x: root.hole.x + root.hole.width; y: root.hole.y
        width: Math.max(0, parent.width - x)
        height: root.hole.height
        color: root.dimColor
    }
    Rectangle {
        visible: root.hasHole
        x: 0; y: root.hole.y + root.hole.height
        width: parent.width
        height: Math.max(0, parent.height - y)
        color: root.dimColor
    }

    Rectangle {
        id: ring

        visible: root.hasHole
        x: root.hole.x
        y: root.hole.y
        width: root.hole.width
        height: root.hole.height
        radius: root.theme.radiusSmall + 2
        color: "transparent"
        border.width: 2
        border.color: root.theme.accentBright

        SequentialAnimation on opacity {
            running: ring.visible && !root.theme.reducedMotion && !root.satisfied
            loops: Animation.Infinite
            NumberAnimation { from: 1.0; to: 0.45; duration: 900; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.45; to: 1.0; duration: 900; easing.type: Easing.InOutSine }
            onRunningChanged: if (!running) ring.opacity = 1
        }
    }

    // ---- Instruction card ---------------------------------------------------

    FocusScope {
        id: card

        readonly property int margin: 14
        readonly property real preferredX: {
            if (!root.hasHole) {
                return (root.width - width) / 2
            }
            const centred = root.hole.x + root.hole.width / 2 - width / 2
            // Beside a tall, narrow target (the rail), centred under a wide one.
            if (root.hole.height > root.hole.width * 1.5 || root.hole.x < 80) {
                return root.hole.x + root.hole.width + margin
            }
            return centred
        }
        readonly property real preferredY: {
            if (!root.hasHole) {
                return (root.height - height) / 2
            }
            if (root.hole.x < 80 && root.hole.width < 80) {
                return root.hole.y
            }
            const below = root.hole.y + root.hole.height + margin
            return below + height < root.height - margin ? below : root.hole.y - height - margin
        }

        width: Math.min(368, root.width - 2 * margin)
        height: cardColumn.implicitHeight + 28
        x: Math.round(Math.max(margin, Math.min(root.width - width - margin, preferredX)))
        y: Math.round(Math.max(margin, Math.min(root.height - height - margin, preferredY)))
        focus: true

        Behavior on x { enabled: !root.theme.reducedMotion; NumberAnimation { duration: root.theme.motionFast; easing.type: Easing.OutCubic } }
        Behavior on y { enabled: !root.theme.reducedMotion; NumberAnimation { duration: root.theme.motionFast; easing.type: Easing.OutCubic } }

        Accessible.role: Accessible.Dialog
        Accessible.name: String(root.step.title || "")
        Accessible.description: String(root.step.body || "")

        Keys.onEscapePressed: Tutorials.exit()
        Keys.onLeftPressed: Tutorials.back()
        Keys.onRightPressed: Tutorials.next()

        // Clicks on the card stay on the card.
        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.AllButtons
        }

        Rectangle {
            anchors.fill: parent
            radius: root.theme.radiusPanel
            color: root.theme.surfaceBg
            border.width: 1
            border.color: root.theme.panelBorder
        }

        ColumnLayout {
            id: cardColumn

            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: 14
            spacing: 6

            RowLayout {
                Layout.fillWidth: true
                spacing: 6

                Text {
                    Layout.fillWidth: true
                    text: Tutorials.lessonTitle
                    color: root.theme.mutedText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeMicro
                    elide: Text.ElideRight
                }

                Text {
                    text: "Step " + (Tutorials.stepIndex + 1) + " of " + Tutorials.stepCount
                    color: root.theme.mutedText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeMicro
                }

                Item { Layout.preferredWidth: 4 }

                DockDialogButton {
                    theme: root.theme
                    text: "Exit"
                    Accessible.name: "Exit lesson"
                    onClicked: Tutorials.exit()
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 3
                color: root.theme.quietBorder
                radius: 1.5

                Rectangle {
                    width: parent.width * Math.min(1, (Tutorials.stepIndex + 1) / Math.max(1, Tutorials.stepCount))
                    height: parent.height
                    radius: parent.radius
                    color: root.theme.accentBright
                }
            }

            Text {
                Layout.fillWidth: true
                text: String(root.step.title || "")
                color: root.theme.appText
                font.family: root.theme.titleFontFamily
                font.pixelSize: root.theme.textControlSize + 1
                font.weight: root.theme.textWeightEmphasis
                wrapMode: Text.Wrap
            }

            Text {
                Layout.fillWidth: true
                text: String(root.step.body || "")
                color: root.theme.appText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.textCaptionSize
                lineHeight: 1.2
                wrapMode: Text.Wrap
            }

            Text {
                Layout.fillWidth: true
                visible: root.targetMissing
                text: "This control isn't on screen right now. " + String(root.step.fallback || "")
                color: root.theme.mutedText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.textCaptionSize
                wrapMode: Text.Wrap
            }

            Text {
                Layout.fillWidth: true
                visible: root.waiting && !root.targetMissing
                text: root.satisfied ? "Done." : "Use the highlighted control to continue."
                color: root.satisfied ? root.theme.accentBright : root.theme.mutedText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.typeMicro
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.topMargin: 6
                spacing: 6

                DockDialogButton {
                    theme: root.theme
                    visible: Tutorials.stepIndex > 0
                    text: "Back"
                    implicitWidth: 64
                    onClicked: Tutorials.back()
                }

                DockDialogButton {
                    theme: root.theme
                    text: "Pause"
                    implicitWidth: 64
                    ToolTip.visible: hovered
                    ToolTip.delay: 500
                    ToolTip.text: "Resume later from Help (F1)"
                    onClicked: Tutorials.pause()
                }

                Item { Layout.fillWidth: true }

                DockDialogButton {
                    theme: root.theme
                    primary: !root.waiting || root.targetMissing
                    text: root.waiting
                        ? (root.targetMissing ? "Continue" : "Skip step")
                        : (root.isLast ? "Finish" : "Next")
                    onClicked: Tutorials.next()
                }
            }
        }
    }
}
