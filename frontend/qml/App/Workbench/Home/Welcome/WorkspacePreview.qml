import QtQuick

// A small, honest drawing of a starting view: the panels it arranges, in
// the places they go. `shows` comes from Onboarding.startingViews.
Item {
    id: root

    required property var theme
    property var shows: []
    property string viewId: ""

    readonly property color pane: theme.withAlpha(theme.appText, 0.07)
    readonly property color paneStrong: theme.withAlpha(theme.appText, 0.12)
    readonly property color line: theme.withAlpha(theme.appText, 0.16)

    implicitWidth: 168
    implicitHeight: 96

    component Pane: Rectangle {
        property string label: ""
        radius: 3
        color: root.pane
        border.width: 1
        border.color: root.theme.withAlpha(root.theme.appText, 0.06)

        Text {
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.margins: 4
            text: parent.label
            color: root.theme.withAlpha(root.theme.appText, 0.45)
            font.pixelSize: root.theme.px(8)
            visible: parent.width > 30 && parent.height > 14
        }
    }

    // A chat column: a few message lines, one of them "yours".
    component ChatLines: Column {
        spacing: 4
        Repeater {
            model: [0.8, 0.55, 0.7]
            Rectangle {
                required property real modelData
                required property int index
                x: index === 1 ? parent.width * (1 - modelData) : 0
                width: parent.width * modelData
                height: 4
                radius: 2
                color: index === 1 ? root.theme.withAlpha(root.theme.accent, 0.5) : root.line
            }
        }
    }

    Rectangle {
        anchors.fill: parent
        radius: 5
        color: root.theme.withAlpha(root.theme.appBgDeep, 0.6)
        border.width: 1
        border.color: root.theme.withAlpha(root.theme.appText, 0.08)
    }

    // Chat: just the conversation, centred.
    Item {
        anchors.fill: parent
        anchors.margins: 6
        visible: root.viewId === "chat"

        Pane {
            anchors.horizontalCenter: parent.horizontalCenter
            width: parent.width * 0.62
            height: parent.height
            label: "Chat"

            ChatLines {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 6
                anchors.topMargin: 18
            }
        }
    }

    // Focused: files, chat, preview.
    Row {
        anchors.fill: parent
        anchors.margins: 6
        spacing: 3
        visible: root.viewId === "focused"

        Pane { width: parent.width * 0.22; height: parent.height; label: "Files" }
        Pane {
            width: parent.width * 0.4
            height: parent.height
            label: "Chat"
            ChatLines {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 5
                anchors.topMargin: 18
            }
        }
        Pane { width: parent.width * 0.38 - 6; height: parent.height; label: "Preview"; color: root.paneStrong }
    }

    // Workbench: files, editor over terminal, chat.
    Row {
        anchors.fill: parent
        anchors.margins: 6
        spacing: 3
        visible: root.viewId === "workbench"

        Pane { width: parent.width * 0.18; height: parent.height; label: "Files" }
        Column {
            width: parent.width * 0.52
            height: parent.height
            spacing: 3
            Pane { width: parent.width; height: parent.height * 0.62; label: "Editor"; color: root.paneStrong }
            Pane { width: parent.width; height: parent.height * 0.38 - 3; label: "Terminal" }
        }
        Pane {
            width: parent.width * 0.3 - 6
            height: parent.height
            label: "Chat"
            ChatLines {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 5
                anchors.topMargin: 18
            }
        }
    }

    // Custom: your own arrangement.
    Rectangle {
        anchors.fill: parent
        anchors.margins: 8
        visible: root.viewId === "custom"
        radius: 3
        color: "transparent"
        border.width: 1
        border.color: root.line

        Text {
            anchors.centerIn: parent
            text: "Your layout"
            color: root.theme.withAlpha(root.theme.appText, 0.5)
            font.pixelSize: root.theme.typeMicro
        }
    }
}
