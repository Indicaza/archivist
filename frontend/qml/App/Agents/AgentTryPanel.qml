import QtQuick
import QtQuick.Controls
import Archivist.Services 1.0
import "../Workbench/Studio"

// Trying the draft as it is now, saved or not. Each reply runs in a
// disposable profile with this definition only: none of your chats,
// memories or Library. A paid model needs a spending limit first.
Rectangle {
    id: root

    required property var theme

    readonly property var cost: AgentDraftStore.trialCost
    readonly property var spending: AgentDraftStore.trialSpending
    readonly property bool paid: cost.paid === true
    readonly property bool needsLimit: paid && spending.allowed !== true
    property string problem: ""

    function money(micros) {
        return "$" + (Number(micros || 0) / 1000000).toFixed(2)
    }

    function send() {
        var text = composer.text.trim()
        if (text.length === 0) {
            return
        }
        var result = AgentDraftStore.sendTrial(text)
        root.problem = result.ok === false ? String(result.message || "") : ""
        if (result.ok !== false) {
            composer.text = ""
        }
    }

    color: theme.workspaceBgDeep
    radius: theme.radiusMedium
    border.width: 1
    border.color: theme.quietBorder

    Column {
        id: head

        x: root.theme.px(12)
        y: root.theme.px(10)
        width: parent.width - root.theme.px(24)
        spacing: root.theme.px(4)

        Item {
            width: parent.width
            height: root.theme.px(24)

            Text {
                anchors.left: parent.left
                anchors.verticalCenter: parent.verticalCenter
                text: "Try it"
                color: root.theme.appText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.textCaptionSize
                font.weight: root.theme.textWeightEmphasis
            }
            Row {
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                spacing: root.theme.px(4)

                StudioButton {
                    theme: root.theme
                    iconName: "stop"
                    tip: "Stop this reply"
                    visible: AgentDraftStore.trialBusy
                    onClicked: AgentDraftStore.stopTrial()
                }
                StudioButton {
                    theme: root.theme
                    iconName: "trash"
                    tip: "Clear this conversation"
                    visible: AgentDraftStore.trialMessages.length > 0 && !AgentDraftStore.trialBusy
                    onClicked: AgentDraftStore.clearTrial()
                }
            }
        }
        Text {
            width: parent.width
            wrapMode: Text.WordWrap
            text: (AgentDraftStore.dirty ? "Runs this draft with its unsaved changes" : "Runs the saved Agent")
                + " on " + String((root.cost.models || ({})).agent || "its model")
                + (root.paid ? (root.spending.allowed ? ", up to " + root.money(root.spending.remainingMicros) + " left of your limit." : ", a paid model.") : ", free.")
                + " Nothing of yours is shared with it, and this conversation isn't kept."
            color: root.theme.mutedText
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.typeMicro
        }
    }

    ListView {
        id: transcript

        anchors.top: head.bottom
        anchors.topMargin: root.theme.px(8)
        anchors.bottom: footer.top
        anchors.bottomMargin: root.theme.px(8)
        x: root.theme.px(12)
        width: parent.width - root.theme.px(24)
        clip: true
        spacing: root.theme.px(8)
        model: AgentDraftStore.trialMessages
        boundsBehavior: Flickable.StopAtBounds
        onCountChanged: Qt.callLater(function() { transcript.positionViewAtEnd() })

        delegate: Column {
            id: entry

            required property var modelData
            readonly property bool mine: String(modelData.role) === "user"
            readonly property var details: modelData.details || ({})

            width: transcript.width
            spacing: root.theme.px(2)

            Rectangle {
                x: entry.mine ? parent.width - width : 0
                width: Math.min(parent.width * 0.86, bubble.implicitWidth + root.theme.px(20))
                height: bubble.implicitHeight + root.theme.px(14)
                radius: root.theme.radiusSmall
                color: entry.mine ? root.theme.userBg : root.theme.controlSurfaceBg
                border.width: String(entry.modelData.status) === "failed" ? 1 : 0
                border.color: root.theme.danger

                TextEdit {
                    id: bubble

                    x: root.theme.px(10)
                    y: root.theme.px(7)
                    width: Math.min(transcript.width * 0.86 - root.theme.px(20), implicitWidth)
                    readOnly: true
                    selectByMouse: true
                    wrapMode: TextEdit.Wrap
                    text: String(entry.modelData.status) === "pending" ? "…" : String(entry.modelData.text)
                    color: String(entry.modelData.status) === "failed" ? root.theme.danger : root.theme.appText
                    selectionColor: root.theme.messageSelectionBg
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.textCaptionSize
                }
            }
            Text {
                visible: !entry.mine && String(entry.modelData.status) !== "pending"
                width: parent.width
                elide: Text.ElideRight
                text: {
                    var d = entry.details
                    var parts = []
                    parts.push(d.unsaved ? "Draft, unsaved" : "Saved version")
                    if (d.model) parts.push(String(d.model))
                    var usage = d.usage || ({})
                    if (usage.costMicros !== undefined) parts.push(root.money(usage.costMicros))
                    if (d.latencyMs) parts.push((Number(d.latencyMs) / 1000).toFixed(1) + " s")
                    if ((d.tools || []).length > 0) parts.push(d.tools.length + " tool calls")
                    if (d.errorCode) parts.push(String(d.errorCode))
                    return parts.join(" · ")
                }
                color: root.theme.mutedText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.typeMicro
            }
        }

        Text {
            anchors.centerIn: parent
            width: parent.width - root.theme.px(20)
            visible: transcript.count === 0
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            text: "Say something to see how it answers. A few exchanges show the setup works; they can't prove how it holds up over a long conversation."
            color: root.theme.mutedText
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.typeMicro
        }
    }

    Column {
        id: footer

        anchors.bottom: parent.bottom
        anchors.bottomMargin: root.theme.px(10)
        x: root.theme.px(12)
        width: parent.width - root.theme.px(24)
        spacing: root.theme.px(6)

        Row {
            visible: root.needsLimit
            spacing: root.theme.px(6)

            StudioField {
                id: limitField

                theme: root.theme
                width: root.theme.px(70)
                value: "0.50"
            }
            StudioButton {
                theme: root.theme
                tone: "accent"
                label: "Allow up to $" + limitField.text
                tip: "Let tries of this Agent spend up to this much in this session"
                onClicked: {
                    var amount = Number(limitField.text)
                    if (isFinite(amount) && amount > 0) {
                        AgentDraftStore.authorizeTrialSpending(amount)
                    }
                }
            }
        }

        Text {
            width: parent.width
            visible: root.problem.length > 0
            wrapMode: Text.WordWrap
            text: root.problem
            color: root.theme.danger
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.typeMicro
        }

        Row {
            width: parent.width
            spacing: root.theme.px(6)

            Rectangle {
                width: parent.width - sendButton.width - parent.spacing
                height: root.theme.px(28)
                radius: root.theme.radiusSmall
                color: composer.activeFocus ? root.theme.composerCardFocusBg : root.theme.controlSurfaceBg
                border.width: 1
                border.color: composer.activeFocus ? root.theme.accent : root.theme.quietBorder

                TextInput {
                    id: composer

                    anchors.fill: parent
                    anchors.leftMargin: root.theme.px(8)
                    anchors.rightMargin: root.theme.px(8)
                    verticalAlignment: TextInput.AlignVCenter
                    readOnly: root.needsLimit
                    clip: true
                    selectByMouse: true
                    color: root.theme.appText
                    selectionColor: root.theme.messageSelectionBg
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.textCaptionSize
                    Accessible.name: "Message to the Agent"
                    onAccepted: root.send()

                    Text {
                        anchors.fill: parent
                        verticalAlignment: Text.AlignVCenter
                        visible: composer.text.length === 0
                        text: root.needsLimit ? "Set a spending limit to try a paid model" : "Message it…"
                        color: root.theme.composerPlaceholder
                        elide: Text.ElideRight
                        font: composer.font
                    }
                }
            }
            StudioButton {
                id: sendButton

                theme: root.theme
                iconName: "send"
                tone: "accent"
                enabled: !AgentDraftStore.trialBusy && !root.needsLimit
                tip: "Send"
                onClicked: root.send()
            }
        }
    }
}
