import QtQuick
import QtQuick.Controls
import Archivist.Services 1.0
import "../Icons"

// The one place to change Hats, opened from the profile menu and from the
// composer (Hats.openPicker). Picking a Hat wears it; from a conversation it
// also becomes that conversation's Hat for its next replies. Each row can be
// edited; "New Hat" and "About you" sit below. Arrow keys and Return work.
Popup {
    id: root

    required property var theme
    // The conversation it was opened from, if any.
    property string chatId: ""
    property int highlighted: -1

    readonly property string currentId: {
        void Hats.revision
        var fromChat = chatId.length > 0 ? Hats.chatHat(chatId) : ""
        return fromChat.length > 0 ? fromChat : Hats.activeHatId
    }
    readonly property var hats: Hats.hats
    readonly property int actionCount: 2
    readonly property int rowCount: hats.length + actionCount

    signal editRequested(string kind, string hatId, string section)

    function openFor(conversationId) {
        chatId = conversationId || ""
        Hats.refresh()
        highlighted = -1
        open()
    }

    function choose(index) {
        if (index < 0) return
        if (index < hats.length) {
            var id = String(hats[index].id)
            if (id !== currentId || (chatId.length > 0 && id !== Hats.activeHatId)) {
                Hats.wearInChat(chatId, id)
            }
            close()
            return
        }
        requestEdit(index === hats.length ? "hat" : "profile", "", "")
    }

    // The editor opens once this has closed, so focus lands in the editor
    // rather than returning to whatever had it before the picker.
    property var pendingEdit: null
    function requestEdit(kind, hatId, section) {
        pendingEdit = { kind: kind, hatId: hatId, section: section }
        close()
    }
    onClosed: {
        if (pendingEdit) {
            var edit = pendingEdit
            pendingEdit = null
            editRequested(edit.kind, edit.hatId, edit.section)
        }
    }

    parent: Overlay.overlay
    z: 900
    width: Math.min(parent ? parent.width - theme.px(48) : 420, theme.px(420))
    height: Math.min(parent ? parent.height - theme.px(80) : 600, body.implicitHeight + theme.px(24))
    x: parent ? Math.round((parent.width - width) / 2) : 0
    y: parent ? Math.round(Math.max(theme.px(40), (parent.height - height) / 2 - theme.px(40))) : 0
    padding: 0
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    enter: Transition {
        ParallelAnimation {
            NumberAnimation { property: "opacity"; from: 0; to: 1; duration: root.theme.reducedMotion ? 0 : root.theme.motionModalLaunch; easing.type: Easing.OutCubic }
            NumberAnimation { property: "scale"; from: root.theme.reducedMotion ? 1 : 0.97; to: 1; duration: root.theme.reducedMotion ? 0 : root.theme.motionModalLaunch; easing.type: Easing.OutCubic }
        }
    }
    exit: Transition {
        NumberAnimation { property: "opacity"; to: 0; duration: root.theme.reducedMotion ? 0 : root.theme.motionModalClose; easing.type: Easing.InCubic }
    }

    Overlay.modal: Rectangle {
        color: "#99090908"
        opacity: root.opacity
    }

    background: Rectangle {
        radius: root.theme.radiusLarge
        color: root.theme.surfaceBg
        border.width: 1
        border.color: root.theme.panelBorder
    }

    contentItem: FocusScope {
        focus: true

        Keys.onDownPressed: root.highlighted = Math.min(root.rowCount - 1, root.highlighted + 1)
        Keys.onUpPressed: root.highlighted = Math.max(0, root.highlighted - 1)
        Keys.onReturnPressed: root.choose(root.highlighted)
        Keys.onEnterPressed: root.choose(root.highlighted)

        Flickable {
            anchors.fill: parent
            contentHeight: body.implicitHeight + root.theme.px(24)
            clip: true
            boundsBehavior: Flickable.StopAtBounds

            Column {
                id: body

                x: root.theme.px(12)
                y: root.theme.px(14)
                width: parent.width - root.theme.px(24)
                spacing: root.theme.px(2)

                Text {
                    leftPadding: root.theme.px(10)
                    bottomPadding: root.theme.px(8)
                    text: root.chatId.length > 0 ? "Wear for this conversation" : "Hats"
                    color: root.theme.appText
                    font.family: root.theme.titleFontFamily
                    font.pixelSize: root.theme.typeTitle
                }

                Repeater {
                    model: root.hats

                    delegate: Rectangle {
                        id: row

                        required property var modelData
                        required property int index
                        readonly property bool current: String(modelData.id) === root.currentId
                        readonly property bool lit: rowHover.hovered || root.highlighted === index

                        width: body.width
                        height: root.theme.px(52)
                        radius: root.theme.radiusSmall + 2
                        color: lit ? root.theme.hoverBg : current ? root.theme.withAlpha(root.theme.accent, 0.08) : "transparent"

                        Behavior on color { ColorAnimation { duration: root.theme.motionFast } }

                        HatPortrait {
                            id: rowPortrait

                            x: root.theme.px(10)
                            anchors.verticalCenter: parent.verticalCenter
                            theme: root.theme
                            size: root.theme.px(32)
                            raised: row.lit
                            name: String(row.modelData.name)
                            icon: String(row.modelData.icon || "")
                            image: String(row.modelData.imageUrl || "")
                            colorKey: String(row.modelData.color || "")
                        }
                        Column {
                            anchors.left: rowPortrait.right
                            anchors.leftMargin: root.theme.px(12)
                            anchors.right: rowEnd.left
                            anchors.rightMargin: root.theme.px(8)
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: root.theme.px(1)

                            Text {
                                width: parent.width
                                elide: Text.ElideRight
                                text: String(row.modelData.name)
                                color: root.theme.appText
                                font.family: root.theme.bodyFontFamily
                                font.pixelSize: root.theme.typeLabel
                                font.weight: row.current ? root.theme.textWeightEmphasis : root.theme.textWeightRegular
                            }
                            Text {
                                width: parent.width
                                visible: text.length > 0
                                elide: Text.ElideRight
                                text: String(row.modelData.description || "")
                                color: root.theme.mutedText
                                font.family: root.theme.bodyFontFamily
                                font.pixelSize: root.theme.typeMicro
                            }
                        }
                        Row {
                            id: rowEnd

                            anchors.right: parent.right
                            anchors.rightMargin: root.theme.px(8)
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: root.theme.px(6)

                            Rectangle {
                                anchors.verticalCenter: parent.verticalCenter
                                visible: row.current && Hats.pendingSuggestions > 0 && String(row.modelData.id) === Hats.activeHatId
                                width: reviewText.implicitWidth + root.theme.px(12)
                                height: root.theme.px(18)
                                radius: height / 2
                                color: root.theme.withAlpha(root.theme.accent, 0.16)

                                Text {
                                    id: reviewText

                                    anchors.centerIn: parent
                                    text: Hats.pendingSuggestions + " to review"
                                    color: root.theme.appText
                                    font.family: root.theme.bodyFontFamily
                                    font.pixelSize: root.theme.typeMicro
                                }
                                HoverHandler { id: reviewHover; cursorShape: Qt.PointingHandCursor }
                                TapHandler {
                                    onTapped: root.requestEdit("hat", String(row.modelData.id), "knowledge")
                                }
                            }
                            // Edit: shown under the pointer, out of the way otherwise.
                            Rectangle {
                                anchors.verticalCenter: parent.verticalCenter
                                width: root.theme.px(26)
                                height: width
                                radius: width / 2
                                opacity: row.lit ? 1 : 0
                                color: editHover.hovered ? root.theme.activeBg : "transparent"
                                Accessible.role: Accessible.Button
                                Accessible.name: "Edit " + String(row.modelData.name)

                                Behavior on opacity { NumberAnimation { duration: root.theme.motionFast } }

                                AppIcon {
                                    anchors.centerIn: parent
                                    name: "edit"
                                    tone: editHover.hovered ? "normal" : "muted"
                                    iconSize: 13
                                }
                                HoverHandler { id: editHover; cursorShape: Qt.PointingHandCursor }
                                TapHandler {
                                    onTapped: root.requestEdit("hat", String(row.modelData.id), "")
                                }
                                ToolTip.visible: editHover.hovered
                                ToolTip.delay: 700
                                ToolTip.text: "Edit"
                            }
                            AppIcon {
                                anchors.verticalCenter: parent.verticalCenter
                                width: root.theme.px(16)
                                name: "check"
                                tone: "accent"
                                iconSize: 13
                                opacity: row.current ? 1 : 0
                            }
                        }

                        HoverHandler {
                            id: rowHover

                            cursorShape: Qt.PointingHandCursor
                        }
                        TapHandler {
                            // Edit and "to review" are their own buttons.
                            onTapped: if (!editHover.hovered && !reviewHover.hovered) root.choose(row.index)
                        }
                    }
                }

                Rectangle {
                    width: body.width
                    height: 1
                    color: root.theme.quietBorder
                    anchors.horizontalCenter: undefined
                }

                Repeater {
                    model: [
                        { icon: "add", title: "New Hat" },
                        { icon: "agent", title: "About you" }
                    ]

                    delegate: Rectangle {
                        id: action

                        required property var modelData
                        required property int index
                        readonly property int row: root.hats.length + index
                        readonly property bool lit: actionHover.hovered || root.highlighted === row

                        width: body.width
                        height: root.theme.px(38)
                        radius: root.theme.radiusSmall + 2
                        color: lit ? root.theme.hoverBg : "transparent"

                        AppIcon {
                            id: actionIcon

                            x: root.theme.px(10) + (root.theme.px(32) - width) / 2
                            anchors.verticalCenter: parent.verticalCenter
                            name: action.modelData.icon
                            tone: action.lit ? "normal" : "muted"
                            iconSize: 14
                        }
                        Text {
                            x: root.theme.px(54)
                            anchors.verticalCenter: parent.verticalCenter
                            text: action.modelData.title
                            color: action.lit ? root.theme.appText : root.theme.mutedText
                            font.family: root.theme.bodyFontFamily
                            font.pixelSize: root.theme.typeLabel
                        }
                        HoverHandler { id: actionHover; cursorShape: Qt.PointingHandCursor }
                        TapHandler { onTapped: root.choose(action.row) }
                    }
                }
            }
        }
    }
}
