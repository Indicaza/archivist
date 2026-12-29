import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "Format.js" as F

// Installations as compact rows. Grouped by channel when asked. Arrow keys
// move the selection.
ListView {
    id: list
    property bool grouped: false
    property string emptyText: "Nothing here yet."
    clip: true
    spacing: 2
    focus: true
    // The selection lives in the store. The list follows it, and only arrow
    // keys or clicks change it: a list that is filled or refreshed never
    // moves the selection by itself.
    keyNavigationEnabled: false
    boundsBehavior: Flickable.StopAtBounds
    readonly property int selectedIndex: {
        for (let i = 0; i < count; ++i) if (model[i] && model[i].id === forge.selectedId) return i
        return -1
    }
    function follow() { if (currentIndex !== selectedIndex) currentIndex = selectedIndex }
    onSelectedIndexChanged: follow()
    onCountChanged: follow()
    Component.onCompleted: follow()
    function step(delta) {
        const next = Math.max(0, Math.min(count - 1, (selectedIndex < 0 ? 0 : selectedIndex + delta)))
        if (model[next]) forge.selectedId = model[next].id
    }
    Keys.onUpPressed: step(-1)
    Keys.onDownPressed: step(1)

    delegate: Column {
        id: entry
        required property var modelData
        required property int index
        readonly property bool startsGroup: list.grouped && (index === 0 || list.model[index - 1].channel !== modelData.channel)
        width: ListView.view.width
        Item {
            visible: entry.startsGroup
            width: parent.width
            height: entry.startsGroup ? (entry.index === 0 ? 26 : 36) : 0
            SectionLabel {
                anchors { left: parent.left; leftMargin: 12; bottom: parent.bottom; bottomMargin: 6 }
                text: Theme.channelName(entry.modelData.channel)
                color: entry.modelData.channel === "stable" ? Theme.copper : Theme.textTertiary
            }
        }
        InstallationRow {
            width: parent.width
            installation: entry.modelData
            selected: entry.modelData.id === forge.selectedId
            onClicked: { forge.selectedId = entry.modelData.id; list.forceActiveFocus() }
        }
    }

    TextLabel {
        anchors.centerIn: parent
        width: parent.width - 40
        visible: list.count === 0
        role: "secondary"
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.WordWrap
        text: list.emptyText
    }

    ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded; width: 6 }
}
