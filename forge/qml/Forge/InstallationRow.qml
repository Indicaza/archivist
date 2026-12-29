import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "Format.js" as F

AbstractButton {
    id: row
    property var installation: ({})
    property bool selected: false
    readonly property var check: F.verification(installation)
    readonly property bool running: installation.runtime && installation.runtime.running
    readonly property bool busy: installation.verification && installation.verification.status === "running"

    implicitHeight: Theme.rowHeight + 4
    hoverEnabled: true
    focusPolicy: Qt.NoFocus
    Accessible.name: (installation.label || "") + ", " + Theme.channelName(installation.channel) + ", " + check.text

    background: Rectangle {
        radius: Theme.radius
        color: row.selected ? Qt.rgba(0.76, 0.45, 0.24, 0.1) : row.down ? Theme.pressed : row.hovered ? Theme.hover : "transparent"
        Behavior on color { ColorAnimation { duration: Theme.fast } }
        Rectangle {
            visible: row.selected
            width: 2.5
            radius: 1.25
            color: Theme.copper
            anchors { left: parent.left; top: parent.top; bottom: parent.bottom; topMargin: 12; bottomMargin: 12 }
        }
    }

    contentItem: RowLayout {
        spacing: Theme.s3
        anchors.fill: parent
        anchors.leftMargin: 12
        anchors.rightMargin: 10

        Item {
            Layout.preferredWidth: 10
            Layout.fillHeight: true
            StatusDot {
                anchors.centerIn: parent
                tone: row.installation.state === "broken" ? "bad" : row.running ? "good" : row.busy ? "info" : "neutral"
                pulse: row.busy
                opacity: row.running || row.busy || row.installation.state === "broken" ? 1 : 0.5
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 3
            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                TextLabel {
                    Layout.fillWidth: true
                    text: row.installation.label || F.sourceLabel(row.installation)
                    font.weight: Font.Medium
                    color: row.selected ? Theme.text : "#d6d2cc"
                }
                Icon { visible: row.installation.pinned === true; name: "pin"; size: 11; color: Theme.textTertiary }
                Icon { name: row.check.icon; size: 12; weight: 2; color: row.check.tone === "good" ? Theme.good : row.check.tone === "bad" ? Theme.bad
                    : row.check.tone === "warn" ? Theme.warn : Theme.textTertiary }
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                Text {
                    text: row.installation.stableRole === "current" ? "Current Stable"
                        : row.installation.stableRole === "rollback" ? "Earlier Stable"
                        : row.installation.stableRole === "retired" ? "Retired Stable"
                        : Theme.channelName(row.installation.channel)
                    color: row.installation.stableRole !== undefined && row.installation.stableRole !== "current" ? Theme.textTertiary : Theme.channelColor(row.installation.channel)
                    font.pixelSize: Theme.fontXs
                    font.weight: Font.DemiBold
                }
                TextLabel {
                    Layout.fillWidth: true
                    role: "caption"
                    font.letterSpacing: 0
                    text: [F.sourceLabel(row.installation), F.shortSha(F.sourceSha(row.installation)), forge.relativeTime(row.installation.createdAt)]
                        .filter(s => s && s.length > 0).join(" · ")
                }
            }
        }
    }
}
