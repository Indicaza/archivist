import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Archivist.Services 1.0

Item {
    id: root

    required property var theme

    signal sourceOpening()

    property string pendingLibraryId: ""
    property string pendingFileId: ""

    readonly property var contextRun: ChatStore.inspectedContext || ({})
    readonly property var compiler: contextRun.compiler || ({})
    readonly property var manifest: contextRun.manifest || ({})
    readonly property var warnings: contextRun.warnings || []
    readonly property var sources: contextRun.sources || []
    // Context Assembly v3 runs carry their budget ledger; older runs do not.
    readonly property var ledger: (manifest.assembly || ({})).ledger || ({})
    readonly property var ledgerLines: ledger.lines || []

    function ledgerKindLabel(kind) {
        switch (String(kind || "")) {
        case "instructions":
            return "Instructions"
        case "tool-definitions":
            return "Tool definitions"
        case "current-request":
            return "Current message"
        case "conversation-history":
            return "Conversation"
        case "conversation-recall":
            return "Recalled messages"
        case "attachment":
            return "Attached files"
        case "library-evidence":
            return "Library excerpts"
        case "tool-result":
            return "Tool results"
        default:
            return String(kind || "")
        }
    }
    readonly property bool hasContext: String(contextRun.id || "").length > 0

    function statusLabel(status) {
        switch (String(status || "")) {
        case "included":
            return "INCLUDED"
        case "truncated":
            return "TRUNCATED"
        case "omitted":
            return "OMITTED"
        case "unavailable":
            return "UNAVAILABLE"
        case "failed":
            return "FAILED"
        default:
            return "UNKNOWN"
        }
    }

    function statusColor(status) {
        switch (String(status || "")) {
        case "included":
            return root.theme.success
        case "truncated":
            return root.theme.warning
        case "omitted":
            return root.theme.mutedText
        case "unavailable":
        case "failed":
            return root.theme.danger
        default:
            return root.theme.mutedText
        }
    }

    function filesContain(fileId) {
        var catalog = LibraryStore.files || []

        for (var index = 0; index < catalog.length; index += 1) {
            if (String(catalog[index].id || "") === String(fileId || "")) {
                return true
            }
        }

        return false
    }

    function tryOpenPendingSource() {
        if (
            root.pendingLibraryId.length === 0
            || root.pendingFileId.length === 0
            || LibraryStore.selectedLibraryId !== root.pendingLibraryId
            || LibraryStore.loadingFiles
            || !root.filesContain(root.pendingFileId)
        ) {
            return
        }

        const fileId = root.pendingFileId
        root.pendingLibraryId = ""
        root.pendingFileId = ""
        LibraryStore.previewFile(fileId)
    }

    function openSource(libraryId, fileId) {
        const normalizedLibraryId = String(libraryId || "")
        const normalizedFileId = String(fileId || "")

        if (normalizedLibraryId.length === 0 || normalizedFileId.length === 0) {
            return
        }

        root.sourceOpening()
        root.pendingLibraryId = normalizedLibraryId
        root.pendingFileId = normalizedFileId

        if (LibraryStore.selectedLibraryId !== normalizedLibraryId) {
            LibraryStore.selectLibrary(normalizedLibraryId)
            return
        }

        root.tryOpenPendingSource()
    }

    Connections {
        target: LibraryStore

        function onFilesChanged() {
            root.tryOpenPendingSource()
        }

        function onLoadingFilesChanged() {
            if (!LibraryStore.loadingFiles) {
                Qt.callLater(root.tryOpenPendingSource)
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 14
        spacing: 12

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 64
            radius: 7
            color: root.theme.controlSurfaceBg
            border.width: 1
            border.color: root.theme.quietBorder
            visible: root.hasContext

            RowLayout {
                anchors.fill: parent
                anchors.margins: 10
                spacing: 10

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2

                    Text {
                        Layout.fillWidth: true
                        text: String(root.compiler.name || root.compiler.id || "Context Compiler")
                        color: root.theme.appText
                        font.pixelSize: root.theme.typeSize(12)
                        font.weight: Font.DemiBold
                        elide: Text.ElideRight
                    }

                    Text {
                        Layout.fillWidth: true
                        text: String(root.contextRun.provider || "provider")
                            + "  ·  "
                            + String(root.contextRun.model || "model")
                            + "  ·  v"
                            + String(root.compiler.version || 1)
                        color: root.theme.mutedText
                        font.pixelSize: root.theme.typeSize(9)
                        opacity: 0.78
                        elide: Text.ElideRight
                    }
                }

                ColumnLayout {
                    Layout.alignment: Qt.AlignRight
                    spacing: 2

                    Text {
                        Layout.alignment: Qt.AlignRight
                        text: String(root.manifest.estimatedInputTokens || 0)
                            + " / "
                            + String(
                                Math.max(
                                    0,
                                    Number(root.manifest.totalBudget || 0)
                                        - Number(root.manifest.responseTokenReserve || 0)
                                )
                            )
                        color: root.theme.accentBright
                        font.pixelSize: root.theme.typeSize(11)
                        font.weight: Font.Bold
                    }

                    Text {
                        Layout.alignment: Qt.AlignRight
                        text: "input tokens"
                        color: root.theme.mutedText
                        font.pixelSize: root.theme.typeSize(8)
                        opacity: 0.68
                    }
                }
            }
        }

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: ChatStore.loadingContext

            Column {
                anchors.centerIn: parent
                spacing: 8

                BusyIndicator {
                    anchors.horizontalCenter: parent.horizontalCenter
                    running: true
                    width: 34
                    height: 34
                }

                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: "Loading context…"
                    color: root.theme.mutedText
                    font.pixelSize: root.theme.typeSize(11)
                }
            }
        }

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: !ChatStore.loadingContext
                && ChatStore.contextErrorMessage.length > 0

            Column {
                anchors.centerIn: parent
                width: Math.min(parent.width - 24, 290)
                spacing: 8

                Text {
                    width: parent.width
                    text: "Context unavailable"
                    color: root.theme.appText
                    font.pixelSize: root.theme.typeSize(14)
                    font.weight: Font.DemiBold
                    horizontalAlignment: Text.AlignHCenter
                }

                Text {
                    width: parent.width
                    text: ChatStore.contextErrorMessage
                    color: root.theme.mutedText
                    font.pixelSize: root.theme.typeSize(10)
                    lineHeight: root.theme.typeLineHeightCompact
                    wrapMode: Text.Wrap
                    horizontalAlignment: Text.AlignHCenter
                }
            }
        }

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: !ChatStore.loadingContext
                && ChatStore.contextErrorMessage.length === 0
                && !root.hasContext

            Column {
                anchors.centerIn: parent
                width: Math.min(parent.width - 24, 290)
                spacing: 8

                Text {
                    width: parent.width
                    text: "Select a response"
                    color: root.theme.appText
                    font.pixelSize: root.theme.typeSize(14)
                    font.weight: Font.DemiBold
                    horizontalAlignment: Text.AlignHCenter
                }

                Text {
                    width: parent.width
                    text: "Use the Context button on an Archivist response to inspect how it was assembled."
                    color: root.theme.mutedText
                    font.pixelSize: root.theme.typeSize(10)
                    lineHeight: root.theme.typeLineHeightCompact
                    wrapMode: Text.Wrap
                    horizontalAlignment: Text.AlignHCenter
                }
            }
        }

        ScrollView {
            id: contextScroll

            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: !ChatStore.loadingContext
                && ChatStore.contextErrorMessage.length === 0
                && root.hasContext
            clip: true
            contentWidth: availableWidth

            Column {
                width: contextScroll.availableWidth
                spacing: 10

                Rectangle {
                    width: parent.width
                    height: budgetColumn.implicitHeight + 18
                    radius: 7
                    color: root.theme.controlSurfaceBg
                    border.width: 1
                    border.color: root.theme.quietBorder

                    Column {
                        id: budgetColumn

                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 9
                        spacing: 5

                        Text {
                            text: "CONTEXT ACCOUNTING"
                            color: root.theme.mutedText
                            font.pixelSize: root.theme.typeSize(8)
                            font.weight: Font.Bold
                            font.letterSpacing: 0.55
                        }

                        Text {
                            width: parent.width
                            text: String(root.manifest.includedMessageCount || 0)
                                + " messages included  ·  "
                                + String(root.manifest.omittedMessageCount || 0)
                                + " omitted"
                            color: root.theme.appText
                            font.pixelSize: root.theme.typeSize(10)
                            wrapMode: Text.Wrap
                        }

                        Text {
                            width: parent.width
                            text: String(root.manifest.responseTokenReserve || 0)
                                + " tokens reserved for the response  ·  "
                                + String(root.manifest.compilationTimeMs || 0)
                                + " ms compile"
                            color: root.theme.mutedText
                            font.pixelSize: root.theme.typeSize(9)
                            wrapMode: Text.Wrap
                        }

                        Repeater {
                            model: root.ledgerLines

                            delegate: Text {
                                required property var modelData

                                width: budgetColumn.width
                                visible: Number(modelData.tokens || 0) > 0 || Number(modelData.items || 0) > 0
                                text: root.ledgerKindLabel(modelData.kind)
                                    + "  ·  " + String(modelData.tokens || 0) + " tokens"
                                    + (modelData.cap === null || modelData.cap === undefined
                                        ? ""
                                        : " of " + String(modelData.cap))
                                color: root.theme.mutedText
                                font.pixelSize: root.theme.typeCaption
                                wrapMode: Text.Wrap
                            }
                        }

                        Text {
                            width: parent.width
                            visible: root.ledger.overBudget === true
                            text: "Required context alone exceeded the input budget."
                            color: root.theme.warning
                            font.pixelSize: root.theme.typeCaption
                            wrapMode: Text.Wrap
                        }
                    }
                }

                Column {
                    width: parent.width
                    spacing: 6
                    visible: root.warnings.length > 0

                    Text {
                        text: "WARNINGS  " + String(root.warnings.length)
                        color: root.theme.warning
                        font.pixelSize: root.theme.typeSize(8)
                        font.weight: Font.Bold
                        font.letterSpacing: 0.55
                    }

                    Repeater {
                        model: root.warnings

                        delegate: Rectangle {
                            required property var modelData

                            width: parent.width
                            height: warningText.implicitHeight + 16
                            radius: 6
                            color: "#1d1913"
                            border.width: 1
                            border.color: "#4d3d26"

                            Text {
                                id: warningText

                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: parent.top
                                anchors.margins: 8
                                text: String(modelData)
                                color: root.theme.warning
                                font.pixelSize: root.theme.typeSize(9)
                                lineHeight: root.theme.typeLineHeightCompact
                                wrapMode: Text.Wrap
                            }
                        }
                    }
                }

                // What the person's Hat, preferences and kept notes added
                // (UserContext): included items, and how many were left out.
                Column {
                    id: userContextColumn

                    readonly property var context: root.manifest.userContext || ({})
                    readonly property var items: {
                        var list = context.items || []
                        var included = []
                        for (var index = 0; index < list.length; index += 1) {
                            if (String(list[index].status) === "included") included.push(list[index])
                        }
                        return included
                    }
                    readonly property int omitted: (context.items || []).length - items.length

                    width: parent.width
                    spacing: 6
                    visible: items.length > 0 || String(context.hatName || "").length > 0

                    Text {
                        width: parent.width
                        text: "ABOUT YOU  " + (String(userContextColumn.context.hatName || "").length > 0 ? String(userContextColumn.context.hatName).toUpperCase() : "")
                        color: root.theme.mutedText
                        font.pixelSize: root.theme.typeEyebrow
                        font.weight: Font.Bold
                        font.letterSpacing: 0.55
                        elide: Text.ElideRight
                    }

                    Repeater {
                        model: userContextColumn.items

                        delegate: Rectangle {
                            id: userItem

                            required property var modelData
                            readonly property string label: {
                                var source = String(modelData.source)
                                var section = String(modelData.section || "")
                                var names = { about: "About me", workingStyle: "How I like to work", communication: "How I like AI to communicate" }
                                if (source === "observation") {
                                    return (String(modelData.origin) === "person" ? "Your note" : "Learned, kept by you") + " · " + String(modelData.category)
                                }
                                return (source === "hat" ? "This Hat" : "Every Hat") + " · " + (names[section] || section)
                            }

                            width: parent.width
                            height: userItemColumn.implicitHeight + 14
                            radius: 6
                            color: root.theme.controlSurfaceBg
                            border.width: 1
                            border.color: root.theme.quietBorder

                            Column {
                                id: userItemColumn

                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: parent.top
                                anchors.margins: 7
                                spacing: 3

                                Text {
                                    width: parent.width
                                    text: userItem.label + " · " + String(userItem.modelData.tokens || 0) + " tokens"
                                    color: root.theme.mutedText
                                    font.pixelSize: root.theme.typeEyebrow
                                    elide: Text.ElideRight
                                }
                                Text {
                                    width: parent.width
                                    text: String(userItem.modelData.excerpt || "")
                                    color: root.theme.appText
                                    font.pixelSize: root.theme.typeMicro
                                    wrapMode: Text.Wrap
                                    maximumLineCount: 3
                                    elide: Text.ElideRight
                                }
                            }
                        }
                    }

                    Text {
                        width: parent.width
                        visible: userContextColumn.omitted > 0
                        text: userContextColumn.omitted + " more left out (not relevant, over budget, or not shared)."
                        color: root.theme.mutedText
                        font.pixelSize: root.theme.typeMicro
                        wrapMode: Text.Wrap
                        opacity: 0.72
                    }
                }

                // What Archivist remembered from earlier conversations
                // (Memory), with why each memory was retrieved.
                Column {
                    id: memoryColumn

                    readonly property var retrieval: root.manifest.memoryRetrieval || ({})
                    readonly property var items: {
                        var list = retrieval.items || []
                        var included = []
                        for (var index = 0; index < list.length; index += 1) {
                            if (String(list[index].status) === "included") included.push(list[index])
                        }
                        return included
                    }
                    readonly property int omitted: (retrieval.items || []).length - items.length
                    readonly property var kindNames: ({ semantic: "Fact", procedural: "Rule", episodic: "Conversation summary", working: "Plan" })

                    width: parent.width
                    spacing: 6
                    visible: items.length > 0

                    Text {
                        width: parent.width
                        text: "REMEMBERED  " + String(memoryColumn.items.length)
                        color: root.theme.mutedText
                        font.pixelSize: root.theme.typeEyebrow
                        font.weight: Font.Bold
                        font.letterSpacing: 0.55
                    }

                    Repeater {
                        model: memoryColumn.items

                        delegate: Rectangle {
                            id: memoryItem

                            required property var modelData

                            width: parent.width
                            height: memoryItemColumn.implicitHeight + 14
                            radius: 6
                            color: root.theme.controlSurfaceBg
                            border.width: 1
                            border.color: root.theme.quietBorder

                            Column {
                                id: memoryItemColumn

                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: parent.top
                                anchors.margins: 7
                                spacing: 3

                                Text {
                                    width: parent.width
                                    text: {
                                        var parts = [memoryColumn.kindNames[String(memoryItem.modelData.kind)] || String(memoryItem.modelData.kind)]
                                        if (String(memoryItem.modelData.origin) === "person") parts.push("you said this")
                                        if (!memoryItem.modelData.current) parts.push("replaced since")
                                        parts.push(String(memoryItem.modelData.why))
                                        parts.push(String(memoryItem.modelData.tokens || 0) + " tokens")
                                        return parts.join(" · ")
                                    }
                                    color: root.theme.mutedText
                                    font.pixelSize: root.theme.typeEyebrow
                                    elide: Text.ElideRight
                                }
                                Text {
                                    width: parent.width
                                    text: String(memoryItem.modelData.excerpt || "")
                                    color: root.theme.appText
                                    font.pixelSize: root.theme.typeMicro
                                    wrapMode: Text.Wrap
                                    maximumLineCount: 3
                                    elide: Text.ElideRight
                                }
                            }
                        }
                    }

                    Text {
                        width: parent.width
                        visible: memoryColumn.omitted > 0
                        text: memoryColumn.omitted + " more left out (over budget or already in the conversation)."
                        color: root.theme.mutedText
                        font.pixelSize: root.theme.typeMicro
                        wrapMode: Text.Wrap
                        opacity: 0.72
                    }
                }

                // How retrieval was planned when the compiler used a model
                // to plan it (assisted or adaptive strategy).
                Column {
                    id: planColumn

                    readonly property var strategy: root.manifest.strategy || ({})
                    readonly property var plan: strategy.plan || ({})
                    readonly property bool planned: Boolean(plan.valid)
                    readonly property string fallback: String(strategy.fallback || "")

                    width: parent.width
                    spacing: 4
                    visible: String(strategy.strategy || "static") !== "static" && (strategy.escalated || fallback.length > 0)

                    Text {
                        width: parent.width
                        text: "RETRIEVAL PLAN"
                        color: root.theme.mutedText
                        font.pixelSize: root.theme.typeEyebrow
                        font.weight: Font.Bold
                        font.letterSpacing: 0.55
                    }
                    Text {
                        width: parent.width
                        text: planColumn.planned
                            ? "Searched for: " + (planColumn.plan.queries || []).join(" · ")
                            : "Planning didn't work (" + planColumn.fallback + "), so the request was searched as written."
                        color: root.theme.appText
                        font.pixelSize: root.theme.typeMicro
                        wrapMode: Text.Wrap
                    }
                    Text {
                        width: parent.width
                        visible: (planColumn.strategy.reasons || []).length > 0 && String(planColumn.strategy.strategy) === "adaptive"
                        text: "Why plan: " + (planColumn.strategy.reasons || []).join(", ")
                        color: root.theme.mutedText
                        font.pixelSize: root.theme.typeMicro
                        wrapMode: Text.Wrap
                    }
                }

                Text {
                    width: parent.width
                    text: "SOURCES  " + String(root.sources.length)
                    color: root.theme.mutedText
                    font.pixelSize: root.theme.typeSize(8)
                    font.weight: Font.Bold
                    font.letterSpacing: 0.55
                }

                Text {
                    width: parent.width
                    visible: root.sources.length === 0
                    text: "No Library evidence was used for this response."
                    color: root.theme.mutedText
                    font.pixelSize: root.theme.typeSize(10)
                    wrapMode: Text.Wrap
                    opacity: 0.72
                }

                Repeater {
                    model: root.sources

                    delegate: Rectangle {
                        id: sourceCard

                        required property var modelData

                        readonly property var metadata: modelData.metadata || ({})
                        readonly property string statusValue: String(modelData.status || "")
                        readonly property string libraryId: String(metadata.libraryId || "")
                        readonly property string fileId: String(metadata.fileId || "")
                        readonly property string retrievalMode: String(metadata.retrievalMode || "attached")

                        width: parent.width
                        height: sourceColumn.implicitHeight + 18
                        radius: 7
                        color: root.theme.controlSurfaceBg
                        border.width: 1
                        border.color: root.statusColor(sourceCard.statusValue)

                        Column {
                            id: sourceColumn

                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.margins: 9
                            spacing: 6

                            RowLayout {
                                width: parent.width
                                spacing: 8

                                Text {
                                    Layout.fillWidth: true
                                    text: String(modelData.label || metadata.relativePath || "Library source")
                                    color: root.theme.appText
                                    font.pixelSize: root.theme.typeSize(10)
                                    font.weight: Font.DemiBold
                                    elide: Text.ElideMiddle
                                }

                                Text {
                                    text: root.statusLabel(sourceCard.statusValue)
                                    color: root.statusColor(sourceCard.statusValue)
                                    font.pixelSize: root.theme.typeSize(8)
                                    font.weight: Font.Bold
                                }
                            }

                            Text {
                                width: parent.width
                                text: (sourceCard.retrievalMode === "automatic"
                                    ? (sourceCard.statusValue === "included"
                                        || sourceCard.statusValue === "truncated"
                                        ? "AUTO RETRIEVED  ·  "
                                        : "AUTO CANDIDATE  ·  ")
                                    : "ATTACHED  ·  ")
                                    + String(modelData.includedTokens || 0)
                                    + " included / "
                                    + String(modelData.estimatedTokens || 0)
                                    + " estimated tokens"
                                color: sourceCard.retrievalMode === "automatic"
                                    && (sourceCard.statusValue === "included"
                                        || sourceCard.statusValue === "truncated")
                                    ? root.theme.accentBright
                                    : root.theme.mutedText
                                font.pixelSize: root.theme.typeSize(9)
                                font.weight: sourceCard.retrievalMode === "automatic"
                                    ? Font.DemiBold
                                    : Font.Normal
                                wrapMode: Text.Wrap
                            }

                            Text {
                                width: parent.width
                                visible: String(modelData.reason || "").length > 0
                                text: String(modelData.reason) === "historical"
                                    ? "Kept for history only (archived or marked outdated); left out because the question is about now."
                                    : String(modelData.reason || "")
                                color: sourceCard.statusValue === "failed"
                                    || sourceCard.statusValue === "unavailable"
                                    ? root.theme.danger
                                    : root.theme.mutedText
                                font.pixelSize: root.theme.typeSize(9)
                                lineHeight: root.theme.typeLineHeightCompact
                                wrapMode: Text.Wrap
                            }

                            Button {
                                width: 98
                                height: 28
                                text: "Open source"
                                enabled: sourceCard.libraryId.length > 0
                                    && sourceCard.fileId.length > 0
                                hoverEnabled: true
                                padding: 0
                                onClicked: root.openSource(
                                    sourceCard.libraryId,
                                    sourceCard.fileId
                                )

                                contentItem: Text {
                                    text: parent.text
                                    color: parent.enabled && parent.hovered
                                        ? root.theme.accentBright
                                        : root.theme.mutedText
                                    font.pixelSize: root.theme.typeSize(9)
                                    font.weight: Font.DemiBold
                                    horizontalAlignment: Text.AlignHCenter
                                    verticalAlignment: Text.AlignVCenter
                                    opacity: parent.enabled ? 1 : 0.45
                                }

                                background: Rectangle {
                                    radius: 4
                                    color: parent.enabled && parent.hovered
                                        ? root.theme.hoverBg
                                        : "transparent"
                                    border.width: 1
                                    border.color: root.theme.quietBorder
                                }
                            }
                        }
                    }
                }

                Item {
                    width: 1
                    height: 4
                }
            }
        }
    }
}
