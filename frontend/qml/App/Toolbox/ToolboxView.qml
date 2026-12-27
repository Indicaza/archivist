import QtQuick
import QtQuick.Controls
import Archivist.Services 1.0
import "../Icons"
import "../Workbench/Studio"
import "../Workbench/Lab"

// Tools and Skills (archivist.toolbox; Core: Improvement/IMPROVEMENT.md):
// what agents can use, how it has performed, the Quartermaster's findings
// and the improvement requests that wait for a person. A panel in the
// workspace, like Memory. Nothing here acts without the person's click.
Item {
    id: root

    required property var theme

    property string page: "attention"
    readonly property var counts: Toolbox.counts || ({})
    readonly property bool narrow: width < theme.px(680)
    property string query: ""

    readonly property var attentionItems: {
        var items = []
        var findings = Toolbox.findings || []
        for (var i = 0; i < findings.length; ++i) {
            if (findings[i].status === "open") items.push({ type: "finding", data: findings[i] })
        }
        var requests = Toolbox.requests || []
        for (var j = 0; j < requests.length; ++j) {
            if (requests[j].status === "open" || requests[j].status === "evaluated") items.push({ type: "request", data: requests[j] })
        }
        return items
    }

    function matches(item) {
        var needle = root.query.toLowerCase()
        if (needle.length === 0) return true
        return [item.id, item.name, item.family, item.description, item.source].some(function(part) {
            return String(part || "").toLowerCase().indexOf(needle) >= 0
        })
    }

    function pageTitle() {
        switch (root.page) {
        case "requests": return "Requests"
        case "findings": return "Findings"
        case "tools": return "Tools"
        case "skills": return "Skills"
        default: return "Needs you"
        }
    }

    function pageSummary() {
        switch (root.page) {
        case "requests": return "What agents and findings asked for. A candidate is judged in the Lab and becomes active only when you promote it."
        case "findings": return "What the Quartermaster saw in the last 30 days of recorded tool calls, with its numbers."
        case "tools": return "Every tool an agent can be offered, the permission it needs, and its use in the last 30 days."
        case "skills": return "Procedures agents can load. Skills grant nothing: permissions decide what an agent may do."
        default: return "Open findings and requests waiting for a decision."
        }
    }

    // Each page starts at its top, header included (the Tools page's
    // header grows from nothing, which would leave it scrolled above).
    onPageChanged: Qt.callLater(list.positionViewAtBeginning)
    Component.onCompleted: Toolbox.reload()
    onVisibleChanged: if (visible) Toolbox.reload()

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

        Column {
            id: railColumn

            y: root.theme.px(12)
            width: parent.width - 1
            spacing: root.theme.px(2)

            Row {
                x: root.theme.px(14)
                spacing: root.theme.px(7)
                bottomPadding: root.theme.px(8)

                AppIcon {
                    anchors.verticalCenter: parent.verticalCenter
                    name: "tools"
                    tone: "accent"
                    iconSize: root.theme.px(14)
                }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: "Tools and Skills"
                    color: root.theme.appText
                    font.family: root.theme.titleFontFamily
                    font.pixelSize: root.theme.textControlSize
                    font.weight: root.theme.textWeightEmphasis
                }
            }

            Repeater {
                model: [
                    { id: "attention", title: "Needs you", count: root.attentionItems.length, unit: ["to decide", "to decide"] },
                    { id: "requests", title: "Requests", count: (Toolbox.requests || []).length, unit: ["request", "requests"] },
                    { id: "findings", title: "Findings", count: (Toolbox.findings || []).length, unit: ["finding", "findings"] },
                    { id: "tools", title: "Tools", count: Number(root.counts.tools || 0), unit: ["tool", "tools"] },
                    { id: "skills", title: "Skills", count: Number(root.counts.skills || 0), unit: ["skill", "skills"] },
                ]
                delegate: LabRailRow {
                    required property var modelData

                    theme: root.theme
                    width: railColumn.width
                    title: modelData.title
                    detail: modelData.count === 0 ? "None" : modelData.count + " " + modelData.unit[modelData.count === 1 ? 0 : 1]
                    dotColor: modelData.id === "attention" && modelData.count > 0 ? root.theme.warning : "transparent"
                    current: root.page === modelData.id
                    onActivated: root.page = modelData.id
                }
            }
        }
    }

    // ---- page --------------------------------------------------------------

    Item {
        id: pageArea

        anchors.left: rail.right
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom

        readonly property real gutter: root.theme.px(root.narrow ? 14 : 22)
        readonly property real columnWidth: Math.min(width - gutter * 2, root.theme.px(760))

        Column {
            id: header

            x: pageArea.gutter
            y: root.theme.px(16)
            width: pageArea.columnWidth
            spacing: root.theme.px(root.narrow ? 10 : 4)

            StudioSegmented {
                visible: root.narrow
                theme: root.theme
                fill: false
                current: root.page
                options: [
                    { id: "attention", label: root.attentionItems.length > 0 ? "Needs you  " + root.attentionItems.length : "Needs you" },
                    { id: "requests", label: "Requests" },
                    { id: "findings", label: "Findings" },
                    { id: "tools", label: "Tools" },
                    { id: "skills", label: "Skills" },
                ]
                onChosen: function(id) { root.page = id }
            }

            Item {
                width: parent.width
                height: Math.max(titleColumn.implicitHeight, search.visible ? search.height : 0, reviewButton.visible ? reviewButton.height : 0)

                Column {
                    id: titleColumn

                    width: parent.width - (search.visible ? search.width + root.theme.px(12) : 0) - (reviewButton.visible ? reviewButton.width + root.theme.px(12) : 0)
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
                    id: reviewButton

                    anchors.right: parent.right
                    anchors.top: parent.top
                    visible: root.page === "attention" || root.page === "findings"
                    theme: root.theme
                    iconName: "refresh"
                    label: "Review now"
                    tip: "Runs the Quartermaster's rules over the last 30 days. No model is called"
                    busy: Toolbox.busy
                    enabled: !Toolbox.busy
                    onClicked: Toolbox.review()
                }

                StudioField {
                    id: search

                    anchors.right: parent.right
                    anchors.top: parent.top
                    visible: root.page === "tools" || root.page === "skills"
                    width: Math.min(root.theme.px(220), parent.width * 0.4)
                    theme: root.theme
                    placeholder: "Search"
                    value: root.query
                    onCommitted: function(text) { root.query = text.trim() }
                }
            }

            Text {
                width: parent.width
                visible: Toolbox.insufficient.length > 0 && (root.page === "attention" || root.page === "findings")
                wrapMode: Text.WordWrap
                text: "Not enough data yet. " + Toolbox.insufficient.join(" ")
                color: root.theme.mutedText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.typeMicro
            }

            Text {
                width: parent.width
                visible: Toolbox.errorMessage.length > 0
                wrapMode: Text.WordWrap
                text: Toolbox.errorMessage
                color: root.theme.danger
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.typeMicro
            }
        }

        ListView {
            id: list

            x: pageArea.gutter
            anchors.top: header.bottom
            anchors.topMargin: root.theme.px(14)
            anchors.bottom: parent.bottom
            width: pageArea.columnWidth + root.theme.px(10)
            rightMargin: root.theme.px(10)
            // The compact composer floats over the workspace's bottom edge.
            bottomMargin: root.theme.px(140)
            clip: true
            spacing: root.page === "tools" || root.page === "skills" ? 0 : root.theme.px(8)
            boundsBehavior: Flickable.StopAtBounds
            model: {
                switch (root.page) {
                case "requests": return (Toolbox.requests || []).map(function(item) { return { type: "request", data: item } })
                case "findings": return (Toolbox.findings || []).map(function(item) { return { type: "finding", data: item } })
                case "tools": return (Toolbox.tools || []).filter(root.matches).map(function(item) { return { type: "tool", data: item } })
                case "skills": return (Toolbox.skills || []).filter(root.matches).map(function(item) { return { type: "skill", data: item } })
                default: return root.attentionItems
                }
            }

            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

            // On the Tools page: the MCP servers the person connected.
            header: Item {
                width: pageArea.columnWidth
                height: root.page === "tools" ? serversColumn.implicitHeight + root.theme.px(12) : 0
                visible: root.page === "tools"

            Column {
                id: serversColumn

                width: parent.width
                spacing: root.theme.px(4)

                Row {
                    width: parent.width
                    spacing: root.theme.px(8)

                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        text: "CONNECTED SERVERS"
                        color: root.theme.mutedText
                        font.family: root.theme.bodyFontFamily
                        font.pixelSize: root.theme.typeMicro
                        font.weight: root.theme.textWeightEmphasis
                        font.letterSpacing: root.theme.px(0.6)
                    }
                    StudioButton {
                        anchors.verticalCenter: parent.verticalCenter
                        theme: root.theme
                        iconName: "edit"
                        label: "Edit servers…"
                        tip: "Opens mcp-servers.json, where you connect MCP servers and allow tools by name"
                        onClicked: Qt.openUrlExternally(Toolbox.serversFileUrl)
                    }
                }

                Text {
                    width: parent.width
                    visible: (Toolbox.servers || []).length === 0
                    wrapMode: Text.WordWrap
                    text: "No MCP servers connected. Their read-only tools appear here once you add one and refresh it; an Agent needs “Use connected tools” to call them."
                    color: root.theme.mutedText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeMicro
                }
                Text {
                    width: parent.width
                    visible: Toolbox.serverProblems.length > 0
                    wrapMode: Text.WordWrap
                    text: Toolbox.serverProblems.join(" ")
                    color: root.theme.warning
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeMicro
                }

                Repeater {
                    model: Toolbox.servers || []

                    delegate: Item {
                        id: serverRow

                        required property var modelData

                        width: pageArea.columnWidth
                        height: serverText.implicitHeight + root.theme.px(10)

                        Column {
                            id: serverText

                            y: root.theme.px(5)
                            width: parent.width - refresh.width - root.theme.px(10)
                            spacing: root.theme.px(1)

                            Text {
                                width: parent.width
                                elide: Text.ElideRight
                                text: serverRow.modelData.id + (serverRow.modelData.enabled ? "" : "  (off)")
                                color: root.theme.appText
                                font.family: root.theme.monospaceFontFamily
                                font.pixelSize: root.theme.typeLabel
                            }
                            Text {
                                width: parent.width
                                wrapMode: Text.WordWrap
                                text: String(serverRow.modelData.lastError || "").length > 0 ? "Last refresh failed: " + serverRow.modelData.lastError
                                    : String(serverRow.modelData.refreshedAt || "").length === 0 ? "Not refreshed yet."
                                    : [serverRow.modelData.offered.length + " offered (read-only on the server's word, or allowed by you)",
                                        serverRow.modelData.withheld.length > 0 ? serverRow.modelData.withheld.length + " withheld until you allow them by name ("
                                            + serverRow.modelData.withheld.join(", ") + ")" : "",
                                        "protocol " + serverRow.modelData.protocolVersion].filter(function(part) { return part.length > 0 }).join(" · ")
                                color: String(serverRow.modelData.lastError || "").length > 0 ? root.theme.warning : root.theme.mutedText
                                font.family: root.theme.bodyFontFamily
                                font.pixelSize: root.theme.typeMicro
                            }
                        }
                        StudioButton {
                            id: refresh

                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.topMargin: root.theme.px(4)
                            theme: root.theme
                            iconName: "refresh"
                            label: "Refresh"
                            tip: "Asks the server for its tools. Tools it adds later wait until you allow them by name"
                            busy: Toolbox.busy
                            enabled: !Toolbox.busy
                            onClicked: Toolbox.refreshServer(String(serverRow.modelData.id))
                        }
                    }
                }
            }
            }

            delegate: Loader {
                id: entry

                required property var modelData
                required property int index

                width: pageArea.columnWidth
                sourceComponent: modelData.type === "finding" ? findingComponent
                    : modelData.type === "request" ? requestComponent
                    : rowComponent

                Component {
                    id: findingComponent

                    ToolboxFindingCard {
                        width: entry.width
                        theme: root.theme
                        modelData: entry.modelData.data
                    }
                }
                Component {
                    id: requestComponent

                    ToolboxRequestCard {
                        width: entry.width
                        theme: root.theme
                        modelData: entry.modelData.data
                    }
                }
                Component {
                    id: rowComponent

                    ToolboxRow {
                        width: entry.width
                        theme: root.theme
                        kind: entry.modelData.type
                        modelData: entry.modelData.data
                        showFamily: entry.index === 0 || entry.modelData.type !== "tool"
                            || String((list.model[entry.index - 1] || {}).data.family) !== String(entry.modelData.data.family)
                    }
                }
            }

            Text {
                visible: list.count === 0
                width: pageArea.columnWidth
                wrapMode: Text.WordWrap
                text: root.page === "attention" ? "Nothing needs you. Review now checks recent tool calls; agents can also ask for a capability they lack."
                    : root.page === "requests" ? "No requests yet. Agents file one when a skill or tool would have helped."
                    : root.page === "findings" ? "No findings. Review now runs the rules over the last 30 days."
                    : "Nothing matches."
                color: root.theme.mutedText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.typeLabel
            }
        }
    }
}
