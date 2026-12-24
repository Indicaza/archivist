import QtQuick
import QtQuick.Controls
import Archivist.Services 1.0
import "../Icons"
import "../Hats"

// The profile menu, under the portrait top right: who is signed in, the Hat
// being worn (opens the Hat picker), what Archivist knows about you, and
// settings. Room for more personal things later. Arrow keys and Return work.
Popup {
    id: root

    required property var theme

    readonly property var account: Account.account || ({})
    readonly property bool signedIn: String(account.email || "").length > 0
    readonly property string displayName: String(account.name || (Account.profile || {}).name || "You")
    readonly property var rows: [
        { id: "hat", icon: "hat", title: "Hat" },
        { id: "about", icon: "agent", title: "About you" },
        { id: "settings", icon: "settings", title: "Settings" },
        { id: "account", icon: "lock", title: signedIn ? "Account" : "Sign in" }
    ]
    property int highlighted: -1

    signal hatsRequested()
    signal aboutRequested()
    signal settingsRequested(string section)

    function activate(index) {
        if (index < 0 || index >= rows.length) return
        chosen = rows[index].id
        close()
    }
    // Acted on once closed, so the next dialog keeps keyboard focus.
    property string chosen: ""
    onClosed: {
        var id = chosen
        chosen = ""
        if (id === "hat") hatsRequested()
        else if (id === "about") aboutRequested()
        else if (id === "settings") settingsRequested("appearance")
        else if (id === "account") settingsRequested("account")
    }

    width: theme.px(264)
    padding: theme.px(6)
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    onOpened: {
        Hats.refresh()
        highlighted = -1
    }

    enter: Transition {
        ParallelAnimation {
            NumberAnimation { property: "opacity"; from: 0; to: 1; duration: root.theme.reducedMotion ? 0 : 140; easing.type: Easing.OutCubic }
            NumberAnimation { property: "y"; from: root.y - root.theme.px(4); to: root.y; duration: root.theme.reducedMotion ? 0 : 160; easing.type: Easing.OutCubic }
        }
    }
    exit: Transition {
        NumberAnimation { property: "opacity"; to: 0; duration: root.theme.reducedMotion ? 0 : 90 }
    }

    background: Rectangle {
        radius: root.theme.px(12)
        color: root.theme.controlSurfaceBg
        border.width: 1
        border.color: root.theme.panelBorder
    }

    contentItem: FocusScope {
        implicitHeight: column.implicitHeight
        focus: true

        Keys.onDownPressed: root.highlighted = Math.min(root.rows.length - 1, root.highlighted + 1)
        Keys.onUpPressed: root.highlighted = Math.max(0, root.highlighted - 1)
        Keys.onReturnPressed: root.activate(root.highlighted)
        Keys.onEnterPressed: root.activate(root.highlighted)

        Column {
            id: column

            width: parent.width
            spacing: root.theme.px(2)

            Column {
                width: parent.width
                leftPadding: root.theme.px(10)
                rightPadding: root.theme.px(10)
                topPadding: root.theme.px(8)
                bottomPadding: root.theme.px(10)
                spacing: root.theme.px(1)

                Text {
                    width: parent.width - root.theme.px(20)
                    elide: Text.ElideRight
                    text: root.displayName
                    color: root.theme.appText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeLabel
                    font.weight: root.theme.textWeightEmphasis
                }
                Text {
                    width: parent.width - root.theme.px(20)
                    elide: Text.ElideRight
                    text: root.signedIn ? String(root.account.email) : "Not signed in"
                    color: root.theme.mutedText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeMicro
                }
            }

            Rectangle {
                width: parent.width
                height: 1
                color: root.theme.quietBorder
            }

            Repeater {
                model: root.rows

                delegate: Rectangle {
                    id: row

                    required property var modelData
                    required property int index
                    readonly property bool lit: rowHover.hovered || root.highlighted === index
                    readonly property bool hatRow: modelData.id === "hat"

                    width: column.width
                    height: root.theme.px(hatRow ? 40 : 34)
                    radius: root.theme.radiusSmall + 2
                    color: lit ? root.theme.hoverBg : "transparent"

                    Behavior on color { ColorAnimation { duration: root.theme.motionFast } }

                    AppIcon {
                        id: rowIcon

                        x: root.theme.px(10)
                        anchors.verticalCenter: parent.verticalCenter
                        name: row.modelData.icon
                        tone: row.lit ? "normal" : "muted"
                        iconSize: 14
                    }
                    Text {
                        anchors.left: rowIcon.right
                        anchors.leftMargin: root.theme.px(10)
                        anchors.verticalCenter: parent.verticalCenter
                        text: row.modelData.title
                        color: row.lit ? root.theme.appText : root.theme.withAlpha(root.theme.appText, 0.85)
                        font.family: root.theme.bodyFontFamily
                        font.pixelSize: root.theme.typeLabel
                    }
                    // The Hat row shows the Hat being worn.
                    Row {
                        visible: row.hatRow
                        anchors.right: parent.right
                        anchors.rightMargin: root.theme.px(8)
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: root.theme.px(8)

                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            width: Math.min(implicitWidth, root.theme.px(120))
                            elide: Text.ElideRight
                            text: String(Hats.activeHat.name || "")
                            color: root.theme.mutedText
                            font.family: root.theme.bodyFontFamily
                            font.pixelSize: root.theme.typeMicro
                        }
                        HatPortrait {
                            anchors.verticalCenter: parent.verticalCenter
                            theme: root.theme
                            size: root.theme.px(22)
                            raised: row.lit
                            name: String(Hats.activeHat.name || "")
                            icon: String(Hats.activeHat.icon || "")
                            image: String(Hats.activeHat.imageUrl || "")
                            colorKey: String(Hats.activeHat.color || "")
                        }
                    }

                    HoverHandler { id: rowHover; cursorShape: Qt.PointingHandCursor }
                    TapHandler { onTapped: root.activate(row.index) }
                }
            }
        }
    }
}
