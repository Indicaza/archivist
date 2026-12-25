import QtQuick
import QtQuick.Layouts
import QtQuick.Controls

// A single-line field in the Settings style (as in AI Providers).
TextField {
    id: field

    required property var theme

    Layout.preferredHeight: 34
    placeholderTextColor: theme.composerPlaceholder
    color: theme.appText
    font.pixelSize: theme.typeLabel
    leftPadding: 12
    rightPadding: 12
    selectByMouse: true

    background: Rectangle {
        color: field.activeFocus ? "#211f1b" : field.theme.surfaceBg
        border.width: 1
        border.color: field.activeFocus ? "#5a4d8c" : field.theme.panelBorder
        radius: field.theme.radiusSmall
    }
}
