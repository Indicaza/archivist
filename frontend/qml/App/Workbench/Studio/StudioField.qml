import QtQuick
import QtQuick.Controls

// A labelled field that commits when you leave it (or press Return on a
// single line), and only when the text really changed. While it has focus
// the draft never overwrites what is being typed.
Column {
    id: root

    required property var theme
    property string label: ""
    property string hint: ""
    property string value: ""
    property string placeholder: ""
    property bool multiline: false
    property bool monospace: false
    property bool readOnly: false
    property int minLines: 3
    property int maxLines: 14
    // Type for the text itself; the Agent editor's page uses larger type.
    property int textSize: theme.textCaptionSize
    property string textFamily: monospace ? theme.monospaceFontFamily : theme.bodyFontFamily
    property int textWeight: Font.Normal
    // No box until it is hovered or focused, for text that reads as a page.
    property bool quiet: false
    // Marks the field as wrong (a short reason under it).
    property string problem: ""
    // Extra controls on the label's line (variants, for instance).
    property alias accessory: accessoryHolder.data
    readonly property alias editing: input.activeFocus
    readonly property alias text: input.text

    signal committed(string text)
    signal focused()

    function commit() {
        if (!readOnly && input.text !== value) {
            committed(input.text)
        }
    }

    function forceFocus() {
        input.forceActiveFocus()
    }

    // Replaces what is typed (clearing a field after it was used).
    function setText(text) {
        input.text = text
    }

    spacing: theme.px(4)

    onValueChanged: {
        if (!input.activeFocus && input.text !== value) {
            input.text = value
        }
    }
    Component.onCompleted: input.text = value

    Item {
        width: parent.width
        height: Math.max(labelText.implicitHeight, accessoryHolder.childrenRect.height)
        visible: root.label.length > 0

        Text {
            id: labelText

            anchors.verticalCenter: parent.verticalCenter
            text: root.label
            color: root.theme.mutedText
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.typeEyebrow
            font.letterSpacing: root.theme.textTrackingCaps
            font.capitalization: Font.AllUppercase
        }
        Row {
            id: accessoryHolder

            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            spacing: root.theme.px(4)
        }
    }

    Rectangle {
        id: box

        width: parent.width
        height: root.multiline
            // The text's own height up to maxLines: counting lines times the
            // font's height cut the last line of a long text.
            ? Math.min(root.maxLines * metrics.lineSpacing, Math.max(root.minLines * metrics.lineSpacing, input.implicitHeight)) + root.theme.px(14)
            : Math.max(root.theme.px(28), metrics.height + root.theme.px(12))
        radius: root.theme.radiusSmall
        color: root.readOnly ? "transparent"
            : input.activeFocus ? root.theme.composerCardFocusBg
            : root.quiet ? (hover.hovered ? Qt.rgba(root.theme.controlSurfaceBg.r, root.theme.controlSurfaceBg.g, root.theme.controlSurfaceBg.b, 0.6) : "transparent")
            : root.theme.controlSurfaceBg
        border.width: 1
        border.color: root.problem.length > 0 ? root.theme.danger
            : input.activeFocus ? root.theme.accent
            : hover.hovered && !root.readOnly ? root.theme.panelBorder
            : root.quiet ? "transparent" : root.theme.quietBorder

        Behavior on color { ColorAnimation { duration: root.theme.motionFast } }

        Behavior on border.color { ColorAnimation { duration: root.theme.motionFast } }

        HoverHandler { id: hover }

        // A click in the empty lines below a short text still edits it.
        TapHandler {
            enabled: root.multiline && !root.readOnly
            onTapped: input.forceActiveFocus()
        }

        FontMetrics {
            id: metrics

            font: input.font
        }

        Flickable {
            id: flick

            anchors.fill: parent
            anchors.margins: root.theme.px(7)
            anchors.topMargin: root.multiline ? root.theme.px(7) : 0
            anchors.bottomMargin: root.multiline ? root.theme.px(7) : 0
            clip: true
            contentWidth: width
            contentHeight: input.implicitHeight
            interactive: root.multiline && contentHeight > height
            boundsBehavior: Flickable.StopAtBounds

            function follow(cursor) {
                if (cursor.y < contentY) {
                    contentY = cursor.y
                } else if (cursor.y + cursor.height > contentY + height) {
                    contentY = cursor.y + cursor.height - height
                }
            }

            TextEdit {
                id: input

                width: flick.width
                // Multiline: its own height, never the box's. The box's
                // height follows lineCount, so binding to it was a loop.
                height: root.multiline ? implicitHeight : flick.height
                verticalAlignment: root.multiline ? TextEdit.AlignTop : TextEdit.AlignVCenter
                wrapMode: root.multiline ? TextEdit.Wrap : TextEdit.NoWrap
                readOnly: root.readOnly
                selectByMouse: true
                color: root.readOnly ? root.theme.mutedText : root.theme.appText
                selectionColor: root.theme.messageSelectionBg
                selectedTextColor: root.theme.messageSelectionText
                font.family: root.textFamily
                font.pixelSize: root.textSize
                font.weight: root.textWeight
                activeFocusOnTab: true
                clip: !root.multiline

                onCursorRectangleChanged: flick.follow(cursorRectangle)
                onActiveFocusChanged: {
                    if (activeFocus) {
                        root.focused()
                    } else {
                        root.commit()
                    }
                }
                Keys.onPressed: function(event) {
                    if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter)
                            && (!root.multiline || (event.modifiers & (Qt.ControlModifier | Qt.MetaModifier)))) {
                        root.commit()
                        event.accepted = true
                    } else if (event.key === Qt.Key_Escape) {
                        input.text = root.value
                        input.focus = false
                        event.accepted = true
                    }
                }

                Text {
                    visible: input.text.length === 0 && root.placeholder.length > 0
                    width: parent.width
                    height: root.multiline ? implicitHeight : parent.height
                    verticalAlignment: Text.AlignVCenter
                    text: root.placeholder
                    color: root.theme.composerPlaceholder
                    elide: Text.ElideRight
                    font: input.font
                }
            }
        }
    }

    Text {
        visible: text.length > 0
        width: parent.width
        wrapMode: Text.WordWrap
        text: root.problem.length > 0 ? root.problem : root.hint
        color: root.problem.length > 0 ? root.theme.danger : Qt.rgba(root.theme.mutedText.r, root.theme.mutedText.g, root.theme.mutedText.b, 0.8)
        font.family: root.theme.bodyFontFamily
        font.pixelSize: root.theme.typeMicro
    }
}
