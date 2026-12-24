import QtQuick

// A small uppercase section label, as the Studio's.
Text {
    required property var theme

    color: theme.mutedText
    font.family: theme.bodyFontFamily
    font.pixelSize: theme.typeEyebrow
    font.letterSpacing: theme.textTrackingCaps
    font.capitalization: Font.AllUppercase
    bottomPadding: theme.px(4)
}
