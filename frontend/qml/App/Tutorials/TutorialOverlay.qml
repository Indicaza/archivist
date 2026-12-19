import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Archivist.Services 1.0
import "../Workbench/Dock"
import "../Icons"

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
// Asked to Show me or Do it for me, the same card narrates what Archivist
// does (TutorialPlayer.qml); Guide is the default and never acts.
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
    readonly property bool playing: player.playing
    readonly property bool demonstrating: playing && Tutorials.mode === "demonstrate"
    readonly property bool lessonDemonstrable: running && Boolean(Tutorials.lesson(Tutorials.lessonId).demonstrable)
    // "Do it for me" was pressed: the card asks before anything happens.
    property bool confirmingExecute: false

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
    visible: running || player.report.length > 0

    // The app's live states (Capabilities/CapabilityState.qml). "always"
    // never holds: the step waits for Next.
    required property var capabilityState

    function conditionMet(id) {
        return id !== "always" && capabilityState.holds(id)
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
        reportStatus()
    }

    // What the step is doing, for the AI's help_session: waiting, done, its
    // control missing, or a demonstration that failed, and why.
    function reportStatus() {
        if (!running) {
            return
        }
        if (playing && player.phase === "failed") {
            Tutorials.reportStepStatus("failed", player.note)
        } else if (targetMissing) {
            Tutorials.reportStepStatus("control-missing", "The control for this step isn't on screen. " + String(step.fallback || ""))
        } else {
            Tutorials.reportStepStatus(satisfied ? "done" : "waiting", "")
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
        confirmingExecute = false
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
        // A chat link's "Do it for me": show what will change, then wait.
        function onExecuteConfirmationRequested() { root.confirmingExecute = true }
    }

    Timer {
        interval: 150
        repeat: true
        running: root.running
        onTriggered: root.refresh()
    }

    TutorialPlayer {
        id: player

        theme: root.theme
        stepSatisfied: root.satisfied
        stepWaits: root.waiting
    }

    // A moment to see the step was done before the next one appears; longer
    // while Archivist is showing it, so the narration can be read.
    Timer {
        id: advanceTimer

        interval: root.theme.reducedMotion ? 250 : (root.playing ? 1500 : 700)
        onTriggered: if (root.running && root.satisfied && !player.held) Tutorials.next()
    }

    // ---- Dim, with a gap for the target -----------------------------------

    readonly property color dimColor: "#5c0a0910"
    readonly property bool hasHole: running && target !== null

    Rectangle {
        visible: root.running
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
            running: ring.visible && !root.theme.reducedMotion && !root.satisfied && player.phase !== "done"
            loops: Animation.Infinite
            NumberAnimation { from: 1.0; to: 0.45; duration: 900; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.45; to: 1.0; duration: 900; easing.type: Easing.InOutSine }
            onRunningChanged: if (!running) ring.opacity = 1
        }
    }

    // ---- Instruction card ---------------------------------------------------
    //
    // Short by design: a step title, one line of instruction, and the
    // actions. Everything is sized from the Theme, so the card and its
    // controls grow and shrink together with the interface size, and the
    // actions wrap onto a second line instead of overflowing a narrow card.

    FocusScope {
        id: card

        visible: root.running

        readonly property int margin: root.theme.px(14)
        readonly property int pad: root.theme.px(14)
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

        width: Math.max(root.theme.px(220), Math.min(root.theme.px(340), root.width - 2 * margin))
        height: cardColumn.implicitHeight + 2 * pad
        x: Math.round(Math.max(margin, Math.min(root.width - width - margin, preferredX)))
        y: Math.round(Math.max(margin, Math.min(root.height - height - margin, preferredY)))
        focus: true

        Behavior on x { enabled: !root.theme.reducedMotion; NumberAnimation { duration: root.theme.motionFast; easing.type: Easing.OutCubic } }
        Behavior on y { enabled: !root.theme.reducedMotion; NumberAnimation { duration: root.theme.motionFast; easing.type: Easing.OutCubic } }

        Accessible.role: Accessible.Dialog
        Accessible.name: Tutorials.lessonTitle + ": " + String(root.step.title || "")
        Accessible.description: String(root.step.body || "")

        Keys.onEscapePressed: Tutorials.exit()
        Keys.onLeftPressed: root.playing ? player.stepBack() : Tutorials.back()
        Keys.onRightPressed: root.playing && root.isLast ? player.finish() : Tutorials.next()
        Keys.onSpacePressed: if (root.playing) player.togglePause()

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
            anchors.margins: card.pad
            spacing: root.theme.px(6)

            // Where you are, and the way out.
            RowLayout {
                Layout.fillWidth: true
                spacing: root.theme.px(8)

                Text {
                    objectName: "tutorialStepCount"
                    text: (Tutorials.stepIndex + 1) + " / " + Tutorials.stepCount
                    color: root.theme.mutedText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeMicro
                    font.features: { "tnum": 1 }
                }

                Text {
                    visible: root.playing
                    text: root.demonstrating ? "Showing you" : "Doing it for you"
                    color: root.theme.accentBright
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeMicro
                    font.weight: Font.DemiBold
                }

                Item { Layout.fillWidth: true }

                IconButton {
                    theme: root.theme
                    Layout.preferredWidth: root.theme.px(22)
                    Layout.preferredHeight: root.theme.px(22)
                    iconName: "close"
                    iconSize: root.theme.px(10)
                    toolTipText: "Exit lesson (Esc)"
                    Accessible.name: "Exit lesson"
                    onClicked: Tutorials.exit()
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 2
                color: root.theme.quietBorder
                radius: 1

                Rectangle {
                    width: parent.width * Math.min(1, (Tutorials.stepIndex + 1) / Math.max(1, Tutorials.stepCount))
                    height: parent.height
                    radius: parent.radius
                    color: root.theme.accentBright

                    Behavior on width { enabled: !root.theme.reducedMotion; NumberAnimation { duration: root.theme.motionFast } }
                }
            }

            Text {
                Layout.fillWidth: true
                Layout.topMargin: root.theme.px(2)
                text: String(root.step.title || "")
                    + (root.satisfied && root.waiting && !root.playing ? "  ✓" : "")
                color: root.theme.appText
                font.family: root.theme.titleFontFamily
                font.pixelSize: root.theme.textControlSize + 1
                font.weight: root.theme.textWeightEmphasis
                wrapMode: Text.Wrap
            }

            Text {
                objectName: "tutorialStepBody"
                Layout.fillWidth: true
                // While Archivist shows or does a step, its own line replaces
                // the instruction rather than adding to it.
                text: root.playing && root.statusLine.length > 0
                    ? root.statusLine
                    : root.targetMissing && String(root.step.fallback || "").length > 0
                        ? String(root.step.fallback)
                        : String(root.step.body || "")
                color: root.playing && player.phase === "failed" ? root.theme.danger : root.theme.appText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.textCaptionSize
                lineHeight: 1.2
                wrapMode: Text.Wrap
            }

            // Guide: Archivist can show this lesson, or do it, when asked.
            Flow {
                Layout.fillWidth: true
                visible: !root.playing && !root.confirmingExecute && (root.lessonDemonstrable || Tutorials.lessonTemporary)
                spacing: root.theme.px(14)

                TutorialLink {
                    theme: root.theme
                    visible: root.lessonDemonstrable
                    text: "Show me"
                    toolTip: "Watch it on a practice panel, then it's put back"
                    onActivated: Tutorials.startIn(Tutorials.lessonId, "demonstrate")
                }

                TutorialLink {
                    theme: root.theme
                    visible: root.lessonDemonstrable
                    text: "Do it for me"
                    toolTip: "Do the steps in your workspace, after you confirm"
                    onActivated: root.confirmingExecute = true
                }

                // A lesson made in chat is temporary until it's saved.
                TutorialLink {
                    theme: root.theme
                    visible: Tutorials.lessonTemporary
                    text: "Save lesson"
                    toolTip: "Keep it in Help under Your lessons"
                    onActivated: Tutorials.saveLesson(Tutorials.lessonId)
                }
            }

            // Before anything real happens: what will change, and how back.
            Text {
                Layout.fillWidth: true
                visible: root.confirmingExecute && root.running
                text: {
                    const planned = root.confirmingExecute ? player.plannedSteps() : []
                    return planned.length > 0
                        ? "Archivist will " + planned.join(", then ") + ". Put back undoes it."
                        : "Nothing left to do here."
                }
                color: root.theme.appText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.textCaptionSize
                lineHeight: 1.2
                wrapMode: Text.Wrap
            }

            // Actions, right-aligned; they wrap when the card is narrow or
            // the interface is large. The primary action is the rightmost.
            Flow {
                objectName: "tutorialActions"
                Layout.fillWidth: true
                Layout.topMargin: root.theme.px(4)
                layoutDirection: Qt.RightToLeft
                spacing: root.theme.px(6)

                DockDialogButton {
                    theme: root.theme
                    minimumWidth: 52
                    visible: root.confirmingExecute
                    primary: true
                    text: "Do it"
                    onClicked: {
                        root.confirmingExecute = false
                        player.doItForMe()
                    }
                }

                DockDialogButton {
                    theme: root.theme
                    minimumWidth: 52
                    visible: root.confirmingExecute
                    text: "Cancel"
                    onClicked: root.confirmingExecute = false
                }

                DockDialogButton {
                    theme: root.theme
                    minimumWidth: 52
                    visible: !root.confirmingExecute
                    primary: root.playing || !root.waiting || root.targetMissing
                    text: root.demonstrating && root.isLast
                        ? (player.arranged ? "Put it back" : "Finish")
                        : root.playing
                            ? (root.isLast ? "Finish" : player.phase === "yours" ? "Skip" : "Next")
                            : root.waiting
                                ? (root.targetMissing ? "Continue" : "Skip")
                                : (root.isLast ? "Finish" : "Next")
                    onClicked: root.playing && root.isLast ? player.finish() : Tutorials.next()
                }

                DockDialogButton {
                    theme: root.theme
                    minimumWidth: 52
                    visible: !root.confirmingExecute && root.demonstrating && root.isLast && player.arranged
                    text: "Keep it"
                    ToolTip.visible: hovered
                    ToolTip.delay: 500
                    ToolTip.text: "Keep this arrangement"
                    onClicked: player.keepLayout()
                }

                DockDialogButton {
                    theme: root.theme
                    minimumWidth: 52
                    visible: !root.confirmingExecute && root.demonstrating && !root.isLast
                    text: "Let me try"
                    ToolTip.visible: hovered
                    ToolTip.delay: 500
                    ToolTip.text: "Put it back and do it yourself"
                    onClicked: player.tryItYourself()
                }

                DockDialogButton {
                    theme: root.theme
                    minimumWidth: 52
                    visible: !root.confirmingExecute && root.playing && player.phase !== "end"
                    text: player.held ? "Play" : "Pause"
                    Accessible.name: player.held ? "Play the demonstration" : "Pause the demonstration"
                    onClicked: player.togglePause()
                }

                DockDialogButton {
                    theme: root.theme
                    minimumWidth: 52
                    visible: !root.confirmingExecute && !root.playing
                    text: "Later"
                    ToolTip.visible: hovered
                    ToolTip.delay: 500
                    ToolTip.text: "Pause. Resume from Help (F1)"
                    onClicked: Tutorials.pause()
                }

                DockDialogButton {
                    theme: root.theme
                    minimumWidth: 52
                    visible: !root.confirmingExecute && Tutorials.stepIndex > 0
                    text: "Back"
                    onClicked: root.playing ? player.stepBack() : Tutorials.back()
                }
            }
        }
    }

    // One short line about what Archivist is doing, while it shows or does.
    readonly property string statusLine: {
        switch (player.phase) {
        case "watch": return player.note
        case "done": return player.note
        case "described": return player.note
        case "failed": return player.note
        case "held": return "Paused."
        case "end": return player.arranged ? "Done. Keep this layout?" : "Done. Nothing was changed."
        case "yours": return (player.note.length > 0 ? player.note + " " : "") + "Your turn."
        }
        return ""
    }

    // After "Do it for me" was stopped: what already happened.
    Rectangle {
        visible: !root.running && player.report.length > 0
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 96
        width: Math.min(420, parent.width - 28)
        height: reportRow.implicitHeight + 24
        radius: root.theme.radiusPanel
        color: root.theme.surfaceBg
        border.width: 1
        border.color: root.theme.panelBorder

        RowLayout {
            id: reportRow

            anchors.fill: parent
            anchors.margins: 12
            spacing: 10

            Text {
                Layout.fillWidth: true
                text: player.report
                color: root.theme.appText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.textCaptionSize
                wrapMode: Text.Wrap
            }

            DockDialogButton {
                theme: root.theme
                text: "OK"
                implicitWidth: 56
                onClicked: player.report = ""
            }
        }
    }
}