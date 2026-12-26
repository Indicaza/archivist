import QtQuick
import Archivist.Services 1.0
import "../Workbench/Studio"

// The Memory view's filters: Agent, Hat, Library, type, source and when it
// was learned. A column in the rail, a wrapping row when the panel is narrow.
Flow {
    id: filters

    required property var theme
    property real fieldWidth: width

    readonly property var filter: MemoryManager.filter || ({})
    readonly property string view: String(filter.view || "current")
    readonly property var facets: MemoryManager.facets || ({})
    readonly property var kindNames: ({ "semantic": "Facts", "procedural": "Rules", "episodic": "Conversation summaries", "working": "Plans" })
    readonly property var originNames: ({ "person": "You said it", "observed": "Observed", "inferred": "Inferred", "summary": "Summaries" })

    function options(list, names, anyLabel) {
        var result = [{ id: "", label: anyLabel }]
        for (var index = 0; index < (list || []).length; index += 1) {
            var item = list[index]
            var name = names ? (names[String(item.id)] || String(item.id)) : String(item.name || item.id)
            result.push({ id: String(item.id), label: name + "  " + Number(item.count || 0) })
        }
        return result
    }

    spacing: theme.px(10)

    StudioSelect {
        width: filters.fieldWidth
        theme: filters.theme
        label: "Agent"
        options: filters.options(filters.facets.agents, null, "Every Agent")
        current: String(filters.filter.agentId || "")
        onChosen: function(id) { MemoryManager.setFilter("agentId", id) }
    }
    StudioSelect {
        width: filters.fieldWidth
        theme: filters.theme
        label: "Hat"
        options: filters.options(filters.facets.hats, null, "Every Hat")
        current: String(filters.filter.hatId || "")
        onChosen: function(id) { MemoryManager.setFilter("hatId", id) }
    }
    StudioSelect {
        width: filters.fieldWidth
        theme: filters.theme
        label: "Library"
        options: filters.options(filters.facets.libraries, null, "Every Library")
        current: String(filters.filter.libraryId || "")
        onChosen: function(id) { MemoryManager.setFilter("libraryId", id) }
    }
    StudioSelect {
        width: filters.fieldWidth
        theme: filters.theme
        visible: filters.view !== "attention"
        label: "Type"
        options: filters.options(filters.facets.kinds, filters.kindNames, "Every type")
        current: String(filters.filter.kind || "")
        onChosen: function(id) { MemoryManager.setFilter("kind", id) }
    }
    StudioSelect {
        width: filters.fieldWidth
        theme: filters.theme
        visible: filters.view !== "attention"
        label: "Source"
        options: filters.options(filters.facets.origins, filters.originNames, "Every source")
        current: String(filters.filter.origin || "")
        onChosen: function(id) { MemoryManager.setFilter("origin", id) }
    }
    StudioSelect {
        width: filters.fieldWidth
        theme: filters.theme
        visible: filters.view !== "attention"
        label: "Learned"
        options: [
            { id: "", label: "Any time" },
            { id: "week", label: "In the last week" },
            { id: "month", label: "In the last month" },
            { id: "year", label: "In the last year" },
        ]
        current: String(filters.filter.period || "")
        onChosen: function(id) { MemoryManager.setFilter("period", id) }
    }
}
