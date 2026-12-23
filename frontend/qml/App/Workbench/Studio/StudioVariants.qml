import QtQuick
import Archivist.Services 1.0

// Named alternatives of one text field (an agent's personality, role or
// summary): save what is there under a name, switch between them, see what
// differs, and line them up for a test. Switching never loses text: what was
// there and unsaved is kept as a variant of its own.
Column {
    id: root

    required property var theme
    // Such as "@reviewer.personality".
    property string target: ""
    property string memberId: ""
    property string field: ""
    // The text in the field right now, typed or saved.
    property string currentText: ""

    readonly property var variants: { Studio.revision; return memberId.length > 0 ? Studio.variants(memberId, field) : [] }
    property string opened: ""
    property bool naming: false
    property string problem: ""
    readonly property var openedVariant: {
        for (var index = 0; index < variants.length; index += 1) {
            if (String(variants[index].name) === opened) {
                return variants[index]
            }
        }
        return null
    }

    signal testRequested(string target)

    function run(command) {
        var result = Studio.apply(command)
        root.problem = result.ok === false ? String(result.message || "") : ""
        return result.ok !== false
    }

    spacing: theme.px(6)

    onTargetChanged: {
        opened = ""
        naming = false
        problem = ""
    }

    Flow {
        width: parent.width
        spacing: root.theme.px(5)

        Repeater {
            model: root.variants

            delegate: Rectangle {
                id: chip

                required property var modelData

                readonly property bool isOpen: root.opened === String(modelData.name)

                width: chipRow.implicitWidth + root.theme.px(16)
                height: root.theme.px(22)
                radius: height / 2
                color: isOpen ? root.theme.activeBg : chipArea.containsMouse ? root.theme.hoverBg : "transparent"
                border.width: 1
                border.color: modelData.active === true ? Qt.rgba(root.theme.accent.r, root.theme.accent.g, root.theme.accent.b, 0.7) : root.theme.panelBorder

                Row {
                    id: chipRow

                    anchors.centerIn: parent
                    spacing: root.theme.px(5)

                    Rectangle {
                        visible: chip.modelData.active === true
                        anchors.verticalCenter: parent.verticalCenter
                        width: 5
                        height: 5
                        radius: 2.5
                        color: root.theme.accentBright
                    }
                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        text: String(chip.modelData.name)
                        color: chip.modelData.active === true ? root.theme.appText : root.theme.mutedText
                        font.family: root.theme.bodyFontFamily
                        font.pixelSize: root.theme.typeEyebrow
                    }
                }

                MouseArea {
                    id: chipArea

                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        root.naming = false
                        root.opened = chip.isOpen ? "" : String(chip.modelData.name)
                    }
                }
            }
        }

        StudioButton {
            theme: root.theme
            height: root.theme.px(22)
            iconName: "add"
            label: root.variants.length === 0 ? "Save as a variant" : "Save"
            tip: "Keep this text under a name"
            visible: !root.naming
            onClicked: {
                root.opened = ""
                root.naming = true
                nameField.forceFocus()
            }
        }

        StudioButton {
            theme: root.theme
            height: root.theme.px(22)
            iconName: "play"
            label: "Test"
            tip: "Run the same task against each variant"
            visible: root.variants.length >= 2 && !root.naming
            onClicked: root.testRequested(root.target)
        }
    }

    // Naming a new variant.
    Row {
        visible: root.naming
        width: parent.width
        spacing: root.theme.px(6)

        StudioField {
            id: nameField

            theme: root.theme
            width: parent.width - saveButton.width - cancelButton.width - parent.spacing * 2
            placeholder: "Name this variant, such as concise"
            onCommitted: function(text) {
                if (root.naming && text.trim().length > 0
                        && root.run({ op: "variant.save", target: root.target, name: text.trim(), value: root.currentText })) {
                    root.naming = false
                    nameField.value = "x"
                    nameField.value = ""
                }
            }
        }
        StudioButton {
            id: saveButton

            theme: root.theme
            height: root.theme.px(28)
            tone: "accent"
            label: "Save"
            onClicked: nameField.commit()
        }
        StudioButton {
            id: cancelButton

            theme: root.theme
            height: root.theme.px(28)
            label: "Cancel"
            onClicked: root.naming = false
        }
    }

    // One variant, opened: what differs from the field, and what to do.
    Rectangle {
        visible: root.openedVariant !== null
        width: parent.width
        height: visible ? openedColumn.implicitHeight + root.theme.px(16) : 0
        radius: root.theme.radiusSmall
        color: root.theme.workspaceBgDeep
        border.width: 1
        border.color: root.theme.quietBorder

        Column {
            id: openedColumn

            x: root.theme.px(8)
            y: root.theme.px(8)
            width: parent.width - root.theme.px(16)
            spacing: root.theme.px(6)

            readonly property var lines: root.openedVariant === null ? []
                : Studio.compareTexts(root.currentText, String(root.openedVariant.value || ""))
            readonly property bool same: root.openedVariant !== null && String(root.openedVariant.value || "") === root.currentText

            Text {
                width: parent.width
                text: openedColumn.same ? "This is the text in use." : "Against the text in use:"
                color: root.theme.mutedText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.typeMicro
            }

            Column {
                width: parent.width
                visible: !openedColumn.same

                Repeater {
                    model: openedColumn.lines.slice(0, 40)

                    delegate: Rectangle {
                        required property var modelData

                        width: openedColumn.width
                        height: lineText.implicitHeight + 2
                        color: modelData.kind === "added" ? Qt.rgba(root.theme.success.r, root.theme.success.g, root.theme.success.b, 0.14)
                            : modelData.kind === "removed" ? Qt.rgba(root.theme.danger.r, root.theme.danger.g, root.theme.danger.b, 0.13)
                            : "transparent"

                        Text {
                            x: 4
                            width: 10
                            text: parent.modelData.kind === "added" ? "+" : parent.modelData.kind === "removed" ? "−" : ""
                            color: parent.modelData.kind === "added" ? root.theme.success : root.theme.danger
                            font.family: root.theme.monospaceFontFamily
                            font.pixelSize: root.theme.typeEyebrow
                        }
                        Text {
                            id: lineText

                            x: 16
                            y: 1
                            width: parent.width - 20
                            text: String(parent.modelData.text)
                            wrapMode: Text.Wrap
                            color: parent.modelData.kind === "same" ? Qt.rgba(root.theme.mutedText.r, root.theme.mutedText.g, root.theme.mutedText.b, 0.8) : root.theme.appText
                            font.family: root.theme.bodyFontFamily
                            font.pixelSize: root.theme.typeEyebrow
                        }
                    }
                }
            }

            Row {
                spacing: root.theme.px(6)

                StudioButton {
                    theme: root.theme
                    tone: "accent"
                    label: "Use this"
                    tip: "Switch the field to this variant; unsaved text is kept as its own variant"
                    enabled: !openedColumn.same
                    onClicked: root.run({ op: "variant.use", target: root.target, name: root.opened })
                }
                StudioButton {
                    theme: root.theme
                    label: "Update from field"
                    tip: "Replace this variant with the text in the field"
                    enabled: !openedColumn.same
                    onClicked: root.run({ op: "variant.save", target: root.target, name: root.opened, value: root.currentText })
                }
                StudioButton {
                    theme: root.theme
                    tone: "danger"
                    iconName: "trash"
                    tip: "Remove this variant"
                    onClicked: {
                        if (root.run({ op: "variant.remove", target: root.target, name: root.opened })) {
                            root.opened = ""
                        }
                    }
                }
            }
        }
    }

    Text {
        visible: root.problem.length > 0
        width: parent.width
        wrapMode: Text.WordWrap
        text: root.problem
        color: root.theme.danger
        font.family: root.theme.bodyFontFamily
        font.pixelSize: root.theme.typeMicro
    }
}
