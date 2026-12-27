import QtQuick
import QtQuick.Dialogs
import Archivist.Services 1.0
import "../Workbench/Studio"

// Which skills the Agent works with (Skills/SKILLS.md). A skill is a written
// procedure; it never adds a permission. Built-in and the person's own
// skills may be used whenever they fit; someone else's (imported) only once
// chosen here, and then at the version that was chosen.
Column {
    id: root

    required property var theme
    required property var model
    property bool readOnly: false

    readonly property var definition: model ? (model.definition || ({})) : ({})
    readonly property var skills: definition.skills || ({})
    readonly property string mode: String(skills.mode || "auto")
    readonly property var assigned: skills.assigned || []
    readonly property var pinned: skills.pinned || ({})
    property var catalog: []
    property string filter: ""
    property bool showAll: false
    property string notice: ""
    readonly property int compactCount: 6

    readonly property var visibleSkills: {
        var needle = filter.trim().toLowerCase()
        var chosen = []
        var rest = []
        for (var index = 0; index < catalog.length; index += 1) {
            var skill = catalog[index]
            if (!skill.valid) {
                continue
            }
            if (needle.length > 0 && (String(skill.name) + " " + String(skill.description)).toLowerCase().indexOf(needle) < 0) {
                continue
            }
            if (assigned.indexOf(String(skill.name)) >= 0) {
                chosen.push(skill)
            } else {
                rest.push(skill)
            }
        }
        var all = chosen.concat(rest)
        return showAll || needle.length > 0 ? all : all.slice(0, Math.max(compactCount, chosen.length))
    }
    readonly property int validCount: {
        var count = 0
        for (var index = 0; index < catalog.length; index += 1) {
            count += catalog[index].valid ? 1 : 0
        }
        return count
    }

    function reload() {
        catalog = AgentStore.skillCatalog()
    }

    function store(nextMode, nextAssigned, nextPinned) {
        model.set("skills", { mode: nextMode, assigned: nextAssigned, pinned: nextPinned })
    }

    // Choosing someone else's skill pins the version that was chosen, so a
    // later change to its files is held back instead of used unseen.
    function toggled(skill, on) {
        var name = String(skill.name)
        var nextAssigned = []
        for (var index = 0; index < assigned.length; index += 1) {
            if (String(assigned[index]) !== name) {
                nextAssigned.push(String(assigned[index]))
            }
        }
        var nextPinned = {}
        for (var key in pinned) {
            if (key !== name) {
                nextPinned[key] = pinned[key]
            }
        }
        if (on) {
            nextAssigned.push(name)
            if (!skill.trusted) {
                nextPinned[name] = String(skill.hash)
            }
        }
        store(mode, nextAssigned, nextPinned)
    }

    // The first sentence: what it is for. The rest ("Use when ...") is for
    // the model choosing it.
    function firstSentence(text) {
        var value = String(text || "")
        var stop = value.indexOf(". ")
        var dash = value.indexOf(" - ")
        if (dash > 0 && (stop < 0 || dash < stop)) {
            return value.slice(0, dash) + "."
        }
        return stop > 0 ? value.slice(0, stop + 1) : value
    }

    function sourceLabel(skill) {
        return skill.source === "built-in" ? "" : skill.source === "user" ? "Yours · " : "Imported · "
    }

    Component.onCompleted: reload()
    spacing: theme.px(10)

    StudioSegmented {
        theme: root.theme
        width: parent.width
        enabled: !root.readOnly
        current: root.mode
        options: [
            { id: "auto", label: "When they fit", tip: "Chosen skills, plus built-in and your own skills that match the request" },
            { id: "assigned", label: "Only chosen", tip: "Only the skills chosen below" },
            { id: "off", label: "Off", tip: "No skills" }
        ]
        onChosen: function(id) { root.store(id, root.assigned, root.pinned) }
    }

    Text {
        width: parent.width
        wrapMode: Text.WordWrap
        text: root.mode === "off"
            ? "Works without written procedures."
            : "Skills are written procedures it can follow. They never add a permission. Type /name in a message to use one."
        color: root.theme.mutedText
        font.family: root.theme.bodyFontFamily
        font.pixelSize: root.theme.typeMicro
    }

    StudioField {
        theme: root.theme
        width: parent.width
        visible: root.mode !== "off" && root.validCount > root.compactCount
        quiet: true
        placeholder: "Find a skill"
        value: root.filter
        onCommitted: function(text) { root.filter = text }
    }

    Column {
        width: parent.width
        spacing: root.theme.px(1)
        visible: root.mode !== "off"

        Repeater {
            model: root.visibleSkills

            delegate: StudioToggleRow {
                required property var modelData

                theme: root.theme
                width: root.width
                title: String(modelData.name)
                summary: root.sourceLabel(modelData) + root.firstSentence(modelData.description)
                checked: root.assigned.indexOf(String(modelData.name)) >= 0
                locked: root.readOnly
                onToggled: function(checked) { root.toggled(modelData, checked) }
            }
        }
    }

    Row {
        spacing: root.theme.px(8)
        visible: root.mode !== "off"

        StudioButton {
            theme: root.theme
            visible: root.filter.length === 0 && root.validCount > root.visibleSkills.length
            label: "Show all " + root.validCount
            onClicked: root.showAll = true
        }
        StudioButton {
            theme: root.theme
            visible: !root.readOnly
            label: "Import skill…"
            tip: "Copy a folder with a SKILL.md into your skills"
            onClicked: importDialog.open()
        }
        Text {
            anchors.verticalCenter: parent.verticalCenter
            visible: root.notice.length > 0
            text: root.notice
            color: root.theme.mutedText
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.typeMicro
        }
    }

    FolderDialog {
        id: importDialog

        title: "Import a skill folder"
        onAccepted: {
            var result = AgentStore.importSkill(String(selectedFolder))
            root.notice = result.ok ? "Imported " + result.name + ". Choose it to use it." : String(result.error)
            root.reload()
        }
    }
}
