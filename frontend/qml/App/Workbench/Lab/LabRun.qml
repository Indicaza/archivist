import QtQuick
import QtQuick.Controls
import Archivist.Services 1.0
import "../../Icons"
import "../Studio"
import "LabFormat.js" as Fmt

// One run: its progress against the limits while it runs, then the verdict
// for each candidate, every metric side by side with its spread, and a grid
// of cases by variants that opens any trial. Reads only the run's records.
Item {
    id: root

    required property var theme

    property string metricGroup: "quality"
    property string exported: ""
    property var proposal: null

    readonly property var run: Lab.selectedRun
    readonly property var results: Lab.results
    readonly property var catalog: Lab.capabilities.metrics || []
    readonly property bool active: Fmt.isActive(run.status)
    readonly property var progress: run.progress || ({})
    readonly property var usage: run.usage || ({})
    readonly property var limits: run.limits || ({})
    readonly property var variants: {
        var fromResults = results.variants || []
        if (fromResults.length > 0) {
            return fromResults
        }
        return run.variants || []
    }
    readonly property var comparisons: results.comparisons || []
    readonly property var cases: Lab.selectedPlan.cases || []
    readonly property string primary: String(results.primaryMetric || ((Lab.selectedPlan.definition || {}).evaluation || {}).primaryMetric || "quality.correctness")

    signal trialRequested(string trialId)
    signal refineRequested(string text)

    function variantIndex(id) {
        for (var index = 0; index < variants.length; index += 1) {
            if (String(variants[index].id) === String(id)) {
                return index
            }
        }
        return -1
    }

    function variantLabel(id) {
        var at = variantIndex(id)
        return at >= 0 ? String(variants[at].label || variants[at].id) : String(id)
    }

    // Trials of one case and variant: [{trialId, metrics, status}].
    function cell(caseId, variantId) {
        var out = []
        var trials = Lab.trials
        for (var index = 0; index < trials.length; index += 1) {
            if (trials[index].caseId === caseId && trials[index].variantId === variantId) {
                out.push(trials[index])
            }
        }
        return out
    }

    function metricsInGroup(group) {
        var seen = {}
        var out = []
        for (var v = 0; v < variants.length; v += 1) {
            var metrics = variants[v].metrics || {}
            for (var key in metrics) {
                if (!seen[key] && String(key).indexOf(group + ".") === 0) {
                    seen[key] = true
                    out.push(key)
                }
            }
        }
        // Catalog order, so related metrics sit together.
        var order = catalog.map(function(m) { return m.id })
        out.sort(function(a, b) {
            var ia = order.indexOf(a)
            var ib = order.indexOf(b)
            return (ia < 0 ? 999 : ia) - (ib < 0 ? 999 : ib)
        })
        return out
    }

    Flickable {
        id: scroll

        anchors.fill: parent
        contentWidth: width
        contentHeight: page.implicitHeight + root.theme.px(40)
        clip: true
        boundsBehavior: Flickable.StopAtBounds

        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

        Column {
            id: page

            x: root.theme.px(20)
            y: root.theme.px(18)
            width: scroll.width - root.theme.px(40)
            spacing: root.theme.px(18)

            // ---- header ----------------------------------------------------

            Column {
                width: page.width
                spacing: root.theme.px(6)

                Row {
                    width: parent.width
                    spacing: root.theme.px(10)

                    Text {
                        id: titleText

                        width: Math.min(implicitWidth, parent.width - statusTag.width - root.theme.px(10))
                        text: String(root.run.title || root.run.experimentId || "")
                        elide: Text.ElideRight
                        color: root.theme.appText
                        font.family: root.theme.titleFontFamily
                        font.pixelSize: root.theme.typeTitle
                        font.weight: root.theme.textWeightEmphasis
                    }
                    LabTag {
                        id: statusTag

                        anchors.verticalCenter: titleText.verticalCenter
                        theme: root.theme
                        text: Fmt.statusWord(root.run.status)
                        tint: Fmt.statusColor(root.theme, root.run.status)
                    }
                }
                Text {
                    width: parent.width
                    visible: text.length > 0
                    wrapMode: Text.WordWrap
                    lineHeight: root.theme.textLineHeightCompact
                    text: String(root.run.hypothesis || "")
                    color: root.theme.mutedText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.textCaptionSize
                }
                Text {
                    width: parent.width
                    wrapMode: Text.WordWrap
                    text: {
                        var dataset = root.run.dataset || {}
                        var parts = [String(root.run.runId || "")]
                        parts.push(String(dataset.id || "") + " v" + dataset.version + " · " + String(dataset.split || "") + " · " + Number(dataset.cases || 0) + " cases")
                        parts.push(Number(root.progress.total || 0) + " trials")
                        parts.push("started by " + String(root.run.startedBy || "?") + " " + Fmt.when(root.run.startedAt || root.run.createdAt))
                        if (root.progress.elapsedMs !== undefined) {
                            parts.push((root.active ? "running for " : "took ") + Fmt.duration(root.progress.elapsedMs))
                        }
                        return parts.join("  ·  ")
                    }
                    color: Qt.rgba(root.theme.mutedText.r, root.theme.mutedText.g, root.theme.mutedText.b, 0.8)
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeMicro
                }
                Text {
                    width: parent.width
                    visible: text.length > 0
                    wrapMode: Text.WordWrap
                    text: String(root.run.statusNote || root.run.note || "")
                    color: root.theme.warning
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeCaption
                }
            }

            // ---- progress and limits ---------------------------------------

            Column {
                width: page.width
                spacing: root.theme.px(8)

                Rectangle {
                    width: parent.width
                    height: root.theme.px(4)
                    radius: height / 2
                    color: root.theme.quietBorder
                    visible: root.active || Number(root.progress.done || 0) < Number(root.progress.total || 0)

                    Rectangle {
                        width: parent.width * Math.min(1, Number(root.progress.done || 0) / Math.max(1, Number(root.progress.total || 1)))
                        height: parent.height
                        radius: height / 2
                        color: root.theme.accentBright

                        Behavior on width { NumberAnimation { duration: root.theme.motionHover; easing.type: Easing.OutCubic } }
                    }
                }

                Flow {
                    width: parent.width
                    spacing: root.theme.px(18)

                    LabMeter {
                        theme: root.theme
                        label: "Trials"
                        value: Number(root.progress.done || 0)
                        maximum: Number(root.progress.total || 0)
                        detail: {
                            var parts = []
                            if (Number(root.progress.failed || 0) > 0) {
                                parts.push(Number(root.progress.failed) + " failed")
                            }
                            if (root.active) {
                                parts.push(Number(root.progress.active || 0) + " running")
                                // From the pace so far; shown once a few trials have finished.
                                var done = Number(root.progress.done || 0)
                                var total = Number(root.progress.total || 0)
                                var elapsed = Number(root.progress.elapsedMs || 0)
                                if (done >= 3 && total > done && elapsed > 0) {
                                    parts.push("about " + Fmt.duration(elapsed / done * (total - done)) + " left")
                                }
                            }
                            return parts.join(" · ")
                        }
                    }
                    LabMeter {
                        theme: root.theme
                        label: "Requests"
                        value: Number(root.usage.requests || 0)
                        maximum: Number(root.limits.maxRequests || 0)
                        detail: Number(root.usage.refused || 0) > 0 ? Number(root.usage.refused) + (root.run.status === "cancelled" ? " refused after the stop" : " refused by a limit") : ""
                    }
                    LabMeter {
                        theme: root.theme
                        label: "Tokens"
                        value: Number(root.usage.inputTokens || 0) + Number(root.usage.outputTokens || 0)
                        maximum: Number(root.limits.maxTokens || 0)
                        format: "tokens"
                        // Unreported usage counts at its reservation: right for the limit, not a count.
                        detail: Number(root.usage.unreportedUsage || 0) > 0 ? "Unknown: " + Number(root.usage.unreportedUsage) + " reported no usage, counted at their reservation" : ""
                    }
                    LabMeter {
                        theme: root.theme
                        label: "Spent"
                        value: Number(root.usage.spentMicros || 0)
                        maximum: Number((root.run.authorization || {}).maxSpendUsd || 0) * 1000000
                        format: "money"
                        detail: Number((root.run.authorization || {}).maxSpendUsd || 0) <= 0 ? "paid requests off"
                              : Number(root.usage.unconfirmedMicros || 0) > 0 ? "includes up to " + Fmt.money(Number(root.usage.unconfirmedMicros)) + " estimated" : ""
                    }
                }

                Flow {
                    width: parent.width
                    spacing: root.theme.px(6)

                    StudioButton {
                        theme: root.theme
                        visible: root.active
                        iconName: "stop"
                        tone: "danger"
                        label: Lab.selectedRun.cancelRequested === true ? "Stopping…" : "Cancel"
                        tip: "Stops after the trials in flight; what finished is kept and summarized"
                        onClicked: Lab.cancel(String(root.run.runId))
                    }
                    StudioButton {
                        theme: root.theme
                        visible: !root.active && ["interrupted", "stopped", "cancelled", "failed"].indexOf(String(root.run.status)) >= 0
                        iconName: "play"
                        label: "Resume"
                        tip: "Runs the trials that didn't finish, keeping the rest"
                        onClicked: Lab.resume(String(root.run.runId))
                    }
                    StudioButton {
                        theme: root.theme
                        iconName: "edit"
                        label: "Refine"
                        tip: "Open this run's definition as a new experiment"
                        onClicked: root.refineRequested(Lab.definitionText(String(root.run.runId)))
                    }
                    StudioButton {
                        theme: root.theme
                        visible: !root.active && root.comparisons.length > 0
                        iconName: "arrow-right"
                        label: "Propose a follow-up"
                        tip: "Draft the next experiment from these results"
                        onClicked: root.proposal = Lab.propose(String(root.run.runId))
                    }
                    StudioButton {
                        theme: root.theme
                        visible: !root.active && root.comparisons.length > 0
                        iconName: "file-markdown"
                        label: "Report"
                        tip: "The findings in Markdown (report.md)"
                        onClicked: root.exported = Lab.exportRun(String(root.run.runId), "md")
                    }
                    StudioButton {
                        theme: root.theme
                        visible: !root.active && root.comparisons.length > 0
                        iconName: "file-spreadsheet"
                        label: "CSV"
                        tip: "One row per trial with every metric"
                        onClicked: root.exported = Lab.exportRun(String(root.run.runId), "csv")
                    }
                    StudioButton {
                        theme: root.theme
                        visible: !root.active && root.comparisons.length > 0
                        iconName: "code"
                        label: "JSON"
                        tip: "Run, plan, results, trials and ratings in one file"
                        onClicked: root.exported = Lab.exportRun(String(root.run.runId), "json")
                    }
                    StudioButton {
                        theme: root.theme
                        iconName: "folder-open"
                        label: "Folder"
                        tip: "The run's records"
                        onClicked: Qt.openUrlExternally("file://" + Lab.runFolder(String(root.run.runId)))
                    }
                }

                Text {
                    width: parent.width
                    visible: root.exported.length > 0
                    text: "Wrote " + root.exported
                    elide: Text.ElideMiddle
                    color: root.theme.success
                    font.family: root.theme.monospaceFontFamily
                    font.pixelSize: root.theme.typeMicro
                }
            }

            // ---- a proposed follow-up -----------------------------------------

            Rectangle {
                visible: root.proposal !== null && root.proposal.definition !== undefined
                width: page.width
                height: proposalColumn.implicitHeight + root.theme.px(22)
                radius: root.theme.radiusMedium
                color: Qt.rgba(root.theme.accent.r, root.theme.accent.g, root.theme.accent.b, 0.08)
                border.width: 1
                border.color: Qt.rgba(root.theme.accent.r, root.theme.accent.g, root.theme.accent.b, 0.35)

                Column {
                    id: proposalColumn

                    x: root.theme.px(14)
                    y: root.theme.px(11)
                    width: parent.width - root.theme.px(28)
                    spacing: root.theme.px(6)

                    Text {
                        text: "Next: " + String(((root.proposal || {}).definition || {}).title || "")
                        color: root.theme.appText
                        font.family: root.theme.bodyFontFamily
                        font.pixelSize: root.theme.textControlSize
                        font.weight: root.theme.textWeightEmphasis
                    }
                    Repeater {
                        model: (root.proposal || {}).rationale || []

                        delegate: Text {
                            required property var modelData

                            width: proposalColumn.width
                            wrapMode: Text.WordWrap
                            text: "• " + String(modelData)
                            color: root.theme.mutedText
                            font.family: root.theme.bodyFontFamily
                            font.pixelSize: root.theme.typeCaption
                        }
                    }
                    Row {
                        spacing: root.theme.px(6)

                        StudioButton {
                            theme: root.theme
                            tone: "accent"
                            iconName: "edit"
                            label: "Open in the designer"
                            onClicked: {
                                var text = String(root.proposal.yaml || "")
                                root.proposal = null
                                root.refineRequested(text)
                            }
                        }
                        StudioButton {
                            theme: root.theme
                            label: "Dismiss"
                            onClicked: root.proposal = null
                        }
                    }
                }
            }

            // ---- verdicts ----------------------------------------------------

            LabEyebrow {
                theme: root.theme
                visible: root.comparisons.length > 0
                text: "Verdicts on " + Fmt.metricInfo(root.catalog, root.primary).label.toLowerCase()
            }

            Text {
                width: page.width
                visible: text.length > 0
                wrapMode: Text.WordWrap
                text: Fmt.runAnswer(root.comparisons, function(c) { return String(c.label || c.candidateId) })
                color: root.theme.appText
                lineHeight: root.theme.textLineHeightCompact
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.textControlSize
            }

            Flow {
                width: page.width
                spacing: root.theme.px(10)
                visible: root.comparisons.length > 0

                Repeater {
                    model: root.comparisons

                    delegate: Rectangle {
                        id: verdictCard

                        required property var modelData

                        readonly property var main: (modelData.metrics || {})[root.primary] || ({})
                        readonly property var info: Fmt.metricInfo(root.catalog, root.primary)
                        readonly property color tint: Fmt.verdictColor(root.theme, modelData.verdict)
                        readonly property int columns: page.width > root.theme.px(900) ? 3 : page.width > root.theme.px(560) ? 2 : 1

                        width: (page.width - root.theme.px(10) * (columns - 1)) / columns
                        height: verdictColumn.implicitHeight + root.theme.px(24)
                        radius: root.theme.radiusMedium
                        color: root.theme.workspaceBgDeep
                        border.width: 1
                        border.color: Qt.rgba(tint.r, tint.g, tint.b, 0.35)

                        Rectangle {
                            width: root.theme.px(3)
                            height: parent.height - root.theme.px(20)
                            anchors.verticalCenter: parent.verticalCenter
                            x: 0
                            radius: width / 2
                            color: Fmt.seriesColor(root.theme, root.variantIndex(verdictCard.modelData.candidateId))
                        }

                        Column {
                            id: verdictColumn

                            x: root.theme.px(14)
                            y: root.theme.px(12)
                            width: parent.width - root.theme.px(28)
                            spacing: root.theme.px(6)

                            Row {
                                width: parent.width
                                spacing: root.theme.px(8)

                                Text {
                                    width: parent.width - verdictTag.width - root.theme.px(8)
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: String(verdictCard.modelData.label || verdictCard.modelData.candidateId)
                                    elide: Text.ElideRight
                                    color: root.theme.appText
                                    font.family: root.theme.bodyFontFamily
                                    font.pixelSize: root.theme.textControlSize
                                    font.weight: root.theme.textWeightEmphasis
                                }
                                LabTag {
                                    id: verdictTag

                                    anchors.verticalCenter: parent.verticalCenter
                                    theme: root.theme
                                    text: Fmt.verdictGlyph(verdictCard.modelData.verdict) + "  " + Fmt.verdictWord(verdictCard.modelData.verdict)
                                    tint: verdictCard.tint
                                }
                            }

                            Row {
                                spacing: root.theme.px(8)

                                Text {
                                    anchors.baseline: deltaText.baseline
                                    text: Fmt.number(verdictCard.main.baseline, verdictCard.info.unit) + " → " + Fmt.number(verdictCard.main.candidate, verdictCard.info.unit)
                                    color: root.theme.appText
                                    font.family: root.theme.bodyFontFamily
                                    font.pixelSize: root.theme.typeTitle
                                }
                                Text {
                                    id: deltaText

                                    text: Fmt.signedNumber(verdictCard.main.delta, verdictCard.info.unit)
                                    color: verdictCard.main.direction === "better" ? root.theme.success
                                        : verdictCard.main.direction === "worse" ? root.theme.danger : root.theme.mutedText
                                    font.family: root.theme.bodyFontFamily
                                    font.pixelSize: root.theme.textCaptionSize
                                    font.weight: root.theme.textWeightEmphasis
                                }
                            }

                            // How far the evidence goes: interval, cases (not trials), coverage.
                            Text {
                                width: parent.width
                                wrapMode: Text.WordWrap
                                textFormat: Text.StyledText
                                text: {
                                    var c = verdictCard.modelData
                                    var coverage = c.coverage || {}
                                    var ci = verdictCard.main.deltaCi95 || []
                                    var parts = []
                                    if (ci.length === 2) {
                                        parts.push("95% interval " + Fmt.signedNumber(ci[0], verdictCard.info.unit) + " to " + Fmt.signedNumber(ci[1], verdictCard.info.unit))
                                    }
                                    parts.push(Number(c.matchedCases || 0) + " cases: " + Number(c.wins || 0) + " better, " + Number(c.ties || 0) + " same, " + Number(c.losses || 0) + " worse")
                                    if (coverage.planned !== undefined && !coverage.complete) {
                                        parts.push("<font color='" + root.theme.warning + "'>" + Number(coverage.evaluated || 0) + " of " + Number(coverage.planned) + " trials evaluated</font>")
                                    }
                                    // From the cases the run evaluated (Lab evidenceOf): a mixed or
                                    // unknown selection is never shown as exploratory.
                                    parts.push(c.evidence === "confirmatory" || c.evidence === "exploratory" || c.evidence === "diagnostic"
                                               || c.evidence === "incomplete" ? String(c.evidence) : "unknown standing")
                                    return parts.join(" · ")
                                }
                                color: root.theme.mutedText
                                lineHeight: root.theme.textLineHeightCompact
                                font.family: root.theme.bodyFontFamily
                                font.pixelSize: root.theme.typeMicro

                                HoverHandler { id: evidenceHover }
                                ToolTip.visible: evidenceHover.hovered && String(verdictCard.modelData.summary || "").length > 0
                                ToolTip.delay: 700
                                ToolTip.text: [String(verdictCard.modelData.summary || "")].concat((verdictCard.modelData.reasons || []).filter(function(r) { return String(r).indexOf("Coverage is incomplete") === 0 })).join("\n\n")
                            }

                            Repeater {
                                model: (verdictCard.modelData.gates || []).filter(function(g) { return g.passed === false })

                                delegate: Text {
                                    required property var modelData

                                    width: verdictColumn.width
                                    wrapMode: Text.WordWrap
                                    text: modelData.reason ? String(modelData.reason) : "Failed gate: " + String(modelData.label)
                                    color: root.theme.danger
                                    font.family: root.theme.bodyFontFamily
                                    font.pixelSize: root.theme.typeMicro
                                }
                            }
                            Repeater {
                                model: (verdictCard.modelData.gates || []).some(function(g) { return g.passed === false }) ? [] : (verdictCard.modelData.reasons || []).filter(function(r) { return String(r).indexOf("Coverage is incomplete") !== 0 }).slice(0, 3)

                                delegate: Text {
                                    required property var modelData

                                    width: verdictColumn.width
                                    wrapMode: Text.WordWrap
                                    text: String(modelData)
                                    color: root.theme.mutedText
                                    font.family: root.theme.bodyFontFamily
                                    font.pixelSize: root.theme.typeMicro
                                }
                            }

                            // The cases it did worse on, each opening its first trial.
                            Flow {
                                width: verdictColumn.width
                                spacing: root.theme.px(6)
                                visible: (verdictCard.modelData.regressions || []).length > 0

                                Text {
                                    text: "Worse on"
                                    color: root.theme.mutedText
                                    font.family: root.theme.bodyFontFamily
                                    font.pixelSize: root.theme.typeMicro
                                }
                                Repeater {
                                    model: (verdictCard.modelData.regressions || []).slice(0, 6)

                                    delegate: Text {
                                        required property var modelData

                                        readonly property string trialId: (modelData.candidateTrials || [])[0] || ""

                                        text: String(modelData.caseId)
                                        color: regressionHover.hovered ? root.theme.appText : root.theme.warning
                                        font.family: root.theme.monospaceFontFamily
                                        font.pixelSize: root.theme.typeMicro
                                        font.underline: regressionHover.hovered

                                        HoverHandler {
                                            id: regressionHover
                                            cursorShape: Qt.PointingHandCursor
                                        }
                                        TapHandler {
                                            onTapped: if (parent.trialId.length > 0) root.trialRequested(parent.trialId)
                                        }
                                        ToolTip.visible: regressionHover.hovered
                                        ToolTip.delay: 700
                                        ToolTip.text: "Open trial " + trialId + " (baseline " + (modelData.baselineTrials || []).join(", ") + ")"
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // ---- metrics -------------------------------------------------------

            Item {
                width: page.width
                height: groupPicker.height
                visible: root.variants.length > 0 && (root.variants[0].metrics !== undefined)

                LabEyebrow {
                    theme: root.theme
                    anchors.verticalCenter: parent.verticalCenter
                    text: "Every measurement"
                }
                StudioSegmented {
                    id: groupPicker

                    anchors.right: parent.right
                    theme: root.theme
                    fill: false
                    current: root.metricGroup
                    options: [
                        { id: "quality", label: "Quality" },
                        { id: "efficiency", label: "Efficiency" },
                        { id: "reliability", label: "Reliability" }
                    ]
                    onChosen: function(id) { root.metricGroup = id }
                }
            }

            // Legend: one swatch per variant.
            Flow {
                width: page.width
                spacing: root.theme.px(14)
                visible: root.variants.length > 0 && (root.variants[0].metrics !== undefined)

                Repeater {
                    model: root.variants

                    delegate: Row {
                        required property var modelData
                        required property int index

                        spacing: root.theme.px(6)

                        Rectangle {
                            anchors.verticalCenter: parent.verticalCenter
                            width: root.theme.px(10)
                            height: width
                            radius: root.theme.px(2)
                            color: Fmt.seriesColor(root.theme, index)
                        }
                        Text {
                            text: String(modelData.label || modelData.id) + (index === 0 ? " (baseline)" : "")
                            color: root.theme.mutedText
                            font.family: root.theme.bodyFontFamily
                            font.pixelSize: root.theme.typeCaption
                        }
                    }
                }
            }

            Flow {
                width: page.width
                spacing: root.theme.px(12)
                visible: root.variants.length > 0 && (root.variants[0].metrics !== undefined)

                Repeater {
                    model: root.metricsInGroup(root.metricGroup)

                    delegate: LabMetricChart {
                        required property var modelData

                        readonly property int columns: page.width > root.theme.px(900) ? 3 : page.width > root.theme.px(560) ? 2 : 1

                        theme: root.theme
                        width: (page.width - root.theme.px(12) * (columns - 1)) / columns
                        info: Fmt.metricInfo(root.catalog, modelData)
                        variants: root.variants
                        primary: modelData === root.primary
                    }
                }
            }

            // ---- cases × variants ---------------------------------------------

            LabEyebrow {
                theme: root.theme
                visible: root.cases.length > 0
                text: "Cases · " + Fmt.metricInfo(root.catalog, root.primary).label.toLowerCase() + " per variant (click to inspect)"
            }

            LabCaseGrid {
                width: page.width
                visible: root.cases.length > 0
                theme: root.theme
                cases: root.cases
                variants: root.variants
                trials: Lab.trials
                metric: root.primary
                onTrialRequested: function(trialId) { root.trialRequested(trialId) }
            }

            // ---- provenance ----------------------------------------------------

            Text {
                width: page.width
                wrapMode: Text.WordWrap
                visible: root.results.provenance !== undefined
                text: {
                    var p = root.results.provenance || {}
                    var notes = (root.results.notes || []).join(" ")
                    // Only what was recorded: a build outside Git has no revision.
                    var parts = []
                    if (p.sourceRevision)
                        parts.push("Source " + String(p.sourceRevision).slice(0, 10) + (p.sourceDirty ? " (with local changes)" : "") + (p.branch ? " on " + p.branch : ""))
                    if (p.qt)
                        parts.push("Qt " + p.qt)
                    for (var key of ["os", "engineVersion", "mockModels"]) {
                        if (p[key])
                            parts.push(String(p[key]))
                    }
                    parts.push("seed " + String(root.results.seed))
                    return notes + (notes.length > 0 ? "\n" : "") + parts.join(" · ")
                }
                color: Qt.rgba(root.theme.mutedText.r, root.theme.mutedText.g, root.theme.mutedText.b, 0.75)
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.typeMicro
                lineHeight: root.theme.textLineHeightCompact
            }
        }
    }
}
