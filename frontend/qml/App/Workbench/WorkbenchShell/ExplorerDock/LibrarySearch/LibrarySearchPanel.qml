import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Archivist.Services 1.0
import "../../../../Icons"
import "../../../Home"
import "../WorkspaceNavigator"

// The rail's Library Search: file names and paths, then the words inside
// files, across the project's Libraries (every Library when no project is
// open). Keyword search in SQLite, so it answers with semantic search off,
// no key and no network. A result opens the file at the matching line.
Item {
    id: root

    required property var theme
    // The Libraries to search ([{id, name, rootPath}]).
    property var libraries: []
    // The docking workspace, to open a result (DockWorkspace.openLocation).
    property var dockWorkspace: null

    property string query: ""
    property string answeredQuery: ""
    property var result: ({ files: [], matches: [] })
    property string error: ""

    readonly property string trimmed: query.trim()
    readonly property bool searching: trimmed.length > 0
    readonly property bool pending: searching && answeredQuery !== trimmed
    readonly property var files: answeredQuery === trimmed ? (result.files || []) : []
    readonly property var matches: answeredQuery === trimmed ? (result.matches || []) : []

    function libraryIds() {
        var ids = []
        for (var index = 0; index < root.libraries.length; index += 1) {
            ids.push(String(root.libraries[index].id))
        }
        return ids
    }

    function libraryFor(id) {
        for (var index = 0; index < root.libraries.length; index += 1) {
            if (String(root.libraries[index].id) === String(id)) return root.libraries[index]
        }
        return null
    }

    function escapeHtml(text) {
        return String(text).replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;")
    }

    // Core marks the matched words with U+0002 … U+0003.
    function excerptMarkup(excerpt) {
        return escapeHtml(excerpt).replace(/\u0002([^\u0003]*)\u0003/g, "<b>$1</b>")
    }

    function folderOf(path) {
        var text = String(path || "")
        var slash = text.lastIndexOf("/")
        return slash > 0 ? text.slice(0, slash) : ""
    }

    function trailingFor(entry) {
        return root.libraries.length > 1 ? String((root.libraryFor(entry.libraryId) || {}).name || "") : ""
    }

    function open(entry, line) {
        var library = root.libraryFor(entry.libraryId)
        if (!library || !root.dockWorkspace) return
        var base = String(library.rootPath || "").replace(/\\/g, "/").replace(/\/$/, "")
        root.dockWorkspace.openLocation(base + "/" + String(entry.relativePath), Math.max(1, line || 1), 1)
    }

    function run() {
        if (!root.searching) {
            root.answeredQuery = ""
            root.result = { files: [], matches: [] }
            return
        }
        LibraryStore.searchLibraries(root.trimmed, root.libraryIds())
    }

    function focusField() {
        searchField.forceActiveFocus()
        searchField.selectAll()
    }

    onQueryChanged: debounce.restart()
    onLibrariesChanged: if (root.searching) debounce.restart()

    Timer {
        id: debounce
        interval: 160
        onTriggered: root.run()
    }

    Connections {
        target: LibraryStore

        function onLibrarySearchFinished(query, result, error) {
            if (query !== root.trimmed) return
            root.answeredQuery = query
            root.result = result || ({ files: [], matches: [] })
            root.error = error
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        Rectangle {
            Layout.fillWidth: true
            Layout.leftMargin: 8
            Layout.rightMargin: 8
            Layout.topMargin: 8
            Layout.bottomMargin: 6
            Layout.preferredHeight: 26
            radius: 5
            color: searchHover.hovered || searchField.activeFocus ? root.theme.hoverBg : root.theme.surfaceBg
            border.width: 1
            border.color: searchField.activeFocus ? root.theme.homeComposerFocusBorder : root.theme.quietBorder

            Behavior on color {
                ColorAnimation { duration: root.theme.motionFast }
            }

            HoverHandler {
                id: searchHover
                cursorShape: Qt.IBeamCursor
            }

            AppIcon {
                id: searchIcon

                anchors.left: parent.left
                anchors.leftMargin: 7
                anchors.verticalCenter: parent.verticalCenter
                name: "search"
                tone: searchField.activeFocus ? "accent" : "muted"
                iconSize: 13
                accessibleLabel: "Search Libraries"
            }

            TextField {
                id: searchField

                anchors.left: searchIcon.right
                anchors.leftMargin: 2
                anchors.right: parent.right
                anchors.rightMargin: 4
                anchors.verticalCenter: parent.verticalCenter
                text: root.query
                onTextChanged: root.query = text
                onAccepted: {
                    if (root.files.length > 0) root.open(root.files[0], 1)
                    else if (root.matches.length > 0) root.open(root.matches[0], root.matches[0].startLine)
                }
                placeholderText: root.libraries.length === 1
                    ? "Search " + String(root.libraries[0].name || "this Library")
                    : "Search file names and contents"
                placeholderTextColor: root.theme.mutedText
                color: root.theme.appText
                font.pixelSize: root.theme.textCaptionSize
                leftPadding: 4
                rightPadding: 4
                topPadding: 0
                bottomPadding: 0
                Accessible.name: "Search Libraries"
                background: Item {}
                Keys.onEscapePressed: function(event) {
                    if (text.length > 0) {
                        text = ""
                        event.accepted = true
                    }
                }
            }
        }

        Flickable {
            id: list

            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: width
            contentHeight: bands.implicitHeight + 12
            boundsBehavior: Flickable.StopAtBounds

            ScrollBar.vertical: ScrollBar {
                policy: list.contentHeight > list.height ? ScrollBar.AsNeeded : ScrollBar.AlwaysOff
            }

            ColumnLayout {
                id: bands

                width: list.width
                spacing: 0

                component BandRows: ColumnLayout {
                    Layout.fillWidth: true
                    Layout.leftMargin: 7
                    Layout.rightMargin: 7
                    Layout.topMargin: 4
                    Layout.bottomMargin: 6
                    spacing: 2
                }

                // What the panel does, before anything is typed, or why
                // nothing shows.
                Text {
                    Layout.fillWidth: true
                    Layout.leftMargin: 14
                    Layout.rightMargin: 14
                    Layout.topMargin: 6
                    visible: text.length > 0
                    wrapMode: Text.WordWrap
                    color: root.theme.mutedText
                    font.pixelSize: root.theme.textCaptionSize
                    text: {
                        if (root.libraries.length === 0) return "Add a Library to this project to search its files."
                        if (!root.searching) return root.libraries.length === 1
                            ? "Find files by name or path, and the words inside them."
                            : "Find files by name or path, and the words inside them, across " + root.libraries.length + " Libraries."
                        if (root.error.length > 0) return root.error
                        if (root.pending && root.files.length === 0 && root.matches.length === 0) return "Searching…"
                        if (root.files.length === 0 && root.matches.length === 0) return "Nothing matches \u201c" + root.trimmed + "\u201d."
                        if (root.result.broadened === true) return "No file holds every word. These hold some of them."
                        return ""
                    }
                }

                SidebarBandHeader {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 28
                    iconSize: 10
                    visible: fileRepeater.count > 0
                    theme: root.theme
                    title: "FILES"
                    iconName: "file"
                    count: fileRepeater.count
                    expanded: true
                }

                BandRows {
                    visible: fileRepeater.count > 0

                    Repeater {
                        id: fileRepeater

                        model: root.files

                        delegate: HomeSidebarRow {
                            required property var modelData

                            Layout.fillWidth: true
                            theme: root.theme
                            iconName: "file"
                            label: String(modelData.name || modelData.relativePath)
                            detail: root.escapeHtml(root.folderOf(modelData.relativePath))
                            trailing: root.trailingFor(modelData)
                            onClicked: root.open(modelData, 1)
                        }
                    }
                }

                SidebarBandHeader {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 28
                    iconSize: 10
                    visible: matchRepeater.count > 0
                    theme: root.theme
                    title: "IN FILES"
                    iconName: "search"
                    count: matchRepeater.count
                    expanded: true
                }

                BandRows {
                    visible: matchRepeater.count > 0

                    Repeater {
                        id: matchRepeater

                        model: root.matches

                        delegate: HomeSidebarRow {
                            required property var modelData

                            Layout.fillWidth: true
                            theme: root.theme
                            iconName: "file-text"
                            label: String(modelData.relativePath)
                            detail: root.excerptMarkup(modelData.excerpt)
                            trailing: Number(modelData.more || 0) > 0 ? "+" + modelData.more : root.trailingFor(modelData)
                            onClicked: root.open(modelData, Number(modelData.startLine || 1))
                        }
                    }
                }
            }
        }
    }
}
