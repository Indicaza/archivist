import QtQuick
import QtQuick.Controls
import Archivist.Services 1.0
import "../../Icons"

// Who the conversation is with, and what it is about. In the Studio the
// chat panel talks to the Designer (the assistant that edits the draft) by
// default; the things selected on the canvas ride along as references the
// Designer can read, shown here as chips that can be taken off. A reference
// names a part of the draft. It is not a grant: it never carries an agent's
// private conversation.
Rectangle {
    id: root

    required property var theme

    readonly property var refs: Studio.contextRefs
    readonly property bool talking: Studio.talkTarget.length > 0
    readonly property color hue: talking ? theme.agentHue(Studio.talkTarget) : theme.accent
    // The one agent selected, if exactly one is.
    readonly property string candidate: {
        var agent = Studio.selectedAgent
        return !talking && Studio.selection.length === 1 && agent.id !== undefined ? String(agent.id) : ""
    }

    implicitHeight: column.implicitHeight + theme.px(12)
    height: implicitHeight
    color: theme.workspaceBgDeep

    Rectangle {
        anchors.bottom: parent.bottom
        width: parent.width
        height: 1
        color: root.theme.quietBorder
    }
    // The recipient's colour along the top edge: a glance says who answers.
    Rectangle {
        width: parent.width
        height: 2
        color: Qt.rgba(root.hue.r, root.hue.g, root.hue.b, root.talking ? 0.85 : 0.4)
    }

    Column {
        id: column

        x: root.theme.px(10)
        y: root.theme.px(7)
        width: parent.width - root.theme.px(20)
        spacing: root.theme.px(5)

        Row {
            width: parent.width
            spacing: root.theme.px(6)

            Text {
                id: toLabel

                anchors.verticalCenter: parent.verticalCenter
                text: "TO"
                color: Qt.rgba(root.theme.mutedText.r, root.theme.mutedText.g, root.theme.mutedText.b, 0.7)
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.typeMicro
                font.letterSpacing: root.theme.textTrackingEyebrow
            }

            Rectangle {
                id: who

                anchors.verticalCenter: parent.verticalCenter
                width: whoRow.implicitWidth + root.theme.px(14)
                height: root.theme.px(22)
                radius: height / 2
                color: Qt.rgba(root.hue.r, root.hue.g, root.hue.b, 0.16)
                border.width: 1
                border.color: Qt.rgba(root.hue.r, root.hue.g, root.hue.b, 0.55)

                Row {
                    id: whoRow

                    anchors.centerIn: parent
                    spacing: root.theme.px(5)

                    AppIcon {
                        anchors.verticalCenter: parent.verticalCenter
                        name: root.talking ? "agent" : "edit"
                        tone: "normal"
                        iconSize: 12
                    }
                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        text: root.talking ? String(Studio.talkAgent.name || Studio.talkTarget) : "Designer"
                        color: root.theme.appText
                        font.family: root.theme.bodyFontFamily
                        font.pixelSize: root.theme.textCaptionSize
                        font.weight: root.theme.textWeightEmphasis
                    }
                }
            }

            Text {
                anchors.verticalCenter: parent.verticalCenter
                width: parent.width - toLabel.width - who.width - buttons.width - parent.spacing * 3
                elide: Text.ElideRight
                text: root.talking ? "private · as drafted · isolated from your chats" : "edits the draft with you"
                color: root.theme.mutedText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.typeEyebrow
            }

            Row {
                id: buttons

                anchors.verticalCenter: parent.verticalCenter
                spacing: root.theme.px(4)

                StudioButton {
                    theme: root.theme
                    height: root.theme.px(22)
                    visible: root.candidate.length > 0
                    iconName: "chat"
                    label: "Talk to " + String(Studio.selectedAgent.name || "")
                    tip: "A private conversation with this agent as drafted"
                    onClicked: Studio.talkTo(root.candidate)
                }
                StudioButton {
                    theme: root.theme
                    height: root.theme.px(22)
                    visible: root.talking
                    iconName: "add"
                    tip: "Start this agent's conversation over"
                    onClicked: Studio.newAgentConversation()
                }
                StudioButton {
                    theme: root.theme
                    height: root.theme.px(22)
                    visible: root.talking
                    iconName: "arrow-left-right"
                    label: "Designer"
                    tip: "Back to the Designer conversation"
                    onClicked: Studio.talkTo("")
                }
            }
        }

        // What rides along with the next message to the Designer.
        Flow {
            width: parent.width
            spacing: root.theme.px(5)
            visible: !root.talking && root.refs.length > 0

            Repeater {
                model: root.talking ? [] : root.refs

                delegate: Rectangle {
                    id: chip

                    required property var modelData

                    width: chipRow.implicitWidth + root.theme.px(10)
                    height: root.theme.px(20)
                    radius: root.theme.radiusSmall
                    color: chipArea.containsMouse ? root.theme.hoverBg : root.theme.controlSurfaceBg
                    border.width: 1
                    border.color: root.theme.panelBorder

                    Row {
                        id: chipRow

                        x: root.theme.px(6)
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: root.theme.px(4)

                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            text: String(chip.modelData.reference)
                            color: root.theme.accentBright
                            font.family: root.theme.monospaceFontFamily
                            font.pixelSize: root.theme.typeMicro
                        }
                        AppIcon {
                            anchors.verticalCenter: parent.verticalCenter
                            name: "close"
                            tone: chipArea.containsMouse ? "normal" : "muted"
                            iconSize: 9
                        }
                    }

                    MouseArea {
                        id: chipArea

                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: Studio.removeContextRef(String(chip.modelData.reference))

                        ToolTip.visible: containsMouse
                        ToolTip.delay: 600
                        ToolTip.text: String(chip.modelData.label || "") + ". Click to leave it out."
                    }
                }
            }
        }
    }
}
