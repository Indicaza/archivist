import QtQuick
import QtQuick.Layouts

// One group of settings in a dialog: a quiet card with a title, an
// optional one-line description and its controls below.
Rectangle {
    id: root

    required property var theme
    property string title: ""
    property string description: ""
    // No card: the controls sit directly in a compact host (the Agent editor).
    property bool flat: false
    default property alias content: contentColumn.data

    Layout.fillWidth: true
    implicitHeight: column.implicitHeight + (flat ? 0 : 32)
    color: flat ? "transparent" : theme.controlSurfaceBg
    border.width: flat ? 0 : 1
    border.color: theme.quietBorder
    radius: theme.radiusMedium

    ColumnLayout {
        id: column

        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: root.flat ? 0 : 16
        spacing: 10

        ColumnLayout {
            Layout.fillWidth: true
            visible: root.title.length > 0 || root.description.length > 0
            spacing: 3

            Text {
                Layout.fillWidth: true
                visible: root.title.length > 0
                text: root.title
                color: root.theme.appText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.typeControl
                font.weight: root.theme.textWeightEmphasis
                Accessible.role: Accessible.Heading
            }

            Text {
                Layout.fillWidth: true
                visible: root.description.length > 0
                text: root.description
                color: root.theme.mutedText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.textCaptionSize
                lineHeight: 1.15
                wrapMode: Text.Wrap
            }
        }

        ColumnLayout {
            id: contentColumn

            Layout.fillWidth: true
            spacing: 10
        }
    }
}
