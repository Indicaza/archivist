import QtQuick
import QtQuick.Controls
import Archivist.Services 1.0
import "../Icons"
import "../Workbench/Studio"
import "../Workbench/Lab"

// Everything Archivist remembers, in one panel (Memory/MEMORY.md): a rail
// to choose what to look at and filter it by Agent, Hat, Library, type,
// source and time, beside the list itself, what needs a person, or the
// controls for forming, using and sending memories. A panel in the
// workspace, never a modal; the Hat editor keeps its own short list.
Item {
    id: root

    required property var theme

    readonly property var filter: MemoryManager.filter || ({})
    readonly property string view: String(filter.view || "current")
    readonly property var counts: MemoryManager.counts || ({})
    readonly property var facets: MemoryManager.facets || ({})
    readonly property bool narrow: width < theme.px(680)
    property bool narrowFilters: false
    readonly property bool filtered: ["agentId", "hatId", "libraryId", "kind", "origin", "period", "query"].some(function(key) {
        return String(root.filter[key] || "").length > 0
    })

    function pageTitle() {
        switch (root.view) {
        case "replaced": return "Replaced"
        case "archived": return "Set aside"
        case "attention": return "Needs attention"
        case "controls": return "Controls"
        default: return "Current"
        }
    }

    function pageSummary() {
        switch (root.view) {
        case "replaced": return "Kept for history. Used only when you ask about the past."
        case "archived": return "Never used, kept until you forget them."
        case "attention": return "Notes that repeat each other, may be outdated, or belong with a Wiki page."
        case "controls": return "How memories are formed, which Agents use them, and what leaves this computer."
        default: return "What your Agents may use now, newest change first."
        }
    }

    Component.onCompleted: MemoryManager.reload()
    onVisibleChanged: if (visible) MemoryManager.reload()

    Rectangle {
        anchors.fill: parent
        color: root.theme.workspaceBg
    }

    // ---- rail --------------------------------------------------------------

    Rectangle {
        id: rail

        width: root.narrow ? 0 : root.theme.px(220)
        visible: !root.narrow
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        color: root.theme.workspaceBgDeep

        Rectangle {
            anchors.right: parent.right
            width: 1
            height: parent.height
            color: root.theme.quietBorder
        }

        Flickable {
            anchors.fill: parent
            anchors.rightMargin: 1
            contentWidth: width
            contentHeight: railColumn.implicitHeight + root.theme.px(24)
            clip: true
            boundsBehavior: Flickable.StopAtBounds

            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

            Column {
                id: railColumn

                y: root.theme.px(12)
                width: parent.width
                spacing: root.theme.px(2)

                Row {
                    x: root.theme.px(14)
                    spacing: root.theme.px(7)
                    bottomPadding: root.theme.px(8)

                    AppIcon {
                        anchors.verticalCenter: parent.verticalCenter
                        name: "context-memory"
                        tone: "accent"
                        iconSize: root.theme.px(14)
                    }
                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        text: "Memory"
                        color: root.theme.appText
                        font.family: root.theme.titleFontFamily
                        font.pixelSize: root.theme.textControlSize
                        font.weight: root.theme.textWeightEmphasis
                    }
                }

                Repeater {
                    model: [
                        { id: "current", title: "Current", count: Number(root.counts.current || 0) },
                        { id: "replaced", title: "Replaced", count: Number(root.counts.replaced || 0) },
                        { id: "archived", title: "Set aside", count: Number(root.counts.archived || 0) },
                        { id: "attention", title: "Needs attention", count: Number(root.counts.attention || 0) },
                        { id: "controls", title: "Controls", count: -1 },
                    ]

                    delegate: LabRailRow {
                        required property var modelData

                        theme: root.theme
                        width: railColumn.width
                        title: modelData.title
                        detail: modelData.count < 0
                            ? (MemoryManager.controls.formation && MemoryManager.controls.formation.enabled === false ? "Remembering is off" : "Forming, use, sending")
                            : modelData.count === 0 ? "None"
                            : modelData.id === "attention" ? (modelData.count === 1 ? "1 to look at" : modelData.count + " to look at")
                            : modelData.count === 1 ? "1 memory" : modelData.count + " memories"
                        dotColor: modelData.id === "attention" && modelData.count > 0 ? root.theme.warning : "transparent"
                        current: root.view === modelData.id
                        onActivated: MemoryManager.setFilter("view", modelData.id)
                    }
                }

                Item { width: 1; height: root.theme.px(14) }

                Column {
                    x: root.theme.px(14)
                    width: railColumn.width - root.theme.px(28)
                    spacing: root.theme.px(10)
                    visible: root.view !== "controls"

                    MemoryFilters {
                        width: parent.width
                        theme: root.theme
                    }
                    StudioButton {
                        theme: root.theme
                        visible: root.filtered
                        label: "Clear filters"
                        onClicked: MemoryManager.clearFilters()
                    }
                }
            }
        }
    }

    // ---- page --------------------------------------------------------------

    Item {
        id: page

        anchors.left: rail.right
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom

        readonly property real gutter: root.theme.px(root.narrow ? 14 : 22)
        readonly property real columnWidth: Math.min(width - gutter * 2, root.theme.px(760))

        Column {
            id: header

            x: page.gutter
            y: root.theme.px(16)
            width: page.columnWidth
            spacing: root.theme.px(root.narrow ? 10 : 4)

            // Narrow: the rail's choice of page becomes one control.
            StudioSegmented {
                visible: root.narrow
                theme: root.theme
                fill: false
                current: root.view
                options: [
                    { id: "current", label: "Current" },
                    { id: "replaced", label: "Replaced" },
                    { id: "archived", label: "Set aside" },
                    { id: "attention", label: Number(root.counts.attention || 0) > 0 ? "Attention  " + root.counts.attention : "Attention" },
                    { id: "controls", label: "Controls" },
                ]
                onChosen: function(id) { MemoryManager.setFilter("view", id) }
            }

            Item {
                width: parent.width
                height: Math.max(titleColumn.implicitHeight, search.height)

                Column {
                    id: titleColumn

                    width: parent.width - (search.visible ? search.width + root.theme.px(12) : 0) - (filtersButton.visible ? filtersButton.width + root.theme.px(6) : 0)
                    spacing: root.theme.px(2)

                    Text {
                        text: root.pageTitle()
                        color: root.theme.appText
                        font.family: root.theme.titleFontFamily
                        font.pixelSize: root.theme.textControlSize + root.theme.px(2)
                        font.weight: root.theme.textWeightEmphasis
                    }
                    Text {
                        width: parent.width
                        text: root.pageSummary()
                        wrapMode: Text.WordWrap
                        color: root.theme.mutedText
                        font.family: root.theme.bodyFontFamily
                        font.pixelSize: root.theme.typeMicro
                    }
                }

                StudioButton {
                    id: filtersButton

                    anchors.right: search.left
                    anchors.rightMargin: root.theme.px(6)
                    anchors.verticalCenter: search.verticalCenter
                    visible: root.narrow && root.view !== "controls"
                    theme: root.theme
                    checked: root.narrowFilters
                    label: root.filtered ? "Filters •" : "Filters"
                    onClicked: root.narrowFilters = !root.narrowFilters
                }

                StudioField {
                    id: search

                    anchors.right: parent.right
                    anchors.top: parent.top
                    visible: root.view !== "controls" && root.view !== "attention"
                    width: Math.min(root.theme.px(220), parent.width * 0.4)
                    theme: root.theme
                    placeholder: "Search"
                    value: String(root.filter.query || "")
                    onCommitted: function(text) { MemoryManager.setFilter("query", text.trim()) }
                }
            }

            MemoryFilters {
                visible: root.narrow && root.narrowFilters && root.view !== "controls"
                width: parent.width
                fieldWidth: root.theme.px(150)
                topPadding: root.theme.px(8)
                theme: root.theme
            }

            Text {
                width: parent.width
                visible: MemoryManager.errorMessage.length > 0
                wrapMode: Text.WordWrap
                text: MemoryManager.errorMessage
                color: root.theme.danger
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.typeMicro
            }
        }

        // The memories under the filter.
        ListView {
            id: list

            visible: root.view === "current" || root.view === "replaced" || root.view === "archived"
            x: page.gutter
            anchors.top: header.bottom
            anchors.topMargin: root.theme.px(14)
            anchors.bottom: parent.bottom
            width: page.columnWidth + root.theme.px(10)
            rightMargin: root.theme.px(10)
            // The compact composer floats over the workspace's bottom edge.
            bottomMargin: root.theme.px(140)
            clip: true
            spacing: root.theme.px(6)
            boundsBehavior: Flickable.StopAtBounds
            model: visible ? MemoryManager.memories : []

            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

            delegate: MemoryCard {
                width: page.columnWidth
                theme: root.theme
                store: MemoryManager
                showAgent: String(root.filter.agentId || "").length === 0
                showPlace: true
            }

            footer: Item {
                width: page.columnWidth
                height: list.count >= 200 ? root.theme.px(36) : root.theme.px(12)

                Text {
                    visible: list.count >= 200
                    anchors.centerIn: parent
                    text: "Showing the 200 newest. Search or filter to find older ones."
                    color: root.theme.mutedText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeMicro
                }
            }

            Text {
                visible: list.count === 0
                width: page.columnWidth
                wrapMode: Text.WordWrap
                text: root.filtered ? "Nothing matches these filters."
                    : root.view === "current"
                        ? (MemoryManager.controls.formation && MemoryManager.controls.formation.enabled === false
                            ? "Remembering is off. Turn it on in Controls."
                            : "Nothing remembered yet. Facts, decisions and rules you state in a chat appear here.")
                    : root.view === "replaced" ? "Nothing replaced yet."
                    : "Nothing set aside."
                color: root.theme.mutedText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.typeLabel
            }
        }

        // What needs a person.
        ListView {
            id: attentionList

            visible: root.view === "attention"
            x: page.gutter
            anchors.top: header.bottom
            anchors.topMargin: root.theme.px(14)
            anchors.bottom: parent.bottom
            width: page.columnWidth + root.theme.px(10)
            rightMargin: root.theme.px(10)
            bottomMargin: root.theme.px(140)
            clip: true
            spacing: root.theme.px(8)
            boundsBehavior: Flickable.StopAtBounds
            model: visible ? MemoryManager.attention : []

            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

            delegate: MemoryAttentionCard {
                width: page.columnWidth
                theme: root.theme
            }

            Text {
                visible: attentionList.count === 0
                width: page.columnWidth
                wrapMode: Text.WordWrap
                text: "Nothing needs you. Librarians look for repeated and outdated notes while Archivist is idle."
                color: root.theme.mutedText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.typeLabel
            }
        }

        Flickable {
            id: controlsScroll

            visible: root.view === "controls"
            x: page.gutter
            anchors.top: header.bottom
            anchors.topMargin: root.theme.px(14)
            anchors.bottom: parent.bottom
            width: page.columnWidth + root.theme.px(10)
            contentWidth: page.columnWidth
            contentHeight: controls.implicitHeight + root.theme.px(150)
            clip: true
            boundsBehavior: Flickable.StopAtBounds

            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

            MemoryControls {
                id: controls

                width: page.columnWidth
                theme: root.theme
            }
        }
    }
}
