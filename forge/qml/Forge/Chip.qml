import QtQuick

// A compact label: channel, status or a fact. `tone` picks the colour.
Rectangle {
    id: chip
    property string text
    property string tone: "neutral" // neutral | copper | good | warn | bad | info
    property string iconName
    property bool outline: false

    readonly property color ink: tone === "copper" ? Theme.ember : tone === "good" ? Theme.good : tone === "warn" ? Theme.warn
        : tone === "bad" ? Theme.bad : tone === "info" ? Theme.info : Theme.textSecondary
    readonly property color wash: tone === "copper" ? Theme.copperWash : tone === "good" ? Theme.goodWash : tone === "warn" ? Theme.warnWash
        : tone === "bad" ? Theme.badWash : tone === "info" ? Theme.infoWash : Qt.rgba(1, 1, 1, 0.05)

    implicitHeight: 20
    implicitWidth: content.implicitWidth + 14
    radius: 10
    color: outline ? "transparent" : wash
    border.width: outline ? 1 : 0
    border.color: Qt.rgba(ink.r, ink.g, ink.b, 0.35)

    Row {
        id: content
        anchors.centerIn: parent
        spacing: 4
        Icon {
            visible: chip.iconName.length > 0
            name: chip.iconName
            size: 11
            weight: 2
            color: chip.ink
            anchors.verticalCenter: parent.verticalCenter
        }
        Text {
            text: chip.text
            color: chip.ink
            font.pixelSize: Theme.fontXs
            font.weight: Font.DemiBold
            font.letterSpacing: 0.2
            anchors.verticalCenter: parent.verticalCenter
        }
    }
}
