import QtQuick
import QtQuick.Controls
import Archivist.Services 1.0
import "../../Icons"
import "../Studio"
import "LabFormat.js" as Fmt

// Designing an experiment. The definition's text (YAML, the same file the
// CLI runs) is what is edited; the form is a view of it for the common
// parts, and anything the form doesn't show (sweeps, factorials, custom
// gates) stays in the text untouched. Validation and the estimate come from
// the engine's own planner as you type.
Item {
    id: root

    required property var theme

    property string text: ""
    property string path: ""
    property string mode: "form"
    property var definition: ({})
    property string parseError: ""
    property var checked: ({})
    property string spend: ""
    property string savedNote: ""

    readonly property var caps: Lab.capabilities
    readonly property var dimensionOptions: {
        var groups = {}
        var groupList = caps.dimensionGroups || []
        for (var g = 0; g < groupList.length; g += 1) {
            groups[groupList[g].id] = groupList[g].label
        }
        var out = []
        var list = caps.dimensions || []
        for (var index = 0; index < list.length; index += 1) {
            var d = list[index]
            out.push({ id: d.path, label: String(d.path).replace(/^context\.config\./, ""), group: groups[d.group] || d.group })
        }
        return out
    }
    readonly property bool valid: checked.ok === true && parseError.length === 0
    readonly property bool paid: checked.paid === true
    readonly property var estimate: checked.estimate || ({})

    function load(text, path) {
        root.path = path
        root.savedNote = ""
        root.spend = ""
        setText(text)
    }

    function setText(text) {
        root.text = text
        var parsed = Lab.parse(text)
        root.parseError = parsed.ok ? "" : String(parsed.error || "This isn't valid YAML or JSON.")
        if (parsed.ok) {
            root.definition = parsed.definition
        }
        checkTimer.restart()
        if (yaml.text !== text && !yaml.editing) {
            yaml.setText(text)
        }
    }

    // Applies a change to a copy of the definition and rewrites the text.
    function change(mutate) {
        var copy = JSON.parse(JSON.stringify(root.definition || {}))
        mutate(copy)
        setText(Lab.toYaml(copy))
    }

    function dimension(path) {
        var list = caps.dimensions || []
        for (var index = 0; index < list.length; index += 1) {
            if (list[index].path === path) {
                return list[index]
            }
        }
        return null
    }

    function optionsOf(d) {
        var out = []
        if (d && d.type === "permissions") {
            return out
        }
        var options = (d && d.options) || []
        for (var index = 0; index < options.length; index += 1) {
            var option = options[index]
            if (typeof option === "object") {
                out.push({ id: option.id + ":" + option.version, label: option.id + " v" + option.version })
            } else {
                out.push({ id: String(option), label: String(option) })
            }
        }
        return out
    }

    function valueText(value) {
        if (value === undefined || value === null) {
            return ""
        }
        if (Array.isArray(value)) {
            return value.join(", ")
        }
        if (typeof value === "object" && value.id !== undefined) {
            return value.id + ":" + value.version
        }
        return String(value)
    }

    function parseValue(path, text) {
        var d = dimension(path)
        var type = d ? String(d.type) : ""
        if (type === "integer") {
            var n = parseInt(text, 10)
            return isNaN(n) ? text : n
        }
        if (type === "number") {
            var f = parseFloat(text)
            return isNaN(f) ? text : f
        }
        if (type === "boolean") {
            return text === "true"
        }
        if (type === "compiler") {
            var parts = String(text).split(":")
            return { id: parts[0], version: parseInt(parts[1] || "1", 10) }
        }
        if (type === "permissions") {
            return String(text).split(",").map(function(s) { return s.trim() }).filter(function(s) { return s.length > 0 })
        }
        return text
    }

    function issuesText(list) {
        var lines = []
        for (var index = 0; index < (list || []).length; index += 1) {
            var issue = list[index]
            lines.push((issue.path ? issue.path + ": " : "") + issue.message + (issue.hint ? " " + issue.hint : ""))
        }
        return lines
    }

    function run() {
        var dollars = 0
        if (root.paid) {
            dollars = parseFloat(String(root.spend).replace(/[^0-9.]/g, ""))
            if (isNaN(dollars) || dollars <= 0) {
                return
            }
        }
        Lab.start(root.text, dollars)
    }

    Timer {
        id: checkTimer

        interval: 260
        onTriggered: root.checked = root.parseError.length > 0 ? ({ ok: false, errors: [{ path: "", message: root.parseError }] }) : Lab.check(root.text)
    }

    // ---- header -------------------------------------------------------------

    Item {
        id: header

        width: parent.width
        height: root.theme.px(46)

        Text {
            anchors.left: parent.left
            anchors.leftMargin: root.theme.px(18)
            anchors.verticalCenter: parent.verticalCenter
            width: parent.width - toolbar.width - root.theme.px(40)
            text: root.path.length > 0 ? String(root.path).split("/").pop() : "New experiment"
            elide: Text.ElideMiddle
            color: root.theme.mutedText
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.textCaptionSize
        }

        Row {
            id: toolbar

            anchors.right: parent.right
            anchors.rightMargin: root.theme.px(14)
            anchors.verticalCenter: parent.verticalCenter
            spacing: root.theme.px(6)

            StudioSegmented {
                theme: root.theme
                fill: false
                current: root.mode
                options: [
                    { id: "form", label: "Form" },
                    { id: "yaml", label: "YAML", tip: "The whole definition, as the CLI reads it" }
                ]
                onChosen: function(id) { root.mode = id }
            }
            StudioButton {
                theme: root.theme
                height: root.theme.px(28)
                iconName: "save"
                label: "Save"
                enabled: root.parseError.length === 0
                tip: "Save under the lab's experiments folder"
                onClicked: {
                    var saved = Lab.save(root.text)
                    if (saved.length > 0) {
                        root.path = saved
                        root.savedNote = "Saved"
                        savedTimer.restart()
                    }
                }
            }
        }

        Text {
            anchors.right: toolbar.left
            anchors.rightMargin: root.theme.px(8)
            anchors.verticalCenter: parent.verticalCenter
            text: root.savedNote
            color: root.theme.success
            opacity: root.savedNote.length > 0 ? 1 : 0
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.typeMicro

            Behavior on opacity { NumberAnimation { duration: root.theme.motionHover } }
            Timer { id: savedTimer; interval: 1800; onTriggered: root.savedNote = "" }
        }

        Rectangle {
            anchors.bottom: parent.bottom
            width: parent.width
            height: 1
            color: root.theme.quietBorder
        }
    }

    // ---- YAML ---------------------------------------------------------------

    Flickable {
        id: yamlScroll

        anchors.top: header.bottom
        anchors.bottom: footer.top
        width: parent.width
        visible: root.mode === "yaml"
        contentWidth: width
        contentHeight: yaml.implicitHeight + root.theme.px(28)
        clip: true
        boundsBehavior: Flickable.StopAtBounds

        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

        StudioField {
            id: yaml

            x: root.theme.px(18)
            y: root.theme.px(14)
            width: yamlScroll.width - root.theme.px(36)
            multiline: true
            monospace: true
            minLines: 24
            maxLines: 400
            theme: root.theme
            onTextChanged: if (editing && text !== root.text) root.setText(text)
        }
    }

    // ---- form ---------------------------------------------------------------

    Flickable {
        id: formScroll

        anchors.top: header.bottom
        anchors.bottom: footer.top
        width: parent.width
        visible: root.mode === "form"
        contentWidth: width
        contentHeight: form.implicitHeight + root.theme.px(36)
        clip: true
        boundsBehavior: Flickable.StopAtBounds

        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

        Column {
            id: form

            x: Math.max(root.theme.px(18), (formScroll.width - width) / 2)
            y: root.theme.px(16)
            width: Math.min(formScroll.width - root.theme.px(36), root.theme.px(760))
            spacing: root.theme.px(16)

            StudioField {
                theme: root.theme
                width: form.width
                label: "Title"
                value: String(root.definition.title || "")
                textSize: root.theme.textControlSize
                onCommitted: function(text) { root.change(function(d) { d.title = text }) }
            }
            StudioField {
                theme: root.theme
                width: form.width
                label: "Hypothesis"
                multiline: true
                minLines: 2
                maxLines: 5
                placeholder: "What you expect to change, and why"
                value: String(root.definition.hypothesis || "")
                onCommitted: function(text) { root.change(function(d) { d.hypothesis = text }) }
            }

            // Dataset, split and repetitions.
            Flow {
                width: form.width
                spacing: root.theme.px(12)

                StudioSelect {
                    theme: root.theme
                    width: root.theme.px(220)
                    label: "Dataset"
                    current: String((root.definition.dataset || {}).id || "")
                    options: Lab.datasets.map(function(d) { return { id: String(d.id), label: String(d.title || d.id) } })
                    detail: {
                        var id = String((root.definition.dataset || {}).id || "")
                        for (var index = 0; index < Lab.datasets.length; index += 1) {
                            if (String(Lab.datasets[index].id) === id) {
                                return Lab.datasets[index].cases + " cases · v" + Lab.datasets[index].version
                            }
                        }
                        return ""
                    }
                    onChosen: function(id) { root.change(function(d) { d.dataset = d.dataset || {}; d.dataset.id = id }) }
                }
                Column {
                    spacing: root.theme.px(4)

                    LabEyebrow { theme: root.theme; text: "Cases" }
                    StudioSegmented {
                        theme: root.theme
                        fill: false
                        current: String((root.definition.dataset || {}).split || "dev")
                        options: [
                            { id: "dev", label: "Development", tip: "Cases you tune against" },
                            { id: "heldout", label: "Held out", tip: "Cases kept back to confirm a result" },
                            { id: "all", label: "All" }
                        ]
                        onChosen: function(id) { root.change(function(d) { d.dataset = d.dataset || {}; d.dataset.split = id }) }
                    }
                }
                Column {
                    spacing: root.theme.px(4)

                    LabEyebrow { theme: root.theme; text: "Repetitions" }
                    StudioSegmented {
                        theme: root.theme
                        fill: false
                        current: String(root.definition.repetitions || 1)
                        options: [
                            { id: "1", label: "1" },
                            { id: "2", label: "2" },
                            { id: "3", label: "3" },
                            { id: "5", label: "5" }
                        ]
                        onChosen: function(id) { root.change(function(d) { d.repetitions = Number(id) }) }
                    }
                }
            }

            // ---- variants -------------------------------------------------

            LabEyebrow { theme: root.theme; text: "Variants" }

            Rectangle {
                width: form.width
                height: baselineColumn.implicitHeight + root.theme.px(22)
                radius: root.theme.radiusMedium
                color: root.theme.workspaceBgDeep
                border.width: 1
                border.color: root.theme.quietBorder

                Column {
                    id: baselineColumn

                    x: root.theme.px(12)
                    y: root.theme.px(11)
                    width: parent.width - root.theme.px(24)
                    spacing: root.theme.px(6)

                    Row {
                        width: parent.width
                        spacing: root.theme.px(8)

                        LabTag { theme: root.theme; text: "Baseline"; anchors.verticalCenter: parent.verticalCenter }
                        StudioField {
                            width: parent.width - root.theme.px(80)
                            theme: root.theme
                            quiet: true
                            value: String((root.definition.baseline || {}).label || "")
                            placeholder: "Baseline"
                            onCommitted: function(text) { root.change(function(d) { d.baseline = d.baseline || {}; d.baseline.label = text }) }
                        }
                    }
                    Text {
                        width: parent.width
                        wrapMode: Text.WordWrap
                        text: {
                            var variants = root.checked.variants || []
                            if (variants.length === 0) {
                                return "Archivist's defaults."
                            }
                            var config = variants[0].config || {}
                            var engine = config.engine || {}
                            var compiler = (config.context || {}).compiler || {}
                            return engine.provider + " · " + engine.model + " · " + compiler.id + " v" + compiler.version + " · Hat: " + (config.hat === "case" ? "each case's own" : String(config.hat || "none"))
                        }
                        color: root.theme.mutedText
                        font.family: root.theme.monospaceFontFamily
                        font.pixelSize: root.theme.typeMicro
                    }
                }
            }

            Repeater {
                model: root.definition.candidates || []

                delegate: Rectangle {
                    id: candidate

                    required property var modelData
                    required property int index

                    readonly property var changes: modelData.changes || ({})
                    readonly property var changeKeys: Object.keys(changes)

                    width: form.width
                    height: candidateColumn.implicitHeight + root.theme.px(22)
                    radius: root.theme.radiusMedium
                    color: root.theme.workspaceBgDeep
                    border.width: 1
                    border.color: root.theme.quietBorder

                    Column {
                        id: candidateColumn

                        x: root.theme.px(12)
                        y: root.theme.px(11)
                        width: parent.width - root.theme.px(24)
                        spacing: root.theme.px(6)

                        Row {
                            width: parent.width
                            spacing: root.theme.px(8)

                            LabTag { theme: root.theme; text: "Candidate"; accent: true; anchors.verticalCenter: parent.verticalCenter }
                            StudioField {
                                width: parent.width - root.theme.px(80) - removeCandidate.width - root.theme.px(8)
                                theme: root.theme
                                quiet: true
                                value: String(candidate.modelData.label || candidate.modelData.id || "")
                                onCommitted: function(text) { root.change(function(d) { d.candidates[candidate.index].label = text }) }
                            }
                            StudioButton {
                                id: removeCandidate

                                anchors.verticalCenter: parent.verticalCenter
                                theme: root.theme
                                iconName: "trash"
                                tip: "Remove this candidate"
                                onClicked: root.change(function(d) { d.candidates.splice(candidate.index, 1) })
                            }
                        }

                        Repeater {
                            model: candidate.changeKeys

                            delegate: Row {
                                id: changeRow

                                required property var modelData

                                readonly property string key: String(modelData)
                                readonly property var dim: root.dimension(key)
                                readonly property var choices: root.optionsOf(dim)

                                width: candidateColumn.width
                                spacing: root.theme.px(6)

                                StudioSelect {
                                    width: Math.min(root.theme.px(280), changeRow.width * 0.45)
                                    theme: root.theme
                                    options: root.dimensionOptions
                                    current: changeRow.key
                                    display: changeRow.key.replace(/^context\.config\./, "")
                                    onChosen: function(id) {
                                        root.change(function(d) {
                                            var changes = d.candidates[candidate.index].changes
                                            var value = changes[changeRow.key]
                                            delete changes[changeRow.key]
                                            var target = root.dimension(id)
                                            changes[id] = target && target["default"] !== undefined ? target["default"] : value
                                        })
                                    }
                                }
                                Text {
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: "="
                                    color: root.theme.mutedText
                                    font.family: root.theme.monospaceFontFamily
                                    font.pixelSize: root.theme.textCaptionSize
                                }
                                StudioSelect {
                                    visible: changeRow.choices.length > 0
                                    width: changeRow.width - x - removeChange.width - root.theme.px(6)
                                    theme: root.theme
                                    options: changeRow.choices
                                    current: root.valueText(candidate.changes[changeRow.key])
                                    onChosen: function(id) {
                                        root.change(function(d) { d.candidates[candidate.index].changes[changeRow.key] = root.parseValue(changeRow.key, id) })
                                    }
                                }
                                StudioField {
                                    visible: changeRow.choices.length === 0
                                    width: changeRow.width - x - removeChange.width - root.theme.px(6)
                                    theme: root.theme
                                    monospace: true
                                    multiline: changeRow.dim !== null && changeRow.dim.type === "text"
                                    minLines: 2
                                    maxLines: 8
                                    value: root.valueText(candidate.changes[changeRow.key])
                                    hint: changeRow.dim !== null ? String(changeRow.dim.description || "") + (changeRow.dim.minimum !== undefined ? " (" + changeRow.dim.minimum + "–" + changeRow.dim.maximum + ")" : "") : ""
                                    onCommitted: function(text) {
                                        root.change(function(d) { d.candidates[candidate.index].changes[changeRow.key] = root.parseValue(changeRow.key, text) })
                                    }
                                }
                                StudioButton {
                                    id: removeChange

                                    theme: root.theme
                                    iconName: "close"
                                    tip: "Remove this change"
                                    onClicked: root.change(function(d) { delete d.candidates[candidate.index].changes[changeRow.key] })
                                }
                            }
                        }

                        StudioButton {
                            theme: root.theme
                            iconName: "add"
                            label: "Change something"
                            tip: "Pick what this candidate changes from the baseline"
                            onClicked: root.change(function(d) {
                                var changes = d.candidates[candidate.index].changes = d.candidates[candidate.index].changes || {}
                                var path = "context.config.libraryEvidenceTokens"
                                if (changes[path] !== undefined) {
                                    path = "engine.model"
                                }
                                var target = root.dimension(path)
                                changes[path] = target && target["default"] !== undefined ? target["default"] : ""
                            })
                        }
                    }
                }
            }

            // A sweep or factorial adds variants the form doesn't edit.
            Text {
                visible: root.definition.sweep !== undefined || root.definition.factorial !== undefined
                width: form.width
                wrapMode: Text.WordWrap
                text: (root.definition.sweep !== undefined ? "Also sweeps " + String((root.definition.sweep || {}).path || "") + ". " : "")
                    + (root.definition.factorial !== undefined ? "Also crosses factors (factorial). " : "")
                    + "Edit those in YAML; they're counted below."
                color: root.theme.mutedText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.typeCaption
            }

            StudioButton {
                theme: root.theme
                iconName: "add"
                label: "Add a candidate"
                onClicked: root.change(function(d) {
                    d.candidates = d.candidates || []
                    var n = d.candidates.length + 1
                    d.candidates.push({ id: "candidate-" + n, label: "Candidate " + n, changes: { "context.config.libraryEvidenceTokens": 3000 } })
                })
            }

            // ---- evaluation -----------------------------------------------

            LabEyebrow { theme: root.theme; text: "Measured by" }

            Flow {
                width: form.width
                spacing: root.theme.px(6)

                Repeater {
                    model: root.caps.evaluators || []

                    delegate: StudioButton {
                        required property var modelData

                        readonly property var chosen: ((root.definition.evaluation || {}).evaluators) || null
                        // The mandatory gates (no leak, no budget breach) need these two,
                        // so the Lab always runs them whatever the definition says.
                        readonly property bool required: modelData.id === "privacy-isolation" || modelData.id === "token-budget"
                        readonly property bool on: required || (chosen === null ? modelData.kind === "deterministic" : chosen.indexOf(String(modelData.id)) >= 0)

                        theme: root.theme
                        height: root.theme.px(26)
                        visible: modelData.kind === "deterministic"
                        checked: on
                        iconName: on ? "check" : ""
                        label: String(modelData.id)
                        tip: required ? "Always on: a candidate that leaks or breaks the budget is rejected. " + String(modelData.description || "")
                                      : String(modelData.description || "")
                        onClicked: if (!required) root.change(function(d) {
                            d.evaluation = d.evaluation || {}
                            var list = d.evaluation.evaluators
                            if (!list) {
                                list = (root.caps.evaluators || []).filter(function(e) { return e.kind === "deterministic" }).map(function(e) { return String(e.id) })
                            }
                            var at = list.indexOf(String(modelData.id))
                            if (at >= 0) {
                                list.splice(at, 1)
                            } else {
                                list.push(String(modelData.id))
                            }
                            d.evaluation.evaluators = list
                        })
                    }
                }
            }

            Row {
                width: form.width
                spacing: root.theme.px(12)

                StudioToggleRow {
                    width: (form.width - root.theme.px(12)) / 2
                    theme: root.theme
                    title: "Judge each answer"
                    summary: "A judge model scores each answer against a rubric. Its model is set in the definition (scripted by default)."
                    checked: ((root.definition.evaluation || {}).judge || {}).enabled === true
                    onToggled: function(on) { root.change(function(d) { d.evaluation = d.evaluation || {}; d.evaluation.judge = d.evaluation.judge || {}; d.evaluation.judge.enabled = on }) }
                }
                StudioToggleRow {
                    width: (form.width - root.theme.px(12)) / 2
                    theme: root.theme
                    title: "Compare with the baseline"
                    summary: "The judge also picks the better of each candidate's and the baseline's answers, in random order."
                    checked: ((root.definition.evaluation || {}).judge || {}).pairwise === true
                    locked: ((root.definition.evaluation || {}).judge || {}).enabled !== true
                    onToggled: function(on) { root.change(function(d) { d.evaluation = d.evaluation || {}; d.evaluation.judge = d.evaluation.judge || {}; d.evaluation.judge.pairwise = on }) }
                }
            }

            // ---- limits ---------------------------------------------------

            LabEyebrow { theme: root.theme; text: "Limits" }

            Text {
                width: form.width
                wrapMode: Text.WordWrap
                text: "Enforced by the lab's gateway on what is actually sent, not by a prompt. A run stops when it reaches any of them and keeps what it finished."
                color: root.theme.mutedText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.typeCaption
            }

            Flow {
                width: form.width
                spacing: root.theme.px(10)

                Repeater {
                    model: [
                        { key: "maxRequests", label: "Requests", hint: "Model and embedding requests" },
                        { key: "maxTokens", label: "Tokens", hint: "Input and output tokens" },
                        { key: "maxConcurrent", label: "At once", hint: "Trials running together" },
                        { key: "maxRuntimeSeconds", label: "Seconds", hint: "Wall-clock time" },
                        { key: "maxSpendUsd", label: "Spend (USD)", hint: "0 allows no paid requests" }
                    ]

                    delegate: StudioField {
                        required property var modelData

                        theme: root.theme
                        width: root.theme.px(132)
                        label: modelData.label
                        monospace: true
                        hint: modelData.hint
                        value: {
                            var limits = root.definition.limits || {}
                            var normalized = ((root.checked.definition || {}).limits) || {}
                            var v = limits[modelData.key] !== undefined ? limits[modelData.key] : normalized[modelData.key]
                            return v === undefined ? "" : String(v)
                        }
                        onCommitted: function(text) {
                            var number = parseFloat(text)
                            root.change(function(d) {
                                d.limits = d.limits || {}
                                if (isNaN(number)) {
                                    delete d.limits[modelData.key]
                                } else {
                                    d.limits[modelData.key] = number
                                }
                            })
                        }
                    }
                }
            }
        }
    }

    // ---- footer: validation, estimate, run ------------------------------------

    Rectangle {
        id: footer

        anchors.bottom: parent.bottom
        width: parent.width
        height: footerColumn.implicitHeight + root.theme.px(20)
        color: root.theme.workspaceBgDeep

        Rectangle {
            width: parent.width
            height: 1
            color: root.theme.quietBorder
        }

        Column {
            id: footerColumn

            x: root.theme.px(18)
            y: root.theme.px(10)
            width: parent.width - root.theme.px(36)
            spacing: root.theme.px(6)

            Repeater {
                model: root.issuesText(root.checked.errors).slice(0, 4)

                delegate: Text {
                    required property var modelData

                    width: footerColumn.width
                    wrapMode: Text.WordWrap
                    text: modelData
                    color: root.theme.danger
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeCaption
                }
            }
            Repeater {
                model: root.issuesText(root.checked.warnings).slice(0, 2)

                delegate: Text {
                    required property var modelData

                    width: footerColumn.width
                    wrapMode: Text.WordWrap
                    text: modelData
                    color: root.theme.warning
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeCaption
                }
            }

            Item {
                width: parent.width
                height: Math.max(runButton.height, estimateText.implicitHeight)

                Text {
                    id: estimateText

                    anchors.left: parent.left
                    anchors.right: spendRow.left
                    anchors.rightMargin: root.theme.px(10)
                    anchors.verticalCenter: parent.verticalCenter
                    wrapMode: Text.WordWrap
                    text: !root.valid ? "Fix the definition to see what it would run."
                        : (root.checked.cases || []).length + " cases × " + (root.checked.variants || []).length + " variants × " + Number((root.checked.definition || {}).repetitions || 1)
                          + " = " + Number(root.estimate.trials || 0) + " trials · about " + Number(root.estimate.requests || 0) + " requests, "
                          + Fmt.tokens(root.estimate.tokens) + " tokens, " + Fmt.duration(Number(root.estimate.runtimeSeconds || 0) * 1000)
                          + " · " + (root.paid ? "worst case $" + Number(root.estimate.worstCaseSpendUsd || 0).toFixed(2) : "free (scripted models)")
                    color: root.valid ? root.theme.appText : root.theme.mutedText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeCaption
                }

                Row {
                    id: spendRow

                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: root.theme.px(6)

                    StudioField {
                        visible: root.paid
                        anchors.verticalCenter: parent.verticalCenter
                        width: root.theme.px(96)
                        theme: root.theme
                        monospace: true
                        placeholder: "$ limit"
                        value: root.spend
                        onTextChanged: root.spend = text
                    }
                    StudioButton {
                        id: runButton

                        theme: root.theme
                        height: root.theme.px(30)
                        tone: "accent"
                        iconName: "play"
                        enabled: root.valid && Lab.runnerAvailable && (!root.paid || parseFloat(root.spend) > 0)
                        label: root.valid ? "Run " + Number(root.estimate.trials || 0) + " trials" : "Run"
                        tip: !Lab.runnerAvailable ? "The lab runner isn't built beside the app"
                            : root.paid ? "This uses a paid provider: set the most this run may spend" : "Runs in disposable profiles; nothing of yours is touched"
                        onClicked: root.run()
                    }
                }
            }
        }
    }
}
