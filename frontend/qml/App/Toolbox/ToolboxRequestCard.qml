import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import Archivist.Services 1.0
import "../Workbench/Studio"

// One improvement request: what an agent or a finding asked for, and where
// it stands (open → approved → candidate → evaluated → promoted). Approving,
// declining and promoting are the person's; an evaluated candidate shows
// the Lab's verdict and any gate it broke before it can be promoted.
Rectangle {
    id: card

    required property var theme
    required property var modelData

    readonly property string status: String(modelData.status || "open")
    readonly property var candidate: modelData.candidate || ({})
    readonly property var evaluation: modelData.evaluation || ({})
    readonly property bool gatesPassed: evaluation.mandatoryGatesPassed === true
    readonly property color statusColor: status === "evaluated" ? theme.accentBright
        : status === "promoted" ? theme.success
        : status === "declined" || status === "withdrawn" ? theme.mutedText
        : theme.warning
    readonly property string kindLabel: ({
        "new-skill": "New skill",
        "improve-skill": "Better skill",
        "new-tool": "New tool",
        "improve-tool": "Better tool",
        "new-integration": "New integration",
    })[String(modelData.kind || "")] || String(modelData.kind || "")

    function statusLabel() {
        switch (status) {
        case "open": return "Waiting for you"
        case "approved": return "Approved"
        case "candidate": return "Candidate written"
        case "evaluated": return gatesPassed ? "Evaluated" : "Evaluated, a gate failed"
        case "promoted": return "Promoted"
        case "declined": return "Declined"
        case "withdrawn": return "Withdrawn"
        default: return status
        }
    }

    height: column.implicitHeight + theme.px(20)
    radius: theme.radiusMedium
    color: "transparent"
    border.width: 1
    border.color: theme.quietBorder
    opacity: status === "declined" || status === "withdrawn" ? 0.6 : 1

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
                color: Qt.rgba(card.statusColor.r, card.statusColor.g, card.statusColor.b, 0.14)

                Text {
                    id: tag

                    anchors.centerIn: parent
                    text: card.statusLabel()
                    color: card.statusColor
                    font.family: card.theme.bodyFontFamily
                    font.pixelSize: card.theme.typeMicro
                    font.weight: card.theme.textWeightEmphasis
                }
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                width: parent.width - x
                elide: Text.ElideRight
                text: [card.kindLabel, String(card.modelData.subject || ""),
                    Number(card.modelData.occurrences || 1) > 1 ? "asked " + card.modelData.occurrences + " times" : "",
                    String(card.modelData.requestedBy || "") === "person" ? "from you" : String(card.modelData.requestedBy || "")].filter(function(part) { return part.length > 0 }).join(" · ")
                color: card.theme.mutedText
                font.family: card.theme.bodyFontFamily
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

        Repeater {
            model: [
                { label: "Wanted", text: String(card.modelData.outcome || "") },
                { label: "Limitation", text: String(card.modelData.limitation || "") },
                { label: "Suggestion", text: String(card.modelData.suggestion || "") },
            ].filter(function(row) { return row.text.length > 0 })

            delegate: Text {
                required property var modelData

                width: column.width
                wrapMode: Text.WordWrap
                maximumLineCount: 3
                elide: Text.ElideRight
                textFormat: Text.PlainText
                text: modelData.label + ": " + modelData.text
                color: card.theme.appText
                opacity: 0.8
                font.family: card.theme.bodyFontFamily
                font.pixelSize: card.theme.typeMicro
            }
        }

        // The candidate and what the Lab made of it.
        Text {
            width: parent.width
            visible: String(card.candidate.name || "").length > 0
            wrapMode: Text.WordWrap
            textFormat: Text.PlainText
            text: "Candidate skill " + String(card.candidate.name || "")
                + (String(card.candidate.replaces || "").length > 0 ? ", replacing " + card.candidate.replaces : "")
                + (card.status === "evaluated" || card.status === "promoted"
                    ? ". Lab verdict: " + String(card.evaluation.verdict || "unknown")
                        + (String(card.evaluation.summary || "").length > 0 ? " (" + card.evaluation.summary + ")" : "")
                        + (card.gatesPassed ? "" : ". Broken gates: " + (card.evaluation.brokenGates || []).join(", "))
                    : ". Not evaluated yet.")
            color: card.theme.mutedText
            font.family: card.theme.bodyFontFamily
            font.pixelSize: card.theme.typeMicro
        }

        Row {
            spacing: card.theme.px(6)
            visible: card.status === "open" || card.status === "approved" || card.status === "candidate" || card.status === "evaluated"

            StudioButton {
                theme: card.theme
                visible: card.status === "open"
                tone: "accent"
                label: "Approve"
                tip: "Lets the Toolsmith write a candidate. Nothing becomes active until you promote it"
                enabled: !Toolbox.busy
                onClicked: Toolbox.decide(String(card.modelData.id), "approve")
            }
            StudioButton {
                theme: card.theme
                visible: card.status === "open"
                label: "Decline"
                enabled: !Toolbox.busy
                onClicked: Toolbox.decide(String(card.modelData.id), "decline")
            }
            StudioButton {
                theme: card.theme
                visible: card.status === "evaluated" && card.gatesPassed
                tone: "accent"
                label: card.modelData.needsExport ? "Export for review…" : "Promote"
                tip: card.modelData.needsExport ? "Built-in skills are code: writes the improved skill to a folder for a pull request"
                    : "Makes the candidate one of your skills"
                enabled: !Toolbox.busy
                onClicked: card.modelData.needsExport ? exportDialog.open() : Toolbox.promote(String(card.modelData.id), "")
            }
            StudioButton {
                theme: card.theme
                visible: card.status !== "open"
                label: "Withdraw"
                enabled: !Toolbox.busy
                onClicked: Toolbox.decide(String(card.modelData.id), "withdraw")
            }
        }
    }

    FolderDialog {
        id: exportDialog

        title: "Export the improved skill"
        acceptLabel: "Export Here"
        onAccepted: Toolbox.promote(String(card.modelData.id), String(selectedFolder))
    }
}
