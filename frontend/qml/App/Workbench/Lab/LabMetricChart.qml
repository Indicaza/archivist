import QtQuick
import QtQuick.Controls
import "LabFormat.js" as Fmt

// One metric across variants: a bar per variant at its mean, a whisker for
// its 95% interval, the value, and whether it was measured, estimated or
// judged. Bars share one scale, so lengths compare within the chart.
Rectangle {
    id: root

    required property var theme
    property var info: ({})
    property var variants: []
    property bool primary: false

    readonly property var stats: variants.map(function(v) { return ((v.metrics || {})[root.info.id]) || null })
    readonly property real scaleMax: {
        if (String(info.unit) === "ratio") {
            return 1
        }
        var top = 0
        for (var index = 0; index < stats.length; index += 1) {
            var s = stats[index]
            if (s) {
                top = Math.max(top, Number(s.mean || 0), (s.ci95 || [0, 0])[1] || 0)
            }
        }
        return top > 0 ? top : 1
    }

    height: column.implicitHeight + theme.px(20)
    radius: theme.radiusMedium
    color: theme.workspaceBgDeep
    border.width: 1
    border.color: primary ? Qt.rgba(theme.accent.r, theme.accent.g, theme.accent.b, 0.45) : theme.quietBorder

    Column {
        id: column

        x: root.theme.px(12)
        y: root.theme.px(10)
        width: root.width - root.theme.px(24)
        spacing: root.theme.px(6)

        Row {
            width: parent.width
            spacing: root.theme.px(6)

            Text {
                id: name

                width: Math.min(implicitWidth, parent.width - kind.width - direction.width - root.theme.px(12))
                text: String(root.info.label || root.info.id)
                elide: Text.ElideRight
                color: root.theme.appText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.textCaptionSize
                font.weight: root.theme.textWeightEmphasis

                HoverHandler { id: nameHover }
                ToolTip.visible: nameHover.hovered && String(root.info.description || "").length > 0
                ToolTip.delay: 700
                ToolTip.text: String(root.info.description || "")
            }
            Text {
                id: direction

                anchors.baseline: name.baseline
                text: root.info.higherIsBetter ? "higher is better" : "lower is better"
                color: Qt.rgba(root.theme.mutedText.r, root.theme.mutedText.g, root.theme.mutedText.b, 0.7)
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.typeMicro
            }
            LabTag {
                id: kind

                anchors.verticalCenter: name.verticalCenter
                theme: root.theme
                text: String(root.info.kind || "measured")
                tint: root.info.kind === "estimated" ? root.theme.warning : root.info.kind === "judged" ? root.theme.accentBright : root.theme.mutedText
            }
        }

        Repeater {
            model: root.variants

            delegate: Item {
                id: bar

                required property var modelData
                required property int index

                readonly property var s: root.stats[index]
                readonly property real track: width - valueText.width - root.theme.px(8)
                readonly property real x0: root.theme.px(0)

                width: column.width
                height: root.theme.px(14)

                Rectangle {
                    id: trackRect

                    width: bar.track
                    height: root.theme.px(6)
                    anchors.verticalCenter: parent.verticalCenter
                    radius: height / 2
                    color: Qt.rgba(root.theme.quietBorder.r, root.theme.quietBorder.g, root.theme.quietBorder.b, 0.6)
                }
                Rectangle {
                    visible: bar.s !== null
                    width: bar.s ? Math.max(root.theme.px(2), trackRect.width * Math.min(1, Number(bar.s.mean || 0) / root.scaleMax)) : 0
                    height: trackRect.height
                    anchors.verticalCenter: parent.verticalCenter
                    radius: height / 2
                    color: Fmt.seriesColor(root.theme, bar.index)
                    opacity: 0.9

                    Behavior on width { NumberAnimation { duration: root.theme.motionHover; easing.type: Easing.OutCubic } }
                }
                // The 95% interval.
                Rectangle {
                    readonly property var ci: bar.s ? (bar.s.ci95 || []) : []
                    visible: ci.length === 2 && Number(bar.s.n || 0) > 1
                    x: ci.length === 2 ? trackRect.width * Math.max(0, Math.min(1, ci[0] / root.scaleMax)) : 0
                    width: ci.length === 2 ? Math.max(1, trackRect.width * Math.max(0, Math.min(1, ci[1] / root.scaleMax)) - x) : 0
                    height: 1
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.verticalCenterOffset: root.theme.px(5)
                    color: root.theme.appText
                    opacity: 0.55

                    Rectangle { width: 1; height: root.theme.px(4); anchors.verticalCenter: parent.verticalCenter; color: parent.color }
                    Rectangle { x: parent.width - 1; width: 1; height: root.theme.px(4); anchors.verticalCenter: parent.verticalCenter; color: parent.color }
                }
                Text {
                    id: valueText

                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    width: root.theme.px(54)
                    horizontalAlignment: Text.AlignRight
                    text: bar.s ? Fmt.number(bar.s.mean, root.info.unit) : "–"
                    color: bar.index === 0 ? root.theme.mutedText : root.theme.appText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeMicro
                }

                HoverHandler { id: barHover }
                ToolTip.visible: barHover.hovered && bar.s !== null
                ToolTip.delay: 600
                ToolTip.text: bar.s ? String(bar.modelData.label || bar.modelData.id) + ": mean " + Fmt.number(bar.s.mean, root.info.unit)
                                      + ", median " + Fmt.number(bar.s.median, root.info.unit) + ", n " + bar.s.n
                                      + ((bar.s.ci95 || []).length === 2 ? ", 95% " + Fmt.number(bar.s.ci95[0], root.info.unit) + "–" + Fmt.number(bar.s.ci95[1], root.info.unit) : "") : ""
            }
        }
    }
}
