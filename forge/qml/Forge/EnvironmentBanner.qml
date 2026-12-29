import QtQuick
import QtQuick.Layouts

// What stands between the person and a build: no checkout, missing tools,
// or a nearly full disk.
Panel {
    id: banner
    property var environment: ({})
    signal openSettings()
    readonly property var missing: environment.missingTools || []
    readonly property bool shouldShow: missing.length > 0 || environment.lowDisk === true
    implicitHeight: 48
    color: Theme.warnWash
    border.color: Qt.rgba(0.81, 0.64, 0.33, 0.3)
    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: Theme.s4
        anchors.rightMargin: Theme.s3
        spacing: Theme.s3
        Icon { name: "warning"; size: 16; color: Theme.warn }
        TextLabel {
            Layout.fillWidth: true
            text: banner.missing.length > 0
                ? "Builds need " + banner.missing.join(", ") + " on the PATH. Install " + (banner.missing.length === 1 ? "it" : "them") + ", or set the build environment in Settings."
                : "Less than 5 GB free where Forge keeps its files (" + forge.formatBytes(banner.environment.freeBytes) + "). Builds may fail; Storage can free space."
        }
        FButton { kind: "quiet"; text: banner.missing.length > 0 ? "Settings" : "Storage"; onClicked: banner.missing.length > 0 ? banner.openSettings() : window.go("storage") }
    }
}
