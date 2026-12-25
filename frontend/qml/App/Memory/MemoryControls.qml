import QtQuick
import QtQuick.Controls
import Archivist.Services 1.0
import "../Workbench/Studio"
import "../Workbench/Lab"

// The three separate decisions about memory, each saying where it applies:
// forming (global), using (each Agent) and sending text out for search by
// meaning (each Library). Nothing leaves this computer without a consent
// given here or in the Library's index strip.
Column {
    id: root

    required property var theme

    readonly property var controls: MemoryManager.controls || ({})
    readonly property var formation: controls.formation || ({})
    readonly property var usage: formation.usage || ({})
    readonly property string method: String(formation.method || "static")
    readonly property string where: String(formation.where || "device")
    property bool confirmingCloud: false
    property string confirmingLibrary: ""

    function when(value) {
        var text = String(value || "")
        if (text.length < 10) return ""
        var date = new Date(text)
        if (isNaN(date.getTime())) return text.slice(0, 16)
        return Qt.formatDateTime(date, date.getFullYear() === new Date().getFullYear() ? "MMM d, h:mm ap" : "MMM d yyyy, h:mm ap")
    }

    function number(value) {
        return Number(value || 0).toLocaleString(Qt.locale(), "f", 0)
    }

    spacing: theme.px(22)

    component Section: Column {
        id: section

        property string title: ""
        property string scope: ""
        default property alias content: body.data

        width: root.width
        spacing: root.theme.px(8)

        Row {
            spacing: root.theme.px(8)

            LabEyebrow {
                theme: root.theme
                text: section.title
                bottomPadding: 0
            }
            Text {
                anchors.baseline: parent.children[0].baseline
                text: section.scope
                color: root.theme.mutedText
                opacity: 0.75
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.typeMicro
            }
        }
        Column {
            id: body

            width: parent.width
            spacing: root.theme.px(8)
        }
    }

    component Note: Text {
        width: root.width
        wrapMode: Text.WordWrap
        color: root.theme.mutedText
        font.family: root.theme.bodyFontFamily
        font.pixelSize: root.theme.typeMicro
    }

    // ---- forming -----------------------------------------------------------

    Section {
        title: "Forming"
        scope: "Applies to every Agent and Hat"

        StudioToggleRow {
            width: root.width
            theme: root.theme
            title: "Remember from conversations"
            summary: "Facts, decisions and rules you state. While it is off, nothing you write is remembered unless you include that period later."
            checked: root.formation.enabled !== false
            onToggled: function(checked) { MemoryManager.setFormationEnabled(checked) }
        }

        Column {
            width: root.width
            spacing: root.theme.px(6)
            visible: root.formation.enabled !== false

            StudioSegmented {
                theme: root.theme
                fill: false
                current: root.method
                options: [
                    { id: "static", label: "Rules", tip: "Fast, on this computer, catches plainly stated facts" },
                    { id: "adaptive", label: "A model when unsure", tip: "Rules first; a model reads only what they found nothing in" },
                    { id: "every", label: "A model reads each message", tip: "Slower; finds more" },
                ]
                onChosen: function(id) { MemoryManager.setFormationMethod(id) }
            }
            Note {
                text: root.method === "static"
                    ? "Rules pick up what you state plainly (“the deadline is Friday”). No model is asked."
                    : "The model proposes notes; only ones that quote your own words are kept. Parts that look like passwords or keys are held back before it reads them."
            }
        }

        Column {
            width: root.width
            spacing: root.theme.px(8)
            visible: root.formation.enabled !== false && root.method !== "static"

            StudioSegmented {
                theme: root.theme
                fill: false
                current: root.where
                options: [
                    { id: "device", label: "On this computer" },
                    { id: "openai", label: "OpenAI" },
                ]
                onChosen: function(id) {
                    if (id === "device") {
                        root.confirmingCloud = false
                        MemoryManager.setFormationModel("device", String(root.formation.localModel || ""), false)
                    } else {
                        root.confirmingCloud = true
                    }
                }
            }

            StudioField {
                visible: root.where === "device" && !root.confirmingCloud
                width: Math.min(root.width, root.theme.px(360))
                theme: root.theme
                label: "Local model"
                placeholder: "The Agent's own model, when it is local"
                value: String(root.formation.localModel || "")
                onCommitted: function(text) { MemoryManager.setFormationModel("device", text, false) }
            }

            // Sending messages out is its own consent, given here.
            Rectangle {
                visible: root.confirmingCloud || root.where === "openai"
                width: root.width
                height: cloudColumn.implicitHeight + root.theme.px(20)
                radius: root.theme.radiusMedium
                color: "transparent"
                border.width: 1
                border.color: root.where === "openai" ? root.theme.quietBorder : root.theme.warning

                Column {
                    id: cloudColumn

                    x: root.theme.px(12)
                    y: root.theme.px(10)
                    width: parent.width - root.theme.px(24)
                    spacing: root.theme.px(8)

                    Text {
                        width: parent.width
                        wrapMode: Text.WordWrap
                        text: root.where === "openai"
                            ? "Your messages are sent to OpenAI to form memories" + (root.method === "adaptive" ? ", only those the rules found nothing in." : ".")
                            : "To form memories, your messages will be sent to OpenAI" + (root.method === "adaptive" ? " (only those the rules found nothing in)" : "")
                                + ". Parts that look like passwords or keys are held back first; anything else you wrote is sent as written."
                        color: root.theme.appText
                        font.family: root.theme.bodyFontFamily
                        font.pixelSize: root.theme.typeMicro
                    }
                    StudioField {
                        id: cloudModel

                        width: Math.min(parent.width, root.theme.px(320))
                        theme: root.theme
                        label: "OpenAI model"
                        placeholder: "gpt-4.1-mini"
                        value: String(root.formation.cloudModel || "")
                        onCommitted: function(text) {
                            if (root.where === "openai" && text.trim().length > 0) MemoryManager.setFormationModel("openai", text, true)
                        }
                    }
                    Row {
                        spacing: root.theme.px(6)

                        StudioButton {
                            visible: root.where !== "openai"
                            theme: root.theme
                            tone: "accent"
                            label: "Send to OpenAI"
                            enabled: cloudModel.text.trim().length > 0 && !MemoryManager.busy
                            onClicked: {
                                root.confirmingCloud = false
                                MemoryManager.setFormationModel("openai", cloudModel.text, true)
                            }
                        }
                        StudioButton {
                            theme: root.theme
                            label: root.where === "openai" ? "Stop sending" : "Cancel"
                            tip: root.where === "openai" ? "Form memories on this computer instead" : ""
                            onClicked: {
                                root.confirmingCloud = false
                                if (root.where === "openai") MemoryManager.setFormationModel("device", "", false)
                            }
                        }
                    }
                }
            }

            Row {
                spacing: root.theme.px(10)

                StudioField {
                    width: root.theme.px(110)
                    theme: root.theme
                    label: "Requests a day"
                    value: String(root.formation.dailyRequestLimit === undefined ? "" : root.formation.dailyRequestLimit)
                    onCommitted: function(text) {
                        var limit = parseInt(text, 10)
                        if (!isNaN(limit)) MemoryManager.setDailyRequestLimit(limit)
                    }
                }
                Note {
                    width: root.width - root.theme.px(120)
                    anchors.bottom: parent.bottom
                    bottomPadding: root.theme.px(6)
                    // Unknown stays unknown, never zero.
                    text: Number(root.usage.requests || 0) === 0 ? "No model requests today."
                        : "Today: " + root.number(root.usage.requests) + (Number(root.usage.requests) === 1 ? " request" : " requests")
                            + (root.usage.inputTokens === null || root.usage.inputTokens === undefined
                                ? " · tokens not reported"
                                : " · " + root.number(root.usage.inputTokens) + " tokens in, " + root.number(root.usage.outputTokens) + " out"
                                    + (Number(root.usage.unreportedRequests || 0) > 0 ? " (" + root.usage.unreportedRequests + " not reported)" : ""))
                }
            }
        }

        // Periods remembering was off: never read unless included.
        Column {
            width: root.width
            spacing: root.theme.px(4)
            visible: (root.controls.pauses || []).length > 0

            Text {
                text: "Paused periods"
                color: root.theme.appText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.typeLabel
            }

            Repeater {
                model: root.controls.pauses || []

                delegate: Item {
                    required property var modelData

                    readonly property bool open: modelData.endedAt === null || modelData.endedAt === undefined
                    readonly property bool included: !(modelData.includedAt === null || modelData.includedAt === undefined)

                    width: root.width
                    height: Math.max(pauseText.implicitHeight, include.visible ? include.height : 0)

                    Text {
                        id: pauseText

                        anchors.verticalCenter: parent.verticalCenter
                        width: parent.width - (include.visible ? include.width + root.theme.px(8) : 0)
                        elide: Text.ElideRight
                        text: (parent.open ? "Since " + root.when(modelData.startedAt) : root.when(modelData.startedAt) + " to " + root.when(modelData.endedAt))
                            + (parent.included ? " · included" : parent.open ? " · nothing is remembered" : " · not remembered")
                        color: root.theme.mutedText
                        font.family: root.theme.bodyFontFamily
                        font.pixelSize: root.theme.typeMicro
                    }
                    StudioButton {
                        id: include

                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        visible: !parent.open && !parent.included
                        theme: root.theme
                        label: "Include this period"
                        tip: "What you wrote then is read the next time memories form"
                        enabled: !MemoryManager.busy
                        onClicked: MemoryManager.includePause(String(modelData.id))
                    }
                }
            }
        }
    }

    // ---- using -------------------------------------------------------------

    Section {
        title: "Using"
        scope: "Each Agent decides"

        Repeater {
            model: root.controls.agents || []

            delegate: Item {
                required property var modelData

                width: root.width
                height: agentName.implicitHeight + root.theme.px(4)

                Text {
                    id: agentName

                    width: parent.width * 0.55
                    elide: Text.ElideRight
                    text: String(modelData.name || "")
                    color: root.theme.appText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeLabel
                }
                Text {
                    anchors.right: parent.right
                    anchors.baseline: agentName.baseline
                    // From the Agent's saved context (ContextCompilers::readsMemories),
                    // the same check the reply makes.
                    text: modelData.memoryUse === "on" ? "Uses memories"
                        : modelData.memoryUse === "off" ? "Turned off"
                        : "Doesn't use memories"
                    color: modelData.readsMemories ? root.theme.appText : root.theme.mutedText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeMicro
                }
            }
        }
        Note {
            text: "Forming memories doesn't mean an Agent uses them. To use them, open the Agent's editor and choose Assembled context under Memory and knowledge. An Agent reads its own memories and those kept for every Agent, never another Hat's or Library's, and personal ones go only to models on this computer."
        }
    }

    // ---- sending -----------------------------------------------------------

    Section {
        title: "Search by meaning"
        scope: "Each Library decides"

        Note {
            text: SemanticIndex.staysOnDevice
                ? "Memories are embedded on this computer (" + SemanticIndex.destinationLabel + "). Nothing is sent out."
                : "Memories are sent to " + SemanticIndex.destinationLabel + " only for a Library that allows it. A Library's files never count as consent for its memories."
        }

        Note {
            visible: (root.controls.libraries || []).length === 0
            text: "No Libraries yet."
        }

        Repeater {
            model: root.controls.libraries || []

            delegate: Item {
                id: libraryRow

                required property var modelData

                readonly property var status: {
                    SemanticIndex.revision
                    return SemanticIndex.status(String(modelData.id))
                }
                readonly property bool indexOn: status.enabled === true
                readonly property bool consent: status.memoryConsent === true
                readonly property bool confirming: root.confirmingLibrary === String(modelData.id)

                width: root.width
                height: Math.max(libraryColumn.implicitHeight, libraryAction.visible ? libraryAction.height : 0) + root.theme.px(4)

                Column {
                    id: libraryColumn

                    width: parent.width - (libraryAction.visible ? libraryAction.width + root.theme.px(10) : 0)
                    spacing: root.theme.px(1)

                    Text {
                        width: parent.width
                        elide: Text.ElideRight
                        text: String(libraryRow.modelData.name || "")
                        color: root.theme.appText
                        font.family: root.theme.bodyFontFamily
                        font.pixelSize: root.theme.typeLabel
                    }
                    Text {
                        width: parent.width
                        wrapMode: Text.WordWrap
                        text: {
                            var memories = Number(libraryRow.modelData.memories || 0)
                            var searchable = Number(libraryRow.modelData.searchable || 0)
                            var counts = memories === 0 ? "No memories" : searchable + " of " + memories + " memories searchable by meaning"
                            if (!libraryRow.indexOn) return counts + " · search by meaning is off for this Library"
                            if (SemanticIndex.staysOnDevice) return counts + " · on this computer"
                            return counts + (libraryRow.consent ? " · sent to " + SemanticIndex.destinationLabel : " · kept on this computer")
                        }
                        color: root.theme.mutedText
                        font.family: root.theme.bodyFontFamily
                        font.pixelSize: root.theme.typeMicro
                    }
                }

                StudioButton {
                    id: libraryAction

                    anchors.right: parent.right
                    anchors.top: parent.top
                    visible: libraryRow.indexOn && !SemanticIndex.staysOnDevice
                    theme: root.theme
                    tone: libraryRow.confirming ? "accent" : "plain"
                    label: libraryRow.consent ? "Stop sending" : libraryRow.confirming ? "Send to " + SemanticIndex.destinationLabel : "Include memories…"
                    tip: libraryRow.consent ? "Vectors made from them are deleted here; what was already sent can't be recalled"
                        : libraryRow.confirming ? "What was said in this Library's conversations is sent to be embedded" : ""
                    onClicked: {
                        var id = String(libraryRow.modelData.id)
                        if (libraryRow.consent) {
                            SemanticIndex.setMemoryConsent(id, false)
                        } else if (libraryRow.confirming) {
                            root.confirmingLibrary = ""
                            SemanticIndex.setMemoryConsent(id, true)
                        } else {
                            root.confirmingLibrary = id
                        }
                        MemoryManager.reload()
                    }
                }
            }
        }
    }
}
