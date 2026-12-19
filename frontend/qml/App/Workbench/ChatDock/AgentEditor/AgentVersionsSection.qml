import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Archivist.Services 1.0
import "../../../Tutorials"

// The Agent's saved versions, newest first. A task runs with the version it
// was assigned (AgentVersions::pin), so editing never changes work already
// handed out.
Rectangle {
    id: root

    required property var theme
    property string agentId: ""
    readonly property var versions: AgentStore.versionsAgentId === agentId ? AgentStore.versions : []

    // Field names as a person reads them.
    readonly property var fieldNames: ({
        name: "name",
        description: "description",
        identity: "identity",
        profession: "profession",
        doctrine: "doctrine",
        outputContract: "output",
        systemInstructions: "instructions",
        generation: "model",
        context: "context",
        policy: "permissions and budget"
    })

    function changeText(entry) {
        if (entry.first) {
            return "First saved version"
        }
        var names = (entry.changed || []).map(function(key) { return fieldNames[key] || key })
        return names.length > 0 ? "Changed " + names.join(", ") : "No changes"
    }

    function dateText(value) {
        var date = new Date(String(value))
        return isNaN(date.getTime()) ? String(value) : Qt.formatDateTime(date, "d MMM yyyy, hh:mm")
    }

    onAgentIdChanged: if (agentId.length > 0) AgentStore.loadVersions(agentId)

    Connections {
        target: AgentStore

        function onAgentUpdated(agent) {
            if (String(agent.id) === root.agentId) {
                AgentStore.loadVersions(root.agentId)
            }
        }
    }

    Layout.fillWidth: true
    Layout.leftMargin: 14
    Layout.rightMargin: 14
    implicitHeight: section.implicitHeight + 24
    color: theme.controlSurfaceBg
    border.width: 1
    border.color: theme.quietBorder
    radius: 6

    TutorialTarget { targetId: "agentEditor.versions" }

    ColumnLayout {
        id: section

        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: 12
        spacing: 6

        Text {
            text: "VERSIONS"
            color: root.theme.accentBright
            font.pixelSize: root.theme.textCaptionSize
            font.weight: Font.Bold
            font.letterSpacing: 0.7
        }

        Text {
            Layout.fillWidth: true
            text: "Each save that changes the Agent is a new version. A task keeps the version it was assigned."
            color: root.theme.mutedText
            font.pixelSize: root.theme.textCaptionSize
            wrapMode: Text.Wrap
            opacity: 0.75
        }

        Repeater {
            model: root.versions

            delegate: RowLayout {
                id: versionRow

                required property var modelData

                Layout.fillWidth: true
                spacing: 8

                Text {
                    Layout.preferredWidth: 28
                    text: "v" + String(versionRow.modelData.version)
                    color: root.theme.appText
                    font.pixelSize: root.theme.typeLabel
                    font.weight: Font.DemiBold
                }

                Text {
                    Layout.fillWidth: true
                    text: root.changeText(versionRow.modelData)
                    color: root.theme.appText
                    font.pixelSize: root.theme.textCaptionSize
                    elide: Text.ElideRight
                }

                Text {
                    text: root.dateText(versionRow.modelData.createdAt)
                    color: root.theme.mutedText
                    font.pixelSize: root.theme.textCaptionSize
                }
            }
        }

        Text {
            visible: root.versions.length === 0
            text: "No saved versions yet."
            color: root.theme.mutedText
            font.pixelSize: root.theme.textCaptionSize
        }
    }
}
