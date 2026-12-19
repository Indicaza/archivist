import QtQuick
import Archivist.Services 1.0

// Marks its parent as a control that lessons can point at:
//
//     Button {
//         TutorialTarget { targetId: "dock.split" }
//     }
//
// Only the parent's geometry is used, to place the highlight. Nothing
// reads its text, so a highlighted key field stays private. Several
// controls may share an id (one per panel); the overlay picks the first
// one on screen. scripts/check-tutorials.mjs checks that every target a
// lesson names is declared somewhere like this.
Item {
    id: root

    property string targetId: ""

    // Registered as (id, item), so a change of either re-registers.
    property string registeredId: ""
    property Item registeredItem: null
    property bool ready: false

    visible: false
    width: 0
    height: 0

    function sync() {
        const item = root.parent
        if (root.registeredId === root.targetId && root.registeredItem === item) {
            return
        }
        if (root.registeredId.length > 0 && root.registeredItem) {
            Tutorials.unregisterTarget(root.registeredId, root.registeredItem)
        }
        root.registeredId = root.targetId
        root.registeredItem = item
        if (root.targetId.length > 0 && item) {
            Tutorials.registerTarget(root.targetId, item)
        }
    }

    onTargetIdChanged: if (ready) sync()
    onParentChanged: if (ready) sync()

    Component.onCompleted: {
        ready = true
        sync()
    }

    Component.onDestruction: {
        if (root.registeredId.length > 0 && root.registeredItem) {
            Tutorials.unregisterTarget(root.registeredId, root.registeredItem)
        }
    }
}
