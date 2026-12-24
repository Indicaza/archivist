import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import Archivist.Services 1.0
import "../../Icons"

// The same draft as text. Typing here edits the draft the canvas and the
// inspector show, a moment after you stop, and only when the text is a
// valid definition: text that doesn't parse never replaces the last good
// draft, and never changes what a run would use. Changes made anywhere else
// arrive here unless you are in the middle of typing.
Item {
    id: root

    required property var theme

    // True while the editor holds text the draft hasn't taken.
    property bool pending: false
    // The draft's revision the text was taken at. Text typed over an older
    // revision never replaces a newer draft unasked (STALE_YAML).
    property int base: -1
    // The draft's YAML when the text was taken: a change elsewhere is a
    // conflict only when the definition moved, never for the layout alone.
    property string taken: ""
    property bool applying: false
    property bool conflict: false
    readonly property var error: Studio.yamlError
    readonly property bool hasError: error.message !== undefined && String(error.message).length > 0
    property string notice: ""

    function push() {
        applyTimer.stop()
        if (!Studio.open || !root.pending) {
            return
        }
        apply(root.base)
    }

    function apply(revision) {
        root.applying = true
        var result = Studio.applyYaml(editor.text, revision)
        root.applying = false
        if (result.ok === false && String(result.code) === "STALE_YAML") {
            root.conflict = true
            return
        }
        if (result.ok !== false) {
            root.pending = false
            root.conflict = false
            root.base = Studio.revision
            root.taken = Studio.yaml
        }
    }

    // Takes the draft's text, keeping the caret where it was.
    function pull() {
        root.base = Studio.revision
        root.taken = Studio.yaml
        root.conflict = false
        if (editor.text === Studio.yaml) {
            return
        }
        var at = editor.cursorPosition
        editor.loading = true
        editor.text = Studio.yaml
        editor.loading = false
        editor.cursorPosition = Math.min(at, editor.length)
    }

    function say(text) {
        root.notice = text
        noticeTimer.restart()
    }

    Timer {
        id: applyTimer

        interval: 650
        onTriggered: root.push()
    }

    Timer {
        id: noticeTimer

        interval: 5000
        onTriggered: root.notice = ""
    }

    Connections {
        target: Studio

        function onDocumentChanged() {
            if (root.applying) {
                return
            }
            // Someone else changed the draft. Untouched text follows it;
            // typed text is kept, and applying it asks which one wins.
            if (!root.pending) {
                root.pull()
            } else if (Studio.yaml !== root.taken) {
                applyTimer.stop()
                root.conflict = true
            }
        }
        function onDraftChanged() {
            root.pending = false
            root.pull()
        }
    }

    Component.onCompleted: pull()

    Rectangle {
        anchors.fill: parent
        color: root.theme.workspaceBgDeep
    }

    // ---- bar -------------------------------------------------------------
    Item {
        id: bar

        width: parent.width
        height: root.theme.px(34)

        Row {
            anchors.left: parent.left
            anchors.leftMargin: root.theme.px(10)
            anchors.verticalCenter: parent.verticalCenter
            spacing: root.theme.px(7)

            Rectangle {
                anchors.verticalCenter: parent.verticalCenter
                width: 7
                height: 7
                radius: 3.5
                color: !Studio.open ? root.theme.mutedText : root.hasError ? root.theme.danger : root.pending ? root.theme.warning : root.theme.success
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: !Studio.open ? "No draft open"
                    : root.notice.length > 0 ? root.notice
                    : root.conflict ? "Changed elsewhere. Your text is kept."
                    : root.hasError ? "Line " + root.error.line + ": not applied"
                    : root.pending ? "Typing…"
                    : "In step with the draft"
                color: root.hasError ? root.theme.danger : root.theme.mutedText
                width: Math.min(implicitWidth, Math.max(0, bar.width - barActions.width - root.theme.px(40)))
                elide: Text.ElideRight
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.typeEyebrow
            }
        }

        Row {
            id: barActions

            anchors.right: parent.right
            anchors.rightMargin: root.theme.px(8)
            anchors.verticalCenter: parent.verticalCenter
            spacing: root.theme.px(4)

            StudioButton {
                theme: root.theme
                visible: root.conflict
                tone: "accent"
                label: "Apply mine"
                tip: "Replace the newer draft with this text (undoable)"
                onClicked: root.apply(Studio.revision)
            }
            StudioButton {
                theme: root.theme
                visible: root.hasError || root.pending
                label: root.conflict ? "Use the draft's" : "Revert"
                tip: "Throw away this text and show the draft again"
                onClicked: {
                    applyTimer.stop()
                    root.pending = false
                    Studio.applyYaml(Studio.yaml)
                    root.pull()
                }
            }
            StudioButton {
                theme: root.theme
                // The choice comes first while a change elsewhere waits.
                visible: !root.conflict
                enabled: Studio.open
                label: "Import"
                tip: "Open a Studio or harness YAML file as this draft (undoable)"
                onClicked: importDialog.open()
            }
            StudioButton {
                theme: root.theme
                visible: !root.conflict
                enabled: Studio.open
                label: "Export"
                tip: "Write this draft to a YAML file. Keys and credentials are never part of it."
                onClicked: exportDialog.ask("yaml")
            }
            StudioButton {
                theme: root.theme
                visible: !root.conflict
                enabled: Studio.open && Studio.executable
                label: "Export runnable"
                tip: "Write the files the command-line runner uses, personalities included"
                onClicked: exportDialog.ask("harness")
            }
        }

        Rectangle {
            anchors.bottom: parent.bottom
            width: parent.width
            height: 1
            color: root.theme.quietBorder
        }
    }

    // ---- text ------------------------------------------------------------
    Flickable {
        id: flick

        anchors.top: bar.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: errorBar.top
        clip: true
        contentWidth: width
        contentHeight: editor.implicitHeight + root.theme.px(20)
        boundsBehavior: Flickable.StopAtBounds

        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

        function follow(cursor) {
            var top = cursor.y + root.theme.px(10)
            if (top < contentY) {
                contentY = Math.max(0, top - root.theme.px(10))
            } else if (top + cursor.height > contentY + height) {
                contentY = top + cursor.height - height + root.theme.px(10)
            }
        }

        // The line the parser stopped on.
        Rectangle {
            visible: root.hasError && Number(root.error.line) > 0
            x: 0
            y: root.theme.px(10) + (Number(root.error.line) - 1) * metrics.lineSpacing
            width: flick.width
            height: metrics.lineSpacing
            color: Qt.rgba(root.theme.danger.r, root.theme.danger.g, root.theme.danger.b, 0.16)

            Rectangle {
                width: 2
                height: parent.height
                color: root.theme.danger
            }
        }

        FontMetrics {
            id: metrics

            font: editor.font
        }

        // Line numbers.
        Column {
            id: gutter

            x: 0
            y: root.theme.px(10)
            width: root.theme.px(38)

            Repeater {
                model: Math.min(editor.lineCount, 2000)

                delegate: Text {
                    required property int index

                    width: gutter.width - root.theme.px(8)
                    height: metrics.lineSpacing
                    horizontalAlignment: Text.AlignRight
                    verticalAlignment: Text.AlignVCenter
                    text: index + 1
                    color: root.hasError && Number(root.error.line) === index + 1 ? root.theme.danger
                        : Qt.rgba(root.theme.mutedText.r, root.theme.mutedText.g, root.theme.mutedText.b, 0.45)
                    font.family: root.theme.monospaceFontFamily
                    font.pixelSize: root.theme.typeMicro
                }
            }
        }

        TextEdit {
            id: editor

            property bool loading: false

            x: gutter.width + root.theme.px(4)
            y: root.theme.px(10)
            width: flick.width - x - root.theme.px(12)
            readOnly: !Studio.open
            wrapMode: TextEdit.NoWrap
            selectByMouse: true
            tabStopDistance: metrics.averageCharacterWidth * 2
            color: root.theme.codeThemeText
            selectionColor: root.theme.messageSelectionBg
            selectedTextColor: root.theme.messageSelectionText
            font.family: root.theme.monospaceFontFamily
            font.pixelSize: root.theme.textCaptionSize
            activeFocusOnTab: true

            onTextChanged: {
                if (!loading && Studio.open) {
                    root.pending = text !== Studio.yaml
                    if (root.pending && !root.conflict) {
                        applyTimer.restart()
                    }
                }
            }
            onCursorRectangleChanged: flick.follow(cursorRectangle)
            onActiveFocusChanged: {
                if (!activeFocus) {
                    root.push()
                }
            }
            Keys.onPressed: function(event) {
                var command = (event.modifiers & (Qt.ControlModifier | Qt.MetaModifier)) !== 0
                if (event.key === Qt.Key_Tab) {
                    // YAML indents with spaces.
                    editor.insert(editor.cursorPosition, "  ")
                    event.accepted = true
                } else if (command && (event.key === Qt.Key_S || event.key === Qt.Key_Return)) {
                    root.push()
                    event.accepted = true
                }
            }
        }
    }

    // ---- what is wrong ---------------------------------------------------
    Rectangle {
        id: errorBar

        anchors.bottom: parent.bottom
        width: parent.width
        height: root.hasError ? errorText.implicitHeight + root.theme.px(14) : 0
        visible: root.hasError
        color: Qt.rgba(0.16, 0.09, 0.085, 1)

        Rectangle {
            width: parent.width
            height: 1
            color: Qt.rgba(root.theme.danger.r, root.theme.danger.g, root.theme.danger.b, 0.5)
        }
        AppIcon {
            x: root.theme.px(10)
            y: root.theme.px(8)
            name: "warning"
            tone: "danger"
            iconSize: 13
        }
        Text {
            id: errorText

            x: root.theme.px(30)
            y: root.theme.px(7)
            width: parent.width - x - root.theme.px(10)
            wrapMode: Text.WordWrap
            text: root.hasError ? "Line " + root.error.line + (Number(root.error.column) > 0 ? ", column " + root.error.column : "") + ". " + String(root.error.message) : ""
            color: "#e8c1bc"
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.textCaptionSize

            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.PointingHandCursor
                onClicked: {
                    var lines = editor.text.split("\n")
                    var position = 0
                    for (var index = 0; index < Number(root.error.line) - 1 && index < lines.length; index += 1) {
                        position += lines[index].length + 1
                    }
                    editor.cursorPosition = Math.min(editor.length, position + Math.max(0, Number(root.error.column) - 1))
                    editor.forceActiveFocus()
                }
            }
        }
    }

    FileDialog {
        id: importDialog

        title: "Import a definition"
        fileMode: FileDialog.OpenFile
        nameFilters: ["YAML (*.yaml *.yml)", "All files (*)"]
        onAccepted: {
            var result = Studio.importFrom(String(selectedFile))
            root.say(result.ok === false ? String(result.message || "That file could not be imported.") : "Imported. Undo brings the old draft back.")
            if (result.ok !== false) {
                root.pending = false
                root.pull()
            }
        }
    }

    FileDialog {
        id: exportDialog

        property string format: "yaml"

        title: format === "harness" ? "Export the harness" : "Export the definition"
        fileMode: FileDialog.SaveFile
        defaultSuffix: format === "harness" ? "json" : "yaml"
        nameFilters: format === "harness" ? ["Harness (*.json)"] : ["YAML (*.yaml *.yml)"]

        function ask(kind) {
            format = kind
            var suggested = Studio.suggestedExportFile(kind)
            if (suggested.file !== undefined) {
                selectedFile = suggested.file
            }
            open()
        }
        onAccepted: {
            var result = Studio.exportTo(String(selectedFile), format)
            root.say(result.ok === false ? String(result.message || "That file could not be written.") : "Exported.")
        }
    }
}
