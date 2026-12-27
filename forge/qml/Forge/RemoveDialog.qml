import QtQuick
import QtQuick.Layouts
import "Format.js" as F

FDialog {
    id: dialog
    property var installation: ({})
    title: "Remove " + (installation.label || "installation") + "?"
    width: 480
    function openFor(i) { installation = i; open() }
    TextLabel {
        Layout.fillWidth: true
        wrapMode: Text.WordWrap
        color: Theme.textSecondary
        text: "Forge deletes this installation's files and its isolated profile" + (installation.profileBytes ? " (" + forge.formatBytes(installation.profileBytes) + ")" : "")
            + ". Your Stable data isn't touched. The source is still in your checkout, so you can build it again."
    }
    footer: [
        FButton { text: "Keep it"; kind: "quiet"; onClicked: dialog.close() },
        FButton { text: "Remove"; kind: "danger"; iconName: "trash"; onClicked: { forge.remove(dialog.installation.id); dialog.close() } }
    ]
}
