import QtQuick
import QtQuick.Controls

// A row of choices where exactly one is current. `options` is a list of
// { id, label, tip?, color? }.
Rectangle {
    id: root

    required property var theme
    property var options: []
    property string current: ""
    property bool fill: true

    signal chosen(string id)

    implicitHeight: theme.px(28)
    implicitWidth: fill ? theme.px(240) : row.implicitWidth + 4
    height: implicitHeight
    radius: theme.radiusSmall
    color: theme.workspaceBgDeep
    border.width: 1
    border.color: theme.quietBorder

    Row {
        id: row

        x: 2
        y: 2
        height: parent.height - 4

        Repeater {
            model: root.options

            delegate: Rectangle {
                id: cell

                required property var modelData
                required property int index

                readonly property bool isCurrent: String(modelData.id) === root.current

                width: root.fill ? (root.width - 4) / Math.max(1, root.options.length) : cellText.implicitWidth + root.theme.px(20)
                height: row.height
                radius: root.theme.radiusSmall - 1
                color: isCurrent ? root.theme.hoverBg : "transparent"
                border.width: isCurrent ? 1 : 0
                border.color: root.theme.panelBorder
                activeFocusOnTab: true
                Accessible.role: Accessible.RadioButton
                Accessible.name: String(modelData.label)
                Accessible.checked: isCurrent
                Keys.onSpacePressed: root.chosen(String(modelData.id))

                Behavior on color { ColorAnimation { duration: root.theme.motionFast } }

                Row {
                    anchors.centerIn: parent
                    spacing: root.theme.px(5)

                    Rectangle {
                        visible: cell.modelData.color !== undefined
                        anchors.verticalCenter: parent.verticalCenter
                        width: 6
                        height: 6
                        radius: 3
                        color: cell.modelData.color !== undefined ? cell.modelData.color : "transparent"
                        opacity: cell.isCurrent ? 1 : 0.55
                    }
                    Text {
                        id: cellText

                        anchors.verticalCenter: parent.verticalCenter
                        text: String(cell.modelData.label)
                        color: cell.isCurrent ? root.theme.appText : cellArea.containsMouse ? root.theme.appText : root.theme.mutedText
                        font.family: root.theme.bodyFontFamily
                        font.pixelSize: root.theme.textCaptionSize
                        font.weight: cell.isCurrent ? root.theme.textWeightEmphasis : root.theme.textWeightRegular
                    }
                }

                MouseArea {
                    id: cellArea

                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.chosen(String(cell.modelData.id))

                    ToolTip.visible: containsMouse && String(cell.modelData.tip || "").length > 0
                    ToolTip.delay: 600
                    ToolTip.text: String(cell.modelData.tip || "")
                }
            }
        }
    }
}
