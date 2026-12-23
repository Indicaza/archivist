import QtQuick
import QtQuick.Controls
import Archivist.Services 1.0
import "../../Icons"

// Trying the draft out. A test runs the swarm, exactly as drafted, on an
// objective in a disposable profile of its own: nothing it does reaches
// your conversations, memories or Libraries, and the folder is deleted when
// it ends. Each run records the draft it used, so a later edit never
// changes what an earlier result means.
//
// Paid providers send nothing until you allow spending here, with a limit.
// That switch exists only in this view; the conversation cannot flip it.
Item {
    id: root

    required property var theme

    property string opened: ""
    property string problem: ""
    property int repeats: 1
    // Comparing variants: "@agent.field", or "" to run the draft as it is.
    property string compareTarget: ""
    readonly property var cost: { Studio.revision; return Studio.open ? Studio.costProfile() : ({}) }
    readonly property bool paid: cost.paid === true
    readonly property var spending: Studio.spending
    // Fields of this draft that have two or more variants to line up.
    readonly property var comparable: {
        Studio.revision
        var out = []
        if (!Studio.open) {
            return out
        }
        var fields = ["personality", "role", "summary"]
        for (var index = 0; index < Studio.nodes.count; index += 1) {
            var node = Studio.nodes.get(index)
            if (Number(node.variantCount || 0) < 2) {
                continue
            }
            for (var f = 0; f < fields.length; f += 1) {
                var variants = Studio.variants(String(node.id), fields[f])
                if (variants.length >= 2) {
                    var names = []
                    for (var v = 0; v < variants.length; v += 1) {
                        names.push(String(variants[v].name))
                    }
                    out.push({ id: "@" + node.id + "." + fields[f], label: String(node.name) + " · " + fields[f], names: names })
                }
            }
        }
        return out
    }
    readonly property var comparing: {
        for (var index = 0; index < comparable.length; index += 1) {
            if (comparable[index].id === compareTarget) {
                return comparable[index]
            }
        }
        return null
    }

    signal observatoryRequested()

    function money(micros) {
        var value = Number(micros || 0) / 1000000
        return "$" + (value >= 1 ? value.toFixed(2) : value.toFixed(value === 0 ? 2 : 4))
    }

    function seconds(ms) {
        var value = Number(ms || 0)
        return value >= 1000 ? (value / 1000).toFixed(1) + " s" : Math.round(value) + " ms"
    }

    function statusWord(run) {
        switch (String(run.status)) {
        case "queued": return "Waiting"
        case "running": return "Running"
        case "completed": return "Completed"
        case "failed": return "Failed"
        case "cancelled": return "Cancelled"
        case "refused": return "Not started"
        }
        return String(run.status)
    }

    function statusColor(run) {
        switch (String(run.status)) {
        case "completed": return theme.success
        case "failed": return theme.danger
        case "refused": return theme.warning
        case "running":
        case "queued": return theme.accentBright
        }
        return theme.mutedText
    }

    function start() {
        var options = { repeats: root.repeats }
        if (root.comparing !== null) {
            options.compare = { target: root.comparing.id, names: root.comparing.names }
        }
        var result = Studio.startTest(objective.text, options)
        root.problem = result.ok === false ? String(result.message || "The test could not start.") : ""
        if (result.ok !== false && result.runIds !== undefined && result.runIds.length > 0) {
            root.opened = String(result.runIds[0])
        }
    }

    // Lets another surface line up a comparison ("Test" on a variant).
    function compare(target) {
        root.compareTarget = target
    }

    Rectangle {
        anchors.fill: parent
        color: root.theme.workspaceBg
    }

    Text {
        anchors.centerIn: parent
        visible: !Studio.open
        text: "Open a Studio draft to test it."
        color: root.theme.mutedText
        font.family: root.theme.bodyFontFamily
        font.pixelSize: root.theme.textCaptionSize
    }

    Flickable {
        id: scroll

        anchors.fill: parent
        visible: Studio.open
        contentWidth: width
        contentHeight: page.implicitHeight + root.theme.px(28)
        clip: true
        boundsBehavior: Flickable.StopAtBounds

        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

        Column {
            id: page

            x: root.theme.px(14)
            y: root.theme.px(14)
            width: scroll.width - root.theme.px(28)
            spacing: root.theme.px(10)

            StudioField {
                id: objective

                theme: root.theme
                width: page.width
                label: "Objective"
                multiline: true
                minLines: 2
                maxLines: 6
                placeholder: "What should the swarm do in this test?"
            }

            // What to run.
            Flow {
                width: page.width
                spacing: root.theme.px(6)

                StudioSegmented {
                    theme: root.theme
                    fill: false
                    current: String(root.repeats)
                    options: [
                        { id: "1", label: "Once" },
                        { id: "2", label: "Twice", tip: "Run the same thing twice to see how much it varies" },
                        { id: "3", label: "3 times" }
                    ]
                    onChosen: function(id) { root.repeats = Number(id) }
                }

                Repeater {
                    model: root.comparable

                    delegate: StudioButton {
                        required property var modelData

                        theme: root.theme
                        height: root.theme.px(28)
                        iconName: "variants"
                        checked: root.compareTarget === modelData.id
                        tone: checked ? "accent" : "plain"
                        label: "Compare " + modelData.label + " (" + modelData.names.length + ")"
                        tip: "Run the same objective once per variant: " + modelData.names.join(", ")
                        onClicked: root.compareTarget = checked ? "" : modelData.id
                    }
                }
            }

            // Spending: nothing paid is sent without this.
            Rectangle {
                visible: root.paid
                width: page.width
                height: spendColumn.implicitHeight + root.theme.px(18)
                radius: root.theme.radiusSmall
                color: root.theme.workspaceBgDeep
                border.width: 1
                border.color: root.spending.allowed === true ? root.theme.quietBorder : Qt.rgba(root.theme.warning.r, root.theme.warning.g, root.theme.warning.b, 0.45)

                Column {
                    id: spendColumn

                    x: root.theme.px(10)
                    y: root.theme.px(9)
                    width: parent.width - root.theme.px(20)
                    spacing: root.theme.px(7)

                    Text {
                        width: parent.width
                        wrapMode: Text.WordWrap
                        lineHeight: root.theme.textLineHeightCompact
                        text: root.spending.allowed === true
                            ? "Spending allowed up to " + root.money(root.spending.limitMicros) + " for this session. " + root.money(root.spending.spentMicros) + " spent, " + root.money(root.spending.remainingMicros) + " left."
                            : "This draft uses a paid provider (" + (root.cost.providers || []).join(", ") + "). Nothing is sent until you allow spending and set a limit."
                        color: root.theme.appText
                        font.family: root.theme.bodyFontFamily
                        font.pixelSize: root.theme.textCaptionSize
                    }

                    Row {
                        spacing: root.theme.px(6)

                        StudioField {
                            id: limit

                            theme: root.theme
                            width: root.theme.px(84)
                            placeholder: "$ limit"
                            value: "0.50"
                        }
                        StudioButton {
                            theme: root.theme
                            height: root.theme.px(28)
                            tone: "accent"
                            label: root.spending.allowed === true ? "Set a new limit" : "Allow spending"
                            tip: "Runs stop before they would pass this limit"
                            onClicked: {
                                var dollars = parseFloat(String(limit.text).replace(/[^0-9.]/g, ""))
                                if (isNaN(dollars) || dollars <= 0) {
                                    root.problem = "Enter a limit in dollars, such as 0.50."
                                    return
                                }
                                root.problem = ""
                                Studio.authorizeSpending(dollars)
                            }
                        }
                        StudioButton {
                            theme: root.theme
                            height: root.theme.px(28)
                            visible: root.spending.allowed === true
                            label: "Stop allowing"
                            onClicked: Studio.revokeSpending()
                        }
                    }
                }
            }

            Row {
                width: page.width
                spacing: root.theme.px(8)

                StudioButton {
                    id: go

                    theme: root.theme
                    height: root.theme.px(30)
                    tone: "accent"
                    iconName: "play"
                    enabled: Studio.executable && objective.text.trim().length > 0
                    label: root.comparing !== null ? "Run " + root.comparing.names.length * root.repeats + " tests"
                        : root.repeats > 1 ? "Run " + root.repeats + " tests" : "Run the test"
                    tip: Studio.executable ? "Runs the draft as it is now, in a disposable profile" : "The draft can't run yet: see what is wrong in the inspector"
                    onClicked: root.start()
                }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    width: parent.width - go.width - parent.spacing
                    wrapMode: Text.WordWrap
                    text: !Studio.executable ? "The draft can't run yet. Select nothing on the canvas to see why."
                        : "Runs in its own disposable profile. Your conversations, memories and Libraries are not touched."
                    color: Qt.rgba(root.theme.mutedText.r, root.theme.mutedText.g, root.theme.mutedText.b, 0.85)
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeMicro
                }
            }

            Text {
                visible: root.problem.length > 0
                width: page.width
                wrapMode: Text.WordWrap
                text: root.problem
                color: root.theme.danger
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.textCaptionSize
            }

            Rectangle {
                width: page.width
                height: 1
                color: root.theme.quietBorder
            }

            Row {
                width: page.width

                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    width: parent.width - watch.width
                    text: Studio.runs.length === 0 ? "No tests yet" : "Results"
                    color: root.theme.mutedText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeEyebrow
                    font.letterSpacing: root.theme.textTrackingCaps
                    font.capitalization: Font.AllUppercase
                }
                StudioButton {
                    id: watch

                    theme: root.theme
                    iconName: "history"
                    label: "Observatory"
                    tip: "Timing of Studio runs, live"
                    onClicked: root.observatoryRequested()
                }
            }

            Repeater {
                model: Studio.runs

                delegate: Rectangle {
                    id: card

                    required property var modelData
                    required property int index

                    readonly property var run: modelData
                    readonly property var result: run.result || ({})
                    readonly property var usage: result.usage || ({})
                    readonly property bool live: String(run.status) === "running" || String(run.status) === "queued"
                    readonly property bool isOpen: root.opened === String(run.id)
                    // Runs started together sit together.
                    readonly property bool grouped: String(run.groupId || "").length > 0
                        && index > 0 && String(Studio.runs[index - 1].groupId || "") === String(run.groupId)

                    width: page.width
                    height: body.implicitHeight + root.theme.px(16)
                    radius: root.theme.radiusSmall
                    color: isOpen ? root.theme.surfaceBg : cardArea.containsMouse ? root.theme.surfaceBg : "transparent"
                    border.width: 1
                    border.color: isOpen ? root.theme.panelBorder : root.theme.quietBorder

                    MouseArea {
                        id: cardArea

                        anchors.fill: parent
                        hoverEnabled: true
                        onClicked: root.opened = card.isOpen ? "" : String(card.run.id)
                    }

                    Column {
                        id: body

                        x: root.theme.px(10)
                        y: root.theme.px(8)
                        width: parent.width - root.theme.px(20)
                        spacing: root.theme.px(5)

                        Row {
                            width: parent.width
                            spacing: root.theme.px(7)

                            Rectangle {
                                id: dot

                                anchors.verticalCenter: parent.verticalCenter
                                width: 7
                                height: 7
                                radius: 3.5
                                color: root.statusColor(card.run)

                                SequentialAnimation on opacity {
                                    running: card.live && root.visible
                                    loops: Animation.Infinite
                                    alwaysRunToEnd: true
                                    NumberAnimation { from: 1; to: 0.35; duration: 700 }
                                    NumberAnimation { from: 0.35; to: 1; duration: 700 }
                                }
                            }
                            Text {
                                id: headline

                                anchors.verticalCenter: parent.verticalCenter
                                width: parent.width - dot.width - facts.width - stopButton.width - parent.spacing * 3
                                elide: Text.ElideRight
                                text: (String(card.run.label || "").length > 0 ? card.run.label + "  ·  " : "") + root.statusWord(card.run)
                                    + "  ·  " + String(card.run.objective || "")
                                color: root.theme.appText
                                font.family: root.theme.bodyFontFamily
                                font.pixelSize: root.theme.textCaptionSize
                            }
                            Text {
                                id: facts

                                anchors.verticalCenter: parent.verticalCenter
                                text: card.live ? "" : [
                                    card.result.latencyMs !== undefined ? root.seconds(card.result.latencyMs) : "",
                                    card.usage.inputTokens !== undefined ? (Number(card.usage.inputTokens) + Number(card.usage.outputTokens)) + " tok" : "",
                                    card.usage.costMicros !== undefined ? root.money(card.usage.costMicros) : ""
                                ].filter(function(part) { return part.length > 0 }).join("  ·  ")
                                color: root.theme.mutedText
                                font.family: root.theme.monospaceFontFamily
                                font.pixelSize: root.theme.typeMicro
                            }
                            StudioButton {
                                id: stopButton

                                theme: root.theme
                                visible: card.live
                                width: visible ? implicitWidth : 0
                                height: root.theme.px(20)
                                iconName: "stop"
                                label: "Stop"
                                onClicked: Studio.cancelRun(String(card.run.id))
                            }
                        }

                        Text {
                            visible: text.length > 0
                            width: parent.width
                            wrapMode: Text.WordWrap
                            maximumLineCount: card.isOpen ? 60 : 2
                            elide: Text.ElideRight
                            lineHeight: root.theme.textLineHeightCompact
                            text: String(card.run.errorMessage || "").length > 0 ? String(card.run.errorMessage)
                                : String((card.result.outcome || {}).summary || "")
                            color: String(card.run.errorMessage || "").length > 0 ? (String(card.run.status) === "refused" ? root.theme.warning : root.theme.danger) : root.theme.mutedText
                            font.family: root.theme.bodyFontFamily
                            font.pixelSize: root.theme.textCaptionSize
                        }

                        // ---- opened: who did what ----
                        Column {
                            visible: card.isOpen && !card.live
                            width: parent.width
                            spacing: root.theme.px(3)
                            topPadding: root.theme.px(4)

                            Text {
                                width: parent.width
                                wrapMode: Text.WordWrap
                                text: "Used " + (Number(card.run.savedVersion) > 0 ? "version " + card.run.savedVersion : "the draft at edit " + card.run.draftRevision + " (not a saved version)")
                                    + ". Models: " + Object.keys(card.run.models || {}).map(function(key) { return key + " on " + card.run.models[key] }).join(", ") + "."
                                color: Qt.rgba(root.theme.mutedText.r, root.theme.mutedText.g, root.theme.mutedText.b, 0.85)
                                font.family: root.theme.bodyFontFamily
                                font.pixelSize: root.theme.typeMicro
                            }

                            Repeater {
                                model: card.isOpen ? (card.result.tasks || []) : []

                                delegate: Item {
                                    required property var modelData

                                    width: body.width
                                    height: taskColumn.implicitHeight + root.theme.px(6)

                                    Rectangle {
                                        x: Number(parent.modelData.depth || 0) * root.theme.px(12)
                                        y: root.theme.px(7)
                                        width: 5
                                        height: 5
                                        radius: 2.5
                                        color: String(parent.modelData.status) === "completed" ? root.theme.success
                                            : String(parent.modelData.status) === "failed" ? root.theme.danger : root.theme.mutedText
                                    }
                                    Column {
                                        id: taskColumn

                                        x: Number(parent.modelData.depth || 0) * root.theme.px(12) + root.theme.px(12)
                                        y: root.theme.px(2)
                                        width: parent.width - x
                                        spacing: 1

                                        Text {
                                            width: parent.width
                                            elide: Text.ElideRight
                                            textFormat: Text.StyledText
                                            text: "<b>" + Studio.labelFor("@" + String(parent.parent.modelData.memberId)) + "</b>  " + String(parent.parent.modelData.title || "")
                                                + "  <font color=\"" + root.theme.mutedText + "\">" + root.seconds(parent.parent.modelData.durationMs)
                                                + " · " + (Number(parent.parent.modelData.inputTokens) + Number(parent.parent.modelData.outputTokens)) + " tok · " + root.money(parent.parent.modelData.costMicros) + "</font>"
                                            color: root.theme.appText
                                            font.family: root.theme.bodyFontFamily
                                            font.pixelSize: root.theme.typeEyebrow
                                        }
                                        Text {
                                            visible: text.length > 0
                                            width: parent.width
                                            wrapMode: Text.WordWrap
                                            maximumLineCount: 6
                                            elide: Text.ElideRight
                                            text: String(parent.parent.modelData.reason || "").length > 0 ? String(parent.parent.modelData.reason) : String(parent.parent.modelData.summary || "")
                                            color: String(parent.parent.modelData.reason || "").length > 0 ? root.theme.warning : root.theme.mutedText
                                            font.family: root.theme.bodyFontFamily
                                            font.pixelSize: root.theme.typeEyebrow
                                        }
                                    }
                                }
                            }

                            Text {
                                visible: (card.result.tools || []).length > 0
                                width: parent.width
                                wrapMode: Text.WordWrap
                                topPadding: root.theme.px(3)
                                text: "Tools: " + (card.result.tools || []).map(function(tool) {
                                    return tool.toolId + " (" + tool.status + (String(tool.errorCode || "").length > 0 ? ", " + tool.errorCode : "") + ")"
                                }).join(", ")
                                color: root.theme.mutedText
                                font.family: root.theme.monospaceFontFamily
                                font.pixelSize: root.theme.typeMicro
                            }
                            Text {
                                visible: (card.result.artifacts || []).length > 0
                                width: parent.width
                                wrapMode: Text.WordWrap
                                text: "Artifacts: " + (card.result.artifacts || []).map(function(artifact) {
                                    return String(artifact.title || artifact.path || artifact.kind || "one")
                                }).join(", ")
                                color: root.theme.mutedText
                                font.family: root.theme.bodyFontFamily
                                font.pixelSize: root.theme.typeMicro
                            }
                        }
                    }
                }
            }
        }
    }
}
