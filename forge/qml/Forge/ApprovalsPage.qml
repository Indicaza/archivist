import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "Format.js" as F

// Requests from agents (and from non-interactive commands) to change
// Stable. Only a person approves them, here or at a terminal. An approval
// is for that exact build and is used once.
Item {
    id: page
    readonly property var pending: forge.pendingApprovals

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Theme.s6
        anchors.topMargin: Theme.s5
        spacing: Theme.s4

        ColumnLayout {
            spacing: 2
            TextLabel { role: "title"; text: "Approvals" }
            TextLabel { role: "secondary"; text: page.pending.length === 0 ? "Nothing waiting" : page.pending.length + " waiting for you" }
        }

        EmptyState {
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: page.pending.length === 0
            iconName: "shield"
            title: "Nothing to approve"
            message: "Agents can build, check and compare Experimental installations by themselves. Anything that changes Stable waits here for you."
        }

        ListView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: page.pending.length > 0
            spacing: Theme.s3
            clip: true
            model: page.pending
            delegate: Panel {
                id: card
                required property var modelData
                readonly property var target: forge.installations.find(i => i.id === (modelData.request.candidate || modelData.request.target || modelData.request.installation)) || ({})
                width: ListView.view.width
                implicitHeight: col.implicitHeight + Theme.s5 * 2
                emphasised: true
                ColumnLayout {
                    id: col
                    anchors { left: parent.left; right: parent.right; top: parent.top; margins: Theme.s5 }
                    spacing: Theme.s3
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Theme.s2
                        Chip { text: F.kindLabel(card.modelData.kind); tone: "copper" }
                        Chip { text: (card.modelData.requestedBy.kind === "agent" ? "agent " : "") + card.modelData.requestedBy.name; iconName: card.modelData.requestedBy.kind === "agent" ? "agent" : ""; tone: "info" }
                        TextLabel { Layout.fillWidth: true; role: "caption"; font.letterSpacing: 0; text: "asked " + forge.relativeTime(card.modelData.requestedAt) }
                    }
                    TextLabel {
                        Layout.fillWidth: true
                        role: "heading"
                        text: (card.modelData.kind === "promote" ? "Promote " : card.modelData.kind === "rollback" ? "Roll Stable back to " : "Recover ")
                            + (card.target.label || card.modelData.request.candidate || card.modelData.request.target || card.modelData.request.operation || "")
                    }
                    TextLabel { Layout.fillWidth: true; visible: (card.modelData.reason || "").length > 0; wrapMode: Text.WordWrap; role: "secondary"; text: "“" + card.modelData.reason + "”" }
                    TextLabel {
                        Layout.fillWidth: true
                        visible: card.target.id !== undefined
                        role: "caption"
                        font.letterSpacing: 0
                        text: [F.sourceLabel(card.target), F.shortSha(F.sourceSha(card.target)), F.verification(card.target).text,
                               "artifact " + F.shortSha(card.modelData.request.artifactSha256 || "")].join("  ·  ")
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        Layout.topMargin: Theme.s2
                        FButton { kind: "quiet"; text: "Inspect"; visible: card.target.id !== undefined; onClicked: { forge.selectedId = card.target.id; window.go("installations") } }
                        Item { Layout.fillWidth: true }
                        FButton { kind: "danger"; text: "Reject"; onClicked: forge.decide(card.modelData.id, false) }
                        FButton {
                            kind: "primary"
                            text: card.modelData.kind === "promote" ? "Review and approve…" : "Approve"
                            onClicked: card.modelData.kind === "promote" && card.target.id !== undefined ? approveDialog.openFor(card.modelData, card.target) : forge.decide(card.modelData.id, true)
                        }
                    }
                }
            }
        }
    }

    FDialog {
        id: approveDialog
        property var approval: ({})
        property var target: ({})
        title: "Approve this promotion?"
        width: 520
        function openFor(a, t) { approval = a; target = t; open() }
        TextLabel {
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            color: Theme.textSecondary
            text: "Forge backs up Stable, tests the migration on a copy, then installs " + (approveDialog.target.label || "") + " ("
                + F.shortSha(F.sourceSha(approveDialog.target)) + ") as Stable. The approval is for these exact files and is used once."
        }
        footer: [
            FButton { text: "Cancel"; kind: "quiet"; onClicked: approveDialog.close() },
            FButton { text: "Approve and promote"; kind: "primary"; onClicked: { forge.decide(approveDialog.approval.id, true); approveDialog.close(); window.go("activity") } }
        ]
    }
}
