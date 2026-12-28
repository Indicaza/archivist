import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "Format.js" as F

// Stable, front and centre: what you use every day, whether it's healthy,
// and the one action you most often want (open it).
Panel {
    id: hero
    property var installation: ({})
    property string lastKnownGood
    property bool selected: false
    signal chosen()

    readonly property bool exists: installation && installation.id !== undefined
    readonly property bool running: exists && installation.runtime && installation.runtime.running
    readonly property var check: F.verification(installation)

    emphasised: true
    implicitHeight: 112
    interactive: exists
    hovered: area.containsMouse
    border.color: selected ? Qt.rgba(0.87, 0.54, 0.3, 0.55) : Qt.rgba(0.76, 0.45, 0.24, area.containsMouse ? 0.4 : 0.26)

    MouseArea { id: area; anchors.fill: parent; hoverEnabled: true; onClicked: hero.chosen() }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: Theme.s6
        anchors.rightMargin: Theme.s5
        spacing: Theme.s5

        // The mark of the channel: a copper ring, lit when Stable runs.
        Rectangle {
            Layout.alignment: Qt.AlignVCenter
            width: 46
            height: 46
            radius: 23
            color: Qt.rgba(0.76, 0.45, 0.24, hero.running ? 0.18 : 0.08)
            border.width: 1.5
            border.color: hero.exists ? Theme.copper : Theme.copperDim
            Icon { anchors.centerIn: parent; name: "flame"; size: 22; color: hero.exists ? Theme.ember : Theme.copperDim }
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignVCenter
            spacing: 5
            RowLayout {
                spacing: Theme.s2
                SectionLabel { text: "Stable"; color: Theme.copper }
                StatusDot { visible: hero.running; tone: "good"; Layout.alignment: Qt.AlignVCenter }
                TextLabel { visible: hero.running; role: "caption"; text: "Running"; color: Theme.good }
            }
            TextLabel {
                Layout.fillWidth: true
                role: "title"
                font.pixelSize: Theme.fontHero - 2
                text: hero.exists ? (hero.installation.label || F.sourceLabel(hero.installation)) : "No Stable installation yet"
            }
            TextLabel {
                Layout.fillWidth: true
                role: "secondary"
                text: hero.exists
                    ? [F.sourceLabel(hero.installation), F.shortSha(F.sourceSha(hero.installation)), "schema " + hero.installation.latestSchema,
                       "promoted " + forge.relativeTime(hero.installation.createdAt)].join("  ·  ")
                    : "Build main, check it, then promote it. Forge keeps a backup of your data before every change to Stable."
            }
        }

        RowLayout {
            Layout.alignment: Qt.AlignVCenter
            spacing: Theme.s2
            visible: hero.exists
            Chip { text: hero.check.text; tone: hero.check.tone; iconName: hero.check.icon }
            Chip {
                visible: hero.lastKnownGood.length > 0 && hero.lastKnownGood !== (hero.installation.id || "")
                text: "Rollback ready"
                tone: "neutral"
                iconName: "rollback"
            }
            Item { width: Theme.s3; height: 1 }
            FButton {
                kind: hero.running ? "secondary" : "primary"
                iconName: hero.running ? "stop" : "play"
                text: hero.running ? "Quit Stable" : "Open Stable"
                // Archivist refuses to open Stable's profile until an
                // interrupted change is recovered; say so here first.
                enabled: hero.running || forge.recovery.length === 0
                tip: !enabled ? "Recover Stable first (see the banner above)" : ""
                onClicked: hero.running ? forge.stop(hero.installation.id) : forge.launch(hero.installation.id)
            }
        }
    }
}
