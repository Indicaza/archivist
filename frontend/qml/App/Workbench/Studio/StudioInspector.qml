import QtQuick
import QtQuick.Controls
import Archivist.Services 1.0
import "../../Icons"
import "../../Agents"

// What is selected, on one page: an agent (what it is called, what it is
// for, its model, its personality and what it may do), a relationship, or
// the swarm itself. Only what a person needs to set is here; the YAML holds
// the rest. Every field edits the shared draft through Studio.apply, so the
// canvas, the YAML and the conversation see it at once and it can be undone.
Item {
    id: root

    required property var theme
    // The compact form floats on the canvas in the Immersive layout.
    property bool compact: false

    readonly property var agent: Studio.selectedAgent
    readonly property var relationship: Studio.selectedRelationship
    readonly property bool hasAgent: agent.id !== undefined
    readonly property bool hasRelationship: relationship.id !== undefined
    readonly property string agentId: hasAgent ? String(agent.id) : ""
    readonly property bool bound: hasAgent && agent.bound === true
    readonly property string boundAgentId: bound ? String(agent.agentId || "") : ""
    // The saved Agent's own permissions: a swarm can only narrow them.
    readonly property var boundPermissions: bound && AgentDraftStore.agentId === boundAgentId
        ? ((AgentDraftStore.definition.policy || ({})).permissions || []) : []
    readonly property int pad: theme.px(compact ? 12 : 14)
    // How tall the page wants to be, for a host that sizes itself to it.
    readonly property real pageHeight: scroll.contentHeight
    readonly property int many: Studio.selection.length
    property string problem: ""

    signal talkRequested(string agentId)

    // A built member edited through the shared Agent editor.
    StudioMemberModel {
        id: memberModel

        agent: root.hasAgent && !root.bound ? root.agent : ({})
    }

    // A saved Agent is edited as itself, in the shared draft (the same one
    // the Workbench editor shows), so its edits carry across both.
    onBoundAgentIdChanged: {
        // Later, not while bindings that read the draft are evaluating.
        if (boundAgentId.length > 0) {
            Qt.callLater(function() {
                if (root.boundAgentId.length > 0) {
                    AgentDraftStore.openAgent(root.boundAgentId, String(Studio.chatId || ""))
                }
            })
        }
    }

    function run(command) {
        var result = Studio.apply(command)
        root.problem = result.ok === false ? String(result.message || "That change could not be made.") : ""
        if (result.ok === false) {
            problemTimer.restart()
        }
        return result
    }

    function set(field, value) {
        return run({ op: "agent.set", id: agentId, field: field, value: value })
    }

    function setHarness(field, value) {
        return run({ op: "harness.set", field: field, value: value })
    }

    function setConnection(field, value) {
        return run({ op: "connection.set", connection: String(relationship.id), field: field, value: value })
    }

    readonly property var agentOptions: {
        void Studio.revision
        var out = []
        for (var index = 0; index < Studio.nodes.count; index += 1) {
            var node = Studio.nodes.get(index)
            out.push({ id: String(node.id), label: String(node.name) })
        }
        return out
    }

    // A relationship as a sentence, from the selected agent's side.
    function relation(edge) {
        var outgoing = String(edge.from) === agentId
        var other = "<b>" + Studio.labelFor("@" + String(outgoing ? edge.to : edge.from)) + "</b>"
        switch (String(edge.kind)) {
        case "delegates":
            return outgoing ? "Gives work to " + other : "Gets work from " + other
        case "reviews":
            return outgoing ? "Reviews " + other : "Reviewed by " + other
        default:
            return "Note only: " + other
        }
    }

    function toggled(list, id, on) {
        var next = []
        var source = list || []
        for (var index = 0; index < source.length; index += 1) {
            if (String(source[index]) !== id) {
                next.push(String(source[index]))
            }
        }
        if (on) {
            next.push(id)
        }
        return next
    }

    function dollars(micros) {
        var value = Number(micros || 0)
        return value > 0 ? (value / 1000000).toFixed(2) : ""
    }

    function micros(text) {
        var value = parseFloat(String(text).replace(/[^0-9.]/g, ""))
        return isNaN(value) || value <= 0 ? null : Math.round(value * 1000000)
    }

    function number(text) {
        var value = parseFloat(String(text))
        return isNaN(value) ? null : value
    }

    Timer {
        id: problemTimer

        interval: 6000
        onTriggered: root.problem = ""
    }

    Rectangle {
        anchors.fill: parent
        color: root.compact ? "transparent" : root.theme.workspaceBg
    }

    // ---- no draft ---------------------------------------------------------
    Text {
        anchors.centerIn: parent
        visible: !Studio.open
        text: "Nothing is open yet."
        color: root.theme.mutedText
        font.family: root.theme.bodyFontFamily
        font.pixelSize: root.theme.textCaptionSize
    }

    Flickable {
        id: scroll

        anchors.fill: parent
        visible: Studio.open
        contentWidth: width
        contentHeight: page.implicitHeight + root.pad * 2
        clip: true
        boundsBehavior: Flickable.StopAtBounds

        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

        Column {
            id: page

            x: root.pad
            y: root.pad
            width: scroll.width - root.pad * 2
            spacing: root.theme.px(12)

            component Heading: Text {
                color: root.theme.mutedText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.typeEyebrow
                font.letterSpacing: root.theme.textTrackingCaps
                font.capitalization: Font.AllUppercase
            }

            component Note: Text {
                width: page.width
                wrapMode: Text.WordWrap
                lineHeight: root.theme.textLineHeightCompact
                color: root.theme.mutedText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.textCaptionSize
            }

            component Hairline: Rectangle {
                width: page.width
                height: 1
                color: root.theme.quietBorder
            }

            // What is wrong with the thing being shown.
            component Issues: Column {
                property var items: []

                width: page.width
                spacing: root.theme.px(4)
                visible: items.length > 0

                Repeater {
                    model: parent.items

                    delegate: Rectangle {
                        required property var modelData

                        readonly property bool isError: String(modelData.severity) === "error"
                        readonly property bool isNote: String(modelData.severity) === "note"
                        readonly property color tint: isError ? root.theme.danger : isNote ? root.theme.mutedText : root.theme.warning

                        width: page.width
                        height: issueText.implicitHeight + root.theme.px(12)
                        radius: root.theme.radiusSmall
                        color: Qt.rgba(tint.r, tint.g, tint.b, isNote ? 0.05 : 0.10)
                        border.width: 1
                        border.color: Qt.rgba(tint.r, tint.g, tint.b, isNote ? 0.14 : 0.38)

                        AppIcon {
                            x: root.theme.px(8)
                            y: root.theme.px(7)
                            name: parent.isNote ? "info" : "warning"
                            tone: parent.isError ? "danger" : parent.isNote ? "muted" : "warning"
                            iconSize: 12
                        }
                        Text {
                            id: issueText

                            x: root.theme.px(26)
                            y: root.theme.px(6)
                            width: parent.width - x - root.theme.px(8)
                            wrapMode: Text.WordWrap
                            // The next step says it plainly; the exact refusal is for
                            // problems without one.
                            text: String((!parent.isNote && parent.modelData.hint) || parent.modelData.message || "")
                            color: root.theme.appText
                            font.family: root.theme.bodyFontFamily
                            font.pixelSize: root.theme.typeEyebrow
                        }
                    }
                }
            }

            // A refusal from the last edit, shown where the edit was made.
            Rectangle {
                visible: root.problem.length > 0
                width: page.width
                height: problemText.implicitHeight + root.theme.px(12)
                radius: root.theme.radiusSmall
                color: Qt.rgba(root.theme.danger.r, root.theme.danger.g, root.theme.danger.b, 0.12)
                border.width: 1
                border.color: Qt.rgba(root.theme.danger.r, root.theme.danger.g, root.theme.danger.b, 0.45)

                Text {
                    id: problemText

                    x: root.theme.px(8)
                    y: root.theme.px(6)
                    width: parent.width - root.theme.px(16)
                    wrapMode: Text.WordWrap
                    text: root.problem
                    color: root.theme.appText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeEyebrow
                }
            }

            // ================= several things =================
            Column {
                visible: root.many > 1
                width: page.width
                spacing: root.theme.px(8)

                Text {
                    text: root.many + " selected"
                    color: root.theme.appText
                    font.family: root.theme.titleFontFamily
                    font.pixelSize: root.theme.typeBody
                }
                Note {
                    text: "Drag to move them together, or press Delete to remove them."
                }
            }

            // ================= an agent =================
            Column {
                visible: root.hasAgent && root.many === 1
                width: page.width
                spacing: root.theme.px(12)

                Row {
                    width: page.width
                    spacing: root.theme.px(10)

                    AgentPortrait {
                        id: emblem

                        theme: root.theme
                        size: root.theme.px(36)
                        agentId: root.boundAgentId
                        hueKey: root.agentId
                        name: String(root.agent.name || "")
                    }

                    Column {
                        width: parent.width - emblem.width - actions.width - parent.spacing * 2
                        spacing: 2

                        Text {
                            width: parent.width
                            text: String(root.agent.name || "")
                            color: root.theme.appText
                            elide: Text.ElideRight
                            font.family: root.theme.titleFontFamily
                            font.pixelSize: root.theme.typeBody
                        }
                        Text {
                            width: parent.width
                            text: "@" + root.agentId
                            color: root.theme.mutedText
                            elide: Text.ElideRight
                            font.family: root.theme.monospaceFontFamily
                            font.pixelSize: root.theme.typeEyebrow
                        }
                    }

                    Row {
                        id: actions

                        spacing: root.theme.px(4)

                        StudioButton {
                            theme: root.theme
                            iconName: "chat"
                            label: root.compact ? "" : "Talk"
                            tip: "Talk to this agent privately, as it is drafted"
                            onClicked: root.talkRequested(root.agentId)
                        }
                        StudioButton {
                            theme: root.theme
                            tone: "danger"
                            iconName: "trash"
                            tip: "Remove this agent and its relationships"
                            onClicked: root.run({ op: "agent.remove", id: root.agentId })
                        }
                    }
                }

                Issues {
                    items: { Studio.revision; return root.hasAgent ? Studio.issuesFor("@" + root.agentId) : [] }
                }

                Note {
                    visible: root.bound
                    text: AgentDraftStore.agentId === root.boundAgentId && AgentDraftStore.isOpen
                        ? "A saved Agent. Changes here edit " + String(root.agent.name || "it") + " itself, wherever it is used, once you save them. The swarm only sets what it may do here."
                        : AgentDraftStore.errorMessage
                }

                // What a test or run uses, read the way runs read it
                // (AgentVersions::resolve): the version the member is locked
                // to, else the Agent's saved definition. Unsaved edits never run.
                Note {
                    readonly property int runs: Number(root.agent.runsVersion || 0)
                    readonly property int latest: Number(root.agent.latestVersion || 0)
                    readonly property bool unsaved: AgentDraftStore.isOpen && AgentDraftStore.agentId === root.boundAgentId && AgentDraftStore.dirty

                    visible: root.bound
                    text: root.agent.versionMissing === true
                        ? "This swarm asks for a version " + String(root.agent.name || "this Agent") + " doesn't have, so it can't run."
                        : root.agent.versionPinned === true
                            ? "Runs version " + runs + ", which this swarm is locked to" + (latest > runs ? " (the latest is " + latest + "). Edits here change the latest, not what runs." : ".")
                            : "Runs the saved Agent" + (runs > 0 ? ", version " + runs : "") + (unsaved ? ". Your unsaved changes run once you save them." : ".")
                }

                AgentDefinitionEditor {
                    id: definitionEditor

                    showPortrait: false
                    theme: root.theme
                    width: page.width
                    visible: !root.bound || (AgentDraftStore.isOpen && AgentDraftStore.agentId === root.boundAgentId)
                    model: root.bound ? AgentDraftStore : memberModel
                    draftStore: root.bound
                    agentId: root.bound ? root.boundAgentId : ""
                    hueKey: root.agentId
                    legacy: root.bound ? AgentDraftStore.legacy : ({})
                    compiled: root.bound ? AgentDraftStore.compiled : AgentDraftStore.previewOf(memberModel.definition)
                    // A built member's permissions and spending are the swarm's;
                    // a saved Agent keeps its own, narrowed under "In this swarm".
                    showPermissions: !root.bound
                    showDelegation: false
                    showMemory: root.bound
                }

                Text {
                    width: page.width
                    visible: memberModel.problem.length > 0 && !root.bound
                    wrapMode: Text.WordWrap
                    text: memberModel.problem
                    color: root.theme.danger
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeMicro
                }

                // Saving the saved Agent's edits, from here.
                Row {
                    visible: root.bound && AgentDraftStore.agentId === root.boundAgentId && (AgentDraftStore.dirty || AgentDraftStore.conflict.message !== undefined)
                    spacing: root.theme.px(6)

                    StudioButton {
                        theme: root.theme
                        tone: "accent"
                        label: AgentDraftStore.saving ? "Saving…" : "Save to " + String(root.agent.name || "Agent")
                        enabled: AgentDraftStore.dirty && AgentDraftStore.problem.length === 0 && !AgentDraftStore.saving
                        onClicked: AgentDraftStore.save()
                    }
                    StudioButton {
                        theme: root.theme
                        label: "Revert"
                        tip: "Back to what is saved"
                        onClicked: AgentDraftStore.revert()
                    }
                    StudioButton {
                        theme: root.theme
                        visible: AgentDraftStore.conflict.message !== undefined
                        label: "Use the newer one"
                        onClicked: AgentDraftStore.reloadTheirs()
                    }
                }

                // What it may do in this swarm: only ever less than the Agent itself.
                Column {
                    width: page.width
                    spacing: root.theme.px(2)
                    visible: root.bound

                    Heading { text: "In this swarm"; bottomPadding: root.theme.px(2) }

                    Repeater {
                        model: root.bound && Studio.open ? Studio.permissionCatalog() : []

                        delegate: StudioToggleRow {
                            required property var modelData
                            readonly property bool allowed: root.boundPermissions.indexOf(String(modelData.id)) >= 0

                            theme: root.theme
                            width: page.width
                            visible: allowed
                            title: String(modelData.title || modelData.id)
                            summary: String(modelData.summary || "")
                            checked: (root.agent.permissions || []).indexOf(String(modelData.id)) >= 0
                            onToggled: function(checked) {
                                root.set("permissions", root.toggled(root.agent.permissions, String(modelData.id), checked))
                            }
                        }
                    }
                    StudioField {
                        theme: root.theme
                        width: page.width
                        visible: (root.agent.permissions || []).indexOf("models.paid") >= 0
                        label: "Spending limit per task here ($)"
                        value: root.dollars(root.agent.budgetMicros)
                        onCommitted: function(text) { root.set("budgetMicros", root.micros(text)) }
                    }
                }

                Column {
                    width: page.width
                    spacing: root.theme.px(2)
                    visible: links.count > 0

                    Heading { text: "Works with"; bottomPadding: root.theme.px(4) }

                    Repeater {
                        id: links

                        model: (root.agent.outgoing || []).concat(root.agent.incoming || [])

                        delegate: Rectangle {
                            id: link

                            required property var modelData

                            width: page.width
                            height: root.theme.px(26)
                            radius: root.theme.radiusSmall
                            color: linkArea.containsMouse ? root.theme.hoverBg : "transparent"

                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                x: root.theme.px(8)
                                width: parent.width - root.theme.px(16)
                                elide: Text.ElideRight
                                textFormat: Text.StyledText
                                text: root.relation(link.modelData)
                                color: root.theme.mutedText
                                font.family: root.theme.bodyFontFamily
                                font.pixelSize: root.theme.textCaptionSize
                            }

                            MouseArea {
                                id: linkArea

                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: Studio.select("@" + String(link.modelData.id))
                            }
                        }
                    }
                }

            }

            // ================= a relationship =================
            Column {
                visible: root.hasRelationship && root.many === 1
                width: page.width
                spacing: root.theme.px(12)

                readonly property string kind: String(root.relationship.kind || "")
                readonly property bool sketch: root.relationship.executable !== true

                Row {
                    width: page.width
                    spacing: root.theme.px(6)

                    StudioButton {
                        theme: root.theme
                        label: String(root.relationship.fromName || root.relationship.from || "")
                        tip: "Select this agent"
                        onClicked: Studio.select("@" + String(root.relationship.from))
                    }
                    AppIcon {
                        anchors.verticalCenter: parent.verticalCenter
                        name: "arrow-right"
                        tone: "muted"
                        iconSize: 14
                    }
                    StudioButton {
                        theme: root.theme
                        label: String(root.relationship.toName || root.relationship.to || "")
                        tip: "Select this agent"
                        onClicked: Studio.select("@" + String(root.relationship.to))
                    }
                    Item { width: root.theme.px(4); height: 1 }
                    StudioButton {
                        theme: root.theme
                        iconName: "arrow-left-right"
                        tip: "Swap the direction"
                        onClicked: {
                            var edge = root.relationship
                            if (root.run({ op: "connection.reverse", connection: String(edge.id) }).ok !== false) {
                                Studio.select("@" + String(edge.to) + "->" + String(edge.from) + ":" + String(edge.kind))
                            }
                        }
                    }
                    StudioButton {
                        theme: root.theme
                        tone: "danger"
                        iconName: "trash"
                        tip: "Remove this relationship"
                        onClicked: root.run({ op: "connection.remove", connection: String(root.relationship.id) })
                    }
                }

                StudioSegmented {
                    theme: root.theme
                    width: page.width
                    current: parent.kind
                    options: [
                        { id: "delegates", label: "Gives work to", color: "#b9a7dc" },
                        { id: "reviews", label: "Reviews", color: "#7fb3b0" }
                    ]
                    onChosen: function(id) {
                        var edge = root.relationship
                        if (root.run({ op: "connection.set", connection: String(edge.id), field: "kind", value: id }).ok !== false) {
                            Studio.select("@" + String(edge.from) + "->" + String(edge.to) + ":" + id)
                        }
                    }
                }

                Note {
                    text: parent.kind === "delegates"
                        ? String(root.relationship.fromName) + " can hand tasks to " + String(root.relationship.toName) + " and gets the results back."
                        : parent.kind === "reviews"
                            ? String(root.relationship.fromName) + " checks " + String(root.relationship.toName) + "'s work before it counts as done."
                            : "A note on the canvas. It has no effect when the swarm runs."
                }

                Issues {
                    items: { Studio.revision; return root.hasRelationship ? Studio.issuesFor("@" + String(root.relationship.id)) : [] }
                }

                StudioField {
                    visible: parent.kind === "delegates" && !parent.sketch
                    theme: root.theme
                    width: page.width
                    label: "What kind of work (optional)"
                    multiline: true
                    minLines: 2
                    maxLines: 6
                    placeholder: "One per line, such as: checking sources"
                    value: (root.relationship.capabilities || []).join("\n")
                    onCommitted: function(text) { root.setConnection("capabilities", text.split("\n")) }
                }

                StudioField {
                    visible: parent.sketch
                    theme: root.theme
                    width: page.width
                    label: "Note"
                    multiline: true
                    minLines: 2
                    maxLines: 6
                    placeholder: "What you mean this line to do"
                    value: String(root.relationship.note || "")
                    onCommitted: function(text) { root.setConnection("note", text) }
                }
            }

            // ================= the swarm =================
            Column {
                visible: root.many === 0
                width: page.width
                spacing: root.theme.px(12)

                Row {
                    width: page.width
                    spacing: root.theme.px(8)

                    Column {
                        width: parent.width - stateChip.width - parent.spacing
                        spacing: 2

                        Text {
                            width: parent.width
                            text: Studio.title
                            color: root.theme.appText
                            elide: Text.ElideRight
                            font.family: root.theme.titleFontFamily
                            font.pixelSize: root.theme.typeBody
                        }
                        Text {
                            text: Studio.agentCount + (Studio.agentCount === 1 ? " agent" : " agents")
                                + (Studio.savedVersion > 0 ? "  ·  version " + Studio.savedVersion + (Studio.dirty ? ", edited since" : "") : "")
                            color: root.theme.mutedText
                            font.family: root.theme.bodyFontFamily
                            font.pixelSize: root.theme.typeEyebrow
                        }
                    }

                    Rectangle {
                        id: stateChip

                        width: stateText.implicitWidth + root.theme.px(16)
                        height: root.theme.px(20)
                        radius: height / 2
                        color: Qt.rgba(Studio.executable ? root.theme.success.r : root.theme.warning.r, Studio.executable ? root.theme.success.g : root.theme.warning.g, Studio.executable ? root.theme.success.b : root.theme.warning.b, 0.14)
                        border.width: 1
                        border.color: Qt.rgba(Studio.executable ? root.theme.success.r : root.theme.warning.r, Studio.executable ? root.theme.success.g : root.theme.warning.g, Studio.executable ? root.theme.success.b : root.theme.warning.b, 0.5)

                        Text {
                            id: stateText

                            anchors.centerIn: parent
                            text: Studio.executable ? "Ready to test" : "Needs a fix"
                            color: Studio.executable ? root.theme.success : root.theme.warning
                            font.family: root.theme.bodyFontFamily
                            font.pixelSize: root.theme.typeMicro
                            font.weight: root.theme.textWeightEmphasis
                        }
                    }
                }

                Issues {
                    items: Studio.issues
                }

                StudioField {
                    theme: root.theme
                    width: page.width
                    label: "Name"
                    value: Studio.title
                    onCommitted: function(text) { root.setHarness("title", text.trim()) }
                }
                StudioField {
                    theme: root.theme
                    width: page.width
                    label: "What it is for"
                    multiline: true
                    minLines: 2
                    maxLines: 5
                    value: Studio.description
                    onCommitted: function(text) { root.setHarness("description", text.trim()) }
                }

                StudioSelect {
                    theme: root.theme
                    width: page.width
                    visible: Studio.agentCount > 1
                    label: "Who starts"
                    options: root.agentOptions
                    current: String(Studio.harness.coordinator || "")
                    onChosen: function(id) { root.run({ op: "agent.set", id: id, field: "coordinator", value: true }) }
                }
                Note {
                    visible: Studio.agentCount > 1
                    font.pixelSize: root.theme.typeEyebrow
                    text: "Your request goes to this agent first. It shares the work out along the lines you draw."
                }

                Hairline {}

                Row {
                    width: page.width
                    spacing: root.theme.px(6)

                    Heading {
                        anchors.verticalCenter: parent.verticalCenter
                        width: parent.width - saveVersion.width - parent.spacing
                        text: "Versions"
                    }
                    StudioButton {
                        id: saveVersion

                        theme: root.theme
                        tone: Studio.dirty ? "accent" : "plain"
                        iconName: "save"
                        label: "Save a version"
                        tip: "Keep this as a point you can come back to"
                        enabled: Studio.dirty || Studio.savedVersion === 0
                        onClicked: {
                            var result = Studio.saveVersion("")
                            root.problem = result.ok === false ? String(result.message || "") : ""
                        }
                    }
                }

                Note {
                    visible: Studio.versions.length === 0
                    color: Qt.rgba(root.theme.mutedText.r, root.theme.mutedText.g, root.theme.mutedText.b, 0.75)
                    text: "Your work saves itself. A version is a point you can come back to."
                }

                Repeater {
                    model: Studio.versions.slice(0, 5)

                    delegate: Item {
                        required property var modelData

                        width: page.width
                        height: root.theme.px(28)

                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            width: parent.width - restore.width - root.theme.px(8)
                            elide: Text.ElideRight
                            text: "Version " + parent.modelData.version
                                + (String(parent.modelData.label || "").length > 0 ? "  ·  " + parent.modelData.label : "")
                                + (parent.modelData.executable === true ? "" : "  ·  needs a fix")
                            color: Number(parent.modelData.version) === Studio.savedVersion && !Studio.dirty ? root.theme.appText : root.theme.mutedText
                            font.family: root.theme.bodyFontFamily
                            font.pixelSize: root.theme.textCaptionSize
                        }
                        StudioButton {
                            id: restore

                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            theme: root.theme
                            label: "Restore"
                            tip: "Bring the draft back to this version. Undo returns to where you were."
                            visible: Number(parent.modelData.version) !== Studio.savedVersion || Studio.dirty
                            onClicked: {
                                var result = Studio.restoreVersion(Number(parent.modelData.version))
                                root.problem = result.ok === false ? String(result.message || "") : ""
                            }
                        }
                    }
                }
            }
        }
    }
}
