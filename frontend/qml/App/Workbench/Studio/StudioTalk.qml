import QtQuick
import QtQuick.Controls
import Archivist.Services 1.0
import "../../Icons"

// A private conversation with one agent of the draft, exactly as drafted.
// It takes the chat panel's place while it is open. Each agent has its own
// conversation, kept with the draft and apart from your ordinary chats: the
// Designer does not see it, other agents do not see it, and each reply is
// produced in a disposable profile that is deleted afterwards.
Rectangle {
    id: root

    required property var theme

    readonly property string agentId: Studio.talkTarget
    readonly property color hue: theme.agentHue(agentId)
    readonly property var messages: Studio.talkMessages
    property string problem: ""

    function send() {
        var text = input.text.trim()
        if (text.length === 0 || Studio.talkBusy) {
            return
        }
        var result = Studio.sendToAgent(text)
        if (result.ok === false) {
            root.problem = String(result.message || "That could not be sent.")
            return
        }
        root.problem = ""
        input.text = ""
    }

    color: theme.workspaceBg

    onMessagesChanged: Qt.callLater(function() { list.positionViewAtEnd() })
    onAgentIdChanged: {
        problem = ""
        if (agentId.length > 0) {
            input.forceActiveFocus()
        }
    }

    ListView {
        id: list

        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: composer.top
        anchors.bottomMargin: root.theme.px(8)
        clip: true
        spacing: root.theme.px(12)
        topMargin: root.theme.px(14)
        bottomMargin: root.theme.px(6)
        boundsBehavior: Flickable.StopAtBounds
        model: root.messages

        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

        delegate: Item {
            id: entry

            required property var modelData

            readonly property string role: String(modelData.role)
            readonly property string status: String(modelData.status)
            readonly property bool mine: role === "user"

            width: list.width
            height: bubble.height

            // What the person said: a quiet bubble on the right.
            Rectangle {
                id: bubble

                x: entry.mine ? parent.width - width - root.theme.px(14) : root.theme.px(14)
                width: entry.mine
                    ? Math.min(said.implicitWidth + root.theme.px(24), parent.width * 0.82)
                    : parent.width - root.theme.px(28)
                height: said.implicitHeight + (entry.mine ? root.theme.px(16) : root.theme.px(4)) + (speaker.visible ? speaker.height + root.theme.px(4) : 0)
                radius: root.theme.radiusMedium
                color: entry.mine ? root.theme.userBg : "transparent"

                // The agent speaks under its own colour, like agents do in
                // every conversation.
                Rectangle {
                    visible: entry.role === "agent"
                    x: 0
                    y: 2
                    width: 2
                    height: parent.height - 4
                    radius: 1
                    color: Qt.rgba(root.hue.r, root.hue.g, root.hue.b, 0.8)
                }

                Text {
                    id: speaker

                    visible: entry.role === "agent"
                    x: root.theme.px(12)
                    text: String(Studio.talkAgent.name || root.agentId)
                    color: root.theme.agentHueBright(root.hue)
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeEyebrow
                    font.weight: root.theme.textWeightEmphasis
                }

                TextEdit {
                    id: said

                    x: root.theme.px(12)
                    y: entry.mine ? root.theme.px(8) : speaker.visible ? speaker.height + root.theme.px(4) : 2
                    width: parent.width - root.theme.px(24)
                    readOnly: true
                    selectByMouse: true
                    wrapMode: TextEdit.Wrap
                    textFormat: entry.role === "agent" && entry.status === "completed" ? TextEdit.MarkdownText : TextEdit.PlainText
                    text: entry.status === "pending" ? "Thinking…"
                        : String(entry.modelData.text || "").length > 0 ? String(entry.modelData.text)
                        : entry.status === "cancelled" ? "Stopped." : entry.status === "failed" ? "No reply." : ""
                    color: entry.role === "notice" || entry.status === "pending" ? root.theme.mutedText
                        : entry.status === "failed" ? root.theme.warning
                        : root.theme.appText
                    selectionColor: root.theme.messageSelectionBg
                    selectedTextColor: root.theme.messageSelectionText
                    font.family: root.theme.chatFontFamily
                    font.pixelSize: entry.role === "notice" ? root.theme.textCaptionSize : root.theme.textControlSize
                    font.italic: entry.status === "pending"

                    SequentialAnimation on opacity {
                        running: entry.status === "pending" && root.visible
                        loops: Animation.Infinite
                        alwaysRunToEnd: true
                        NumberAnimation { from: 1; to: 0.45; duration: 700 }
                        NumberAnimation { from: 0.45; to: 1; duration: 700 }
                    }
                }
            }
        }
    }

    // Nothing said yet.
    Column {
        anchors.centerIn: list
        width: Math.min(list.width - root.theme.px(48), root.theme.px(320))
        spacing: root.theme.px(8)
        visible: root.messages.length === 0 && root.agentId.length > 0

        Rectangle {
            anchors.horizontalCenter: parent.horizontalCenter
            width: root.theme.px(44)
            height: width
            radius: root.theme.px(12)
            color: Qt.rgba(root.hue.r, root.hue.g, root.hue.b, 0.2)
            border.width: 1
            border.color: Qt.rgba(root.hue.r, root.hue.g, root.hue.b, 0.55)

            Text {
                anchors.centerIn: parent
                text: String(Studio.talkAgent.name || "?").trim().charAt(0).toUpperCase()
                color: Qt.lighter(root.hue, 1.45)
                font.family: root.theme.titleFontFamily
                font.pixelSize: root.theme.typeTitle
            }
        }
        Text {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            text: "Talk to " + String(Studio.talkAgent.name || "")
            color: root.theme.appText
            font.family: root.theme.titleFontFamily
            font.pixelSize: root.theme.typeBody
        }
        Text {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            lineHeight: root.theme.textLineHeightCompact
            text: "It answers as it is drafted right now: its personality, model and tools. The conversation is private to this agent and never joins your other chats."
            color: root.theme.mutedText
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.textCaptionSize
        }
    }

    // ---- the composer ---------------------------------------------------
    Rectangle {
        id: composer

        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.margins: root.theme.px(12)
        height: Math.min(root.theme.px(150), Math.max(root.theme.px(44), input.implicitHeight + root.theme.px(24))) + (problemText.visible ? problemText.height + root.theme.px(6) : 0)
        radius: root.theme.radiusLarge
        color: root.theme.compactComposerBg
        border.width: 1
        border.color: input.activeFocus ? Qt.rgba(root.hue.r, root.hue.g, root.hue.b, 0.7) : root.theme.compactComposerBorder

        Behavior on border.color { ColorAnimation { duration: root.theme.motionFast } }

        Text {
            id: problemText

            visible: root.problem.length > 0
            x: root.theme.px(14)
            y: root.theme.px(8)
            width: parent.width - root.theme.px(28)
            wrapMode: Text.WordWrap
            text: root.problem
            color: root.theme.warning
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.typeEyebrow
        }

        Flickable {
            id: inputFlick

            anchors.left: parent.left
            anchors.right: sendButton.left
            anchors.bottom: parent.bottom
            anchors.leftMargin: root.theme.px(14)
            anchors.rightMargin: root.theme.px(8)
            anchors.bottomMargin: root.theme.px(12)
            height: Math.min(root.theme.px(126), Math.max(root.theme.px(20), input.implicitHeight))
            contentWidth: width
            contentHeight: input.implicitHeight
            clip: true
            boundsBehavior: Flickable.StopAtBounds

            TextEdit {
                id: input

                width: inputFlick.width
                wrapMode: TextEdit.Wrap
                selectByMouse: true
                color: root.theme.appText
                selectionColor: root.theme.messageSelectionBg
                selectedTextColor: root.theme.messageSelectionText
                font.family: root.theme.chatFontFamily
                font.pixelSize: root.theme.textComposerSize
                activeFocusOnTab: true

                onCursorRectangleChanged: {
                    if (cursorRectangle.y + cursorRectangle.height > inputFlick.contentY + inputFlick.height) {
                        inputFlick.contentY = cursorRectangle.y + cursorRectangle.height - inputFlick.height
                    } else if (cursorRectangle.y < inputFlick.contentY) {
                        inputFlick.contentY = cursorRectangle.y
                    }
                }
                Keys.onPressed: function(event) {
                    if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter) && !(event.modifiers & Qt.ShiftModifier)) {
                        root.send()
                        event.accepted = true
                    } else if (event.key === Qt.Key_Escape && input.text.length === 0) {
                        Studio.talkTo("")
                        event.accepted = true
                    }
                }

                Text {
                    visible: input.text.length === 0
                    text: "Message " + String(Studio.talkAgent.name || "the agent") + "…"
                    color: root.theme.composerPlaceholder
                    font: input.font
                }
            }
        }

        StudioButton {
            id: sendButton

            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.margins: root.theme.px(8)
            theme: root.theme
            width: root.theme.px(30)
            height: root.theme.px(28)
            tone: "accent"
            iconName: Studio.talkBusy ? "stop" : "send"
            tip: Studio.talkBusy ? "Stop the reply" : "Send"
            enabled: Studio.talkBusy || input.text.trim().length > 0
            onClicked: {
                if (Studio.talkBusy) {
                    Studio.stopAgentReply()
                } else {
                    root.send()
                }
            }
        }
    }
}
