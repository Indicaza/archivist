import QtQuick
import QtQuick.Controls
import "../../../Icons"

// The files a person attached to one message, under its bubble: what was
// sent with that turn only, and whether all of it reached the model. The
// text itself was never stored (TurnFiles in Core/Domains/Context).
Flow {
    id: root

    required property var theme
    required property var sources

    // The chips' width on one line, so the message can make room for them.
    property real naturalWidth: 0

    spacing: 6
    layoutDirection: Qt.RightToLeft

    function measure() {
        var total = 0
        for (var index = 0; index < chips.count; index += 1) {
            var chip = chips.itemAt(index)
            total += (chip ? chip.width : 0) + (index > 0 ? spacing : 0)
        }
        naturalWidth = total
    }

    function sizeLabel(bytes) {
        var value = Number(bytes || 0)
        if (value >= 1024 * 1024) {
            return (value / (1024 * 1024)).toFixed(1) + " MB"
        }
        return Math.max(1, Math.round(value / 1024)) + " KB"
    }

    function stateLabel(source) {
        var status = String(source.status || "")
        return status === "truncated" ? "first part only"
            : status === "omitted" ? "not sent"
            : ""
    }

    Repeater {
        id: chips

        model: root.sources || []
        onItemAdded: Qt.callLater(root.measure)
        onItemRemoved: Qt.callLater(root.measure)

        delegate: Rectangle {
            id: chip

            required property var modelData

            readonly property string note: root.stateLabel(modelData)
            readonly property bool dimmed: String(modelData.status || "") === "omitted"

            height: 26
            width: chipRow.implicitWidth + 18
            radius: 8
            color: chipHover.hovered ? root.theme.withAlpha(root.theme.appText, 0.07) : root.theme.withAlpha(root.theme.appText, 0.035)
            border.width: 1
            border.color: root.theme.quietBorder

            Row {
                id: chipRow

                anchors.centerIn: parent
                spacing: 6

                AppIcon {
                    anchors.verticalCenter: parent.verticalCenter
                    name: "file-text"
                    tone: chip.dimmed ? "muted" : "normal"
                    iconSize: 12
                }

                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    width: Math.min(implicitWidth, 220)
                    text: String(chip.modelData.name || "file")
                    elide: Text.ElideMiddle
                    color: chip.dimmed ? root.theme.mutedText : root.theme.appText
                    font.family: root.theme.chatFontFamily
                    font.pixelSize: root.theme.textMetadataSize
                }

                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    visible: chip.note.length > 0
                    text: chip.note
                    color: root.theme.warning
                    font.family: root.theme.chatFontFamily
                    font.pixelSize: root.theme.textMetadataSize
                }
            }

            HoverHandler {
                id: chipHover
            }

            ToolTip.visible: chipHover.hovered
            ToolTip.delay: 600
            ToolTip.text: root.sizeLabel(chip.modelData.bytes) + " · sent with this message only"
                + (chip.modelData.reason ? "\n" + chip.modelData.reason : "")
        }
    }
}
