import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

// The selection against Stable (or another baseline): each metric side by
// side with the change. Green and red only where the direction is known.
ColumnLayout {
    id: table
    property var comparison: ({})
    readonly property var result: comparison && comparison.result ? comparison.result : ({})
    readonly property var rows: result.rows || []
    spacing: 0

    function format(value, unit) {
        if (value === undefined || value === null) return "—"
        if (typeof value === "boolean") return value ? "Passed" : "Failed"
        if (unit === "ms") return forge.formatDuration(value)
        if (unit === "bytes") return forge.formatBytes(value)
        if (unit === "score") return Number(value).toFixed(3)
        return String(value)
    }
    function change(row) {
        if (row.change === undefined) {
            if (row.candidate !== undefined && row.baseline !== undefined && row.candidate !== row.baseline) return "changed"
            return row.candidate === undefined || row.baseline === undefined ? "" : "same"
        }
        if (row.unit === "" || row.metric === "Schema") return row.candidate === row.baseline ? "same" : (row.candidate - row.baseline > 0 ? "+" : "") + (row.candidate - row.baseline)
        const pct = Math.round(row.change * 100)
        return pct === 0 ? "same" : (pct > 0 ? "+" : "") + pct + "%"
    }

    TextLabel {
        visible: table.comparison.ok === undefined
        role: "secondary"
        text: "Comparing…"
        Layout.topMargin: Theme.s2
    }
    TextLabel {
        visible: table.comparison.ok === false
        role: "secondary"
        text: (table.comparison.error || {}).message || "Can't compare these."
        Layout.topMargin: Theme.s2
    }

    RowLayout {
        visible: table.rows.length > 0
        Layout.fillWidth: true
        Layout.bottomMargin: 4
        spacing: Theme.s3
        TextLabel { Layout.preferredWidth: 170; Layout.leftMargin: 6; role: "caption"; text: "" }
        TextLabel { Layout.preferredWidth: 130; role: "caption"; text: "STABLE"; font.weight: Font.DemiBold; font.letterSpacing: 1 }
        TextLabel { Layout.preferredWidth: 130; role: "caption"; text: "THIS BUILD"; font.weight: Font.DemiBold; font.letterSpacing: 1 }
        TextLabel { Layout.fillWidth: true; role: "caption"; text: "CHANGE"; font.weight: Font.DemiBold; font.letterSpacing: 1 }
    }
    Repeater {
        model: table.rows
        delegate: ColumnLayout {
            required property var modelData
            Layout.fillWidth: true
            spacing: 0
            RowLayout {
                Layout.fillWidth: true
                Layout.preferredHeight: 30
                spacing: Theme.s3
                TextLabel { Layout.preferredWidth: 170; Layout.leftMargin: 6; role: "secondary"; text: modelData.metric }
                TextLabel { Layout.preferredWidth: 130; text: table.format(modelData.baseline, modelData.unit); color: Theme.textSecondary }
                TextLabel { Layout.preferredWidth: 130; text: table.format(modelData.candidate, modelData.unit) }
                TextLabel {
                    Layout.fillWidth: true
                    text: table.change(modelData)
                    color: modelData.metric === "Schema" ? Theme.textTertiary : modelData.better ? Theme.good : modelData.worse ? Theme.bad : Theme.textTertiary
                    font.weight: modelData.better || modelData.worse ? Font.Medium : Font.Normal
                }
            }
            Divider { Layout.fillWidth: true }
        }
    }
    Repeater {
        model: table.result.conditionDifferences || []
        delegate: RowLayout {
            required property var modelData
            Layout.topMargin: 6
            spacing: 6
            Icon { name: "info"; size: 12; color: Theme.warn }
            TextLabel { role: "caption"; font.letterSpacing: 0; color: Theme.warn; text: modelData }
        }
    }
}
