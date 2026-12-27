import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import Archivist.Services 1.0
import "../Workbench/Studio"

// One improvement request: what an agent or a finding asked for, and where
// it stands (open → approved → candidate → evaluated → promoted). Approving,
// declining, evaluating and promoting are the person's. The candidate's
// evaluation is the Lab's own record of its run; whether it may be promoted
// is Toolsmith::eligibility, shown here with its reasons and enforced by the
// core, not by this card.
Rectangle {
    id: card

    required property var theme
    required property var modelData

    readonly property string status: String(modelData.status || "open")
    readonly property var candidate: modelData.candidate || ({})
    readonly property var evaluation: modelData.evaluation || ({})
    readonly property var eligibility: modelData.eligibility || ({})
    readonly property string runState: String(evaluation.state || "none")
    readonly property bool running: ["queued", "preparing", "running", "evaluating"].indexOf(runState) >= 0
    readonly property bool ended: ["failed", "cancelled", "stopped", "interrupted"].indexOf(runState) >= 0
    readonly property var blockers: eligibility.blockers || []
    readonly property var decisions: eligibility.decisions || []
    property bool limitsAccepted: false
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
        case "candidate": return running ? "Evaluating" : ended ? "Evaluation " + runState : "Candidate written"
        case "evaluated": return eligibility.eligible ? (eligibility.needsDecision ? "Evaluated, limits to review" : "Ready to promote") : "Evaluated, can't promote"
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
                + (String(card.candidate.version || "").length > 0 ? " " + card.candidate.version : "")
                + ", compared with " + (String(card.candidate.replaces || "").length > 0 ? card.candidate.replaces : "no skill")
                + (card.running ? ". Evaluating in the Lab" + (card.evaluation.progress && card.evaluation.progress.total !== undefined
                        ? " (" + card.evaluation.progress.done + " of " + card.evaluation.progress.total + " trials)" : "") + "…"
                    : card.ended ? ". The evaluation run was " + card.runState + (String(card.evaluation.note || "").length > 0 ? ": " + card.evaluation.note : "") + "."
                    : card.runState === "completed" ? ". Lab verdict: " + String(card.evaluation.verdict || "unknown")
                        + (String(card.evaluation.summary || "").length > 0 ? " (" + card.evaluation.summary + ")" : "")
                    : ". Not evaluated yet.")
            color: card.theme.mutedText
            font.family: card.theme.bodyFontFamily
            font.pixelSize: card.theme.typeMicro
        }

        // What changed, and the limits of the evidence.
        Text {
            width: parent.width
            visible: card.runState === "completed" && text.length > 0
            wrapMode: Text.WordWrap
            textFormat: Text.PlainText
            text: [
                (card.evaluation.improved || []).length > 0 ? "Better: " + card.evaluation.improved.join(", ") : "",
                (card.evaluation.regressed || []).length > 0 ? "Worse: " + card.evaluation.regressed.join(", ") : "",
                card.evaluation.scripted ? "Scripted models only: checks that the skill loads and routes, not that it helps a real model" : "",
                String(card.evaluation.evidence || "") === "exploratory" ? "Exploratory (development cases)" : "",
            ].filter(function(part) { return part.length > 0 }).join(" · ")
            color: card.theme.mutedText
            font.family: card.theme.bodyFontFamily
            font.pixelSize: card.theme.typeMicro
        }

        // Why it can't be promoted, in the core's words.
        Repeater {
            model: card.status === "evaluated" || card.ended ? card.blockers.slice(0, 3) : []

            delegate: Text {
                required property var modelData

                width: column.width
                wrapMode: Text.WordWrap
                textFormat: Text.PlainText
                text: "Can't promote: " + String(modelData.message || "")
                color: card.theme.warning
                font.family: card.theme.bodyFontFamily
                font.pixelSize: card.theme.typeMicro
            }
        }

        // Limits a person may accept; the Lab's verdict stays as it is.
        Column {
            width: parent.width
            spacing: card.theme.px(2)
            visible: card.status === "evaluated" && card.eligibility.needsDecision === true

            Repeater {
                model: card.decisions

                delegate: Text {
                    required property var modelData

                    width: column.width
                    wrapMode: Text.WordWrap
                    textFormat: Text.PlainText
                    text: String(modelData.message || "")
                    color: card.theme.appText
                    opacity: 0.8
                    font.family: card.theme.bodyFontFamily
                    font.pixelSize: card.theme.typeMicro
                }
            }
            StudioToggleRow {
                width: parent.width
                theme: card.theme
                title: "Promote it anyway, as my decision"
                summary: "Recorded with the promotion, beside the Lab's verdict"
                checked: card.limitsAccepted
                onToggled: function(checked) { card.limitsAccepted = checked }
            }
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
                visible: (card.status === "candidate" || card.status === "evaluated") && !card.running
                tone: card.status === "candidate" && !card.ended ? "accent" : "plain"
                label: card.runState === "none" ? "Evaluate" : "Evaluate again"
                tip: "Runs the Lab without and with the candidate, on scripted models. Nothing becomes active"
                enabled: !Toolbox.busy
                onClicked: Toolbox.evaluate(String(card.modelData.id))
            }
            StudioButton {
                theme: card.theme
                visible: String(card.evaluation.runId || "").length > 0
                label: "Open in Lab"
                tip: "The run's trials, answers and checks"
                onClicked: {
                    Docking.openView("archivist.lab", { kind: "lab", id: "lab" }, "Intelligence Lab", { anchorId: "", reveal: true })
                    Lab.selectRun(String(card.evaluation.runId))
                }
            }
            StudioButton {
                theme: card.theme
                visible: card.status === "evaluated" && card.eligibility.eligible === true
                tone: "accent"
                label: card.modelData.needsExport ? "Export for review…" : "Promote"
                tip: card.eligibility.needsDecision && !card.limitsAccepted ? "Accept the limits above first"
                    : card.modelData.needsExport ? "Built-in skills are code: writes the improved skill to a folder for a pull request"
                    : "Makes the candidate one of your skills"
                enabled: !Toolbox.busy && (!card.eligibility.needsDecision || card.limitsAccepted)
                onClicked: card.modelData.needsExport ? exportDialog.open() : Toolbox.promote(String(card.modelData.id), "", card.limitsAccepted, "")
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
        onAccepted: Toolbox.promote(String(card.modelData.id), String(selectedFolder), card.limitsAccepted, "")
    }
}
