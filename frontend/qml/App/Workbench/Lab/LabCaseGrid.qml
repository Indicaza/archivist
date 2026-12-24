import QtQuick
import QtQuick.Controls
import "LabFormat.js" as Fmt

// Cases down, variants across. Each cell is one case answered by one
// variant over every repetition: its colour is the mean of the metric
// (red to green), its text how many repetitions passed. Click a cell to
// open its first trial; differences between variants show as a change of
// colour along a row.
Column {
    id: root

    required property var theme
    property var cases: []
    property var variants: []
    property var trials: []
    property string metric: "quality.correctness"

    signal trialRequested(string trialId)

    readonly property real labelWidth: Math.min(theme.px(260), width * 0.38)
    readonly property real cellWidth: variants.length === 0 ? 0 : Math.max(theme.px(34), Math.min(theme.px(120), (width - labelWidth) / variants.length - theme.px(3)))
    // caseId -> variantId -> [trial summaries]
    readonly property var index: {
        var out = {}
        for (var i = 0; i < trials.length; i += 1) {
            var t = trials[i]
            var byCase = out[t.caseId] || (out[t.caseId] = {})
            var list = byCase[t.variantId] || (byCase[t.variantId] = [])
            list.push(t)
        }
        return out
    }

    spacing: theme.px(3)

    // Variant names.
    Row {
        spacing: root.theme.px(3)

        Item { width: root.labelWidth; height: 1 }
        Repeater {
            model: root.variants

            delegate: Text {
                required property var modelData
                required property int index

                width: root.cellWidth
                height: implicitHeight + root.theme.px(4)
                text: String(modelData.label || modelData.id)
                elide: Text.ElideRight
                horizontalAlignment: Text.AlignHCenter
                color: Fmt.seriesColor(root.theme, index)
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.typeMicro
                font.weight: root.theme.textWeightEmphasis
            }
        }
    }

    Repeater {
        model: root.cases

        delegate: Row {
            id: caseRow

            required property var modelData

            readonly property var byVariant: root.index[String(modelData.id)] || ({})

            spacing: root.theme.px(3)

            Item {
                width: root.labelWidth
                height: root.theme.px(24)

                Text {
                    id: caseName

                    anchors.verticalCenter: parent.verticalCenter
                    width: parent.width - root.theme.px(8)
                    text: String(caseRow.modelData.id) + "  " + (caseRow.modelData.tags || []).join(", ")
                    elide: Text.ElideRight
                    color: root.theme.appText
                    font.family: root.theme.monospaceFontFamily
                    font.pixelSize: root.theme.typeMicro
                }
                HoverHandler { id: caseHover }
                ToolTip.visible: caseHover.hovered
                ToolTip.delay: 700
                ToolTip.text: String(caseRow.modelData.question || "")
            }

            Repeater {
                model: root.variants

                delegate: Rectangle {
                    id: cellRect

                    required property var modelData

                    readonly property var list: caseRow.byVariant[String(modelData.id)] || []
                    readonly property real score: Fmt.mean(list, root.metric)
                    readonly property int passed: list.filter(function(t) { return Number((t.metrics || {})[root.metric]) >= 0.999 }).length
                    readonly property bool failedRun: list.some(function(t) { return t.status !== "completed" })

                    width: root.cellWidth
                    height: root.theme.px(24)
                    radius: root.theme.px(3)
                    color: list.length === 0 ? Qt.rgba(root.theme.quietBorder.r, root.theme.quietBorder.g, root.theme.quietBorder.b, 0.35) : Fmt.scoreColor(root.theme, score)
                    border.width: cellHover.hovered ? 1 : 0
                    border.color: root.theme.appText

                    Text {
                        anchors.centerIn: parent
                        visible: cellRect.list.length > 0 && root.cellWidth > root.theme.px(40)
                        text: cellRect.failedRun ? "!" : cellRect.passed + "/" + cellRect.list.length
                        color: cellRect.failedRun ? root.theme.warning : root.theme.appText
                        opacity: 0.85
                        font.family: root.theme.bodyFontFamily
                        font.pixelSize: root.theme.typeMicro
                    }

                    HoverHandler { id: cellHover; cursorShape: cellRect.list.length > 0 ? Qt.PointingHandCursor : Qt.ArrowCursor }
                    TapHandler {
                        enabled: cellRect.list.length > 0
                        onTapped: root.trialRequested(String(cellRect.list[0].trialId))
                    }
                    ToolTip.visible: cellHover.hovered && cellRect.list.length > 0
                    ToolTip.delay: 500
                    ToolTip.text: String(cellRect.modelData.label || cellRect.modelData.id) + " · " + String(caseRow.modelData.id) + ": "
                                  + (isNaN(cellRect.score) ? "–" : Math.round(cellRect.score * 100) + "%") + " over " + cellRect.list.length
                                  + (cellRect.list.length === 1 ? " trial" : " trials")
                }
            }
        }
    }
}
