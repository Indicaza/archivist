import QtQuick
import QtQuick.Controls
import "../Workbench/Studio"

// One remembered note: its words (editing them is a correction), what it is
// and where it came from in one quiet line, and the actions under the
// pointer. Used by the Hat editor's list and the Memory view; `store` is
// whichever of their stores owns the list (both have correct, archive,
// restore, forget and history).
Rectangle {
    id: card

    required property var theme
    required property var store
    required property var modelData
    // Name the Agent (several remember separately), and the Hat and Library.
    property bool showAgent: false
    property bool showPlace: false
    property bool editingState: false
    property bool historyState: false
    property bool confirming: false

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

    function shortDate(value) {
        var text = String(value || "")
        if (text.length < 10) return ""
        var date = new Date(text)
        if (isNaN(date.getTime())) return text.slice(0, 10)
        return Qt.formatDate(date, date.getFullYear() === new Date().getFullYear() ? "MMM d" : "MMM d, yyyy")
    }

    readonly property string memoryId: String(modelData.id)
    readonly property string status: String(modelData.status)
    readonly property var source: modelData.sourceSummary || ({})
    readonly property bool editing: editingState
    readonly property bool showingHistory: historyState

    height: memoryColumn.implicitHeight + card.theme.px(18)
    radius: card.theme.radiusMedium
    color: memoryHover.hovered || editing ? card.theme.hoverBg : "transparent"
    border.width: 1
    border.color: card.theme.quietBorder

    Behavior on color { ColorAnimation { duration: card.theme.motionFast } }

    HoverHandler { id: memoryHover }

    Column {
        id: memoryColumn

        x: card.theme.px(12)
        y: card.theme.px(9)
        width: parent.width - card.theme.px(24)
        spacing: card.theme.px(6)

        // The memory itself; editing it is a correction.
        StudioField {
            id: contentField

            width: parent.width
            theme: card.theme
            quiet: true
            multiline: true
            minLines: 1
            maxLines: 6
            textSize: card.theme.typeLabel + card.theme.px(1)
            readOnly: !card.editing
            value: String(card.modelData.content)
            onCommitted: function(text) {
                var corrected = text.trim()
                card.editingState = false
                if (corrected.length > 0 && corrected !== String(card.modelData.content)) card.store.correct(card.memoryId, corrected)
            }
        }

        // What replaced it, for a memory kept for history.
        Text {
            width: parent.width
            visible: card.status === "superseded" && String(card.modelData.replacedByContent || "").length > 0
            wrapMode: Text.WordWrap
            maximumLineCount: 2
            elide: Text.ElideRight
            text: "Now: " + String(card.modelData.replacedByContent || "")
            color: card.theme.appText
            opacity: 0.8
            font.family: card.theme.bodyFontFamily
            font.pixelSize: card.theme.typeMicro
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
                width: parent.width - (actions.visible ? actions.width + card.theme.px(8) : 0)
                elide: Text.ElideRight
                text: {
                    var kind = String(card.modelData.kind)
                    var parts = [card.kindLabels[kind] || kind]
                    if (kind !== "episodic") parts.push(card.originLabels[String(card.modelData.origin)] || String(card.modelData.origin))
                    if (card.showAgent && String(card.modelData.agentName || "").length > 0) parts.push(String(card.modelData.agentName))
                    if (card.showPlace && String(card.modelData.hatName || "").length > 0) parts.push(String(card.modelData.hatName))
                    if (card.showPlace && String(card.modelData.libraryName || "").length > 0) parts.push(String(card.modelData.libraryName))
                    if (kind !== "episodic" && String(card.source.chatTitle || "").length > 0) parts.push("in “" + String(card.source.chatTitle) + "”")
                    var since = card.shortDate(card.modelData.validFrom)
                    if (since.length > 0) parts.push(card.status === "superseded" ? since + " to " + card.shortDate(card.modelData.validUntil) : since)
                    if (Number(card.modelData.accessCount || 0) > 0) parts.push("used " + card.modelData.accessCount + "×")
                    return parts.join(" · ")
                }
                color: card.theme.mutedText
                font.family: card.theme.bodyFontFamily
                font.pixelSize: card.theme.typeMicro

                HoverHandler { id: metaHover }
                ToolTip.visible: metaHover.hovered && String(card.source.excerpt || "").length > 0
                ToolTip.delay: 700
                ToolTip.text: "“" + String(card.source.excerpt || "") + "”"
            }

            Row {
                id: actions

                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                spacing: card.theme.px(4)
                visible: opacity > 0
                opacity: memoryHover.hovered || card.editing || card.confirming ? 1 : 0

                Behavior on opacity { NumberAnimation { duration: card.theme.motionFast } }

                StudioButton {
                    theme: card.theme
                    visible: card.status === "active" && !card.editing
                    iconName: "edit"
                    label: "Correct"
                    tip: "Your wording replaces it; the old one stays in history"
                    onClicked: {
                        card.editingState = true
                        contentField.forceFocus()
                    }
                }
                StudioButton {
                    theme: card.theme
                    visible: card.editing
                    tone: "accent"
                    iconName: "check"
                    label: "Save"
                    onClicked: contentField.commit()
                }
                StudioButton {
                    theme: card.theme
                    visible: card.editing
                    label: "Cancel"
                    onClicked: {
                        contentField.setText(String(card.modelData.content))
                        card.editingState = false
                    }
                }
                StudioButton {
                    theme: card.theme
                    visible: !card.editing && (Number(card.modelData.revision || 1) > 1 || String(card.modelData.supersededBy || "").length > 0
                        || String(card.modelData.previousId || "").length > 0 || card.status === "superseded")
                    label: card.showingHistory ? "Hide history" : "History"
                    onClicked: card.historyState = !card.historyState
                }
                StudioButton {
                    theme: card.theme
                    visible: card.status === "active" && !card.editing
                    label: "Set aside"
                    tip: "Stop using it, without deleting it"
                    onClicked: card.store.archive(card.memoryId)
                }
                StudioButton {
                    theme: card.theme
                    visible: card.status === "archived"
                    label: "Use again"
                    onClicked: card.store.restore(card.memoryId)
                }
                StudioButton {
                    theme: card.theme
                    visible: !card.editing
                    tone: card.confirming ? "danger" : "plain"
                    iconName: "trash"
                    label: card.confirming ? "Forget" : ""
                    // Memory::forget: the memory and its earlier wordings are
                    // deleted and not formed again; the conversation is kept.
                    tip: card.confirming ? "Deleted with its history; your conversation stays" : "Forget this"
                    onClicked: {
                        if (!card.confirming) {
                            card.confirming = true
                            return
                        }
                        card.confirming = false
                        card.store.forget(card.memoryId)
                    }
                }
            }
        }

        // Revisions and replacements, oldest first.
        Column {
            width: parent.width
            spacing: card.theme.px(4)
            visible: card.showingHistory

            Repeater {
                model: card.showingHistory ? card.store.history(card.memoryId) : []

                delegate: Text {
                    required property var modelData

                    width: parent.width
                    wrapMode: Text.WordWrap
                    text: (String(modelData.id) === card.memoryId ? "This: " : "")
                        + String(modelData.content)
                        + "  (" + (String(modelData.status) === "active" ? "current" : String(modelData.status) === "superseded" ? "replaced" : "set aside")
                        + (card.shortDate(modelData.validFrom).length > 0 ? ", " + card.shortDate(modelData.validFrom) : "") + ")"
                    color: String(modelData.id) === card.memoryId ? card.theme.appText : card.theme.mutedText
                    font.family: card.theme.bodyFontFamily
                    font.pixelSize: card.theme.typeMicro
                }
            }
        }

    }
}
