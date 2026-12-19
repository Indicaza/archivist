import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// The frame Archivist's own dialogs share (Settings, Help): the modal
// launch and close motion of the Agent editor, a dimmed backdrop, a header
// with an eyebrow, a title and a close button, and a body below. Esc,
// clicking outside and the close button all close it.
//
//     AppDialog {
//         theme: theme
//         eyebrow: "Settings"
//         title: "AI Providers"
//         SomePage { anchors.fill: parent }
//     }
Popup {
    id: root

    required property var theme
    property string eyebrow: ""
    property string title: ""
    property string subtitle: ""
    property int preferredWidth: 760
    property int preferredHeight: 600
    // Items that sit at the right of the header, before the close button.
    property alias headerActions: actionsRow.data
    default property alias body: bodyItem.data

    parent: Overlay.overlay
    x: parent ? Math.round((parent.width - width) / 2) : 0
    y: parent ? Math.round((parent.height - height) / 2) : 0
    // Sizes are at 100% interface size; the dialog grows with its text
    // (Theme.px) and never past the window.
    width: Math.min(theme.px(preferredWidth), parent ? parent.width - 48 : theme.px(preferredWidth))
    height: Math.min(theme.px(preferredHeight), parent ? parent.height - 48 : theme.px(preferredHeight))
    modal: true
    focus: true
    padding: 0
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    enter: Transition {
        ParallelAnimation {
            NumberAnimation { property: "opacity"; from: 0.0; to: 1.0; duration: root.theme.reducedMotion ? 0 : root.theme.motionModalLaunch; easing.type: Easing.OutCubic }

            SequentialAnimation {
                NumberAnimation { property: "scale"; from: root.theme.reducedMotion ? 1.0 : 0.94; to: root.theme.reducedMotion ? 1.0 : root.theme.modalOvershootScale; duration: root.theme.reducedMotion ? 0 : root.theme.motionModalLaunch; easing.type: Easing.OutCubic }
                NumberAnimation { property: "scale"; to: 1.0; duration: root.theme.reducedMotion ? 0 : root.theme.motionModalSettle; easing.type: Easing.OutQuad }
            }
        }
    }

    exit: Transition {
        ParallelAnimation {
            NumberAnimation { property: "opacity"; from: 1.0; to: 0.0; duration: root.theme.reducedMotion ? 0 : root.theme.motionModalClose; easing.type: Easing.InCubic }
            NumberAnimation { property: "scale"; from: 1.0; to: root.theme.reducedMotion ? 1.0 : 0.96; duration: root.theme.reducedMotion ? 0 : root.theme.motionModalClose; easing.type: Easing.InCubic }
        }
    }

    Overlay.modal: Rectangle {
        color: "#aa090908"
        opacity: root.opacity
    }

    background: Rectangle {
        color: root.theme.surfaceBg
        border.width: 1
        border.color: root.theme.panelBorder
        radius: root.theme.radiusPanel
    }

    contentItem: ColumnLayout {
        spacing: 0

        // Header.
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: headerColumn.implicitHeight + 32

            ColumnLayout {
                id: headerColumn

                anchors.left: parent.left
                anchors.right: actionsRow.left
                anchors.leftMargin: 24
                anchors.rightMargin: 12
                anchors.verticalCenter: parent.verticalCenter
                spacing: 3

                Text {
                    Layout.fillWidth: true
                    visible: root.eyebrow.length > 0
                    text: root.eyebrow.toUpperCase()
                    color: root.theme.accentBright
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeEyebrow
                    font.weight: Font.Bold
                    font.letterSpacing: 0.8
                }

                Text {
                    Layout.fillWidth: true
                    text: root.title
                    color: root.theme.appText
                    font.family: root.theme.titleFontFamily
                    font.pixelSize: root.theme.typeTitle
                    font.weight: Font.DemiBold
                    elide: Text.ElideRight
                    Accessible.role: Accessible.Heading
                }

                Text {
                    Layout.fillWidth: true
                    visible: root.subtitle.length > 0
                    text: root.subtitle
                    color: root.theme.mutedText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.textCaptionSize
                    wrapMode: Text.Wrap
                }
            }

            Row {
                id: actionsRow

                anchors.right: closeButton.left
                anchors.rightMargin: 6
                anchors.verticalCenter: parent.verticalCenter
                spacing: 6
            }

            Button {
                id: closeButton

                anchors.right: parent.right
                anchors.rightMargin: 14
                anchors.top: parent.top
                anchors.topMargin: 14
                width: 30
                height: 30
                padding: 0
                hoverEnabled: true
                focusPolicy: Qt.TabFocus
                text: "×"
                Accessible.name: "Close"
                ToolTip.visible: hovered
                ToolTip.delay: 500
                ToolTip.text: "Close (Esc)"
                onClicked: root.close()

                contentItem: Text {
                    text: closeButton.text
                    color: closeButton.hovered ? root.theme.appText : root.theme.mutedText
                    font.pixelSize: root.theme.typeTitle
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }

                background: Rectangle {
                    radius: root.theme.radiusSmall
                    color: closeButton.down ? root.theme.activeBg : closeButton.hovered ? root.theme.hoverBg : "transparent"
                    border.width: closeButton.visualFocus ? 1 : 0
                    border.color: root.theme.accent
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 1
            color: root.theme.quietBorder
        }

        Item {
            id: bodyItem

            Layout.fillWidth: true
            Layout.fillHeight: true
        }
    }
}
