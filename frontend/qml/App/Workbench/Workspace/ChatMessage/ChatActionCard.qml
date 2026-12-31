import QtQuick
import QtQuick.Controls
import "../../../Icons"

// One organizing change the assistant proposed (ChatActions): what it
// would do, and Apply / Dismiss while it waits. Nothing changes until the
// person applies it; afterwards the card says what happened.
Rectangle {
    id: root

    required property var theme
    required property var action
    property bool busy: false
    property bool reviewReady: true

    signal applyRequested(string actionId)
    signal declineRequested(string actionId)

    readonly property string actionId: String(action.id || "")
    readonly property string kind: String(action.action || "")
    readonly property string status: String(action.status || "pending")
    readonly property bool pending: status === "pending"
    readonly property string iconName: kind === "create_project" ? "collection"
        : kind === "start_chat" ? "chat"
        : kind === "link_library" || kind === "unlink_library" ? "library"
        : "arrow-right"
    readonly property string outcome: status === "applied" ? "Applied"
        : status === "declined" ? "Dismissed"
        : status === "stale" ? "Nothing changed: " + String((action.result || {}).error || "it no longer applies.")
        : status === "failed" ? "Couldn't apply"
        : ""

    implicitHeight: Math.max(48, details.implicitHeight + 20)
    radius: 10
    color: root.theme.withAlpha(root.theme.appText, root.pending ? 0.045 : 0.025)
    border.width: 1
    border.color: root.pending ? root.theme.panelBorder : root.theme.quietBorder

    AppIcon {
        id: icon

        anchors.left: parent.left
        anchors.leftMargin: 14
        anchors.verticalCenter: parent.verticalCenter
        name: root.iconName
        tone: root.pending ? "accent" : root.status === "applied" ? "success" : "muted"
        iconSize: 15
    }

    Column {
        id: details

        anchors.left: icon.right
        anchors.leftMargin: 10
        anchors.right: root.pending ? buttons.left : parent.right
        anchors.rightMargin: root.pending ? 10 : 14
        anchors.verticalCenter: parent.verticalCenter
        spacing: 2

        Text {
            width: parent.width
            text: String(root.action.summary || "")
            wrapMode: Text.Wrap
            maximumLineCount: 3
            elide: Text.ElideRight
            color: root.pending || root.status === "applied" ? root.theme.appText : root.theme.mutedText
            font.family: root.theme.chatFontFamily
            font.pixelSize: root.theme.textCaptionSize + 1
        }

        Text {
            width: parent.width
            visible: text.length > 0
            text: root.pending ? "Proposed · nothing changes until you apply it" : root.outcome
            elide: Text.ElideRight
            color: root.status === "stale" ? root.theme.warning : root.theme.mutedText
            font.family: root.theme.chatFontFamily
            font.pixelSize: root.theme.textMetadataSize
        }
    }

    Row {
        id: buttons

        anchors.right: parent.right
        anchors.rightMargin: 10
        anchors.verticalCenter: parent.verticalCenter
        spacing: 6
        visible: root.pending

        Button {
            id: dismissButton

            width: 76
            height: 28
            text: "Dismiss"
            enabled: !root.busy
            hoverEnabled: true
            padding: 0
            onClicked: root.declineRequested(root.actionId)
            contentItem: Text {
                text: parent.text
                color: parent.hovered ? root.theme.appText : root.theme.mutedText
                font.family: root.theme.chatFontFamily
                font.pixelSize: root.theme.textCaptionSize
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
            }
            background: Rectangle {
                radius: 7
                color: parent.hovered && parent.enabled ? root.theme.hoverBg : "transparent"
            }
        }

        Button {
            id: applyButton

            width: 72
            height: 28
            text: "Apply"
            enabled: !root.busy && root.reviewReady
            hoverEnabled: true
            padding: 0
            Accessible.name: "Apply: " + String(root.action.summary || "")
            onClicked: root.applyRequested(root.actionId)
            contentItem: Text {
                text: parent.text
                color: root.theme.appText
                opacity: parent.enabled ? 1 : 0.45
                font.family: root.theme.chatFontFamily
                font.pixelSize: root.theme.textCaptionSize
                font.weight: Font.DemiBold
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
            }
            background: Rectangle {
                radius: 7
                color: parent.hovered && parent.enabled ? root.theme.withAlpha(root.theme.accent, 0.32) : root.theme.withAlpha(root.theme.accent, 0.2)
                border.width: 1
                border.color: root.theme.withAlpha(root.theme.accent, 0.5)
            }
        }
    }
}
