import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "Format.js" as F

// Everything about one installation: what it is, whether it's healthy,
// how it compares with Stable, where it came from, and what you can do.
Item {
    id: detail
    property var installation: ({})

    readonly property bool exists: installation && installation.id !== undefined
    readonly property bool isStable: exists && forge.stable && installation.id === forge.stable.id
    readonly property bool formerStable: exists && installation.channel === "stable" && !isStable
    readonly property bool running: exists && installation.runtime && installation.runtime.running
    readonly property var check: F.verification(installation)
    readonly property var manifest: exists && installation.manifest ? installation.manifest : ({})
    readonly property var result: exists && installation.verificationResult ? installation.verificationResult : ({})
    readonly property var activeOps: exists ? forge.activeOperations.filter(op => op.installation === installation.id
        || (op.request && (op.request.installation === installation.id || op.request.candidate === installation.id))) : []
    readonly property bool busy: activeOps.length > 0
    readonly property string promoteBlock: !exists ? "" : installation.state === "broken" ? "This installation is damaged."
        : busy ? "Wait for the running work to finish."
        : check.tone !== "good" ? "Verify this build first. Forge only promotes a build whose exact files passed its checks."
        : ""

    // Compare once both the selection and Stable are known, whichever
    // arrives last.
    readonly property string stableId: forge.stable && forge.stable.id !== undefined ? forge.stable.id : ""
    function compareIfNeeded() {
        if (exists && !isStable && stableId !== "" && forge.comparison.ok === undefined)
            forge.loadComparison(installation.id)
    }
    onInstallationChanged: Qt.callLater(compareIfNeeded)
    onExistsChanged: Qt.callLater(compareIfNeeded)
    onStableIdChanged: Qt.callLater(compareIfNeeded)

    TextLabel {
        anchors.centerIn: parent
        visible: !detail.exists
        role: "secondary"
        text: forge.selectedId.length > 0 ? "Loading…" : "Select an installation"
    }

    Flickable {
        id: flick
        anchors.fill: parent
        visible: detail.exists
        contentHeight: body.implicitHeight + Theme.s8
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar { width: 6 }

        ColumnLayout {
            id: body
            width: flick.width - Theme.s6 * 2
            x: Theme.s6
            y: Theme.s5
            spacing: Theme.s5

            // Header
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 6
                RowLayout {
                    spacing: Theme.s2
                    Chip { text: Theme.channelName(detail.installation.channel); tone: detail.installation.channel === "stable" ? "copper" : detail.installation.channel === "preview" ? "info" : "neutral"; outline: true }
                    Chip { visible: detail.isStable; text: "Current"; tone: "copper" }
                    Chip { text: detail.check.text; tone: detail.check.tone; iconName: detail.check.icon }
                    Chip { visible: detail.running; text: "Running"; tone: "good"; iconName: "dot" }
                    Chip { visible: detail.installation.state === "broken"; text: "Damaged"; tone: "bad"; iconName: "warning" }
                    Chip { visible: detail.installation.pinned === true; text: "Pinned"; iconName: "pin" }
                }
                TextLabel {
                    Layout.fillWidth: true
                    role: "title"
                    text: detail.installation.label || F.sourceLabel(detail.installation)
                }
                TextLabel {
                    Layout.fillWidth: true
                    role: "secondary"
                    text: [F.sourceLabel(detail.installation), F.shortSha(F.sourceSha(detail.installation)),
                           (detail.installation.source && detail.installation.source.summary) || "",
                           "built " + forge.relativeTime(detail.installation.createdAt)].filter(s => s.length > 0).join("  ·  ")
                }
            }

            // Actions: the likely one in copper, the rest quiet.
            Flow {
                Layout.fillWidth: true
                spacing: Theme.s2
                FButton {
                    visible: !detail.formerStable || detail.running
                    kind: detail.running ? "secondary" : (detail.isStable || detail.promoteBlock.length > 0 ? "primary" : "secondary")
                    iconName: detail.running ? "stop" : "play"
                    text: detail.running ? "Quit" : "Open"
                    enabled: detail.installation.state !== "broken" && (detail.running || !detail.isStable || forge.recovery.length === 0)
                    tip: !enabled && detail.isStable ? "Recover Stable first (see the banner above)"
                        : detail.running ? "Quit this installation" : "Open with " + (detail.isStable ? "your real profile" : "its own profile")
                    onClicked: detail.running ? forge.stop(detail.installation.id) : forge.launch(detail.installation.id)
                }
                FButton {
                    visible: !detail.isStable && !detail.formerStable
                    kind: detail.promoteBlock.length === 0 ? "primary" : "secondary"
                    iconName: "promote"
                    text: "Promote to Stable…"
                    enabled: detail.promoteBlock.length === 0
                    tip: detail.promoteBlock.length > 0 ? detail.promoteBlock : "Back up Stable, test the migration on a copy, then switch"
                    onClicked: window.confirmPromote(detail.installation)
                }
                FButton {
                    visible: detail.formerStable && !detail.running
                    kind: "primary"
                    iconName: "rollback"
                    text: "Roll back to this…"
                    enabled: !detail.busy && detail.installation.state !== "broken"
                    onClicked: window.confirmRollback(detail.installation)
                }
                FButton {
                    iconName: "verify"
                    text: detail.check.tone === "good" ? "Verify again" : "Verify"
                    enabled: !detail.busy && detail.installation.state !== "broken"
                    tip: "Run the desktop smoke check and the deterministic Lab experiment against this exact executable"
                    onClicked: forge.verify(detail.installation.id, true)
                }
                FButton {
                    kind: "quiet"
                    iconName: "pin"
                    text: detail.installation.pinned ? "Unpin" : "Pin"
                    visible: !detail.isStable
                    tip: "Pinned builds are never cleaned up"
                    onClicked: forge.setPinned(detail.installation.id, !detail.installation.pinned)
                }
                FButton {
                    kind: "quiet"
                    iconName: "copy"
                    text: "Copy diagnostics"
                    tip: "Copy a plain-text report for a bug or another session"
                    onClicked: { forge.copyText(forge.diagnosticsText(detail.installation.id)); window.notify("Diagnostics copied", "neutral") }
                }
                FButton {
                    kind: "danger"
                    iconName: "trash"
                    text: "Remove…"
                    visible: !detail.isStable
                    enabled: !detail.installation.protected
                    tip: detail.installation.protected ? detail.installation.protectedReason : "Remove this installation and its profile"
                    onClicked: window.confirmRemove(detail.installation)
                }
            }

            // Running work for this installation.
            Repeater {
                model: detail.activeOps
                delegate: OperationCard {
                    required property var modelData
                    Layout.fillWidth: true
                    operation: modelData
                }
            }

            // Last failure, when there is one.
            Panel {
                Layout.fillWidth: true
                visible: detail.result.passed === false && !detail.busy
                color: Theme.badWash
                border.color: Qt.rgba(0.81, 0.42, 0.36, 0.3)
                implicitHeight: failure.implicitHeight + Theme.s6
                RowLayout {
                    id: failure
                    anchors { left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter; margins: Theme.s4 }
                    spacing: Theme.s3
                    Icon { name: "warning"; size: 16; color: Theme.bad; Layout.alignment: Qt.AlignTop }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 3
                        TextLabel { text: detail.result.summary || "The last verification failed."; font.weight: Font.Medium }
                        TextLabel {
                            Layout.fillWidth: true
                            role: "secondary"
                            wrapMode: Text.WordWrap
                            text: (detail.result.error && detail.result.error.message) || "Open Activity for the log and evidence."
                        }
                    }
                    FButton { kind: "quiet"; text: "Show log"; onClicked: { forge.selectedOperationId = detail.installation.verification.operation; window.go("activity") } }
                }
            }

            // Verification
            Section {
                title: "Verification"
                caption: detail.result.completedAt ? "Ran " + forge.relativeTime(detail.result.completedAt) + (detail.result.platform ? " on " + F.platformName(detail.result.platform) : "") : "Not run yet"
                Layout.fillWidth: true
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 0
                    CheckRow {
                        title: "Files match what was built"
                        ok: detail.installation.integrity === "intact"
                        detailText: detail.installation.integrity === "intact" ? "SHA-256 " + F.shortSha((detail.installation.artifact || {}).sha256) + "…" : (detail.installation.integrity || "")
                    }
                    CheckRow {
                        visible: detail.result.identity !== undefined
                        title: "Uses its own profile"
                        ok: detail.result.identity ? detail.result.identity.ok !== false : null
                        detailText: detail.result.identity && detail.result.identity.profileDirectory ? detail.result.identity.profileDirectory : "the real profile (Stable)"
                    }
                    CheckRow {
                        visible: detail.result.smoke !== undefined
                        title: "Desktop smoke check"
                        ok: detail.result.smoke ? detail.result.smoke.ok : null
                        detailText: detail.result.smoke ? ((detail.result.smoke.checks || []).filter(c => c.ok).length + " of " + (detail.result.smoke.checks || []).length + " checks"
                            + (detail.result.smoke.windowReadyMs ? " · window ready in " + detail.result.smoke.windowReadyMs + " ms" : "")) : ""
                        expandable: true
                        items: detail.result.smoke ? detail.result.smoke.checks || [] : []
                    }
                    CheckRow {
                        visible: detail.result.lab !== undefined
                        title: "Intelligence Lab, deterministic fixture"
                        ok: detail.result.lab ? (detail.result.lab.skipped ? null : detail.result.lab.ok) : null
                        detailText: !detail.result.lab ? "" : detail.result.lab.skipped ? "Skipped"
                            : (detail.result.lab.experiment || "") + (detail.result.lab.durationMs ? " · " + forge.formatDuration(detail.result.lab.durationMs) : "")
                    }
                }
            }

            // Compared with Stable
            Section {
                visible: !detail.isStable && forge.stable && forge.stable.id !== undefined
                title: "Compared with Stable"
                caption: forge.stable.label ? "against " + forge.stable.label : ""
                Layout.fillWidth: true
                CompareTable { Layout.fillWidth: true; comparison: forge.comparison }
            }

            // Provenance
            Section {
                title: "Provenance"
                caption: "From the build manifest"
                Layout.fillWidth: true
                KeyValues {
                    Layout.fillWidth: true
                    rows: {
                        const s = detail.installation.source || {}
                        const b = detail.manifest.build || {}
                        const p = detail.manifest.platform || {}
                        return [
                            ["Source", s.spec || ""],
                            ["Commit", s.sha || ""],
                            s.snapshotSha ? ["Snapshot", s.snapshotSha + " (uncommitted changes)"] : null,
                            ["Message", s.summary || ""],
                            ["Author", s.author ? s.author + (s.committedAt ? " · " + s.committedAt.substring(0, 10) : "") : ""],
                            ["Platform", [p.os, p.version, p.architecture].filter(x => x).join(" ")],
                            ["Qt", b.qtVersion || ""],
                            ["Build", [b.type, b.compiler].filter(x => x).join(" · ")],
                            ["Build time", detail.manifest.durationsMs && detail.manifest.durationsMs.total ? forge.formatDuration(detail.manifest.durationsMs.total) : ""],
                            ["Schema", detail.installation.latestSchema ? "v" + detail.installation.latestSchema : ""],
                            ["Size", forge.formatBytes((detail.installation.artifact || {}).bytes || 0)],
                            ["Artifact", (detail.installation.artifact || {}).sha256 || ""],
                            ["Built by", detail.manifest.actor ? (detail.manifest.actor.kind === "agent" ? "agent " : "") + detail.manifest.actor.name : ""],
                            ["Operation", detail.installation.buildOperation || ""]
                        ].filter(r => r && r[1].length > 0)
                    }
                }
            }

            // Profile and files
            Section {
                title: "Profile"
                caption: detail.isStable || (detail.installation.profile || {}).mode === "system" ? "Your real Archivist data" : "Isolated: no credentials, safe to discard"
                Layout.fillWidth: true
                KeyValues {
                    Layout.fillWidth: true
                    rows: [
                        ["Data", (detail.installation.profile || {}).path || "the system profile"],
                        ["Size", detail.installation.profileBytes !== undefined ? forge.formatBytes(detail.installation.profileBytes) : ""],
                        ["App", detail.installation.executablePath || ""],
                        ["Last opened", detail.installation.lastLaunchAt ? forge.relativeTime(detail.installation.lastLaunchAt) : "never"]
                    ].filter(r => r[1].length > 0)
                    revealable: true
                }
            }
        }
    }

    // A titled group inside the detail.
    component Section: ColumnLayout {
        id: section
        property string title
        property string caption
        default property alias content: holder.data
        spacing: Theme.s2
        RowLayout {
            Layout.fillWidth: true
            SectionLabel { text: section.title }
            Item { Layout.fillWidth: true }
            TextLabel { role: "caption"; text: section.caption }
        }
        ColumnLayout { id: holder; Layout.fillWidth: true; spacing: 0 }
    }
}
