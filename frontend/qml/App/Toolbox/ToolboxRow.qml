import QtQuick
import QtQuick.Controls

// One tool or one skill in a compact list. Tools are grouped by family
// (showFamily puts the family's heading above the first of them).
Item {
    id: row

    required property var theme
    required property var modelData
    property string kind: "tool"
    property bool showFamily: false

    readonly property bool isTool: kind === "tool"
    readonly property int calls: Number(modelData.calls || 0)
    readonly property int failed: Number(modelData.failed || 0)

    function useLine() {
        if (!isTool) {
            return [String(modelData.source || ""), modelData.trusted ? "trusted" : "reviewed before use",
                String(modelData.version || "").length > 0 ? "v" + modelData.version : ""].filter(function(part) { return part.length > 0 }).join(" · ")
        }
        var parts = [String(modelData.permission || "").length > 0 ? "needs “" + modelData.permissionTitle + "”" : "no permission needed",
            String(modelData.latency || "")]
        if (calls > 0) {
            parts.push(calls === 1 ? "1 call" : calls + " calls")
            if (failed > 0) parts.push(failed + " failed")
            if (modelData.p95Ms !== undefined && modelData.p95Ms !== null) parts.push("p95 " + modelData.p95Ms + " ms")
        } else {
            parts.push("not used in 30 days")
        }
        return parts.join(" · ")
    }

    height: column.implicitHeight + theme.px(12)

    Column {
        id: column

        y: row.theme.px(6)
        width: parent.width
        spacing: row.theme.px(2)

        Text {
            visible: row.isTool && row.showFamily
            topPadding: row.theme.px(row.isTool ? 8 : 0)
            bottomPadding: row.theme.px(4)
            text: String(row.modelData.family || "other")
            color: row.theme.mutedText
            font.family: row.theme.bodyFontFamily
            font.pixelSize: row.theme.typeMicro
            font.weight: row.theme.textWeightEmphasis
            font.capitalization: Font.AllUppercase
            font.letterSpacing: row.theme.px(0.6)
        }

        Row {
            width: parent.width
            spacing: row.theme.px(8)

            Text {
                id: identity

                text: row.isTool ? String(row.modelData.id || "") : String(row.modelData.name || "")
                color: row.modelData.valid === false ? row.theme.danger : row.theme.appText
                font.family: row.theme.monospaceFontFamily
                font.pixelSize: row.theme.typeLabel
            }
            Text {
                anchors.baseline: identity.baseline
                width: parent.width - identity.width - row.theme.px(8)
                elide: Text.ElideRight
                text: row.useLine()
                color: row.failed > 0 && row.failed * 3 >= row.calls ? row.theme.warning : row.theme.mutedText
                font.family: row.theme.bodyFontFamily
                font.pixelSize: row.theme.typeMicro
            }
        }

        Text {
            width: parent.width
            wrapMode: Text.WordWrap
            maximumLineCount: 2
            elide: Text.ElideRight
            textFormat: Text.PlainText
            text: row.modelData.valid === false && (row.modelData.problems || []).length > 0
                ? "Not usable: " + row.modelData.problems.join("; ")
                : String(row.modelData.description || "")
            color: row.theme.appText
            opacity: 0.75
            font.family: row.theme.bodyFontFamily
            font.pixelSize: row.theme.typeMicro
        }
    }

    Rectangle {
        anchors.bottom: parent.bottom
        width: parent.width
        height: 1
        color: row.theme.quietBorder
        opacity: 0.6
    }
}
