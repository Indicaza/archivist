import QtQuick
import QtQuick.Controls
import "../../Icons"

// A labelled dropdown. `options` is a list of { id, label, group? }; rows
// with the same group sit under one heading.
Column {
    id: root

    required property var theme
    property string label: ""
    property var options: []
    property string current: ""
    // Shown in the closed field; the current option's label when empty.
    property string display: ""
    // The current choice's group, shown muted at the right of the field.
    property string detail: ""
    property string emptyText: "Nothing to choose from"
    readonly property int currentIndex: {
        for (var index = 0; index < options.length; index += 1) {
            if (String(options[index].id) === current) {
                return index
            }
        }
        return -1
    }

    signal chosen(string id)
    signal aboutToOpen()

    function open() {
        aboutToOpen()
        list.currentIndex = root.currentIndex
        menu.open()
        list.positionViewAtIndex(Math.max(0, root.currentIndex), ListView.Center)
    }

    function pick(index) {
        if (index < 0 || index >= options.length) {
            return
        }
        var id = String(options[index].id)
        menu.close()
        if (id !== current) {
            root.chosen(id)
        }
    }

    spacing: theme.px(4)

    Text {
        visible: root.label.length > 0
        text: root.label
        color: root.theme.mutedText
        font.family: root.theme.bodyFontFamily
        font.pixelSize: root.theme.typeEyebrow
        font.letterSpacing: root.theme.textTrackingCaps
        font.capitalization: Font.AllUppercase
    }

    Rectangle {
        id: field

        width: parent.width
        height: root.theme.px(28)
        radius: root.theme.radiusSmall
        color: root.theme.controlSurfaceBg
        border.width: 1
        border.color: activeFocus || menu.visible ? root.theme.accent : area.containsMouse ? root.theme.panelBorder : root.theme.quietBorder
        activeFocusOnTab: true
        Accessible.role: Accessible.ComboBox
        Accessible.name: root.label + " " + value.text
        Keys.onSpacePressed: root.open()
        Keys.onReturnPressed: root.open()
        Keys.onDownPressed: root.open()

        Behavior on border.color { ColorAnimation { duration: root.theme.motionFast } }

        Text {
            id: value

            anchors.left: parent.left
            anchors.leftMargin: root.theme.px(8)
            anchors.right: group.left
            anchors.rightMargin: root.theme.px(8)
            anchors.verticalCenter: parent.verticalCenter
            elide: Text.ElideRight
            text: root.display.length > 0 ? root.display : root.currentIndex >= 0 ? String(root.options[root.currentIndex].label) : "Choose"
            color: root.theme.appText
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.textCaptionSize
        }
        Text {
            id: group

            anchors.right: arrow.left
            anchors.rightMargin: root.theme.px(6)
            anchors.verticalCenter: parent.verticalCenter
            text: root.detail
            color: root.theme.mutedText
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.typeEyebrow
        }
        AppIcon {
            id: arrow

            anchors.right: parent.right
            anchors.rightMargin: root.theme.px(7)
            anchors.verticalCenter: parent.verticalCenter
            name: "chevron-down"
            tone: "muted"
            iconSize: 12
        }

        MouseArea {
            id: area

            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: menu.visible ? menu.close() : root.open()
        }

        Popup {
            id: menu

            y: field.height + root.theme.px(4)
            width: field.width
            height: Math.min(root.theme.px(300), Math.max(root.theme.px(36), list.contentHeight + padding * 2))
            padding: root.theme.px(4)
            margins: root.theme.px(8)
            closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent
            onOpened: list.forceActiveFocus()

            enter: Transition { NumberAnimation { property: "opacity"; from: 0; to: 1; duration: root.theme.motionFast } }
            exit: Transition { NumberAnimation { property: "opacity"; from: 1; to: 0; duration: root.theme.motionFast } }

            background: Rectangle {
                radius: root.theme.radiusMedium
                color: root.theme.surfaceBg
                border.width: 1
                border.color: root.theme.panelBorder
            }

            contentItem: ListView {
                id: list

                clip: true
                model: root.options
                boundsBehavior: Flickable.StopAtBounds
                keyNavigationEnabled: true
                Keys.onReturnPressed: root.pick(currentIndex)
                Keys.onSpacePressed: root.pick(currentIndex)
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                delegate: Item {
                    id: option

                    required property var modelData
                    required property int index

                    readonly property string heading: String(modelData.group || "")
                    readonly property bool headed: heading.length > 0
                        && (index === 0 || String(root.options[index - 1].group || "") !== heading)
                    readonly property bool isCurrent: String(modelData.id) === root.current

                    width: ListView.view.width
                    height: root.theme.px(26) + (headed ? root.theme.px(24) : 0)

                    Text {
                        visible: option.headed
                        x: root.theme.px(8)
                        height: root.theme.px(24)
                        verticalAlignment: Text.AlignVCenter
                        text: option.heading
                        color: root.theme.mutedText
                        font.family: root.theme.bodyFontFamily
                        font.pixelSize: root.theme.typeMicro
                        font.weight: root.theme.textWeightEmphasis
                    }
                    Rectangle {
                        anchors.bottom: parent.bottom
                        width: parent.width
                        height: root.theme.px(26)
                        radius: root.theme.radiusSmall
                        color: optionArea.containsMouse || (option.ListView.isCurrentItem && list.activeFocus) ? root.theme.hoverBg : "transparent"

                        Text {
                            anchors.left: parent.left
                            anchors.leftMargin: root.theme.px(8)
                            anchors.right: tick.left
                            anchors.verticalCenter: parent.verticalCenter
                            elide: Text.ElideRight
                            text: String(option.modelData.label)
                            color: root.theme.appText
                            font.family: root.theme.bodyFontFamily
                            font.pixelSize: root.theme.textCaptionSize
                            font.weight: option.isCurrent ? root.theme.textWeightEmphasis : root.theme.textWeightRegular
                        }
                        Rectangle {
                            id: tick

                            anchors.right: parent.right
                            anchors.rightMargin: root.theme.px(10)
                            anchors.verticalCenter: parent.verticalCenter
                            visible: option.isCurrent
                            width: 6
                            height: 6
                            radius: 3
                            color: root.theme.accentBright
                        }
                        MouseArea {
                            id: optionArea

                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: root.pick(option.index)
                        }
                    }
                }

                Text {
                    anchors.centerIn: parent
                    visible: root.options.length === 0
                    text: root.emptyText
                    color: root.theme.mutedText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.textCaptionSize
                }
            }
        }
    }
}
