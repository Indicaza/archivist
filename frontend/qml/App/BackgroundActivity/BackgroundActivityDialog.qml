import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Archivist.Services 1.0
import "../Dialogs"

// Background Activity: what Archivist is preparing on its own, what it has
// spent and may still spend, what needs a person, and the policy that
// decides it (Preparation, PREPARATION.md). Opened from the status bar or a
// Library's readiness line; Preparation.showActivity(libraryId) opens it.
AppDialog {
    id: root

    eyebrow: "Background activity"
    title: "Library preparation"
    subtitle: root.subtitleText()
    preferredWidth: 760
    preferredHeight: 620

    // Opens a section of Settings ("ai-providers", "search").
    signal settingsRequested(string section)

    property string tab: "activity"
    property string focusLibraryId: ""
    // Which Library cards are open, by id: the cards are rebuilt on every
    // update, so their state lives here.
    property var expandedIds: ({})

    function setExpanded(libraryId, open) {
        const next = Object.assign({}, root.expandedIds)
        next[libraryId] = open
        root.expandedIds = next
    }

    readonly property var overview: {
        Preparation.revision
        return root.opened ? Preparation.overview() : ({})
    }
    readonly property var libraries: root.overview.libraries || []
    readonly property var profile: root.overview.profile || ({})
    readonly property var settings: root.overview.settings || ({})

    function openFor(libraryId) {
        root.focusLibraryId = libraryId || ""
        root.tab = "activity"
        root.open()
    }

    function subtitleText() {
        const active = (root.overview.active || []).length
        const attention = (root.overview.attention || []).length
        const parts = []
        if (active > 0)
            parts.push(active === 1 ? "1 Library in progress" : active + " Libraries in progress")
        else
            parts.push("Every Library is ready to use")
        if (attention > 0)
            parts.push(attention === 1 ? "1 needs you" : attention + " need you")
        return parts.join(" · ")
    }

    function usdRange(low, high) {
        if (Number(high || 0) < 0.01)
            return "Under $0.01"
        return root.usd(low) + "–" + root.usd(high)
    }

    function usd(value) {
        const number = Number(value || 0)
        if (number > 0 && number < 0.01)
            return "<$0.01"
        return "$" + number.toFixed(2)
    }

    function statusLabel(status) {
        switch (status) {
        case "completed": return "Done"
        case "running": return "Running"
        case "preparing": return "Preparing"
        case "queued": return "Queued"
        case "paused": return "Paused"
        case "waiting-chat": return "Waiting for chat"
        case "waiting-provider": return "Waiting for provider"
        case "waiting-budget": return "Waiting for budget"
        case "waiting-retry": return "Retrying soon"
        case "partial": return "Partly done"
        case "needs-authorization": return "Needs approval to spend"
        case "needs-approval": return "Off until approved"
        case "needs-credential": return "Needs an API key"
        case "needs-configuration": return "Check settings"
        case "failed": return "Failed"
        case "cancelled": return "Cancelled"
        case "outdated": return "Catching up"
        case "off": return "Off"
        default: return status ? status : "Queued"
        }
    }

    function statusColor(status) {
        if (status === "completed")
            return root.theme.success
        if (status === "failed")
            return root.theme.danger
        if (status === "needs-approval")
            return root.theme.mutedText
        if (String(status).indexOf("needs-") === 0 || status === "paused" || status === "waiting-budget" || status === "partial")
            return root.theme.warning
        if (status === "off" || status === "cancelled")
            return root.theme.mutedText
        return root.theme.accent
    }

    onOpened: Preparation.revision

    headerActions: [
        Repeater {
            model: [
                { id: "activity", label: "Activity" },
                { id: "review", label: "Review" },
                { id: "settings", label: "Settings" }
            ]

            delegate: Button {
                id: tabButton

                required property var modelData

                implicitWidth: tabLabel.implicitWidth + 20
                implicitHeight: 28
                hoverEnabled: true
                checkable: true
                checked: root.tab === modelData.id
                objectName: "backgroundActivity.tab." + modelData.id
                onClicked: root.tab = modelData.id

                contentItem: Text {
                    id: tabLabel

                    text: tabButton.modelData.label
                    color: tabButton.checked || tabButton.hovered ? root.theme.appText : root.theme.mutedText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.textCaptionSize
                    font.weight: tabButton.checked ? root.theme.textWeightEmphasis : Font.Normal
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }

                background: Rectangle {
                    radius: root.theme.radiusSmall
                    color: tabButton.checked ? root.theme.activeBg : tabButton.hovered ? root.theme.hoverBg : "transparent"
                }
            }
        }
    ]

    // Activity.
    ScrollView {
        id: activityView

        anchors.fill: parent
        visible: root.tab === "activity"
        contentWidth: availableWidth
        clip: true

        ColumnLayout {
            width: activityView.availableWidth
            spacing: 12

            Item { Layout.preferredHeight: 4 }

            // Spending across every Library.
            RowLayout {
                Layout.fillWidth: true
                Layout.leftMargin: 24
                Layout.rightMargin: 24
                spacing: 18

                Metric {
                    label: "Today"
                    value: root.usd(root.profile.todayUsd) + " of " + root.usd(root.profile.dailyLimitUsd)
                }
                Metric {
                    label: "This month"
                    value: root.usd(root.profile.monthUsd) + " of " + root.usd(root.profile.monthlyLimitUsd)
                }
                Metric {
                    label: "Held for requests in flight"
                    value: root.usd(root.profile.reservedUsd)
                    visible: Number(root.profile.reservedUsd || 0) > 0
                }
                Item { Layout.fillWidth: true }
            }

            // The cloud policy, offered once rather than per Library.
            Rectangle {
                Layout.fillWidth: true
                Layout.leftMargin: 16
                Layout.rightMargin: 16
                visible: Number(root.overview.awaitingApproval || 0) > 0 && root.settings.cloudApproved !== true
                implicitHeight: offerRow.implicitHeight + 20
                radius: root.theme.radiusSmall
                color: root.theme.accentSoft
                border.width: 1
                border.color: root.theme.quietBorder

                RowLayout {
                    id: offerRow

                    anchors.fill: parent
                    anchors.margins: 10
                    spacing: 10

                    Caption {
                        readonly property bool localEmbeddings: String((root.overview.embedding || {}).destination || "") === "local"
                        color: root.theme.appText
                        text: localEmbeddings
                            ? "Keyword and semantic search run on this computer. Librarian research uses OpenAI, "
                              + "so it stays off until you approve cloud processing and its spending limits."
                            : "Keyword search works in every Library. Semantic search and librarian research use OpenAI, "
                              + "so they stay off until you approve cloud processing and its spending limits."
                    }
                    QuietButton {
                        text: "Review and approve"
                        strong: true
                        onClicked: root.tab = "settings"
                    }
                }
            }

            Caption {
                Layout.leftMargin: 24
                Layout.rightMargin: 24
                text: "Amounts are estimates from list prices and the usage providers report, not a bill. "
                    + "Finding files and keyword search run on this computer and are always free."
            }

            Repeater {
                model: root.libraries

                delegate: LibraryCard {
                    required property var modelData

                    Layout.fillWidth: true
                    Layout.leftMargin: 16
                    Layout.rightMargin: 16
                    library: modelData
                    highlighted: modelData.libraryId === root.focusLibraryId
                }
            }

            Caption {
                Layout.leftMargin: 24
                visible: root.libraries.length === 0
                text: "Add a folder as a Library and Archivist prepares it here."
            }

            Item { Layout.preferredHeight: 12 }
        }
    }

    // Review: what the librarians proposed, in one place. Work never waits
    // on these; nothing reaches a page until a person approves it.
    ScrollView {
        id: reviewView

        anchors.fill: parent
        visible: root.tab === "review"
        contentWidth: availableWidth
        clip: true

        readonly property var pending: {
            Wiki.revision
            if (!root.opened || root.tab !== "review")
                return []
            const rows = []
            for (let index = 0; index < root.libraries.length; ++index) {
                const library = root.libraries[index]
                const proposals = Wiki.proposals(library.libraryId, "pending")
                for (let item = 0; item < proposals.length; ++item)
                    rows.push(Object.assign({ libraryName: library.name }, proposals[item]))
            }
            return rows
        }

        ColumnLayout {
            width: reviewView.availableWidth
            spacing: 10

            Item { Layout.preferredHeight: 4 }

            Caption {
                Layout.leftMargin: 24
                Layout.rightMargin: 24
                text: reviewView.pending.length > 0
                    ? reviewView.pending.length + " proposals from librarian research. Each cites the files it is based on; "
                      + "approving one writes it to the Wiki as a new revision."
                    : "Nothing to review. Librarian proposals appear here as research finishes; preparation keeps going meanwhile."
            }

            Repeater {
                model: reviewView.pending

                delegate: Rectangle {
                    id: proposalCard

                    required property var modelData
                    property string outcome: ""

                    Layout.fillWidth: true
                    Layout.leftMargin: 16
                    Layout.rightMargin: 16
                    implicitHeight: proposalColumn.implicitHeight + 20
                    radius: root.theme.radiusSmall
                    color: root.theme.controlSurfaceBg
                    border.width: 1
                    border.color: root.theme.quietBorder

                    ColumnLayout {
                        id: proposalColumn

                        anchors.fill: parent
                        anchors.margins: 10
                        spacing: 4

                        Text {
                            Layout.fillWidth: true
                            text: proposalCard.modelData.libraryName + "  ·  " + String(proposalCard.modelData.proposalType || "page")
                            color: root.theme.mutedText
                            font.family: root.theme.bodyFontFamily
                            font.pixelSize: root.theme.textMetadataSize
                            elide: Text.ElideRight
                        }
                        Text {
                            Layout.fillWidth: true
                            text: String(proposalCard.modelData.title || "Untitled")
                            color: root.theme.appText
                            font.family: root.theme.bodyFontFamily
                            font.pixelSize: root.theme.textBodySize
                            font.weight: root.theme.textWeightEmphasis
                            elide: Text.ElideRight
                        }
                        Caption {
                            text: String(proposalCard.modelData.explanation || "")
                            maximumLineCount: 3
                            elide: Text.ElideRight
                        }
                        RowLayout {
                            spacing: 4

                            QuietButton {
                                text: "Approve"
                                strong: true
                                visible: proposalCard.outcome.length === 0
                                onClicked: {
                                    const result = Wiki.approve(proposalCard.modelData.id)
                                    proposalCard.outcome = result.status === "conflicted"
                                        ? "The page changed since this was proposed; nothing was applied."
                                        : (result.error ? String(result.error) : "Applied.")
                                }
                            }
                            QuietButton {
                                text: "Reject"
                                visible: proposalCard.outcome.length === 0
                                onClicked: {
                                    const result = Wiki.reject(proposalCard.modelData.id)
                                    proposalCard.outcome = result.error ? String(result.error) : "Rejected. Nothing changed."
                                }
                            }
                            Caption {
                                visible: proposalCard.outcome.length > 0
                                text: proposalCard.outcome
                            }
                        }
                    }
                }
            }

            Item { Layout.preferredHeight: 12 }
        }
    }

    // Settings: the background policy.
    ScrollView {
        id: settingsView

        anchors.fill: parent
        visible: root.tab === "settings"
        contentWidth: availableWidth
        clip: true

        property string message: ""

        function save(changes) {
            const result = Preparation.saveSettings(changes)
            settingsView.message = result.ok ? "Saved." : String(result.error || "Not saved.")
        }

        ColumnLayout {
            width: settingsView.availableWidth
            spacing: 14

            Item { Layout.preferredHeight: 4 }

            SettingRow {
                title: "Prepare Libraries automatically"
                detail: "Find files and build keyword search for every Library as soon as it is added, then do what the policy below allows."
                Toggle {
                    objectName: "backgroundActivity.automatic"
                    checked: root.settings.automatic === true
                    onToggled: settingsView.save({ automatic: checked })
                }
            }

            // The reusable cloud approval.
            Rectangle {
                Layout.fillWidth: true
                Layout.leftMargin: 16
                Layout.rightMargin: 16
                implicitHeight: cloudColumn.implicitHeight + 24
                radius: root.theme.radiusSmall
                color: root.theme.controlSurfaceBg
                border.width: 1
                border.color: root.settings.cloudApproved === true ? root.theme.quietBorder : root.theme.panelBorder

                ColumnLayout {
                    id: cloudColumn

                    anchors.fill: parent
                    anchors.margins: 12
                    spacing: 6

                    Text {
                        Layout.fillWidth: true
                        text: root.settings.cloudApproved === true ? "Cloud processing is approved" : "Approve cloud processing"
                        color: root.theme.appText
                        font.family: root.theme.bodyFontFamily
                        font.pixelSize: root.theme.textBodySize
                        font.weight: root.theme.textWeightEmphasis
                    }
                    Caption {
                        text: "Lets Archivist send Library files and Wiki text to OpenAI for semantic search and librarian research, "
                            + "within the allowances below, without asking for each Library. Conversations and remembered notes are never included. "
                            + (root.settings.cloudApproved === true && root.settings.cloudApprovedAt
                               ? "Approved " + String(root.settings.cloudApprovedAt).slice(0, 10) + "." : "")
                    }
                    RowLayout {
                        spacing: 14
                        Toggle {
                            label: "Semantic search"
                            checked: root.settings.cloudEmbeddings !== false
                            onToggled: settingsView.save({ cloudEmbeddings: checked })
                        }
                        Toggle {
                            label: "Librarian research"
                            checked: root.settings.cloudLibrarian !== false
                            onToggled: settingsView.save({ cloudLibrarian: checked })
                        }
                    }
                    RowLayout {
                        spacing: 8
                        Caption { Layout.fillWidth: false; text: "Applies to" }
                        QuietButton {
                            text: "Libraries added from now on"
                            selected: root.settings.cloudScope !== "all"
                            onClicked: settingsView.save({ cloudScope: "new" })
                        }
                        QuietButton {
                            text: "Every Library"
                            selected: root.settings.cloudScope === "all"
                            onClicked: settingsView.save({ cloudScope: "all" })
                        }
                        Item { Layout.fillWidth: true }
                        QuietButton {
                            text: root.settings.cloudApproved === true ? "Withdraw" : "Approve"
                            strong: root.settings.cloudApproved !== true
                            onClicked: settingsView.save({ cloudApproved: root.settings.cloudApproved !== true })
                        }
                    }
                }
            }

            Heading { text: "Allowances per Library" }

            SettingRow {
                title: "First preparation"
                detail: "Spent once, when a Library is first prepared."
                MoneyField { key: "initialEmbeddingsUsd"; label: "Semantic search" }
                MoneyField { key: "initialLibrarianUsd"; label: "Librarians" }
            }
            SettingRow {
                title: "Upkeep each month"
                detail: "For changed files and follow-up research."
                MoneyField { key: "maintenanceEmbeddingsUsd"; label: "Semantic search" }
                MoneyField { key: "maintenanceLibrarianUsd"; label: "Librarians" }
            }

            Heading { text: "Every Library together" }

            SettingRow {
                title: "Background spending limits"
                detail: "Work pauses when a limit is reached and continues when it renews (UTC)."
                MoneyField { key: "profileDailyUsd"; label: "Per day" }
                MoneyField { key: "profileMonthlyUsd"; label: "Per month" }
            }

            Heading { text: "Advanced" }

            SettingRow {
                title: "Models without a known price"
                detail: "Tokens each Library may use with a model Archivist has no price for. 0 asks first."
                NumberField { key: "unpricedTokenLimit"; label: "Tokens"; maximum: 1000000000 }
            }
            SettingRow {
                title: "Resources"
                detail: "Requests in flight, inputs per request and files indexed per step."
                NumberField { key: "embeddingConcurrency"; label: "Requests"; maximum: 8 }
                NumberField { key: "embeddingBatchSize"; label: "Batch"; maximum: 256 }
                NumberField { key: "keywordFilesPerStep"; label: "Files"; maximum: 1000 }
            }
            SettingRow {
                title: "Give way to chats"
                detail: "Background work waits while a reply is being written."
                Toggle {
                    checked: root.settings.yieldToChat !== false
                    onToggled: settingsView.save({ yieldToChat: checked })
                }
            }

            Caption {
                Layout.leftMargin: 24
                visible: settingsView.message.length > 0
                text: settingsView.message
            }

            Item { Layout.preferredHeight: 12 }
        }
    }

    // A Library: its headline, stages, spending and the actions that apply.
    component LibraryCard: Rectangle {
        id: card

        property var library: ({})
        property bool highlighted: false
        readonly property bool expanded: root.expandedIds[library.libraryId] !== undefined
            ? root.expandedIds[library.libraryId] === true
            : highlighted || (library.attention || []).length > 0
        readonly property var spending: library.spending || ({})
        readonly property var semantic: library.semantic || ({})
        readonly property string status: String(library.status || "queued")
        readonly property var attentionList: library.attention || []

        implicitHeight: cardColumn.implicitHeight + 22
        radius: root.theme.radiusSmall
        color: card.highlighted ? root.theme.activeBg : root.theme.controlSurfaceBg
        border.width: 1
        border.color: root.theme.quietBorder

        ColumnLayout {
            id: cardColumn

            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: 11
            spacing: 6

            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                Rectangle {
                    Layout.preferredWidth: 7
                    Layout.preferredHeight: 7
                    radius: 3.5
                    color: root.statusColor(card.status)
                }
                Text {
                    text: String(card.library.name || "Library")
                    color: root.theme.appText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.textBodySize
                    font.weight: root.theme.textWeightEmphasis
                    elide: Text.ElideRight
                    Layout.maximumWidth: 260
                }
                Text {
                    Layout.fillWidth: true
                    text: String(card.library.headline || "")
                    color: root.theme.mutedText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.textCaptionSize
                    elide: Text.ElideRight
                }
                QuietButton {
                    text: card.status === "paused" ? "Resume" : "Pause"
                    visible: card.status !== "completed" || card.library.paused === true
                    onClicked: card.library.paused === true ? Preparation.resume(card.library.libraryId) : Preparation.pause(card.library.libraryId)
                }
                QuietButton {
                    text: card.expanded ? "Less" : "Details"
                    onClicked: root.setExpanded(card.library.libraryId, !card.expanded)
                }
            }

            // Stages.
            Repeater {
                model: card.expanded ? (card.library.stages || []) : []

                delegate: RowLayout {
                    id: stageRow

                    required property var modelData

                    Layout.fillWidth: true
                    Layout.leftMargin: 15
                    spacing: 8

                    Text {
                        Layout.preferredWidth: 130
                        text: stageRow.modelData.label
                        color: root.theme.appText
                        font.family: root.theme.bodyFontFamily
                        font.pixelSize: root.theme.textCaptionSize
                    }
                    Text {
                        Layout.preferredWidth: 150
                        text: root.statusLabel(stageRow.modelData.status)
                        color: root.statusColor(stageRow.modelData.status)
                        font.family: root.theme.bodyFontFamily
                        font.pixelSize: root.theme.textCaptionSize
                        font.weight: root.theme.textWeightEmphasis
                    }
                    Rectangle {
                        Layout.preferredWidth: 90
                        Layout.preferredHeight: 3
                        radius: 1.5
                        color: root.theme.quietBorder
                        opacity: stageRow.modelData.progress !== undefined ? 1 : 0

                        Rectangle {
                            width: parent.width * Number(stageRow.modelData.progress || 0)
                            height: parent.height
                            radius: 1.5
                            color: root.statusColor(stageRow.modelData.status)
                            Behavior on width { NumberAnimation { duration: root.theme.motionFast } }
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        text: String(stageRow.modelData.detail || "")
                        color: root.theme.mutedText
                        font.family: root.theme.bodyFontFamily
                        font.pixelSize: root.theme.textMetadataSize
                        elide: Text.ElideRight
                    }
                }
            }

            // Spending for this Library.
            RowLayout {
                Layout.fillWidth: true
                Layout.leftMargin: 15
                spacing: 18
                visible: card.expanded

                Metric {
                    readonly property var budget: (card.spending.embeddings || {})[(card.spending.embeddings || {}).phase || "initial"] || ({})
                    readonly property bool free: card.semantic.priceFree === true
                    label: "Semantic search"
                    value: free ? "Free" : root.usd(budget.spentUsd) + " of " + root.usd(budget.allowanceUsd)
                    detail: free ? "On this computer"
                        : Number(budget.tokens || 0).toLocaleString(Qt.locale(), "f", 0) + " tokens · " + Number(budget.requests || 0) + " requests"
                }
                Metric {
                    readonly property var budget: (card.spending.librarian || {})[(card.spending.librarian || {}).phase || "initial"] || ({})
                    label: "Librarians"
                    value: root.usd(budget.spentUsd) + " of " + root.usd(budget.allowanceUsd)
                    detail: Number(budget.tokens || 0).toLocaleString(Qt.locale(), "f", 0) + " tokens · " + Number(budget.requests || 0) + " requests"
                }
                Metric {
                    readonly property var assessment: card.library.assessment || ({})
                    readonly property var embedding: assessment.embedding || ({})
                    label: "First pass estimate"
                    visible: assessment.tokensHigh !== undefined
                    value: embedding.free === true ? "Free"
                        : embedding.priceKnown === true ? root.usdRange(embedding.usdLow, embedding.usdHigh)
                        : "Unknown price"
                    detail: Number(assessment.tokensLow || 0).toLocaleString(Qt.locale(), "f", 0) + "–"
                        + Number(assessment.tokensHigh || 0).toLocaleString(Qt.locale(), "f", 0) + " tokens"
                }
                Item { Layout.fillWidth: true }
            }

            // What needs a person, with the action that fixes it.
            Repeater {
                model: card.attentionList

                delegate: RowLayout {
                    id: attentionRow

                    required property var modelData
                    readonly property string itemStatus: String(modelData.status || "")
                    readonly property string purpose: modelData.id === "librarian" ? "librarian" : "embeddings"

                    Layout.fillWidth: true
                    Layout.leftMargin: 15
                    spacing: 6

                    Text {
                        Layout.fillWidth: true
                        text: attentionRow.modelData.label + ": " + (attentionRow.itemStatus === "needs-credential"
                                ? "add or fix the provider key to continue."
                                : attentionRow.itemStatus === "needs-configuration"
                                ? String(card.semantic.job && card.semantic.job.errorMessage || "the provider refused the settings.")
                                : attentionRow.itemStatus === "needs-approval"
                                ? "approve cloud processing in Settings, or keep using keyword search."
                                : attentionRow.itemStatus === "waiting-budget"
                                ? "a spending limit was reached; it continues when the limit renews."
                                : String(attentionRow.modelData.detail || root.statusLabel(attentionRow.itemStatus)))
                        color: root.theme.warning
                        font.family: root.theme.bodyFontFamily
                        font.pixelSize: root.theme.textCaptionSize
                        wrapMode: Text.Wrap
                    }
                    QuietButton {
                        text: "Approve $0.50 more"
                        strong: true
                        visible: attentionRow.itemStatus === "needs-authorization"
                        onClicked: Preparation.approveMore(card.library.libraryId, attentionRow.purpose, 0.5)
                    }
                    QuietButton {
                        text: "AI Providers…"
                        visible: attentionRow.itemStatus === "needs-credential"
                        onClicked: { root.close(); root.settingsRequested("ai-providers") }
                    }
                    QuietButton {
                        text: "Search settings…"
                        visible: attentionRow.itemStatus === "needs-configuration"
                        onClicked: { root.close(); root.settingsRequested("search") }
                    }
                    QuietButton {
                        text: "Review policy"
                        visible: attentionRow.itemStatus === "needs-approval"
                        onClicked: root.tab = "settings"
                    }
                    QuietButton {
                        text: "Retry"
                        visible: attentionRow.itemStatus === "failed" || attentionRow.itemStatus === "needs-configuration"
                        onClicked: Preparation.retry(card.library.libraryId)
                    }
                }
            }

            // Inputs the provider refused: skipped, the rest go on.
            Caption {
                Layout.leftMargin: 15
                visible: card.expanded && Number((card.semantic.skipped || {}).count || 0) > 0
                text: Number((card.semantic.skipped || {}).count || 0) + " passages were refused by the embedding provider and skipped "
                    + "(for example " + String((((card.semantic.skipped || {}).samples || [])[0] || {}).relativePath || "a long line") + "). "
                    + "They stay searchable by keyword."
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.leftMargin: 15
                spacing: 4
                visible: card.expanded && card.status !== "completed"

                QuietButton {
                    text: "Stop indexing and research"
                    onClicked: Preparation.cancel(card.library.libraryId)
                }
                QuietButton {
                    text: "Retry skipped passages"
                    visible: Number((card.semantic.skipped || {}).count || 0) > 0
                    onClicked: Preparation.retry(card.library.libraryId)
                }
            }
        }
    }

    component Metric: ColumnLayout {
        id: metric

        property string label
        property string value
        property string detail: ""

        spacing: 1

        Text {
            text: metric.label
            color: root.theme.mutedText
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.textMetadataSize
        }
        Text {
            text: metric.value
            color: root.theme.appText
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.textCaptionSize
            font.weight: root.theme.textWeightEmphasis
        }
        Text {
            visible: metric.detail.length > 0
            text: metric.detail
            color: root.theme.mutedText
            opacity: 0.8
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.textMetadataSize
        }
    }

    component Caption: Text {
        Layout.fillWidth: true
        color: root.theme.mutedText
        font.family: root.theme.bodyFontFamily
        font.pixelSize: root.theme.textCaptionSize
        lineHeight: 1.15
        wrapMode: Text.Wrap
    }

    component Heading: Text {
        Layout.fillWidth: true
        Layout.leftMargin: 24
        Layout.topMargin: 4
        color: root.theme.accentBright
        font.family: root.theme.bodyFontFamily
        font.pixelSize: root.theme.typeEyebrow
        font.weight: Font.Bold
        font.letterSpacing: 0.6
        font.capitalization: Font.AllUppercase
    }

    component SettingRow: RowLayout {
        id: settingRow

        property string title
        property string detail
        default property alias controls: controlsRow.data

        Layout.fillWidth: true
        Layout.leftMargin: 24
        Layout.rightMargin: 24
        spacing: 16

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 2

            Text {
                Layout.fillWidth: true
                text: settingRow.title
                color: root.theme.appText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.textCaptionSize
                font.weight: root.theme.textWeightEmphasis
            }
            Caption {
                text: settingRow.detail
                font.pixelSize: root.theme.textMetadataSize
            }
        }

        RowLayout {
            id: controlsRow
            spacing: 8
        }
    }

    component MoneyField: ColumnLayout {
        id: moneyField

        property string key
        property string label

        spacing: 2

        Text {
            text: moneyField.label
            color: root.theme.mutedText
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.textMetadataSize
        }
        Field {
            text: "$" + Number(root.settings[moneyField.key] || 0).toFixed(2)
            validator: RegularExpressionValidator { regularExpression: /^\$?\d{0,5}(\.\d{0,2})?$/ }
            onEditingFinished: {
                const value = Number(String(text).replace("$", ""))
                if (!isNaN(value)) {
                    const changes = {}
                    changes[moneyField.key] = value
                    settingsView.save(changes)
                }
            }
        }
    }

    component NumberField: ColumnLayout {
        id: numberField

        property string key
        property string label
        property int maximum: 1000

        spacing: 2

        Text {
            text: numberField.label
            color: root.theme.mutedText
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.textMetadataSize
        }
        Field {
            text: String(root.settings[numberField.key] !== undefined ? root.settings[numberField.key] : "")
            validator: IntValidator { bottom: 0; top: numberField.maximum }
            onEditingFinished: {
                const changes = {}
                changes[numberField.key] = Number(text)
                settingsView.save(changes)
            }
        }
    }

    component Field: TextField {
        id: field

        implicitWidth: 86
        implicitHeight: 28
        color: root.theme.appText
        font.family: root.theme.bodyFontFamily
        font.pixelSize: root.theme.textCaptionSize
        leftPadding: 8
        rightPadding: 8
        selectByMouse: true

        background: Rectangle {
            color: field.activeFocus ? root.theme.workspaceBgDeep : root.theme.surfaceBg
            border.width: 1
            border.color: field.activeFocus ? root.theme.accent : root.theme.panelBorder
            radius: root.theme.radiusSmall
        }
    }

    // A compact switch in the Theme's colours, with an optional label.
    component Toggle: Item {
        id: toggle

        property bool checked: false
        property string label: ""
        signal toggled()

        implicitWidth: track.width + (toggleLabel.text.length > 0 ? toggleLabel.implicitWidth + 7 : 0)
        implicitHeight: 20
        Accessible.role: Accessible.CheckBox
        Accessible.name: toggle.label
        Accessible.checked: toggle.checked

        Rectangle {
            id: track

            anchors.verticalCenter: parent.verticalCenter
            width: 28
            height: 16
            radius: 8
            color: toggle.checked ? root.theme.accent : root.theme.quietBorder
            border.width: 1
            border.color: toggle.checked ? root.theme.accent : root.theme.panelBorder
            Behavior on color { ColorAnimation { duration: root.theme.motionFast } }

            Rectangle {
                width: 12
                height: 12
                radius: 6
                y: 2
                x: toggle.checked ? parent.width - width - 2 : 2
                color: toggle.checked ? root.theme.appText : root.theme.mutedText
                Behavior on x { NumberAnimation { duration: root.theme.motionFast; easing.type: Easing.OutCubic } }
            }
        }

        Text {
            id: toggleLabel

            anchors.left: track.right
            anchors.leftMargin: 7
            anchors.verticalCenter: parent.verticalCenter
            text: toggle.label
            color: root.theme.appText
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.textCaptionSize
        }

        MouseArea {
            anchors.fill: parent
            cursorShape: Qt.PointingHandCursor
            onClicked: {
                toggle.checked = !toggle.checked
                toggle.toggled()
            }
        }
    }

    component QuietButton: Button {
        id: quietButton

        property bool strong: false
        property bool selected: false

        implicitWidth: quietLabel.implicitWidth + 16
        implicitHeight: 24
        hoverEnabled: true
        padding: 0

        contentItem: Text {
            id: quietLabel

            text: quietButton.text
            color: quietButton.strong ? root.theme.accentBright : quietButton.hovered || quietButton.selected ? root.theme.appText : root.theme.mutedText
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.textMetadataSize
            font.weight: root.theme.textWeightStrong
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }

        background: Rectangle {
            radius: root.theme.radiusSmall
            color: quietButton.down || quietButton.selected ? root.theme.activeBg : quietButton.hovered ? root.theme.hoverBg : "transparent"
            border.width: quietButton.strong ? 1 : 0
            border.color: root.theme.accentSoft
        }
    }
}
