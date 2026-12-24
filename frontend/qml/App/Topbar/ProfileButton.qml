import QtQuick
import QtQuick.Controls
import Archivist.Services 1.0
import "../Hats"

// The person, top right: their portrait (the account picture when signed
// in), with the Hat they are wearing as a small portrait on its upper-right
// edge. The portrait opens the profile menu; the Hat opens the Hat picker.
Item {
    id: root

    required property var theme
    property bool menuOpen: false

    readonly property var account: Account.account || ({})
    readonly property string displayName: String(account.name || (Account.profile || {}).name || "")
    readonly property string pictureUrl: String(account.pictureUrl || "")
    readonly property int avatarSize: theme.topbarAvatarSize
    // Big enough to tell which Hat it is, small enough to stay an accent.
    readonly property int badgeSize: Math.round(avatarSize * 0.6)

    signal menuRequested()
    signal pickerRequested()

    implicitWidth: avatarSize + Math.round(badgeSize * 0.45) + theme.px(4)
    implicitHeight: avatarSize + theme.px(6)
    activeFocusOnTab: true
    Accessible.role: Accessible.Button
    Accessible.name: "Profile" + (displayName.length > 0 ? ": " + displayName : "")
    Keys.onSpacePressed: root.menuRequested()
    Keys.onReturnPressed: root.menuRequested()

    Item {
        id: avatar

        x: root.theme.px(2)
        anchors.verticalCenter: parent.verticalCenter
        width: root.avatarSize
        height: root.avatarSize
        scale: avatarHover.hovered && !root.menuOpen && !badge.hovered ? 1.06 : 1.0

        Behavior on scale {
            enabled: !root.theme.reducedMotion
            SpringAnimation { spring: avatarHover.hovered ? 6 : 3.2; damping: avatarHover.hovered ? 0.5 : 0.34; epsilon: 0.002 }
        }

        // Focus and open state.
        Rectangle {
            anchors.fill: parent
            anchors.margins: -root.theme.px(3)
            radius: width / 2
            color: "transparent"
            border.width: root.activeFocus || root.menuOpen ? 1.5 : 0
            border.color: root.theme.accent
        }

        // No account picture: the decorative portrait Archivist always had.
        Rectangle {
            anchors.fill: parent
            radius: width / 2
            border.width: 1
            border.color: "#3c3656"
            visible: !photo.visible
            gradient: Gradient {
                GradientStop { position: 0.0; color: "#9d8ae8" }
                GradientStop { position: 0.45; color: "#6f70ca" }
                GradientStop { position: 1.0; color: "#2b6f69" }
            }

            Rectangle {
                x: parent.width * 0.21
                y: parent.height * 0.14
                width: parent.width * 0.25
                height: parent.height * 0.18
                radius: height
                color: "#70ffffff"
                rotation: -18
            }
        }

        HatPortrait {
            id: photo

            anchors.fill: parent
            theme: root.theme
            size: root.avatarSize
            name: root.displayName
            image: root.pictureUrl
            visible: hasImage
        }

        HoverHandler {
            id: avatarHover

            cursorShape: Qt.PointingHandCursor
        }
        TapHandler {
            // The Hat on the edge is its own button.
            onTapped: if (!badge.hovered) root.menuRequested()
        }
    }

    HatButton {
        id: badge

        theme: root.theme
        x: avatar.x + avatar.width - Math.round(root.badgeSize * 0.55)
        y: avatar.y - Math.round(root.badgeSize * 0.2)
        size: root.badgeSize
        hat: Hats.activeHat
        outline: root.theme.topbarBg
        attention: Hats.pendingSuggestions > 0
        tipPlacement: "below"
        tipAlign: "end"
        suppressTip: root.menuOpen
        activeFocusOnTab: false
        onClicked: root.pickerRequested()
    }
}
