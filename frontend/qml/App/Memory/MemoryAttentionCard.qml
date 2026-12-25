import QtQuick
import QtQuick.Controls
import Archivist.Services 1.0
import "../Workbench/Studio"

// One thing that needs a person: notes that repeat each other (keep one),
// a temporary note that outlived its conversation, a note a current
// document may contradict, or a note that belongs with a Wiki page. Every
// choice is the person's; nothing here changes a memory by itself.
Rectangle {
    id: card

    required property var theme
    required property var modelData

    readonly property string type: String(modelData.type || "")
    readonly property var memories: modelData.memories || []
    readonly property string typeLabel: ({
        "duplicate-memory": "Repeated",
        "stale-memory": "Old temporary note",
        "memory-conflict": "May be outdated",
        "relationship-suggestion": "Belongs with a page",
    })[type] || type

    function shortDate(value) {
        var text = String(value || "")
        if (text.length < 10) return ""
        var date = new Date(text)
        if (isNaN(date.getTime())) return text.slice(0, 10)
        return Qt.formatDate(date, date.getFullYear() === new Date().getFullYear() ? "MMM d" : "MMM d, yyyy")
    }

    height: column.implicitHeight + theme.px(20)
    radius: theme.radiusMedium
    color: "transparent"
    border.width: 1
    border.color: theme.quietBorder

    Column {
        id: column

        x: card.theme.px(12)
        y: card.theme.px(10)
        width: parent.width - card.theme.px(24)
        spacing: card.theme.px(8)

        Row {
            width: parent.width
            spacing: card.theme.px(8)

            Rectangle {
                anchors.verticalCenter: parent.verticalCenter
                width: tag.implicitWidth + card.theme.px(12)
                height: tag.implicitHeight + card.theme.px(4)
                radius: height / 2
                color: Qt.rgba(card.theme.warning.r, card.theme.warning.g, card.theme.warning.b, 0.14)

                Text {
                    id: tag

                    anchors.centerIn: parent
                    text: card.typeLabel
                    color: card.theme.warning
                    font.family: card.theme.bodyFontFamily
                    font.pixelSize: card.theme.typeMicro
                    font.weight: card.theme.textWeightEmphasis
                }
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                width: parent.width - x
                elide: Text.ElideRight
                text: [String(card.modelData.libraryName || ""), card.type === "relationship-suggestion" && String(card.modelData.pageTitle || "").length > 0
                    ? "Wiki page “" + card.modelData.pageTitle + "”" : ""].filter(function(part) { return part.length > 0 }).join(" · ")
                color: card.theme.mutedText
                font.family: card.theme.bodyFontFamily
                font.pixelSize: card.theme.typeMicro
            }
        }

        Text {
            width: parent.width
            visible: card.type !== "duplicate-memory" && String(card.modelData.detail || "").length > 0
            wrapMode: Text.WordWrap
            text: String(card.modelData.detail || "")
            color: card.theme.appText
            opacity: 0.85
            font.family: card.theme.bodyFontFamily
            font.pixelSize: card.theme.typeMicro
        }

        // The notes themselves; for repeats, each can be the one kept.
        Repeater {
            model: card.memories

            delegate: Item {
                id: entry

                required property var modelData
                required property int index

                width: column.width
                height: Math.max(entryText.implicitHeight, keep.visible ? keep.height : 0) + card.theme.px(2)

                Rectangle {
                    x: 0
                    width: card.theme.px(2)
                    height: parent.height
                    radius: 1
                    color: card.theme.quietBorder
                }

                Column {
                    id: entryText

                    x: card.theme.px(10)
                    width: parent.width - x - (keep.visible ? keep.width + card.theme.px(8) : 0)
                    spacing: card.theme.px(1)

                    Text {
                        width: parent.width
                        wrapMode: Text.WordWrap
                        maximumLineCount: 4
                        elide: Text.ElideRight
                        text: String(entry.modelData.content || "")
                        color: card.theme.appText
                        font.family: card.theme.bodyFontFamily
                        font.pixelSize: card.theme.typeLabel
                    }
                    Text {
                        width: parent.width
                        elide: Text.ElideRight
                        text: [String(entry.modelData.agentName || ""), String(entry.modelData.hatName || ""),
                            String((entry.modelData.sourceSummary || {}).chatTitle || "").length > 0 ? "in “" + entry.modelData.sourceSummary.chatTitle + "”" : "",
                            card.shortDate(entry.modelData.validFrom)].filter(function(part) { return part.length > 0 }).join(" · ")
                        color: card.theme.mutedText
                        font.family: card.theme.bodyFontFamily
                        font.pixelSize: card.theme.typeMicro
                    }
                }

                StudioButton {
                    id: keep

                    anchors.right: parent.right
                    anchors.top: parent.top
                    visible: card.type === "duplicate-memory"
                    theme: card.theme
                    label: "Keep this"
                    tip: "The others are set aside and stay in history"
                    enabled: !MemoryManager.busy
                    onClicked: MemoryManager.keepOne(String(card.modelData.id), String(entry.modelData.id))
                }
            }
        }

        Row {
            spacing: card.theme.px(6)

            StudioButton {
                theme: card.theme
                visible: card.type === "stale-memory" || card.type === "memory-conflict"
                iconName: "archive"
                label: "Set aside"
                tip: "Stop using it, without deleting it"
                enabled: !MemoryManager.busy
                onClicked: MemoryManager.setAsideFinding(String(card.modelData.id))
            }
            StudioButton {
                theme: card.theme
                label: card.type === "duplicate-memory" ? "Not the same"
                    : card.type === "relationship-suggestion" ? "Dismiss"
                    : card.type === "stale-memory" ? "Keep it" : "Still right"
                tip: "Not asked again"
                enabled: !MemoryManager.busy
                onClicked: MemoryManager.dismiss(String(card.modelData.id))
            }
        }
    }
}
