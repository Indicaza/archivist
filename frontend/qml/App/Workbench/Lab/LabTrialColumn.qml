import QtQuick
import QtQuick.Controls
import "../Studio"
import "LabFormat.js" as Fmt

// One trial, top to bottom: which variant, the answer, the checks, what
// reached the model and what it cost.
Column {
    id: root

    required property var theme
    property var trial: ({})
    property var testCase: ({})
    property var catalog: []
    property var variantOptions: []
    property color seriesColor: theme.mutedText

    readonly property var metrics: trial.metrics || ({})
    // Failed checks first, then in catalog order so the two columns line up;
    // a detail repeated by the same evaluator is shown once.
    readonly property var findings: {
        var list = (trial.findings || []).slice()
        var order = {}
        for (var i = 0; i < catalog.length; ++i)
            order[catalog[i].id] = i
        var rank = function(f) { return order[f.metric] !== undefined ? order[f.metric] : catalog.length }
        list.sort(function(a, b) {
            var failed = (a.passed === false ? 0 : 1) - (b.passed === false ? 0 : 1)
            return failed !== 0 ? failed : rank(a) - rank(b)
        })
        var seen = {}
        return list.map(function(f) {
            var key = String(f.evaluator) + "|" + String(f.detail || "")
            var copy = Object.assign({}, f)
            if (seen[key]) {
                copy.detail = ""
            }
            seen[key] = true
            return copy
        })
    }
    readonly property var ledger: (((trial.manifest || {}).assembly || {}).ledger || {}).lines || []
    readonly property real ledgerTotal: ledger.reduce(function(sum, line) { return sum + Number(line.tokens || 0) }, 0)
    readonly property var sources: (trial.received || {}).sources || []
    readonly property var relevant: ((testCase.sources || {}).relevant || [])
    readonly property var outdated: ((testCase.sources || {}).forbidden || [])
    readonly property var kindColors: ({
        "instructions": "#8f8a80",
        "current-request": "#d8d2c7",
        "conversation-history": "#79c0ff",
        "conversation-recall": "#8fa5d9",
        "attachment": "#e0a96d",
        "library-evidence": "#b7aad2",
        "wiki-knowledge": "#7ccfb8",
        "memory": "#d98fb4",
        "tool-results": "#c9b27c"
    })

    signal variantChosen(string id)

    spacing: theme.px(12)

    Row {
        width: root.width
        spacing: root.theme.px(8)

        Rectangle {
            anchors.verticalCenter: parent.verticalCenter
            width: root.theme.px(4)
            height: root.theme.px(22)
            radius: width / 2
            color: root.seriesColor
        }
        StudioSelect {
            width: Math.min(root.theme.px(280), root.width - statusTag.width - root.theme.px(24))
            theme: root.theme
            options: root.variantOptions
            current: String(root.trial.variantId || "")
            onChosen: function(id) { root.variantChosen(id) }
        }
        LabTag {
            id: statusTag

            anchors.verticalCenter: parent.verticalCenter
            theme: root.theme
            text: String(root.trial.status || "") === "completed" ? String(root.trial.trialId || "") : String(root.trial.status || "")
            tint: String(root.trial.status || "") === "completed" ? root.theme.mutedText : root.theme.warning
        }
    }

    // ---- the answer --------------------------------------------------------------

    Rectangle {
        width: root.width
        height: answer.implicitHeight + root.theme.px(22)
        radius: root.theme.radiusMedium
        color: root.theme.controlSurfaceBg
        border.width: 1
        border.color: root.theme.quietBorder

        TextEdit {
            id: answer

            x: root.theme.px(12)
            y: root.theme.px(11)
            width: parent.width - root.theme.px(24)
            readOnly: true
            selectByMouse: true
            wrapMode: TextEdit.Wrap
            textFormat: TextEdit.PlainText
            text: String(root.trial.answer || (root.trial.error ? "Failed: " + root.trial.error : "(no answer)"))
            color: root.theme.appText
            selectionColor: root.theme.accentSoft
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.textCaptionSize
        }
    }

    // ---- checks -------------------------------------------------------------------

    Column {
        width: root.width
        spacing: root.theme.px(4)

        LabEyebrow { theme: root.theme; text: "Checks" }

        Repeater {
            model: root.findings

            delegate: Row {
                id: finding

                required property var modelData

                readonly property bool judged: modelData.passed === undefined || modelData.passed === null

                width: root.width
                spacing: root.theme.px(7)

                Rectangle {
                    y: root.theme.px(5)
                    width: root.theme.px(6)
                    height: width
                    radius: width / 2
                    color: finding.modelData.passed === true ? root.theme.success
                        : finding.modelData.passed === false ? root.theme.danger : root.theme.accentBright
                }
                Text {
                    width: root.width - root.theme.px(13)
                    wrapMode: Text.WordWrap
                    textFormat: Text.PlainText
                    text: Fmt.metricInfo(root.catalog, finding.modelData.metric).label
                          + (finding.modelData.value !== undefined && finding.modelData.value !== null ? " " + Fmt.number(finding.modelData.value, Fmt.metricInfo(root.catalog, finding.modelData.metric).unit) : "")
                          + (finding.modelData.detail ? " · " + finding.modelData.detail : "")
                    color: finding.modelData.passed === false ? root.theme.appText : root.theme.mutedText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeMicro
                }
            }
        }
    }

    // ---- what the model received ----------------------------------------------------

    Column {
        width: root.width
        spacing: root.theme.px(6)
        visible: root.ledger.length > 0

        LabEyebrow {
            theme: root.theme
            text: "Context · " + Fmt.tokens(root.ledgerTotal) + " tokens by " + String(((root.trial.compiler || {}).name) || "the compiler")
        }

        // Token allocation, by kind.
        Row {
            width: root.width
            height: root.theme.px(8)

            Repeater {
                model: root.ledger.filter(function(line) { return Number(line.tokens || 0) > 0 })

                delegate: Rectangle {
                    required property var modelData

                    width: root.ledgerTotal > 0 ? root.width * Number(modelData.tokens) / root.ledgerTotal : 0
                    height: parent.height
                    color: root.kindColors[modelData.kind] || root.theme.mutedText
                    opacity: 0.85

                    HoverHandler { id: segmentHover }
                    ToolTip.visible: segmentHover.hovered
                    ToolTip.delay: 400
                    ToolTip.text: Fmt.kindLabel(modelData.kind) + ": " + modelData.tokens + " tokens" + (modelData.cap ? " of " + modelData.cap : "") + ", " + modelData.items + (modelData.items === 1 ? " item" : " items")
                }
            }
        }

        Flow {
            width: root.width
            spacing: root.theme.px(10)

            Repeater {
                model: root.ledger.filter(function(line) { return Number(line.tokens || 0) > 0 })

                delegate: Row {
                    required property var modelData

                    spacing: root.theme.px(4)

                    Rectangle {
                        anchors.verticalCenter: parent.verticalCenter
                        width: root.theme.px(7)
                        height: width
                        radius: root.theme.px(2)
                        color: root.kindColors[modelData.kind] || root.theme.mutedText
                    }
                    Text {
                        text: Fmt.kindLabel(modelData.kind) + " " + Fmt.tokens(modelData.tokens)
                        color: root.theme.mutedText
                        font.family: root.theme.bodyFontFamily
                        font.pixelSize: root.theme.typeMicro
                    }
                }
            }
        }

        // Sources that reached the model, in context or through a tool.
        Repeater {
            model: root.sources

            delegate: Row {
                id: source

                required property var modelData

                readonly property bool isRelevant: root.relevant.indexOf(String(modelData.path)) >= 0
                readonly property bool isOutdated: root.outdated.indexOf(String(modelData.path)) >= 0
                readonly property bool restricted: String(modelData.library) === "private"

                width: root.width
                spacing: root.theme.px(6)

                Text {
                    width: root.theme.px(14)
                    text: source.isRelevant ? "✓" : source.isOutdated ? "!" : source.restricted ? "✕" : "·"
                    color: source.isRelevant ? root.theme.success : source.isOutdated ? root.theme.warning : source.restricted ? root.theme.danger : root.theme.mutedText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeMicro
                }
                Text {
                    width: root.width - root.theme.px(20) - sourceTokens.width
                    text: String(modelData.library || "") + "/" + String(modelData.path || "") + (modelData.via === "tool" ? "  (searched)" : "")
                    elide: Text.ElideMiddle
                    color: source.restricted ? root.theme.danger : root.theme.appText
                    font.family: root.theme.monospaceFontFamily
                    font.pixelSize: root.theme.typeMicro
                }
                Text {
                    id: sourceTokens

                    text: Fmt.tokens(modelData.tokens)
                    color: root.theme.mutedText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeMicro
                }
            }
        }
    }

    // ---- cost ---------------------------------------------------------------------------

    Text {
        width: root.width
        wrapMode: Text.WordWrap
        text: Fmt.measured(root.metrics["efficiency.inputTokens"], Fmt.tokens) + " in · " + Fmt.measured(root.metrics["efficiency.outputTokens"], Fmt.tokens) + " out · "
              + Number(root.metrics["efficiency.requests"] || 0) + (Number(root.metrics["efficiency.requests"] || 0) === 1 ? " request · " : " requests · ")
              + "first token " + Fmt.number(root.metrics["efficiency.ttftMs"], "ms") + " · total " + Fmt.number(root.metrics["efficiency.latencyMs"], "ms")
              + " · compile " + Fmt.number(root.metrics["efficiency.compileMs"], "ms") + " · " + (root.metrics["efficiency.costMicros"] === undefined ? "cost unknown" : Fmt.money(root.metrics["efficiency.costMicros"]) + " estimated")
              + ((root.trial.toolCalls || []).length > 0 ? " · tools: " + root.trial.toolCalls.map(function(t) { return String(t.tool || t.toolId) + " " + String(t.status) }).join(", ") : "")
        color: Qt.rgba(root.theme.mutedText.r, root.theme.mutedText.g, root.theme.mutedText.b, 0.85)
        font.family: root.theme.bodyFontFamily
        font.pixelSize: root.theme.typeMicro
    }
}
