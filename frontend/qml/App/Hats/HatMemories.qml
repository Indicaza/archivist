import QtQuick
import QtQuick.Controls
import Archivist.Services 1.0
import "../Icons"
import "../Workbench/Studio"

// What Archivist remembers from conversations in one Hat (or every Hat):
// facts, decisions, rules and plans the person stated, each with where it
// came from. Corrections become the person's own words; a replaced memory
// stays in history and says what replaced it; forgetting deletes it and
// everything derived from it.
Column {
    id: root

    required property var theme
    // "" shows every Hat's memories.
    property string hatId: ""
    property string editingId: ""
    property string confirmingForget: ""
    property string historyId: ""

    readonly property var counts: Memories.counts || ({})
    readonly property int currentCount: Number(counts.current || 0)
    readonly property int replacedCount: Number(counts.replaced || 0)
    readonly property int archivedCount: Number(counts.archived || 0)
    readonly property string summary: {
        if (!Memories.formationEnabled && currentCount === 0) return "Off"
        if (currentCount === 0) return "Nothing yet"
        return currentCount === 1 ? "1 memory" : currentCount + " memories"
    }

    readonly property var kindLabels: ({
        "semantic": "Fact",
        "procedural": "Rule",
        "episodic": "Conversation summary",
        "working": "Plan",
    })
    readonly property var originLabels: ({
        "person": "You said this",
        "observed": "Observed",
        "inferred": "Inferred",
        "summary": "Summary",
    })

    // Several Agents remember separately; name the Agent only when it tells
    // memories apart.
    readonly property bool severalAgents: {
        var seen = ({})
        var count = 0
        for (var index = 0; index < Memories.memories.length; index += 1) {
            var agent = String(Memories.memories[index].agentId || "")
            if (agent.length > 0 && !seen[agent]) { seen[agent] = true; count += 1 }
        }
        return count > 1
    }

    function shortDate(value) {
        var text = String(value || "")
        if (text.length < 10) return ""
        var date = new Date(text)
        if (isNaN(date.getTime())) return text.slice(0, 10)
        return Qt.formatDate(date, date.getFullYear() === new Date().getFullYear() ? "MMM d" : "MMM d, yyyy")
    }
    function reload() {
        editingId = ""
        confirmingForget = ""
        historyId = ""
        Memories.load(hatId)
    }

    spacing: theme.px(10)

    onHatIdChanged: reload()
    Component.onCompleted: reload()

    Row {
        width: parent.width
        spacing: root.theme.px(8)

        StudioSegmented {
            id: views

            theme: root.theme
            fill: false
            current: Memories.view
            options: [
                { id: "current", label: root.currentCount > 0 ? "Current  " + root.currentCount : "Current" },
                { id: "replaced", label: root.replacedCount > 0 ? "Replaced  " + root.replacedCount : "Replaced", tip: "Kept for history" },
                { id: "archived", label: "Set aside", tip: "Never used" },
            ]
            onChosen: function(id) {
                root.editingId = ""
                root.historyId = ""
                Memories.view = id
            }
        }

        StudioField {
            theme: root.theme
            width: Math.max(root.theme.px(120), parent.width - views.width - parent.spacing)
            placeholder: "Search"
            value: Memories.query
            onCommitted: function(text) { Memories.query = text.trim() }
        }
    }

    Text {
        width: parent.width
        visible: Memories.memories.length === 0
        wrapMode: Text.WordWrap
        text: Memories.query.length > 0 ? "No memory matches."
            : Memories.view === "current" ? (Memories.formationEnabled ? "Nothing remembered yet." : "Remembering is off.")
            : Memories.view === "replaced" ? "Nothing replaced."
            : "Nothing set aside."
        color: root.theme.mutedText
        font.family: root.theme.bodyFontFamily
        font.pixelSize: root.theme.typeLabel
    }

    Repeater {
        model: Memories.memories

        delegate: Rectangle {
            id: memory

            required property var modelData
            readonly property string memoryId: String(modelData.id)
            readonly property string status: String(modelData.status)
            readonly property var source: modelData.sourceSummary || ({})
            readonly property bool editing: root.editingId === memoryId
            readonly property bool showingHistory: root.historyId === memoryId

            width: root.width
            height: memoryColumn.implicitHeight + root.theme.px(18)
            radius: root.theme.radiusMedium
            color: memoryHover.hovered || editing ? root.theme.hoverBg : "transparent"
            border.width: 1
            border.color: root.theme.quietBorder

            Behavior on color { ColorAnimation { duration: root.theme.motionFast } }

            HoverHandler { id: memoryHover }

            Column {
                id: memoryColumn

                x: root.theme.px(12)
                y: root.theme.px(9)
                width: parent.width - root.theme.px(24)
                spacing: root.theme.px(6)

                // The memory itself; editing it is a correction.
                StudioField {
                    id: contentField

                    width: parent.width
                    theme: root.theme
                    quiet: true
                    multiline: true
                    minLines: 1
                    maxLines: 6
                    textSize: root.theme.typeLabel + root.theme.px(1)
                    readOnly: !memory.editing
                    value: String(memory.modelData.content)
                    onCommitted: function(text) {
                        var corrected = text.trim()
                        root.editingId = ""
                        if (corrected.length > 0 && corrected !== String(memory.modelData.content)) Memories.correct(memory.memoryId, corrected)
                    }
                }

                // What replaced it, for a memory kept for history.
                Text {
                    width: parent.width
                    visible: memory.status === "superseded" && String(memory.modelData.replacedByContent || "").length > 0
                    wrapMode: Text.WordWrap
                    maximumLineCount: 2
                    elide: Text.ElideRight
                    text: "Now: " + String(memory.modelData.replacedByContent || "")
                    color: root.theme.appText
                    opacity: 0.8
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeMicro
                }

                // What it is and where it came from in one quiet line; the
                // actions take its end under the pointer, and the message it
                // came from shows on hover.
                Item {
                    width: parent.width
                    height: Math.max(metaText.implicitHeight, actions.implicitHeight)

                    Text {
                        id: metaText

                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                        width: parent.width - (actions.visible ? actions.width + root.theme.px(8) : 0)
                        elide: Text.ElideRight
                        text: {
                            var kind = String(memory.modelData.kind)
                            var parts = [root.kindLabels[kind] || kind]
                            if (kind !== "episodic") parts.push(root.originLabels[String(memory.modelData.origin)] || String(memory.modelData.origin))
                            if (root.severalAgents && String(memory.modelData.agentName || "").length > 0) parts.push(String(memory.modelData.agentName))
                            if (kind !== "episodic" && String(memory.source.chatTitle || "").length > 0) parts.push("in “" + String(memory.source.chatTitle) + "”")
                            var since = root.shortDate(memory.modelData.validFrom)
                            if (since.length > 0) parts.push(memory.status === "superseded" ? since + " to " + root.shortDate(memory.modelData.validUntil) : since)
                            if (Number(memory.modelData.accessCount || 0) > 0) parts.push("used " + memory.modelData.accessCount + "×")
                            return parts.join(" · ")
                        }
                        color: root.theme.mutedText
                        font.family: root.theme.bodyFontFamily
                        font.pixelSize: root.theme.typeMicro

                        HoverHandler { id: metaHover }
                        ToolTip.visible: metaHover.hovered && String(memory.source.excerpt || "").length > 0
                        ToolTip.delay: 700
                        ToolTip.text: "“" + String(memory.source.excerpt || "") + "”"
                    }

                    Row {
                        id: actions

                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: root.theme.px(4)
                        visible: opacity > 0
                        opacity: memoryHover.hovered || memory.editing || root.confirmingForget === memory.memoryId ? 1 : 0

                        Behavior on opacity { NumberAnimation { duration: root.theme.motionFast } }

                        StudioButton {
                            theme: root.theme
                            visible: memory.status === "active" && !memory.editing
                            iconName: "edit"
                            label: "Correct"
                            tip: "Your wording replaces it; the old one stays in history"
                            onClicked: {
                                root.editingId = memory.memoryId
                                contentField.forceFocus()
                            }
                        }
                        StudioButton {
                            theme: root.theme
                            visible: memory.editing
                            tone: "accent"
                            iconName: "check"
                            label: "Save"
                            onClicked: contentField.commit()
                        }
                        StudioButton {
                            theme: root.theme
                            visible: memory.editing
                            label: "Cancel"
                            onClicked: {
                                contentField.setText(String(memory.modelData.content))
                                root.editingId = ""
                            }
                        }
                        StudioButton {
                            theme: root.theme
                            visible: !memory.editing && (Number(memory.modelData.revision || 1) > 1 || String(memory.modelData.supersededBy || "").length > 0
                                || String(memory.modelData.previousId || "").length > 0 || memory.status === "superseded")
                            label: memory.showingHistory ? "Hide history" : "History"
                            onClicked: root.historyId = memory.showingHistory ? "" : memory.memoryId
                        }
                        StudioButton {
                            theme: root.theme
                            visible: memory.status === "active" && !memory.editing
                            label: "Set aside"
                            tip: "Stop using it, without deleting it"
                            onClicked: Memories.archive(memory.memoryId)
                        }
                        StudioButton {
                            theme: root.theme
                            visible: memory.status === "archived"
                            label: "Use again"
                            onClicked: Memories.restore(memory.memoryId)
                        }
                        StudioButton {
                            theme: root.theme
                            visible: !memory.editing
                            tone: root.confirmingForget === memory.memoryId ? "danger" : "plain"
                            iconName: "trash"
                            label: root.confirmingForget === memory.memoryId ? "Forget" : ""
                            tip: root.confirmingForget === memory.memoryId ? "Deletes it for good" : "Forget this"
                            onClicked: {
                                if (root.confirmingForget !== memory.memoryId) {
                                    root.confirmingForget = memory.memoryId
                                    return
                                }
                                root.confirmingForget = ""
                                Memories.forget(memory.memoryId)
                            }
                        }
                    }
                }

                // Revisions and replacements, oldest first.
                Column {
                    width: parent.width
                    spacing: root.theme.px(4)
                    visible: memory.showingHistory

                    Repeater {
                        model: memory.showingHistory ? Memories.history(memory.memoryId) : []

                        delegate: Text {
                            required property var modelData

                            width: parent.width
                            wrapMode: Text.WordWrap
                            text: (String(modelData.id) === memory.memoryId ? "This: " : "")
                                + String(modelData.content)
                                + "  (" + (String(modelData.status) === "active" ? "current" : String(modelData.status) === "superseded" ? "replaced" : "set aside")
                                + (root.shortDate(modelData.validFrom).length > 0 ? ", " + root.shortDate(modelData.validFrom) : "") + ")"
                            color: String(modelData.id) === memory.memoryId ? root.theme.appText : root.theme.mutedText
                            font.family: root.theme.bodyFontFamily
                            font.pixelSize: root.theme.typeMicro
                        }
                    }
                }

            }
        }
    }

    Text {
        width: parent.width
        visible: Memories.errorMessage.length > 0
        wrapMode: Text.WordWrap
        text: Memories.errorMessage
        color: root.theme.danger
        font.family: root.theme.bodyFontFamily
        font.pixelSize: root.theme.typeMicro
    }
}
