import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../Dock"

// The sidebar's small modal: a question, a line of detail, an optional name
// field, and Cancel beside one action. Styled like the workspace's
// unsaved-changes dialog. Enter confirms, Esc cancels.
Dialog {
    id: root

    required property var theme
    property string heading: ""
    property string detail: ""
    property string confirmText: "OK"
    property bool destructive: false
    // Shows a name field (rename); `text` is what was typed.
    property bool asksForName: false
    property alias text: nameField.text

    signal confirmed(string text)

    function confirm() {
        if (asksForName && nameField.text.trim().length === 0) {
            return
        }
        root.confirmed(nameField.text.trim())
        root.close()
    }

    parent: Overlay.overlay
    anchors.centerIn: parent
    modal: true
    focus: true
    width: Math.min(400, (parent ? parent.width : 400) - 48)
    padding: 20
    topPadding: 18
    bottomPadding: 16
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    onOpened: {
        if (asksForName) {
            nameField.forceActiveFocus()
            nameField.selectAll()
        } else {
            confirmButton.forceActiveFocus()
        }
    }

    enter: Transition {
        enabled: !root.theme.reducedMotion
        NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 140; easing.type: Easing.OutCubic }
        NumberAnimation { property: "scale"; from: 0.96; to: 1; duration: 180; easing.type: Easing.OutBack }
    }
    exit: Transition {
        enabled: !root.theme.reducedMotion
        NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 100 }
    }

    Overlay.modal: Rectangle {
        color: "#80000000"
    }

    background: Rectangle {
        color: root.theme.controlSurfaceBg
        radius: 10
        border.width: 1
        border.color: root.theme.panelBorder
    }

    contentItem: ColumnLayout {
        spacing: 8

        Text {
            Layout.fillWidth: true
            text: root.heading
            color: root.theme.appText
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.textControlSize + 1
            font.weight: Font.DemiBold
            wrapMode: Text.Wrap
        }

        Text {
            Layout.fillWidth: true
            visible: text.length > 0
            text: root.detail
            textFormat: Text.PlainText
            color: root.theme.mutedText
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.textCaptionSize
            wrapMode: Text.Wrap
            maximumLineCount: 3
            elide: Text.ElideRight
        }

        TextField {
            id: nameField

            Layout.fillWidth: true
            Layout.topMargin: 4
            visible: root.asksForName
            color: root.theme.appText
            selectionColor: root.theme.messageSelectionBg
            selectedTextColor: root.theme.messageSelectionText
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.textControlSize
            leftPadding: 10
            rightPadding: 10
            Accessible.name: root.heading
            onAccepted: root.confirm()
            background: Rectangle {
                implicitHeight: 32
                radius: 7
                color: root.theme.surfaceBg
                border.width: 1
                border.color: nameField.activeFocus ? root.theme.withAlpha(root.theme.accent, 0.7) : root.theme.panelBorder
            }
        }

        Item { Layout.preferredHeight: 6 }

        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            Item { Layout.fillWidth: true }

            DockDialogButton {
                theme: root.theme
                text: "Cancel"
                onClicked: root.close()
            }

            DockDialogButton {
                id: confirmButton

                theme: root.theme
                primary: !root.destructive
                destructive: root.destructive
                text: root.confirmText
                enabled: !root.asksForName || nameField.text.trim().length > 0
                Keys.onReturnPressed: root.confirm()
                Keys.onEnterPressed: root.confirm()
                onClicked: root.confirm()
            }
        }
    }
}
