import QtQuick

// A heading on the Agent editor's page: a title and one line on what goes
// there, in the page's quieter type.
Column {
    id: root

    required property var theme
    property string title: ""
    property string hint: ""

    spacing: theme.px(3)

    Text {
        width: parent.width
        text: root.title
        color: root.theme.appText
        font.family: root.theme.titleFontFamily
        font.pixelSize: root.theme.typeTitle - root.theme.px(3)
    }
    Text {
        width: parent.width
        visible: root.hint.length > 0
        text: root.hint
        wrapMode: Text.WordWrap
        color: root.theme.mutedText
        font.family: root.theme.bodyFontFamily
        font.pixelSize: root.theme.typeLabel
    }
}
