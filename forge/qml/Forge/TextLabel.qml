import QtQuick

// Text in Forge's scale. role: title | heading | body | secondary | caption | mono
Text {
    property string role: "body"
    color: role === "secondary" || role === "caption" ? (role === "caption" ? Theme.textTertiary : Theme.textSecondary) : Theme.text
    font.pixelSize: role === "title" ? Theme.fontXl : role === "heading" ? Theme.fontLg : role === "caption" ? Theme.fontXs
        : role === "mono" ? Theme.fontSm : Theme.fontMd
    font.weight: role === "title" || role === "heading" ? Font.DemiBold : Font.Normal
    font.family: role === "mono" ? Theme.mono : Qt.application.font.family
    font.letterSpacing: role === "caption" ? 0.3 : 0
    elide: Text.ElideRight
    textFormat: Text.PlainText
}
