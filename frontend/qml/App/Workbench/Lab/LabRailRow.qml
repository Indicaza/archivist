import QtQuick
import "LabFormat.js" as Fmt

// A row of the Lab's rail: a saved experiment or a run, with a status dot
// and one small mark per candidate's verdict.
Item {
    id: row

    required property var theme
    property string title: ""
    property string detail: ""
    property color detailColor: row.theme.mutedText
    property color dotColor: "transparent"
    property bool pulsing: false
    property bool current: false
    property var verdicts: []

    signal activated()

    height: rowColumn.implicitHeight + row.theme.px(12)

    Rectangle {
        anchors.fill: parent
        anchors.leftMargin: row.theme.px(6)
        anchors.rightMargin: row.theme.px(6)
        radius: row.theme.radiusSmall
        color: row.current ? row.theme.activeBg : rowHover.hovered ? row.theme.hoverBg : "transparent"

        Behavior on color { ColorAnimation { duration: row.theme.motionFast } }
    }

    Rectangle {
        id: dot

        visible: row.dotColor.a > 0
        x: row.theme.px(14)
        y: row.theme.px(6) + titleText.height / 2 - height / 2
        width: row.theme.px(6)
        height: width
        radius: width / 2
        color: row.dotColor

        SequentialAnimation on opacity {
            running: row.pulsing
            loops: Animation.Infinite
            alwaysRunToEnd: true
            NumberAnimation { to: 0.35; duration: 700; easing.type: Easing.InOutSine }
            NumberAnimation { to: 1; duration: 700; easing.type: Easing.InOutSine }
        }
    }

    Column {
        id: rowColumn

        x: dot.visible ? row.theme.px(27) : row.theme.px(14)
        y: row.theme.px(6)
        width: row.width - x - row.theme.px(14)
        spacing: row.theme.px(2)

        Text {
            id: titleText

            width: parent.width
            text: row.title
            elide: Text.ElideRight
            color: row.theme.appText
            font.family: row.theme.bodyFontFamily
            font.pixelSize: row.theme.textCaptionSize
            font.weight: row.current ? row.theme.textWeightEmphasis : Font.Normal
        }
        Text {
            width: parent.width
            text: row.detail
            elide: Text.ElideRight
            color: row.detailColor
            font.family: row.theme.bodyFontFamily
            font.pixelSize: row.theme.typeMicro
        }
        // One small mark per candidate: its verdict's shape, in its colour.
        Row {
            visible: row.verdicts.length > 0
            spacing: row.theme.px(6)

            Repeater {
                model: row.verdicts

                delegate: Text {
                    required property var modelData

                    text: Fmt.verdictGlyph(modelData.verdict)
                    color: Fmt.verdictColor(row.theme, modelData.verdict)
                    font.family: row.theme.bodyFontFamily
                    font.pixelSize: row.theme.typeMicro
                    font.weight: Font.DemiBold
                }
            }
        }
    }

    HoverHandler { id: rowHover; cursorShape: Qt.PointingHandCursor }
    TapHandler { onTapped: row.activated() }
}
