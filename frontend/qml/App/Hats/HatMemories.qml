import QtQuick
import QtQuick.Controls
import Archivist.Services 1.0
import "../Icons"
import "../Workbench/Studio"
import "../Memory"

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

    readonly property var counts: Memories.counts || ({})
    readonly property int currentCount: Number(counts.current || 0)
    readonly property int replacedCount: Number(counts.replaced || 0)
    readonly property int archivedCount: Number(counts.archived || 0)
    readonly property string summary: {
        if (!Memories.formationEnabled && currentCount === 0) return "Off"
        if (currentCount === 0) return "Nothing yet"
        return currentCount === 1 ? "1 memory" : currentCount + " memories"
    }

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

    function reload() {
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
            onChosen: function(id) { Memories.view = id }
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

        delegate: MemoryCard {
            width: root.width
            theme: root.theme
            store: Memories
            showAgent: root.severalAgents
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
