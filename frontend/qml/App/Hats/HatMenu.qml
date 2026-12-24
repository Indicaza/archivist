import QtQuick
import QtQuick.Controls
import Archivist.Services 1.0
import "../Icons"

// The profile menu under the portrait at the top right: which Hat is worn,
// the others one click away, and the way into the Hat editor, the person's
// own preferences and what Archivist has learned. Switching changes only
// new conversations; each existing one keeps the Hat it was started in.
Popup {
    id: root

    required property var theme
    // Opens the editor: kind "hat" (hatId, or "" for a new one) or "profile".
    signal editRequested(string kind, string hatId, string section)

    width: theme.px(300)
    padding: theme.px(6)
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    focus: true

    property int highlighted: -1
    readonly property var others: {
        var list = []
        for (var index = 0; index < Hats.hats.length; index += 1) {
            if (String(Hats.hats[index].id) !== Hats.activeHatId) {
                list.push(Hats.hats[index])
            }
        }
        return list
    }
    // Keyboard rows: the other Hats, then the actions.
    readonly property var actions: [
        { id: "edit", icon: "edit", title: "Edit this Hat" },
        { id: "new", icon: "add", title: "New Hat" },
        { id: "profile", icon: "context-memory", title: "About me and what Archivist knows" },
    ]
    readonly property int rowCount: others.length + actions.length

    function activate(index) {
        if (index < 0) {
            return
        }
        if (index < others.length) {
            Hats.setActiveHat(String(others[index].id))
            close()
            return
        }
        var action = actions[index - others.length].id
        close()
        if (action === "edit") {
            editRequested("hat", Hats.activeHatId, Hats.pendingSuggestions > 0 ? "knowledge" : "")
        } else if (action === "new") {
            editRequested("hat", "", "")
        } else {
            editRequested("profile", "", "")
        }
    }

    onOpened: {
        Hats.refresh()
        highlighted = -1
        forceActiveFocus()
    }

    background: Rectangle {
        radius: root.theme.px(12)
        color: root.theme.controlSurfaceBg
        border.width: 1
        border.color: root.theme.panelBorder
    }

    contentItem: FocusScope {
        implicitHeight: column.implicitHeight
        focus: true

        Keys.onDownPressed: root.highlighted = Math.min(root.rowCount - 1, root.highlighted + 1)
        Keys.onUpPressed: root.highlighted = Math.max(0, root.highlighted - 1)
        Keys.onReturnPressed: root.activate(root.highlighted)
        Keys.onEnterPressed: root.activate(root.highlighted)

        Column {
            id: column

            width: parent.width
            spacing: root.theme.px(2)

            // ---- the Hat being worn ----
            Item {
                width: parent.width
                height: root.theme.px(64)

                HatPortrait {
                    id: currentPortrait

                    anchors.left: parent.left
                    anchors.leftMargin: root.theme.px(10)
                    anchors.verticalCenter: parent.verticalCenter
                    theme: root.theme
                    size: root.theme.px(38)
                    name: String(Hats.activeHat.name || "")
                    icon: String(Hats.activeHat.icon || "")
                    colorKey: String(Hats.activeHat.color || "")
                }

                Column {
                    anchors.left: currentPortrait.right
                    anchors.leftMargin: root.theme.px(12)
                    anchors.right: parent.right
                    anchors.rightMargin: root.theme.px(10)
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: root.theme.px(2)

                    Text {
                        text: "Wearing"
                        color: root.theme.mutedText
                        font.family: root.theme.bodyFontFamily
                        font.pixelSize: root.theme.typeEyebrow
                        font.letterSpacing: root.theme.textTrackingCaps
                        font.capitalization: Font.AllUppercase
                    }
                    Text {
                        width: parent.width
                        elide: Text.ElideRight
                        text: String(Hats.activeHat.name || "")
                        color: root.theme.appText
                        font.family: root.theme.bodyFontFamily
                        font.pixelSize: root.theme.typeControl
                        font.weight: root.theme.textWeightEmphasis
                    }
                    Text {
                        width: parent.width
                        visible: text.length > 0
                        elide: Text.ElideRight
                        text: String(Hats.activeHat.description || "")
                        color: root.theme.mutedText
                        font.family: root.theme.bodyFontFamily
                        font.pixelSize: root.theme.typeMicro
                    }
                }
            }

            Rectangle {
                width: parent.width
                height: 1
                color: root.theme.quietBorder
                visible: root.others.length > 0
            }

            // ---- the other Hats ----
            Repeater {
                model: root.others

                delegate: Rectangle {
                    id: hatRow

                    required property var modelData
                    required property int index

                    width: column.width
                    height: root.theme.px(38)
                    radius: root.theme.radiusMedium
                    color: hatHover.hovered || root.highlighted === index ? root.theme.hoverBg : "transparent"

                    Behavior on color { ColorAnimation { duration: root.theme.motionFast } }

                    HatPortrait {
                        id: rowPortrait

                        anchors.left: parent.left
                        anchors.leftMargin: root.theme.px(10)
                        anchors.verticalCenter: parent.verticalCenter
                        theme: root.theme
                        size: root.theme.px(24)
                        name: String(hatRow.modelData.name || "")
                        icon: String(hatRow.modelData.icon || "")
                        colorKey: String(hatRow.modelData.color || "")
                    }
                    Text {
                        anchors.left: rowPortrait.right
                        anchors.leftMargin: root.theme.px(12)
                        anchors.right: parent.right
                        anchors.rightMargin: root.theme.px(10)
                        anchors.verticalCenter: parent.verticalCenter
                        elide: Text.ElideRight
                        text: String(hatRow.modelData.name || "")
                        color: hatHover.hovered || root.highlighted === hatRow.index ? root.theme.appText : root.theme.mutedText
                        font.family: root.theme.bodyFontFamily
                        font.pixelSize: root.theme.textCaptionSize
                    }

                    HoverHandler {
                        id: hatHover

                        cursorShape: Qt.PointingHandCursor
                        onHoveredChanged: if (hovered) root.highlighted = hatRow.index
                    }
                    TapHandler { onTapped: root.activate(hatRow.index) }

                    ToolTip.visible: hatHover.hovered && String(hatRow.modelData.description || "").length > 0
                    ToolTip.delay: 700
                    ToolTip.text: String(hatRow.modelData.description || "")
                }
            }

            Rectangle {
                width: parent.width
                height: 1
                color: root.theme.quietBorder
            }

            // ---- actions ----
            Repeater {
                model: root.actions

                delegate: Rectangle {
                    id: actionRow

                    required property var modelData
                    required property int index
                    readonly property int row: root.others.length + index
                    readonly property bool lit: actionHover.hovered || root.highlighted === row

                    width: column.width
                    height: root.theme.px(34)
                    radius: root.theme.radiusMedium
                    color: lit ? root.theme.hoverBg : "transparent"

                    Behavior on color { ColorAnimation { duration: root.theme.motionFast } }

                    AppIcon {
                        id: actionIcon

                        anchors.left: parent.left
                        anchors.leftMargin: root.theme.px(14)
                        anchors.verticalCenter: parent.verticalCenter
                        name: actionRow.modelData.icon
                        tone: actionRow.lit ? "accent" : "muted"
                        iconSize: 13
                    }
                    Text {
                        anchors.left: actionIcon.right
                        anchors.leftMargin: root.theme.px(14)
                        anchors.right: badge.visible ? badge.left : parent.right
                        anchors.rightMargin: root.theme.px(10)
                        anchors.verticalCenter: parent.verticalCenter
                        elide: Text.ElideRight
                        text: actionRow.modelData.title
                        color: actionRow.lit ? root.theme.appText : root.theme.mutedText
                        font.family: root.theme.bodyFontFamily
                        font.pixelSize: root.theme.textCaptionSize
                    }
                    // Suggestions waiting for review.
                    Rectangle {
                        id: badge

                        visible: actionRow.modelData.id === "edit" && Hats.pendingSuggestions > 0
                        anchors.right: parent.right
                        anchors.rightMargin: root.theme.px(10)
                        anchors.verticalCenter: parent.verticalCenter
                        height: root.theme.px(18)
                        width: Math.max(height, badgeText.implicitWidth + root.theme.px(10))
                        radius: height / 2
                        color: root.theme.accentSoft
                        border.width: 1
                        border.color: Qt.rgba(root.theme.accent.r, root.theme.accent.g, root.theme.accent.b, 0.5)

                        Text {
                            id: badgeText

                            anchors.centerIn: parent
                            text: String(Hats.pendingSuggestions)
                            color: root.theme.accentBright
                            font.family: root.theme.bodyFontFamily
                            font.pixelSize: root.theme.typeMicro
                        }
                        ToolTip.visible: actionHover.hovered && visible
                        ToolTip.delay: 500
                        ToolTip.text: Hats.pendingSuggestions === 1 ? "1 suggestion to review" : Hats.pendingSuggestions + " suggestions to review"
                    }

                    HoverHandler {
                        id: actionHover

                        cursorShape: Qt.PointingHandCursor
                        onHoveredChanged: if (hovered) root.highlighted = actionRow.row
                    }
                    TapHandler { onTapped: root.activate(actionRow.row) }
                }
            }
        }
    }
}
