import QtQuick
import QtQuick.Controls
import Archivist.Services 1.0
import "../Icons"
import "../Workbench/Studio"

// What Archivist knows about the person in one Hat (or everywhere): notes
// they wrote, observations it suggested, and what they approved. Only
// approved notes ever reach a model. Every note says where it came from.
Column {
    id: root

    required property var theme
    // "" shows the notes that apply in every Hat.
    property string hatId: ""
    property string hatName: ""
    property string filter: "review"
    property bool confirmingClear: false

    readonly property var notes: {
        var list = []
        for (var index = 0; index < Hats.observations.length; index += 1) {
            var note = Hats.observations[index]
            if (hatId.length === 0 && String(note.scope) !== "global") {
                continue
            }
            list.push(note)
        }
        return list
    }
    function count(status) {
        var total = 0
        for (var index = 0; index < notes.length; index += 1) {
            var current = String(notes[index].status)
            if (status === "inactive" ? (current === "archived" || current === "rejected") : current === status) {
                total += 1
            }
        }
        return total
    }
    readonly property int reviewCount: count("suggested")
    readonly property int approvedCount: count("approved")
    readonly property int inactiveCount: count("inactive")
    readonly property var shown: {
        var list = []
        for (var index = 0; index < notes.length; index += 1) {
            var status = String(notes[index].status)
            if ((filter === "review" && status === "suggested") || (filter === "approved" && status === "approved")
                || (filter === "inactive" && (status === "archived" || status === "rejected"))) {
                list.push(notes[index])
            }
        }
        return list
    }
    readonly property bool learningOn: Hats.learningEnabled
        && (hatId.length === 0 || Boolean((Hats.hatById(hatId).settings || {}).learning))
    readonly property string summary: {
        var parts = []
        if (reviewCount > 0) parts.push(reviewCount + " to review")
        if (approvedCount > 0) parts.push(approvedCount + " kept")
        if (parts.length === 0) parts.push(learningOn ? "Nothing yet" : "Learning is off")
        return parts.join(" · ")
    }

    readonly property var categoryOptions: [
        { id: "response-style", label: "Response style" },
        { id: "communication", label: "Communication" },
        { id: "expertise", label: "Expertise" },
        { id: "approach", label: "Problem solving" },
        { id: "workflow", label: "Workflow" },
        { id: "interest", label: "Interests" },
        { id: "feedback", label: "Feedback" },
        { id: "collaboration", label: "Collaboration" },
    ]
    function categoryLabel(id) {
        for (var index = 0; index < categoryOptions.length; index += 1) {
            if (categoryOptions[index].id === id) return categoryOptions[index].label
        }
        return id
    }
    function confidenceLabel(value) {
        return value >= 0.8 ? "confident" : value >= 0.5 ? "likely" : "tentative"
    }

    function reload() {
        Hats.loadObservations(hatId)
        filter = reviewCount > 0 ? "review" : "approved"
    }

    spacing: theme.px(10)

    onHatIdChanged: reload()
    Component.onCompleted: reload()

    StudioSegmented {
        theme: root.theme
        fill: false
        current: root.filter
        options: [
            { id: "review", label: root.reviewCount > 0 ? "To review · " + root.reviewCount : "To review" },
            { id: "approved", label: root.approvedCount > 0 ? "Kept · " + root.approvedCount : "Kept" },
            { id: "inactive", label: "Set aside", tip: "Rejected and archived notes. Never used." },
        ]
        onChosen: function(id) { root.filter = id }
    }

    // Empty states, one line each.
    Text {
        width: parent.width
        visible: root.shown.length === 0
        wrapMode: Text.WordWrap
        text: root.filter === "review"
            ? (root.learningOn ? "No suggestions right now. Archivist suggests notes after a few conversations; only the ones you keep are used."
                               : "Learning is off. Turn it on under Memory and access, or write a note below.")
            : root.filter === "approved" ? "Nothing kept yet. Notes you write or keep shape replies" + (root.hatId.length > 0 ? " in this Hat." : " in every Hat.")
            : "Nothing set aside."
        color: root.theme.mutedText
        font.family: root.theme.bodyFontFamily
        font.pixelSize: root.theme.typeLabel
    }

    Repeater {
        model: root.shown

        delegate: Rectangle {
            id: note

            required property var modelData
            readonly property string status: String(modelData.status)
            readonly property bool learned: String(modelData.origin) === "learned"
            readonly property bool global: String(modelData.scope) === "global"

            width: root.width
            height: noteColumn.implicitHeight + root.theme.px(18)
            radius: root.theme.radiusMedium
            color: noteHover.hovered ? root.theme.hoverBg : "transparent"
            border.width: 1
            border.color: status === "suggested" ? Qt.rgba(root.theme.accent.r, root.theme.accent.g, root.theme.accent.b, 0.45) : root.theme.quietBorder

            Behavior on color { ColorAnimation { duration: root.theme.motionFast } }

            HoverHandler { id: noteHover }

            Column {
                id: noteColumn

                x: root.theme.px(12)
                y: root.theme.px(9)
                width: parent.width - root.theme.px(24)
                spacing: root.theme.px(6)

                // The note itself; rewriting it makes it the person's own.
                StudioField {
                    width: parent.width
                    theme: root.theme
                    quiet: true
                    multiline: true
                    minLines: 1
                    maxLines: 6
                    textSize: root.theme.typeLabel + root.theme.px(1)
                    readOnly: note.status === "archived" || note.status === "rejected"
                    value: String(note.modelData.content)
                    onCommitted: function(text) {
                        if (text.trim().length > 0) Hats.editObservation(String(note.modelData.id), text.trim())
                    }
                }

                // Where it came from, how sure, and where it applies.
                Flow {
                    width: parent.width
                    spacing: root.theme.px(6)

                    Repeater {
                        model: {
                            var chips = []
                            chips.push({
                                text: note.learned ? (note.status === "suggested" ? "Suggested by Archivist" : "Learned") : "Written by you",
                                tone: note.learned && note.status === "suggested" ? "accent" : "muted",
                            })
                            if (note.learned) chips.push({ text: root.confidenceLabel(Number(note.modelData.confidence)), tone: "muted" })
                            chips.push({ text: root.categoryLabel(String(note.modelData.category)), tone: "muted" })
                            chips.push({ text: note.global ? "Every Hat" : (root.hatName.length > 0 ? "Only " + root.hatName : "This Hat"), tone: "muted" })
                            var evidence = note.modelData.evidence || []
                            if (evidence.length > 0) {
                                var lines = []
                                for (var index = 0; index < Math.min(3, evidence.length); index += 1) lines.push("“" + String(evidence[index].excerpt || "") + "”")
                                chips.push({ text: evidence.length === 1 ? "From 1 message" : "From " + evidence.length + " messages", tone: "muted", tip: lines.join("\n") })
                            }
                            if (note.status === "rejected") chips.push({ text: "Rejected", tone: "danger" })
                            if (note.status === "archived") chips.push({ text: "Archived", tone: "muted" })
                            return chips
                        }

                        delegate: Rectangle {
                            id: chip

                            required property var modelData

                            height: root.theme.px(20)
                            width: chipText.implicitWidth + root.theme.px(14)
                            radius: height / 2
                            color: modelData.tone === "accent" ? root.theme.accentSoft : "transparent"
                            border.width: 1
                            border.color: modelData.tone === "accent" ? Qt.rgba(root.theme.accent.r, root.theme.accent.g, root.theme.accent.b, 0.5)
                                : modelData.tone === "danger" ? Qt.rgba(root.theme.danger.r, root.theme.danger.g, root.theme.danger.b, 0.5)
                                : root.theme.quietBorder

                            Text {
                                id: chipText

                                anchors.centerIn: parent
                                text: String(chip.modelData.text)
                                color: chip.modelData.tone === "accent" ? root.theme.accentBright
                                    : chip.modelData.tone === "danger" ? root.theme.danger : root.theme.mutedText
                                font.family: root.theme.bodyFontFamily
                                font.pixelSize: root.theme.typeMicro
                            }

                            HoverHandler { id: chipHover }
                            ToolTip.visible: chipHover.hovered && String(chip.modelData.tip || "").length > 0
                            ToolTip.delay: 400
                            ToolTip.text: String(chip.modelData.tip || "")
                        }
                    }
                }

                Row {
                    spacing: root.theme.px(6)

                    StudioButton {
                        theme: root.theme
                        visible: note.status === "suggested"
                        tone: "accent"
                        iconName: "check"
                        label: "Keep"
                        tip: "Use this from now on"
                        onClicked: Hats.setObservationStatus(String(note.modelData.id), "approved")
                    }
                    StudioButton {
                        theme: root.theme
                        visible: note.status === "suggested"
                        label: "Not right"
                        tip: "Never use it; Archivist won't suggest it again"
                        onClicked: Hats.setObservationStatus(String(note.modelData.id), "rejected")
                    }
                    StudioButton {
                        theme: root.theme
                        visible: note.status === "approved" && root.hatId.length > 0
                        label: note.global ? "Only this Hat" : "Use in every Hat"
                        tip: note.global ? "Keep it to " + root.hatName : "Let every Hat use it"
                        onClicked: Hats.setObservationScope(String(note.modelData.id), note.global ? "hat" : "global", root.hatId)
                    }
                    StudioButton {
                        theme: root.theme
                        visible: note.status === "approved"
                        iconName: "archive"
                        label: "Set aside"
                        tip: "Stop using it, without deleting it"
                        onClicked: Hats.setObservationStatus(String(note.modelData.id), "archived")
                    }
                    StudioButton {
                        theme: root.theme
                        visible: note.status === "archived" || note.status === "rejected"
                        label: "Use again"
                        onClicked: Hats.setObservationStatus(String(note.modelData.id), "approved")
                    }
                    StudioButton {
                        theme: root.theme
                        visible: note.status !== "suggested"
                        iconName: "trash"
                        tip: "Delete this note"
                        onClicked: Hats.deleteObservation(String(note.modelData.id))
                    }
                }
            }
        }
    }

    // Writing a note by hand.
    Row {
        width: parent.width
        spacing: root.theme.px(8)

        StudioField {
            id: newNote

            theme: root.theme
            width: parent.width - categorySelect.width - addButton.width - parent.spacing * 2
            placeholder: root.hatId.length > 0 ? "Add something Archivist should know in this Hat" : "Add something Archivist should always know"
        }
        StudioSelect {
            id: categorySelect

            theme: root.theme
            width: root.theme.px(150)
            options: root.categoryOptions
            current: "collaboration"
            onChosen: function(id) { current = id }
        }
        StudioButton {
            id: addButton

            theme: root.theme
            anchors.bottom: parent.bottom
            iconName: "add"
            label: "Add"
            enabled: newNote.text.trim().length > 0
            onClicked: {
                if (newNote.text.trim().length === 0) return
                Hats.addObservation(root.hatId, categorySelect.current, newNote.text.trim())
                newNote.setText("")
                root.filter = "approved"
            }
        }
    }

    Item {
        width: parent.width
        height: root.theme.px(28)

        Row {
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            spacing: root.theme.px(8)

            StudioButton {
                theme: root.theme
                visible: root.hatId.length > 0
                iconName: "refresh"
                label: Hats.learningStatus === "learning" ? "Learning…" : "Learn now"
                busy: Hats.learningStatus === "learning"
                enabled: root.learningOn && Hats.learningStatus !== "learning"
                tip: root.learningOn ? "Read this Hat's recent conversations now" : "Turn learning on under Memory and access first"
                onClicked: Hats.learnNow(root.hatId)
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                visible: Hats.learningStatus.length > 0 && Hats.learningStatus !== "learning"
                text: Hats.learningStatus
                color: root.theme.mutedText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.typeMicro
            }
        }
    }
}
