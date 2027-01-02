import QtQuick
import QtQuick.Controls
import "../../Icons"

// One source above a composer's text: a file staged for the next message,
// or the Library the conversation reads. A quiet pill with an icon, a name,
// an optional detail (the file's size) and a remove button.
FocusScope {
    id: root

    required property var theme
    property string iconName: "file-text"
    property string label: ""
    property string detail: ""
    property string toolTipText: ""
    property string removeLabel: "Remove"
    property bool removable: true
    // A note rather than a source (why a file wasn't added): warning tone.
    property bool warning: false
    // An offer rather than a source ("Read rpg"): quieter, and a click
    // takes it (activated); remove dismisses it.
    property bool suggestion: false

    signal removeRequested()
    signal activated()

    implicitHeight: 26
    implicitWidth: Math.min(260, row.implicitWidth + 18)
    activeFocusOnTab: true
    Accessible.role: suggestion ? Accessible.Button : Accessible.StaticText
    Accessible.name: label + (detail.length > 0 ? ", " + detail : "")

    Keys.onDeletePressed: if (root.removable) root.removeRequested()
    Keys.onPressed: function(event) {
        if (event.key === Qt.Key_Backspace && root.removable) {
            root.removeRequested()
            event.accepted = true
        }
    }

    HoverHandler {
        id: hover
        cursorShape: root.suggestion ? Qt.PointingHandCursor : Qt.ArrowCursor
    }

    TapHandler {
        enabled: root.suggestion
        onTapped: root.activated()
    }
    Keys.onReturnPressed: if (root.suggestion) root.activated()
    Keys.onSpacePressed: if (root.suggestion) root.activated()

    ToolTip.visible: hover.hovered && !removeButton.hovered && toolTipText.length > 0
    ToolTip.delay: 650
    ToolTip.text: toolTipText

    Rectangle {
        anchors.fill: parent
        radius: 8
        color: root.warning
            ? root.theme.withAlpha(root.theme.danger, 0.1)
            : hover.hovered ? root.theme.hoverBg : root.suggestion ? "transparent" : root.theme.withAlpha(root.theme.appText, 0.045)
        border.width: 1
        border.color: root.activeFocus
            ? root.theme.withAlpha(root.theme.accent, 0.6)
            : root.warning
                ? root.theme.withAlpha(root.theme.danger, 0.32)
                : hover.hovered ? root.theme.panelBorder : root.theme.quietBorder

        Behavior on color {
            enabled: !root.theme.reducedMotion
            ColorAnimation { duration: root.theme.motionHover }
        }
    }

    Row {
        id: row

        x: 8
        anchors.verticalCenter: parent.verticalCenter
        spacing: 6

        AppIcon {
            anchors.verticalCenter: parent.verticalCenter
            name: root.warning ? "warning" : root.iconName
            tone: root.warning ? "danger" : "muted"
            iconSize: 13
        }

        Text {
            anchors.verticalCenter: parent.verticalCenter
            width: Math.min(implicitWidth, 170)
            text: root.label
            elide: Text.ElideMiddle
            color: root.suggestion && !hover.hovered ? root.theme.mutedText : root.theme.appText
            font.family: root.theme.chatFontFamily
            font.pixelSize: root.theme.textCaptionSize
        }

        Text {
            anchors.verticalCenter: parent.verticalCenter
            visible: root.detail.length > 0
            text: root.detail
            color: root.theme.mutedText
            font.family: root.theme.chatFontFamily
            font.pixelSize: root.theme.textCaptionSize - 1
        }

        Item {
            id: removeButton

            readonly property bool hovered: removeHover.hovered

            anchors.verticalCenter: parent.verticalCenter
            visible: root.removable
            width: 16
            height: 16

            Rectangle {
                anchors.fill: parent
                radius: 8
                color: removeHover.hovered ? root.theme.activeBg : "transparent"
            }

            AppIcon {
                anchors.centerIn: parent
                name: "close"
                tone: removeHover.hovered ? "normal" : "muted"
                iconSize: 10
            }

            HoverHandler {
                id: removeHover
                cursorShape: Qt.PointingHandCursor
            }

            TapHandler {
                onTapped: root.removeRequested()
            }

            Accessible.role: Accessible.Button
            Accessible.name: root.removeLabel + " " + root.label
            ToolTip.visible: removeHover.hovered
            ToolTip.delay: 650
            ToolTip.text: root.removeLabel
        }
    }
}
