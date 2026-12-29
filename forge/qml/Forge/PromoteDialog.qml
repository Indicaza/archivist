import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "Format.js" as F

// The person's approval for a change to Stable. It says exactly what will
// happen, in order, before anything does.
FDialog {
    id: dialog
    property var candidate: ({})
    property string mode: "promote" // promote | rollback
    readonly property var current: forge.stable
    readonly property bool hasCurrent: current && current.id !== undefined
    readonly property bool stableRunning: hasCurrent && current.runtime && current.runtime.running
    readonly property int fromSchema: hasCurrent ? current.latestSchema || 0 : 0
    readonly property int toSchema: candidate.latestSchema || 0

    title: mode === "rollback" ? "Roll Stable back" : hasCurrent ? "Promote to Stable" : "Make this your first Stable"
    width: 600

    function openFor(installation, kind) {
        candidate = installation
        mode = kind
        quitFirst.checked = stableRunning
        openAfter.checked = true
        reason.text = ""
        open()
    }

    // Now → after
    RowLayout {
        Layout.fillWidth: true
        spacing: Theme.s3
        Side { Layout.fillWidth: true; heading: "Now"; installation: dialog.current; empty: "No Stable yet" }
        Icon { name: "chevron"; size: 18; color: Theme.copper }
        Side { Layout.fillWidth: true; heading: "After"; installation: dialog.candidate; accent: true }
    }

    SectionLabel { text: "What Forge does"; Layout.topMargin: Theme.s2 }
    ColumnLayout {
        Layout.fillWidth: true
        spacing: 6
        Repeater {
            model: dialog.mode === "rollback" ? [
                "Check the installed files and quit Stable before switching",
                "Back up the current profile, including the vault",
                "Keep compatible data or restore a matching backup for this version",
                "Switch Stable and check its installation identity",
                openAfter.checked ? "Launch Stable and check that it stays open" : "Leave Stable closed"
            ] : [
                "Copy the verified build (" + F.shortSha((dialog.candidate.artifact || {}).sha256) + "…) and check its identity",
                "Back up existing Stable databases and vault keys, including on first installation",
                "Try the migration on a copy before changing existing data",
                "Migrate the profile and switch Stable",
                openAfter.checked ? "Launch Stable and try to undo the switch if startup fails" : "Check the installation identity and leave Stable closed"
            ]
            delegate: RowLayout {
                required property string modelData
                required property int index
                Layout.fillWidth: true
                spacing: Theme.s3
                Rectangle {
                    Layout.alignment: Qt.AlignTop
                    width: 20; height: 20; radius: 10
                    color: Theme.copperWash
                    Text { anchors.centerIn: parent; text: index + 1; color: Theme.ember; font.pixelSize: 11; font.weight: Font.Bold }
                }
                TextLabel { Layout.fillWidth: true; text: modelData; wrapMode: Text.WordWrap; color: Theme.textSecondary }
            }
        }
    }

    FCheckBox {
        id: quitFirst
        Layout.topMargin: Theme.s2
        visible: dialog.stableRunning
        text: "Quit Stable first"
        detail: "Stable is open. Forge needs it closed to back up and migrate safely."
    }
    FCheckBox { id: openAfter; text: "Open Stable when it's done" }
    Field { id: reason; Layout.fillWidth: true; placeholderText: "Why (optional, kept in the history)" }

    footer: [
        FButton { text: "Cancel"; kind: "quiet"; onClicked: dialog.close() },
        FButton {
            kind: "primary"
            iconName: dialog.mode === "rollback" ? "rollback" : "promote"
            text: dialog.mode === "rollback" ? "Roll back" : "Promote"
            enabled: !dialog.stableRunning || quitFirst.checked
            onClicked: {
                if (dialog.mode === "rollback") forge.rollback(dialog.candidate.id, quitFirst.checked, openAfter.checked, reason.text)
                else forge.promote(dialog.candidate.id, quitFirst.checked, openAfter.checked, reason.text)
                dialog.close()
                window.go("activity")
            }
        }
    ]

    component Side: Rectangle {
        id: side
        property string heading
        property var installation: ({})
        property string empty: ""
        property bool accent: false
        readonly property bool exists: installation && installation.id !== undefined
        implicitHeight: 74
        radius: Theme.radius
        color: accent ? Theme.copperWash : Theme.sunken
        border.width: 1
        border.color: accent ? Qt.rgba(0.76, 0.45, 0.24, 0.35) : Theme.hairline
        ColumnLayout {
            anchors { fill: parent; margins: Theme.s3 }
            spacing: 3
            SectionLabel { text: side.heading; color: side.accent ? Theme.copper : Theme.textTertiary }
            TextLabel { Layout.fillWidth: true; text: side.exists ? (side.installation.label || F.sourceLabel(side.installation)) : side.empty; font.weight: Font.Medium }
            TextLabel {
                Layout.fillWidth: true
                role: "caption"
                font.letterSpacing: 0
                text: side.exists ? [F.shortSha(F.sourceSha(side.installation)), "schema " + side.installation.latestSchema].join(" · ") : ""
            }
        }
    }
}
