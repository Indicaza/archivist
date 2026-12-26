import QtQuick
import QtQuick.Controls
import Archivist.Services 1.0
import "../Workbench/Studio"

// One Quartermaster finding (Improvement/IMPROVEMENT.md): what a rule saw
// in the recorded executions, with its numbers. The person files a request
// for it or dismisses it; nothing here changes a tool or a skill.
Rectangle {
    id: card

    required property var theme
    required property var modelData

    readonly property string severity: String(modelData.severity || "info")
    readonly property string status: String(modelData.status || "open")
    readonly property color severityColor: severity === "problem" ? theme.danger : severity === "warning" ? theme.warning : theme.mutedText
    readonly property string kindLabel: ({
        "failing-tool": "Fails often",
        "invalid-arguments": "Invalid arguments",
        "slow-tool": "Slow",
        "large-results": "Large results",
        "model-difference": "Differs by model",
        "repeated-calls": "Repeated calls",
        "confused-tools": "Wrong tool first",
        "repeated-sequence": "Repeated sequence",
        "missing-capability": "Missing capability",
        "skill-activation": "Skill rarely used",
        "skill-outcome": "Skill runs fail",
        "unused-tool": "Unused",
        "overlapping-tools": "Overlapping",
    })[String(modelData.kind || "")] || String(modelData.kind || "")

    // A few of the evidence numbers, as "calls 12 · failed 7".
    function evidenceLine() {
        var evidence = modelData.evidence || ({})
        var parts = []
        for (var key in evidence) {
            var value = evidence[key]
            if (typeof value === "number" && parts.length < 4) {
                parts.push(key.replace(/([A-Z])/g, " $1").toLowerCase() + " " + (Math.round(value * 100) / 100))
            }
        }
        return parts.join(" · ")
    }

    height: column.implicitHeight + theme.px(20)
    radius: theme.radiusMedium
    color: "transparent"
    border.width: 1
    border.color: theme.quietBorder
    opacity: status === "dismissed" || status === "resolved" ? 0.6 : 1

    Column {
        id: column

        x: card.theme.px(12)
        y: card.theme.px(10)
        width: parent.width - card.theme.px(24)
        spacing: card.theme.px(6)

        Row {
            width: parent.width
            spacing: card.theme.px(8)

            Rectangle {
                anchors.verticalCenter: parent.verticalCenter
                width: tag.implicitWidth + card.theme.px(12)
                height: tag.implicitHeight + card.theme.px(4)
                radius: height / 2
                color: Qt.rgba(card.severityColor.r, card.severityColor.g, card.severityColor.b, 0.14)

                Text {
                    id: tag

                    anchors.centerIn: parent
                    text: card.kindLabel
                    color: card.severityColor
                    font.family: card.theme.bodyFontFamily
                    font.pixelSize: card.theme.typeMicro
                    font.weight: card.theme.textWeightEmphasis
                }
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                width: parent.width - x
                elide: Text.ElideMiddle
                text: [String(card.modelData.subject || ""), card.status === "open" ? "" : card.status].filter(function(part) { return part.length > 0 }).join(" · ")
                color: card.theme.mutedText
                font.family: card.theme.monospaceFontFamily
                font.pixelSize: card.theme.typeMicro
            }
        }

        Text {
            width: parent.width
            wrapMode: Text.WordWrap
            text: String(card.modelData.title || "")
            color: card.theme.appText
            font.family: card.theme.bodyFontFamily
            font.pixelSize: card.theme.typeLabel
        }
        Text {
            width: parent.width
            visible: text.length > 0
            wrapMode: Text.WordWrap
            text: String(card.modelData.detail || "")
            color: card.theme.appText
            opacity: 0.8
            font.family: card.theme.bodyFontFamily
            font.pixelSize: card.theme.typeMicro
        }
        Text {
            width: parent.width
            visible: text.length > 0
            elide: Text.ElideRight
            text: card.evidenceLine()
            color: card.theme.mutedText
            font.family: card.theme.bodyFontFamily
            font.pixelSize: card.theme.typeMicro
        }

        Row {
            visible: card.status === "open"
            spacing: card.theme.px(6)

            StudioButton {
                theme: card.theme
                tone: "accent"
                label: "Request a fix"
                tip: "Files an improvement request for you to approve"
                enabled: !Toolbox.busy
                onClicked: Toolbox.requestFromFinding(String(card.modelData.id))
            }
            StudioButton {
                theme: card.theme
                label: "Dismiss"
                tip: "Not shown again for this subject"
                enabled: !Toolbox.busy
                onClicked: Toolbox.dismissFinding(String(card.modelData.id))
            }
        }
    }
}
