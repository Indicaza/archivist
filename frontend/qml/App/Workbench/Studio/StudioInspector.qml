import QtQuick
import QtQuick.Controls
import Archivist.Services 1.0
import "../../Icons"

// What the selection is, in four aspects for an agent (Engine, Identity,
// Tools, Memory), one page for a relationship and one for the swarm itself.
// Every field edits the shared draft through Studio.apply, so the canvas,
// the YAML and the conversation see the change at once and it can be undone.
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
    readonly property int pad: theme.px(compact ? 12 : 14)
    // How tall the page wants to be, for a host that sizes itself to it.
    readonly property real pageHeight: scroll.contentHeight
    readonly property int many: Studio.selection.length
    property string problem: ""

    signal testRequested(string target)
    signal talkRequested(string agentId)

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
        text: "Open a Studio draft to inspect it."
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

                        width: page.width
                        height: issueText.implicitHeight + root.theme.px(12)
                        radius: root.theme.radiusSmall
                        color: Qt.rgba(isError ? root.theme.danger.r : root.theme.warning.r, isError ? root.theme.danger.g : root.theme.warning.g, isError ? root.theme.danger.b : root.theme.warning.b, 0.10)
                        border.width: 1
                        border.color: Qt.rgba(isError ? root.theme.danger.r : root.theme.warning.r, isError ? root.theme.danger.g : root.theme.warning.g, isError ? root.theme.danger.b : root.theme.warning.b, 0.38)

                        AppIcon {
                            x: root.theme.px(8)
                            y: root.theme.px(7)
                            name: "warning"
                            tone: parent.isError ? "danger" : "warning"
                            iconSize: 12
                        }
                        Text {
                            id: issueText

                            x: root.theme.px(26)
                            y: root.theme.px(6)
                            width: parent.width - x - root.theme.px(8)
                            wrapMode: Text.WordWrap
                            text: String(parent.modelData.message || "")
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
                    text: "Drag to move them together, or press Delete to remove them. Select one to see what it is."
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

                    Rectangle {
                        id: emblem

                        readonly property color hue: root.theme.agentHue(root.agentId)

                        width: root.theme.px(36)
                        height: width
                        radius: root.theme.px(10)
                        color: Qt.rgba(hue.r, hue.g, hue.b, 0.22)
                        border.width: 1
                        border.color: Qt.rgba(hue.r, hue.g, hue.b, 0.55)

                        Text {
                            anchors.centerIn: parent
                            text: String(root.agent.name || "?").trim().charAt(0).toUpperCase()
                            color: Qt.lighter(emblem.hue, 1.45)
                            font.family: root.theme.titleFontFamily
                            font.pixelSize: root.theme.typeBody
                            font.weight: root.theme.textWeightStrong
                        }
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
                            text: "@" + root.agentId + (root.agent.coordinator === true ? "  ·  leads the swarm" : "")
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

                StudioSegmented {
                    theme: root.theme
                    width: page.width
                    current: Studio.aspect
                    options: [
                        { id: "engine", label: "Engine", tip: "What it runs on" },
                        { id: "identity", label: "Identity", tip: "Who it is" },
                        { id: "tools", label: "Tools", tip: "What it may do" },
                        { id: "memory", label: "Memory", tip: "What it can read" }
                    ]
                    onChosen: function(id) { Studio.aspect = id }
                }

                // ---- Engine ----
                Column {
                    visible: Studio.aspect === "engine"
                    width: page.width
                    spacing: root.theme.px(10)

                    Note {
                        visible: root.bound
                        text: "This is an existing Agent. Its model and personality are set in that Agent; here it only takes a place in the swarm."
                    }

                    Row {
                        width: page.width
                        spacing: root.theme.px(8)
                        visible: !root.bound

                        StudioField {
                            theme: root.theme
                            width: (page.width - parent.spacing) * 0.38
                            label: "Provider"
                            monospace: true
                            placeholder: "openai"
                            value: String(root.agent.provider || "")
                            onCommitted: function(text) { root.set("provider", text.trim()) }
                        }
                        StudioField {
                            theme: root.theme
                            width: (page.width - parent.spacing) * 0.62
                            label: "Model"
                            monospace: true
                            placeholder: "the model's id"
                            value: String(root.agent.model || "")
                            onCommitted: function(text) { root.set("model", text.trim()) }
                        }
                    }

                    Note {
                        visible: !root.bound
                        color: Qt.rgba(root.theme.mutedText.r, root.theme.mutedText.g, root.theme.mutedText.b, 0.8)
                        font.pixelSize: root.theme.typeMicro
                        text: "The provider's key stays in Settings. It is never written into a definition or an export."
                    }

                    StudioButton {
                        id: moreEngine

                        property bool open: false

                        theme: root.theme
                        iconName: open ? "chevron-down" : "chevron-right"
                        label: "Limits and sampling"
                        onClicked: open = !open
                    }

                    Column {
                        visible: moreEngine.open
                        width: page.width
                        spacing: root.theme.px(10)

                        Row {
                            width: page.width
                            spacing: root.theme.px(8)
                            visible: !root.bound

                            StudioField {
                                theme: root.theme
                                width: (page.width - parent.spacing) / 2
                                label: "Temperature"
                                placeholder: "provider default"
                                value: (root.agent.engine || {}).temperature === undefined ? "" : String(root.agent.engine.temperature)
                                onCommitted: function(text) { root.set("temperature", root.number(text)) }
                            }
                            StudioField {
                                theme: root.theme
                                width: (page.width - parent.spacing) / 2
                                label: "Most output tokens"
                                placeholder: "provider default"
                                value: (root.agent.engine || {}).maxOutputTokens === undefined ? "" : String(root.agent.engine.maxOutputTokens)
                                onCommitted: function(text) { root.set("maxOutputTokens", root.number(text)) }
                            }
                        }
                        Row {
                            width: page.width
                            spacing: root.theme.px(8)

                            StudioField {
                                theme: root.theme
                                width: (page.width - parent.spacing) / 2
                                label: "Budget per task ($)"
                                placeholder: "the swarm's"
                                value: root.dollars(root.agent.budgetMicros)
                                onCommitted: function(text) { root.set("budgetMicros", root.micros(text)) }
                            }
                            StudioField {
                                theme: root.theme
                                width: (page.width - parent.spacing) / 2
                                label: "Attempts"
                                placeholder: "2"
                                value: root.agent.maxAttempts === undefined || root.agent.maxAttempts === null ? "" : String(root.agent.maxAttempts)
                                onCommitted: function(text) { root.set("maxAttempts", root.number(text)) }
                            }
                        }
                    }

                    Hairline {}

                    StudioToggleRow {
                        theme: root.theme
                        width: page.width
                        title: "Leads the swarm"
                        summary: "Receives the objective first and hands work on. A swarm has one lead."
                        checked: root.agent.coordinator === true
                        onToggled: function(checked) { root.set("coordinator", checked) }
                    }
                }

                // ---- Identity ----
                Column {
                    visible: Studio.aspect === "identity"
                    width: page.width
                    spacing: root.theme.px(10)

                    StudioField {
                        theme: root.theme
                        width: page.width
                        label: "Name"
                        value: String(root.agent.name || "")
                        onCommitted: function(text) { root.set("name", text.trim()) }
                    }
                    StudioField {
                        theme: root.theme
                        width: page.width
                        label: "Reference"
                        monospace: true
                        hint: "How the swarm, the YAML and the conversation name this agent."
                        value: root.agentId
                        onCommitted: function(text) { root.run({ op: "agent.rename", id: root.agentId, newId: text.trim() }) }
                    }
                    StudioField {
                        id: roleField

                        theme: root.theme
                        width: page.width
                        label: "Role"
                        placeholder: "What it is for, in a line"
                        value: String(root.agent.role || "")
                        onFocused: Studio.focusField("@" + root.agentId + ".role")
                        onCommitted: function(text) { root.set("role", text.trim()) }
                    }
                    StudioVariants {
                        theme: root.theme
                        width: page.width
                        visible: !root.bound && (variants.length > 0 || roleField.editing)
                        target: "@" + root.agentId + ".role"
                        memberId: root.agentId
                        field: "role"
                        currentText: roleField.text
                        onTestRequested: function(target) { root.testRequested(target) }
                    }
                    StudioField {
                        theme: root.theme
                        width: page.width
                        label: "Summary"
                        multiline: true
                        minLines: 2
                        maxLines: 5
                        placeholder: "What others should know before handing it work"
                        value: String(root.agent.summary || "")
                        onFocused: Studio.focusField("@" + root.agentId + ".summary")
                        onCommitted: function(text) { root.set("summary", text.trim()) }
                    }
                    StudioField {
                        id: personalityField

                        theme: root.theme
                        width: page.width
                        label: "Personality"
                        multiline: true
                        readOnly: root.bound
                        minLines: 6
                        maxLines: root.compact ? 9 : 18
                        placeholder: "How it thinks, speaks and decides. This is its standing prompt."
                        value: String(root.agent.personality || "")
                        onFocused: Studio.focusField("@" + root.agentId + ".personality")
                        onCommitted: function(text) { root.set("personality", text) }
                    }
                    StudioVariants {
                        theme: root.theme
                        width: page.width
                        visible: !root.bound
                        target: "@" + root.agentId + ".personality"
                        memberId: root.agentId
                        field: "personality"
                        currentText: personalityField.text
                        onTestRequested: function(target) { root.testRequested(target) }
                    }
                }

                // ---- Tools ----
                Column {
                    visible: Studio.aspect === "tools"
                    width: page.width
                    spacing: root.theme.px(2)

                    Note {
                        bottomPadding: root.theme.px(6)
                        text: "What this agent may do. The runtime enforces these; work handed to another agent never carries more than the one handing it over has."
                    }

                    Repeater {
                        model: Studio.open ? Studio.permissionCatalog() : []

                        delegate: StudioToggleRow {
                            required property var modelData

                            theme: root.theme
                            width: page.width
                            title: String(modelData.title || modelData.id)
                            summary: String(modelData.summary || "")
                            checked: (root.agent.permissions || []).indexOf(String(modelData.id)) >= 0
                            onToggled: function(checked) {
                                root.set("permissions", root.toggled(root.agent.permissions, String(modelData.id), checked))
                            }
                        }
                    }
                }

                // ---- Memory ----
                Column {
                    visible: Studio.aspect === "memory"
                    width: page.width
                    spacing: root.theme.px(2)

                    readonly property var scopes: { Studio.revision; return Studio.open ? Studio.libraryScopes() : [] }

                    Note {
                        bottomPadding: root.theme.px(6)
                        text: "Which of the swarm's Library scopes this agent can read. A scope is bound to a real Library when the swarm is run; in a test it is an empty scratch Library."
                    }

                    Repeater {
                        model: parent.scopes

                        delegate: StudioToggleRow {
                            required property var modelData

                            theme: root.theme
                            width: page.width
                            title: String(modelData.id)
                            summary: String(modelData.description || "")
                            checked: (root.agent.scopes || []).indexOf(String(modelData.id)) >= 0
                            onToggled: function(checked) {
                                root.set("libraries", root.toggled(root.agent.scopes, String(modelData.id), checked))
                            }
                        }
                    }

                    Note {
                        visible: parent.scopes.length === 0
                        color: Qt.rgba(root.theme.mutedText.r, root.theme.mutedText.g, root.theme.mutedText.b, 0.75)
                        text: "The swarm has no scopes yet."
                    }

                    Item { width: 1; height: root.theme.px(8) }

                    StudioField {
                        id: scopeField

                        theme: root.theme
                        width: page.width
                        label: "Add a scope"
                        monospace: true
                        placeholder: "a short name, such as research"
                        onCommitted: function(text) {
                            var scope = text.trim()
                            if (scope.length === 0) {
                                return
                            }
                            var result = Studio.applyAll([
                                { op: "library.add", scope: scope },
                                { op: "agent.set", id: root.agentId, field: "libraries", value: root.toggled(root.agent.scopes, scope, true) }
                            ], "person", -1)
                            root.problem = result.ok === false ? String(result.message || "") : ""
                            if (result.ok !== false) {
                                scopeField.value = " "
                                scopeField.value = ""
                            }
                        }
                    }
                }

                // ---- who it works with ----
                Hairline { visible: links.count > 0 }

                Column {
                    width: page.width
                    spacing: root.theme.px(2)
                    visible: links.count > 0

                    Heading { text: "Works with"; bottomPadding: root.theme.px(4) }

                    Repeater {
                        id: links

                        model: (root.agent.outgoing || []).concat(root.agent.incoming || [])

                        delegate: Rectangle {
                            required property var modelData

                            readonly property bool outgoing: String(modelData.from) === root.agentId
                            readonly property string other: outgoing ? String(modelData.to) : String(modelData.from)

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
                                text: (parent.outgoing ? "" : "<b>" + Studio.labelFor("@" + parent.other) + "</b> ")
                                    + String(parent.modelData.kind)
                                    + (parent.outgoing ? " <b>" + Studio.labelFor("@" + parent.other) + "</b>" : " this one")
                                    + (parent.modelData.executable === true ? "" : "  ·  sketch")
                                color: root.theme.mutedText
                                font.family: root.theme.bodyFontFamily
                                font.pixelSize: root.theme.textCaptionSize
                            }

                            MouseArea {
                                id: linkArea

                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: Studio.select("@" + String(parent.modelData.id))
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
                        { id: "delegates", label: "Delegates", color: "#b9a7dc", tip: "Hands tasks to the other agent" },
                        { id: "reviews", label: "Reviews", color: "#7fb3b0", tip: "Checks the other agent's work before it counts" },
                        { id: "informs", label: "Informs", color: "#8a8479", tip: "A sketch: not run yet" }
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
                        ? String(root.relationship.fromName) + " can hand tasks to " + String(root.relationship.toName) + ". A handed task never carries more permissions than " + String(root.relationship.fromName) + " has, and its budget comes out of the task that created it."
                        : parent.kind === "reviews"
                            ? String(root.relationship.fromName) + " checks " + String(root.relationship.toName) + "'s work. The work only counts once it is accepted, or the rounds run out."
                            : "A sketch only. The runtime doesn't pass information along this line yet, so the swarm runs as if it were not there. It stays in the draft as a note of intent."
                }

                Issues {
                    items: { Studio.revision; return root.hasRelationship ? Studio.issuesFor("@" + String(root.relationship.id)) : [] }
                }

                // Delegation: what may be handed over, and what comes back.
                Column {
                    visible: parent.kind === "delegates" && !parent.sketch
                    width: page.width
                    spacing: root.theme.px(10)

                    StudioField {
                        theme: root.theme
                        width: page.width
                        label: "Hands over"
                        multiline: true
                        minLines: 2
                        maxLines: 6
                        placeholder: "One kind of work per line, such as: source checks"
                        hint: "What this line is for. The receiving agent sees it with each task."
                        value: (root.relationship.capabilities || []).join("\n")
                        onCommitted: function(text) { root.setConnection("capabilities", text.split("\n")) }
                    }

                    Heading { text: "Comes back" }

                    StudioSegmented {
                        theme: root.theme
                        width: page.width
                        current: String(root.relationship.share || "result")
                        options: [
                            { id: "result", label: "The result", tip: "Only the finished result returns" },
                            { id: "result_and_evidence", label: "Result and evidence", tip: "The result and what supports it" }
                        ]
                        onChosen: function(id) { root.setConnection("share", id) }
                    }

                    Note {
                        color: Qt.rgba(root.theme.mutedText.r, root.theme.mutedText.g, root.theme.mutedText.b, 0.8)
                        font.pixelSize: root.theme.typeMicro
                        text: "Private conversations and the other agent's working notes are never shared along a relationship."
                    }
                }

                Row {
                    visible: parent.kind === "reviews" && !parent.sketch
                    width: page.width
                    spacing: root.theme.px(8)

                    StudioField {
                        theme: root.theme
                        width: (page.width - parent.spacing) / 2
                        label: "Rounds at most"
                        placeholder: "1"
                        value: Number(root.relationship.maxRounds || 0) > 0 ? String(root.relationship.maxRounds) : ""
                        onCommitted: function(text) { root.setConnection("maxRounds", root.number(text)) }
                    }
                    StudioField {
                        theme: root.theme
                        width: (page.width - parent.spacing) / 2
                        label: "Review budget ($)"
                        placeholder: "the task's"
                        value: root.dollars(root.relationship.budgetMicros)
                        onCommitted: function(text) { root.setConnection("budgetMicros", root.micros(text)) }
                    }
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
                                + (Studio.savedVersion > 0 ? "  ·  version " + Studio.savedVersion + (Studio.dirty ? ", edited" : "") : "  ·  not saved as a version yet")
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
                            text: Studio.executable ? "Can run" : "Draft only"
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
                    label: "Title"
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

                StudioButton {
                    id: moreSwarm

                    property bool open: false

                    theme: root.theme
                    iconName: open ? "chevron-down" : "chevron-right"
                    label: "Limits"
                    onClicked: open = !open
                }

                Row {
                    visible: moreSwarm.open
                    width: page.width
                    spacing: root.theme.px(8)

                    StudioField {
                        theme: root.theme
                        width: (page.width - parent.spacing) / 2
                        label: "Budget per run ($)"
                        value: root.dollars((Studio.harness.limits || {}).budgetMicros)
                        onCommitted: function(text) { root.setHarness("budgetMicros", root.micros(text)) }
                    }
                    StudioField {
                        theme: root.theme
                        width: (page.width - parent.spacing) / 2
                        label: "Tasks at most"
                        value: (Studio.harness.limits || {}).maxTasks === undefined ? "" : String(Studio.harness.limits.maxTasks)
                        onCommitted: function(text) { root.setHarness("maxTasks", root.number(text)) }
                    }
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
                        tip: "Keep the draft as it is now. Runs record which version they used."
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
                    text: "Edits are kept as you make them and can be undone. A version is a point you can come back to."
                }

                Repeater {
                    model: Studio.versions.slice(0, 8)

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
                                + (parent.modelData.executable === true ? "" : "  ·  draft only")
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
