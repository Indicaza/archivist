import QtQuick

// One thing an agent may or may not have: a title, a line about it, and a
// switch. The whole row is the target.
Item {
    id: root

    required property var theme
    property string title: ""
    property string summary: ""
    property bool checked: false
    property bool locked: false

    signal toggled(bool checked)

    implicitHeight: Math.max(theme.px(34), texts.implicitHeight + theme.px(12))
    height: implicitHeight
    activeFocusOnTab: !locked
    Accessible.role: Accessible.CheckBox
    Accessible.name: title
    Accessible.checked: checked
    Keys.onSpacePressed: {
        if (!locked) {
            root.toggled(!root.checked)
        }
    }

    Rectangle {
        anchors.fill: parent
        radius: root.theme.radiusSmall
        color: area.containsMouse && !root.locked ? root.theme.hoverBg : "transparent"
        border.width: root.activeFocus ? 1 : 0
        border.color: root.theme.accent
    }

    Column {
        id: texts

        anchors.left: parent.left
        anchors.leftMargin: root.theme.px(8)
        anchors.right: knob.left
        anchors.rightMargin: root.theme.px(10)
        anchors.verticalCenter: parent.verticalCenter
        spacing: 1

        Text {
            width: parent.width
            text: root.title
            color: root.checked ? root.theme.appText : root.theme.mutedText
            elide: Text.ElideRight
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.textCaptionSize
        }
        Text {
            visible: root.summary.length > 0
            width: parent.width
            text: root.summary
            color: Qt.rgba(root.theme.mutedText.r, root.theme.mutedText.g, root.theme.mutedText.b, 0.75)
            wrapMode: Text.WordWrap
            maximumLineCount: 2
            elide: Text.ElideRight
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.typeMicro
        }
    }

    Rectangle {
        id: knob

        anchors.right: parent.right
        anchors.rightMargin: root.theme.px(8)
        anchors.verticalCenter: parent.verticalCenter
        width: root.theme.px(26)
        height: root.theme.px(15)
        radius: height / 2
        opacity: root.locked ? 0.5 : 1
        color: root.checked ? Qt.rgba(root.theme.accent.r, root.theme.accent.g, root.theme.accent.b, 0.75) : root.theme.controlSurfaceBg
        border.width: 1
        border.color: root.checked ? root.theme.accent : root.theme.panelBorder

        Behavior on color { ColorAnimation { duration: root.theme.motionFast } }

        Rectangle {
            y: 2
            x: root.checked ? parent.width - width - 2 : 2
            width: parent.height - 4
            height: width
            radius: width / 2
            color: root.checked ? "#f3efe8" : root.theme.mutedText

            Behavior on x { NumberAnimation { duration: root.theme.motionFast; easing.type: Easing.OutCubic } }
        }
    }

    MouseArea {
        id: area

        anchors.fill: parent
        hoverEnabled: true
        cursorShape: root.locked ? Qt.ArrowCursor : Qt.PointingHandCursor
        onClicked: {
            if (!root.locked) {
                root.toggled(!root.checked)
            }
        }
    }
}
