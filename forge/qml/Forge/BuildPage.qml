import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "Format.js" as F

// Choose what to build, then where it goes. Forge resolves the choice to
// an exact commit before anything starts, and shows it.
Item {
    id: page
    property bool active: false
    signal started()

    property string tab: "main"
    property string chosenSpec: ""
    property string channel: "experimental"
    property string commitSpec: ""

    readonly property var all: forge.sources
    readonly property var filtered: all.filter(s => tab === "main" ? s.kind === "main"
        : tab === "branches" ? (s.kind === "branch" || s.kind === "remote")
        : tab === "prs" ? s.kind === "pr"
        : tab === "worktrees" ? s.kind === "worktree" : false)
        .filter(s => search.text.length === 0 || (s.label + " " + s.summary + " " + s.sha + " " + (s.author || "")).toLowerCase().indexOf(search.text.toLowerCase()) >= 0)
    readonly property var resolved: forge.resolvedSource.ok ? forge.resolvedSource.result : null

    readonly property string repository: (forge.status.environment || {}).repository || ""
    onActiveChanged: if (active && repository && !forge.sourcesLoading) forge.loadSources()
    onRepositoryChanged: if (active && repository && !forge.sourcesLoading) forge.loadSources()
    function choose(spec) { chosenSpec = spec; forge.resolve(spec) }

    RowLayout {
        anchors.fill: parent
        anchors.margins: Theme.s6
        anchors.topMargin: Theme.s5
        spacing: Theme.s5

        // Sources
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: Theme.s4
            RowLayout {
                Layout.fillWidth: true
                ColumnLayout {
                    spacing: 2
                    TextLabel { role: "title"; text: "New build" }
                    TextLabel { role: "secondary"; text: forge.status.environment ? forge.status.environment.repository || "No checkout chosen" : "" }
                }
                Item { Layout.fillWidth: true }
                FButton {
                    kind: "quiet"
                    iconName: "refresh"
                    text: "Fetch"
                    enabled: page.repository.length > 0
                    busy: forge.sourcesLoading
                    tip: "Fetch branches and pull requests from GitHub (read-only)"
                    onClicked: forge.fetchSources()
                }
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.s3
                Segmented {
                    value: page.tab
                    options: [
                        { value: "main", label: "Main" },
                        { value: "branches", label: "Branches", count: page.all.filter(s => s.kind === "branch" || s.kind === "remote").length },
                        { value: "prs", label: "Pull requests", count: page.all.filter(s => s.kind === "pr").length },
                        { value: "worktrees", label: "Worktrees", count: page.all.filter(s => s.kind === "worktree").length },
                        { value: "commit", label: "Commit" }
                    ]
                    onChosen: v => page.tab = v
                }
                Field { id: search; Layout.fillWidth: true; iconName: "search"; placeholderText: "Filter by name, message, author or SHA"; visible: page.tab !== "commit" }
            }

            Panel {
                Layout.fillWidth: true
                Layout.fillHeight: true
                visible: page.tab !== "commit"
                ListView {
                    id: sourceList
                    anchors.fill: parent
                    anchors.margins: 6
                    clip: true
                    spacing: 1
                    model: page.filtered
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: ScrollBar { width: 6 }
                    delegate: AbstractButton {
                        id: row
                        required property var modelData
                        readonly property bool chosen: page.chosenSpec === modelData.spec
                        width: ListView.view.width
                        implicitHeight: 56
                        hoverEnabled: true
                        onClicked: page.choose(modelData.spec)
                        background: Rectangle {
                            radius: Theme.radius
                            color: row.chosen ? Qt.rgba(0.76, 0.45, 0.24, 0.1) : row.hovered ? Theme.hover : "transparent"
                            Rectangle { visible: row.chosen; width: 2.5; radius: 1.25; color: Theme.copper; anchors { left: parent.left; top: parent.top; bottom: parent.bottom; topMargin: 14; bottomMargin: 14 } }
                        }
                        contentItem: RowLayout {
                            spacing: Theme.s3
                            Icon { Layout.leftMargin: 12; name: F.sourceIcon(row.modelData.kind); size: 16; color: row.chosen ? Theme.ember : Theme.textTertiary }
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 3
                                RowLayout {
                                    spacing: 6
                                    TextLabel {
                                        text: row.modelData.kind === "pr" ? "#" + row.modelData.pr.number + "  " + (row.modelData.pr.title || row.modelData.summary) : row.modelData.label
                                        font.weight: Font.Medium
                                        Layout.maximumWidth: sourceList.width - 260
                                    }
                                    Chip { visible: row.modelData.dirty === true; text: "uncommitted changes"; tone: "warn" }
                                    Chip { visible: row.modelData.differsFromStable === false; text: "same as Stable"; tone: "copper" }
                                }
                                TextLabel {
                                    Layout.fillWidth: true
                                    role: "caption"
                                    font.letterSpacing: 0
                                    text: [row.modelData.kind === "pr" ? row.modelData.label : row.modelData.summary, row.modelData.author || "",
                                           forge.relativeTime(row.modelData.committedAt)].filter(s => s && s.length > 0).join("  ·  ")
                                }
                            }
                            TextLabel { Layout.rightMargin: 12; text: F.shortSha(row.modelData.sha); font.family: Theme.mono; font.pixelSize: Theme.fontSm; color: Theme.textTertiary }
                        }
                    }
                    TextLabel {
                        anchors.centerIn: parent
                        visible: sourceList.count === 0
                        role: "secondary"
                        text: !page.repository ? "Choose a checkout in Settings to see build sources."
                            : forge.sourcesLoading ? "Reading the checkout…"
                            : page.tab === "prs" ? "No pull requests fetched yet. Fetch reads them from GitHub."
                            : page.tab === "worktrees" ? "No other worktrees of this checkout."
                            : "Nothing matches."
                    }
                }
            }

            Panel {
                Layout.fillWidth: true
                Layout.fillHeight: true
                visible: page.tab === "commit"
                ColumnLayout {
                    anchors { left: parent.left; right: parent.right; top: parent.top; margins: Theme.s5 }
                    spacing: Theme.s3
                    TextLabel { text: "Build an exact commit"; font.weight: Font.Medium }
                    TextLabel { Layout.fillWidth: true; role: "secondary"; wrapMode: Text.WordWrap; text: "A full or abbreviated SHA from the checkout, or any ref Git understands (a tag, origin/branch)." }
                    RowLayout {
                        Layout.fillWidth: true
                        Field { id: commitField; Layout.fillWidth: true; placeholderText: "e.g. 01eee0b"; font.family: Theme.mono; onAccepted: page.choose("commit:" + text.trim()) }
                        FButton { text: "Resolve"; enabled: commitField.text.trim().length > 0; onClicked: page.choose("commit:" + commitField.text.trim()) }
                    }
                }
            }
        }

        // Where it goes
        Panel {
            Layout.preferredWidth: 360
            Layout.fillHeight: true
            ColumnLayout {
                anchors { left: parent.left; right: parent.right; top: parent.top; margins: Theme.s5 }
                spacing: Theme.s4

                SectionLabel { text: "Source" }
                TextLabel {
                    visible: page.chosenSpec.length === 0
                    Layout.fillWidth: true
                    role: "secondary"
                    wrapMode: Text.WordWrap
                    text: "Choose main, a branch, a pull request, a worktree or a commit."
                }
                RowLayout {
                    visible: forge.resolvedSource.loading === true
                    Spinner { size: 13 }
                    TextLabel { role: "secondary"; text: "Resolving " + page.chosenSpec + "…" }
                }
                TextLabel {
                    visible: forge.resolvedSource.ok === false
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    color: Theme.bad
                    text: forge.resolvedSource.error ? forge.resolvedSource.error.message + (forge.resolvedSource.error.hint ? " " + forge.resolvedSource.error.hint : "") : ""
                }
                ColumnLayout {
                    visible: page.resolved !== null
                    Layout.fillWidth: true
                    spacing: 4
                    TextLabel { Layout.fillWidth: true; text: page.resolved ? (page.resolved.kind === "pr" ? "PR #" + page.resolved.pr.number : page.resolved.label) : ""; font.weight: Font.DemiBold; font.pixelSize: Theme.fontLg }
                    TextLabel { Layout.fillWidth: true; role: "secondary"; wrapMode: Text.WordWrap; maximumLineCount: 3; text: page.resolved ? page.resolved.summary : "" }
                    TextLabel { text: page.resolved ? page.resolved.sha : ""; font.family: Theme.mono; font.pixelSize: Theme.fontXs; color: Theme.textTertiary; Layout.fillWidth: true; elide: Text.ElideMiddle }
                    RowLayout {
                        visible: page.resolved !== null && page.resolved.dirty === true
                        Layout.topMargin: 4
                        Icon { name: "warning"; size: 13; color: Theme.warn }
                        TextLabel { Layout.fillWidth: true; role: "secondary"; color: Theme.warn; wrapMode: Text.WordWrap
                            text: "This worktree has uncommitted changes. Forge builds a snapshot of them and records it, without touching the worktree." }
                    }
                }

                Divider { Layout.fillWidth: true }
                SectionLabel { text: "Channel" }
                Segmented {
                    Layout.fillWidth: true
                    value: page.channel
                    options: [{ value: "experimental", label: "Experimental" }, { value: "preview", label: "Preview" }]
                    onChosen: v => page.channel = v
                }
                TextLabel {
                    Layout.fillWidth: true
                    role: "caption"
                    font.letterSpacing: 0
                    wrapMode: Text.WordWrap
                    lineHeight: 1.25
                    text: page.channel === "preview"
                        ? "A candidate for Stable. Its own empty profile, no credentials. Promote it once it passes."
                        : "Disposable. Its own empty profile, no credentials, cleaned up when you have more than " + ((forge.settings.limits || {}).keepExperimental || 6) + "."
                }
                Field { id: label; Layout.fillWidth: true; placeholderText: "Name (optional)" }
                FCheckBox { id: verifyAfter; checked: true; text: "Verify when it's built"; detail: "Desktop smoke check and the deterministic Lab fixture, against this exact build." }

                FButton {
                    Layout.fillWidth: true
                    Layout.topMargin: Theme.s2
                    kind: "primary"
                    iconName: "build"
                    text: "Build " + Theme.channelName(page.channel).toLowerCase()
                    enabled: page.resolved !== null
                    onClicked: { forge.build(page.chosenSpec, page.channel, label.text, verifyAfter.checked); label.text = ""; page.started() }
                }
                TextLabel {
                    Layout.fillWidth: true
                    role: "caption"
                    font.letterSpacing: 0
                    wrapMode: Text.WordWrap
                    text: "Build only trusted revisions. Build scripts run as your user, using " + ((forge.settings.effectiveParallelism) || "most") + " cores. Your checkout isn't touched."
                }
            }
        }
    }
}
