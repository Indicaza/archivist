import QtQuick
import Archivist.Services 1.0

// Plays a lesson's demos when the person asks Archivist to show a lesson
// (Demonstrate) or to do it for them (Execute). In Guide, the default,
// nothing here acts: the person does every step.
//
// Demonstrate works on a practice arrangement. The first workspace change
// remembers how the workspace looked (Docking's temporary arrangement), and
// however the demonstration ends (Finish, Exit, Pause, Let me try, or
// another lesson starting), the workspace, Home and the sidebar are put back
// as they were, unless the person chose Keep this layout. A demonstration
// never touches files, runs a command or starts a terminal (a terminal stays
// open once started, so it is described instead). When a change couldn't be
// put back afterwards (no project open, or an earlier arrangement is still
// waiting for Keep or Put back), the step is described, not done.
//
// Execute does the same actions for real, an idle terminal included, once
// the person asked. Its workspace changes get the usual "Arranged for this
// task · Keep · Put back" line. Steps that are the person's (choosing a
// folder, entering a key) wait for them. Stopping cancels what hasn't
// happened yet and says what already did.
//
// Every action in Tutorials::demoActions() is handled in perform();
// scripts/check-tutorials.mjs keeps the two lists in step.
Item {
    id: root

    required property var theme
    // Whether the running step's condition holds (the overlay evaluates it).
    property bool stepSatisfied: false
    // Whether the running step waits for a condition.
    property bool stepWaits: false

    readonly property string mode: Tutorials.mode
    readonly property bool playing: Tutorials.active && mode !== "guide"
    readonly property var step: Tutorials.step
    readonly property var demo: step.demo || ({})
    readonly property string action: String(demo.action || "")
    readonly property bool isLast: Tutorials.stepIndex === Tutorials.stepCount - 1

    // The person paused the demonstration on this step.
    property bool held: false
    // What the card says about the step:
    //   watch      about to do it (the ring shows where)
    //   done       did it
    //   described  told, not done (simulate, or a change that couldn't be put back)
    //   yours      waits for the person
    //   reading    a step with nothing to do: a moment to read it
    //   failed     tried and it didn't happen
    //   end        a demonstration's last step: waits for Keep or Put back
    property string phase: ""
    property string note: ""

    // The practice, from the first step played until the lesson ends.
    property bool practicing: false
    property string practiceMode: ""
    property string practiceLessonId: ""
    property var shellBefore: null
    property bool canArrange: false
    property bool arranged: false
    property bool keep: false
    property bool finishing: false
    // [{index, shell, workspace}] for Back.
    property var checkpoints: []
    // Execute: what was done, in order.
    property var doneList: []
    // Execute stopped early: what already happened. Shown until dismissed.
    property string report: ""

    function reducedMotion() {
        return root.theme && root.theme.reducedMotion
    }

    function readingTime(text) {
        if (reducedMotion()) {
            return 900
        }
        return Math.max(2200, Math.min(7000, 1400 + String(text || "").length * 38))
    }

    function shellState() {
        return { home: Shell.homeActive, panelId: String(Shell.panelId || ""), panelOpen: Shell.panelOpen }
    }

    function restoreShell(state) {
        if (!state) {
            return
        }
        if (state.panelId.length > 0) {
            Shell.restorePanel(state.panelId, state.panelOpen)
        }
        if (state.home && !Shell.homeActive) {
            Shell.goHome()
        } else if (!state.home && Shell.homeActive) {
            Shell.returnToWorkspace()
        }
    }

    // The workspace can be changed for a demonstration only when it can be
    // put back: a project is open and no earlier arrangement is pending.
    function arrangementAvailable() {
        const pending = Docking.temporaryArrangement || ({})
        return String(Docking.collectionId || "").length > 0 && pending.since === undefined
    }

    function beginPractice() {
        practicing = true
        practiceMode = mode
        practiceLessonId = String(Tutorials.lessonId || "")
        shellBefore = shellState()
        canArrange = arrangementAvailable()
        arranged = false
        keep = false
        finishing = false
        checkpoints = []
        doneList = []
        report = ""
    }

    // However the lesson ended. A demonstration is put back unless kept; an
    // execution stopped early says what it already did.
    function endPractice() {
        if (!practicing) {
            return
        }
        stopTimers()
        practicing = false
        held = false
        phase = ""
        note = ""
        if (practiceMode === "demonstrate" && !keep) {
            if (arranged) {
                Docking.putBackArrangement()
            }
            restoreShell(shellBefore)
        } else if (practiceMode === "execute" && !finishing) {
            report = doneList.length > 0
                ? "Stopped. Already done: " + doneList.join(", ") + "."
                : "Stopped. Nothing was changed."
        }
        arranged = false
        shellBefore = null
        checkpoints = []
    }

    function stopTimers() {
        leadTimer.stop()
        readTimer.stop()
        watchdog.stop()
    }

    // A step was entered while playing.
    function enterStep(force) {
        stopTimers()
        phase = ""
        note = ""
        if (!playing) {
            return
        }
        if (!Tutorials.enteredForward && !force) {
            // Back: wait for Play rather than redo it at once.
            held = true
        }
        if (held && !force) {
            phase = "held"
            return
        }
        held = false
        const narration = String(demo.narration || "")
        if (action.length === 0 || (action === "simulate" && mode === "execute")) {
            if (stepWaits) {
                phase = "yours"
                note = action === "simulate" ? narration : ""
                return
            }
            phase = "reading"
            readTimer.interval = readingTime(String(step.body || ""))
            readTimer.restart()
            return
        }
        if (action === "simulate") {
            describe(narration)
            return
        }
        phase = "watch"
        note = narration
        leadTimer.interval = reducedMotion() ? 300 : 1300
        leadTimer.restart()
    }

    function describe(text) {
        phase = "described"
        note = text
        readTimer.interval = readingTime(text)
        readTimer.restart()
    }

    function fail(text) {
        phase = "failed"
        note = text
        held = true
    }

    // The newest visible control registered as `targetId`, if it can be
    // pressed: the same action the person's click runs.
    function press(targetId) {
        const candidates = Tutorials.targets(targetId)
        for (let i = candidates.length - 1; i >= 0; --i) {
            const item = candidates[i]
            if (item && item.visible && item.enabled && typeof item.clicked === "function") {
                item.clicked()
                return true
            }
        }
        return false
    }

    function perform() {
        if (!playing || held) {
            return
        }
        const checkpoint = { index: Tutorials.stepIndex, shell: shellState(), workspace: false }
        const narration = String(demo.narration || "")
        switch (action) {
        case "home":
            Shell.goHome()
            break
        case "workspace":
            Shell.returnToWorkspace()
            break
        case "panel":
            Shell.showPanel(String(demo.argument || ""))
            break
        case "split": {
            if (mode === "demonstrate" && !canArrange) {
                describe(String(Docking.collectionId || "").length === 0
                    ? "With a project open, the panel would split here. Open a folder and watch again to see it."
                    : "The workspace has an arrangement waiting for Keep or Put back, so this demonstration only describes the split.")
                return
            }
            const result = Docking.runAgentRequest({
                action: "add",
                target: "",
                to: "right",
                name: mode === "demonstrate" ? "Practice" : "",
                explicit: true,
                asked: true,
            }, true)
            if (!result.ok || String(result.status || "") !== "applied") {
                fail("That didn't work here: " + String(result.error || "the workspace refused the change") + ". " + String(step.fallback || ""))
                return
            }
            checkpoint.workspace = true
            arranged = true
            break
        }
        case "terminal":
            if (mode === "demonstrate") {
                describe("A terminal would open here, idle. A demonstration doesn't start one, because it would stay open afterwards. Do it for me starts a real one.")
                return
            }
            if (!press("dock.newTerminal")) {
                fail("New terminal isn't on screen, so Archivist couldn't start one. " + String(step.fallback || ""))
                return
            }
            break
        case "simulate":
            describe(narration)
            return
        default:
            fail("Archivist can't do this step for you. " + String(step.fallback || ""))
            return
        }
        const kept = checkpoints.slice()
        kept.push(checkpoint)
        checkpoints = kept
        doneList = doneList.concat([String(step.title || "").toLowerCase()])
        phase = "done"
        note = narration
        if (stepWaits) {
            // The overlay moves on once the condition holds; if it never
            // does, say so instead of waiting forever.
            watchdog.restart()
        } else {
            readTimer.interval = readingTime(narration)
            readTimer.restart()
        }
    }

    function advance() {
        if (!playing || held) {
            return
        }
        if (isLast && mode === "demonstrate") {
            // The end of a demonstration waits for the person: keep what
            // they see, or put it back.
            phase = "end"
            return
        }
        if (isLast) {
            finish()
        } else {
            Tutorials.next()
        }
    }

    // ---- what the card's buttons do while playing --------------------------

    function togglePause() {
        if (held) {
            enterStep(true)
        } else {
            held = true
            stopTimers()
            phase = "held"
        }
    }

    // Back undoes the step before this one, then waits for Play.
    function stepBack() {
        stopTimers()
        held = true
        const previous = Tutorials.stepIndex - 1
        const kept = checkpoints.slice()
        while (kept.length > 0 && kept[kept.length - 1].index >= previous) {
            const checkpoint = kept.pop()
            if (checkpoint.workspace) {
                Docking.undo()
            }
            restoreShell(checkpoint.shell)
        }
        checkpoints = kept
        Tutorials.back()
    }

    function finish() {
        finishing = true
        Tutorials.next()
    }

    function keepLayout() {
        keep = true
        if (arranged) {
            Docking.keepArrangement()
        }
        finish()
    }

    // Puts the practice back and starts the lesson again for the person.
    function tryItYourself() {
        const lessonId = String(Tutorials.lessonId || "")
        Tutorials.startIn(lessonId, "guide")
    }

    function watchAgain(lessonId) {
        Tutorials.startIn(lessonId, "demonstrate")
    }

    // "Do it for me". From a demonstration the practice is put back first,
    // and the lesson runs from the start for real.
    function doItForMe() {
        const lessonId = String(Tutorials.lessonId || "")
        if (mode === "demonstrate") {
            Tutorials.startIn(lessonId, "execute")
        } else {
            Tutorials.setMode("execute")
        }
    }

    // The steps Execute would do from here on, by title; the rest stay the
    // person's.
    function plannedSteps() {
        const steps = Tutorials.steps(String(Tutorials.lessonId || ""))
        const out = []
        for (let i = Math.max(0, Tutorials.stepIndex); i < steps.length; ++i) {
            const action = String((steps[i].demo || {}).action || "")
            if (action.length > 0 && action !== "simulate") {
                out.push(String(steps[i].title || "").toLowerCase())
            }
        }
        return out
    }

    // ---- wiring -------------------------------------------------------------

    onPlayingChanged: {
        if (playing) {
            if (!practicing) {
                beginPractice()
            }
            Qt.callLater(enterStep, false)
        } else {
            endPractice()
        }
    }

    onModeChanged: {
        // Guide -> Execute at the current step ("Do it for me").
        if (playing && practicing && practiceMode !== mode) {
            practiceMode = mode
            canArrange = arrangementAvailable()
            Qt.callLater(enterStep, true)
        }
    }

    onStepChanged: {
        if (playing) {
            Qt.callLater(enterStep, false)
        }
    }

    onStepSatisfiedChanged: {
        if (stepSatisfied) {
            watchdog.stop()
        }
    }

    Timer {
        id: leadTimer

        onTriggered: root.perform()
    }

    Timer {
        id: readTimer

        onTriggered: root.advance()
    }

    Timer {
        id: watchdog

        interval: 4000
        onTriggered: {
            if (root.playing && !root.stepSatisfied) {
                root.fail("That didn't take effect. " + String(root.step.fallback || ""))
            }
        }
    }
}
