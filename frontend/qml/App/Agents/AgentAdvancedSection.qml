import QtQuick
import QtQuick.Controls
import Archivist.Services 1.0
import "../Workbench/Studio"

// The parts a person rarely needs: exactly what the Agent is told (from
// the same compiler every conversation and task uses), the definition as
// YAML, its saved versions, and how an Agent from the old format was
// carried over.
Column {
    id: root

    required property var theme
    required property var model
    property bool readOnly: false
    // AgentBehavior::preview of the definition.
    property var compiled: ({})
    // Saved versions and YAML exist only for a saved Agent's draft.
    property bool draftStore: false
    property string agentId: ""
    property var legacy: ({})
    property string view: "preview"

    readonly property var versions: AgentStore.versionsAgentId === agentId ? AgentStore.versions : []
    readonly property var originLabels: ({ authored: "Written", generated: "From tuning", runtime: "Always added" })

    function dateText(value) {
        var date = new Date(String(value))
        return isNaN(date.getTime()) ? String(value) : Qt.formatDateTime(date, "d MMM yyyy, hh:mm")
    }

    onAgentIdChanged: if (agentId.length > 0) AgentStore.loadVersions(agentId)
    Component.onCompleted: if (agentId.length > 0) AgentStore.loadVersions(agentId)

    Connections {
        target: AgentDraftStore
        enabled: root.draftStore
        function onAgentSaved(agent, created) {
            if (root.agentId.length > 0) {
                AgentStore.loadVersions(root.agentId)
            }
        }
    }

    spacing: theme.px(10)

    StudioSegmented {
        theme: root.theme
        fill: false
        current: root.view
        options: root.draftStore
            ? [{ id: "preview", label: "What it is told" }, { id: "yaml", label: "YAML" }, { id: "versions", label: "Versions" }]
            : [{ id: "preview", label: "What it is told" }]
        onChosen: function(id) {
            root.view = id
            if (id === "yaml") {
                yamlPanel.pull()
            }
        }
    }

    // ---- what it is told ----
    Column {
        width: parent.width
        spacing: root.theme.px(8)
        visible: root.view === "preview"

        Text {
            width: parent.width
            wrapMode: Text.WordWrap
            text: "About " + Number(root.compiled.estimatedTokens || 0) + " tokens of instructions, the same in every conversation and task. "
                + "Archivist adds its own rules for tools and evidence after these."
            color: root.theme.mutedText
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.typeMicro
        }

        Repeater {
            model: root.compiled.sections || []

            delegate: Rectangle {
                id: block

                required property var modelData

                width: root.width
                height: blockColumn.implicitHeight + root.theme.px(16)
                radius: root.theme.radiusSmall
                color: root.theme.workspaceBgDeep
                border.width: 1
                border.color: root.theme.quietBorder

                Column {
                    id: blockColumn

                    x: root.theme.px(10)
                    y: root.theme.px(8)
                    width: parent.width - root.theme.px(20)
                    spacing: root.theme.px(4)

                    Row {
                        spacing: root.theme.px(8)

                        Text {
                            text: String(block.modelData.title)
                            color: root.theme.appText
                            font.family: root.theme.bodyFontFamily
                            font.pixelSize: root.theme.typeMicro
                            font.weight: root.theme.textWeightEmphasis
                        }
                        Text {
                            text: root.originLabels[String(block.modelData.origin)] || ""
                            color: String(block.modelData.origin) === "generated" ? root.theme.accentBright : root.theme.mutedText
                            font.family: root.theme.bodyFontFamily
                            font.pixelSize: root.theme.typeMicro
                        }
                    }
                    TextEdit {
                        width: parent.width
                        readOnly: true
                        selectByMouse: true
                        wrapMode: TextEdit.Wrap
                        text: String(block.modelData.text)
                        color: root.theme.mutedText
                        selectionColor: root.theme.messageSelectionBg
                        font.family: root.theme.monospaceFontFamily
                        font.pixelSize: root.theme.typeMicro
                    }
                }
            }
        }
    }

    // ---- YAML ----
    // The draft as text, taken at a revision. While the text is unchanged
    // it follows the draft; once edited, a change made elsewhere (a field,
    // the conversation, undo) is never overwritten by it: applying asks
    // which one to keep.
    Column {
        id: yamlPanel

        property string problem: ""
        property int base: -1
        property string taken: ""
        property bool applying: false
        property bool conflict: false
        readonly property bool edited: yamlEdit.text !== taken

        function pull() {
            taken = AgentDraftStore.yaml()
            yamlEdit.text = taken
            base = AgentDraftStore.revision
            conflict = false
            problem = ""
        }

        function apply(over) {
            applying = true
            var result = AgentDraftStore.applyYaml(yamlEdit.text, over ? AgentDraftStore.revision : base)
            applying = false
            if (result.ok === false && String(result.code) === "STALE_YAML") {
                conflict = true
                problem = ""
                return
            }
            problem = result.ok === false ? String(result.message || "") + (result.line ? " (line " + result.line + ")" : "") : ""
            if (result.ok !== false) {
                pull()
            }
        }

        width: parent.width
        spacing: root.theme.px(6)
        visible: root.view === "yaml"

        Connections {
            target: AgentDraftStore

            function onDefinitionChanged() {
                if (yamlPanel.applying || root.view !== "yaml") {
                    return
                }
                if (!yamlPanel.edited) {
                    yamlPanel.pull()
                } else if (AgentDraftStore.revision !== yamlPanel.base) {
                    yamlPanel.conflict = true
                }
            }
        }

        Rectangle {
            width: parent.width
            height: root.theme.px(260)
            radius: root.theme.radiusSmall
            color: root.theme.workspaceBgDeep
            border.width: 1
            border.color: yamlEdit.activeFocus ? root.theme.accent : root.theme.quietBorder

            Flickable {
                id: yamlFlick

                anchors.fill: parent
                anchors.margins: root.theme.px(8)
                clip: true
                contentWidth: width
                contentHeight: yamlEdit.implicitHeight
                boundsBehavior: Flickable.StopAtBounds

                TextEdit {
                    id: yamlEdit

                    width: yamlFlick.width
                    readOnly: root.readOnly
                    selectByMouse: true
                    wrapMode: TextEdit.NoWrap
                    color: root.theme.appText
                    selectionColor: root.theme.messageSelectionBg
                    font.family: root.theme.monospaceFontFamily
                    font.pixelSize: root.theme.typeMicro
                }
            }
        }
        Text {
            width: parent.width
            visible: yamlPanel.conflict
            wrapMode: Text.WordWrap
            text: "The draft changed somewhere else while you were editing this text. Nothing was overwritten."
            color: root.theme.warning
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.typeMicro
        }
        Row {
            spacing: root.theme.px(6)

            StudioButton {
                theme: root.theme
                visible: !yamlPanel.conflict
                label: "Apply YAML"
                tone: "accent"
                enabled: !root.readOnly && yamlPanel.edited
                onClicked: yamlPanel.apply(false)
            }
            StudioButton {
                theme: root.theme
                visible: yamlPanel.conflict
                label: "Use the draft's"
                tip: "Drop this text and show the draft as it is now"
                onClicked: yamlPanel.pull()
            }
            StudioButton {
                theme: root.theme
                visible: yamlPanel.conflict
                tone: "accent"
                label: "Apply mine over it"
                tip: "Replace the newer draft with this text (you can undo it)"
                enabled: !root.readOnly
                onClicked: yamlPanel.apply(true)
            }
            StudioButton {
                theme: root.theme
                visible: !yamlPanel.conflict
                label: "Reload"
                tip: "Show the draft as it is now"
                onClicked: yamlPanel.pull()
            }
        }
        Text {
            width: parent.width
            visible: yamlPanel.problem.length > 0
            wrapMode: Text.WordWrap
            text: yamlPanel.problem
            color: root.theme.danger
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.typeMicro
        }
    }

    // ---- versions ----
    Column {
        width: parent.width
        spacing: root.theme.px(2)
        visible: root.view === "versions"

        Text {
            width: parent.width
            wrapMode: Text.WordWrap
            text: root.agentId.length === 0
                ? "Versions start when the Agent is created."
                : "Each save is a new version. Work already handed out keeps the version it started with. Restoring a version puts it in the editor; its memory and conversations are untouched."
            color: root.theme.mutedText
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.typeMicro
            bottomPadding: root.theme.px(4)
        }

        Repeater {
            model: root.versions

            delegate: Item {
                id: versionRow

                required property var modelData
                required property int index

                width: root.width
                height: root.theme.px(28)

                Rectangle {
                    anchors.fill: parent
                    radius: root.theme.radiusSmall
                    color: versionHover.hovered ? root.theme.hoverBg : "transparent"
                }
                HoverHandler { id: versionHover }

                Text {
                    id: versionLabel

                    x: root.theme.px(8)
                    anchors.verticalCenter: parent.verticalCenter
                    width: root.theme.px(30)
                    text: "v" + String(versionRow.modelData.version)
                    color: root.theme.appText
                    font.family: root.theme.monospaceFontFamily
                    font.pixelSize: root.theme.typeMicro
                }
                Text {
                    anchors.left: versionLabel.right
                    anchors.right: dateLabel.left
                    anchors.rightMargin: root.theme.px(8)
                    anchors.verticalCenter: parent.verticalCenter
                    elide: Text.ElideRight
                    text: versionRow.modelData.first ? "First saved version"
                        : (versionRow.modelData.changed || []).length > 0 ? "Changed " + versionRow.modelData.changed.join(", ") : "No changes"
                    color: root.theme.mutedText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeMicro
                }
                Text {
                    id: dateLabel

                    anchors.right: restore.left
                    anchors.rightMargin: root.theme.px(6)
                    anchors.verticalCenter: parent.verticalCenter
                    text: root.dateText(versionRow.modelData.createdAt)
                    color: root.theme.mutedText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeMicro
                }
                StudioButton {
                    id: restore

                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    theme: root.theme
                    label: "Restore"
                    visible: versionRow.index > 0 && !root.readOnly
                    tip: "Put this version in the editor (save to keep it)"
                    onClicked: AgentDraftStore.restoreVersion(versionRow.modelData.definition, Number(versionRow.modelData.version))
                }
            }
        }
    }

    // ---- carried over from the old format ----
    Rectangle {
        width: parent.width
        visible: (root.legacy.fields || []).length > 0
        height: legacyColumn.implicitHeight + root.theme.px(16)
        radius: root.theme.radiusSmall
        color: "transparent"
        border.width: 1
        border.color: root.theme.quietBorder

        Column {
            id: legacyColumn

            x: root.theme.px(10)
            y: root.theme.px(8)
            width: parent.width - root.theme.px(20)
            spacing: root.theme.px(4)

            Text {
                text: "Carried over from an earlier version of Archivist"
                color: root.theme.appText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.typeMicro
                font.weight: root.theme.textWeightEmphasis
            }
            Text {
                width: parent.width
                wrapMode: Text.WordWrap
                text: "Its old fields were combined into Role, Personality and Instructions."
                    + ((root.legacy.inheritedDefaults || []).length > 0
                        ? " Archivist's old defaults (" + root.legacy.inheritedDefaults.join(", ") + ") were left out, so they no longer compete with what you wrote."
                        : "")
                    + " The originals are kept with the Agent."
                color: root.theme.mutedText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.typeMicro
            }
        }
    }
}
