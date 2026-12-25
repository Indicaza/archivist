import QtQuick
import QtQuick.Controls
import Archivist.Services 1.0
import "../../Icons"
import "../Studio"
import "LabFormat.js" as Fmt

// One case, side by side: the trial that was opened and the same case and
// repetition answered by another variant. For each: the answer, every
// check with its evidence, what the model received (by kind and by source)
// and what it cost. A person can rate the pair; ratings feed the results.
Item {
    id: root

    required property var theme
    property string trialId: ""
    property string compareVariant: ""
    property int overall: 0
    property string preference: ""
    property string savedNote: ""

    readonly property string runId: Lab.selectedRunId
    readonly property var trial: trialId.length > 0 && runId.length > 0 ? Lab.trial(runId, trialId) : ({})
    readonly property var variants: Lab.selectedRun.variants || []
    readonly property string otherVariant: {
        if (compareVariant.length > 0 && compareVariant !== String(trial.variantId)) {
            return compareVariant
        }
        for (var index = 0; index < variants.length; index += 1) {
            if (String(variants[index].id) !== String(trial.variantId)) {
                return String(variants[index].id)
            }
        }
        return ""
    }
    readonly property string otherTrialId: otherVariant.length > 0 ? Lab.pairedTrialId(trialId, otherVariant) : ""
    readonly property var other: otherTrialId.length > 0 ? Lab.trial(runId, otherTrialId) : ({})
    readonly property var testCase: {
        var cases = Lab.selectedPlan.cases || []
        for (var index = 0; index < cases.length; index += 1) {
            if (String(cases[index].id) === String(trial.caseId)) {
                return cases[index]
            }
        }
        return ({})
    }
    readonly property var variantOptions: variants.map(function(v) { return { id: String(v.id), label: String(v.label || v.id) + (v.role === "baseline" ? " (baseline)" : "") } })

    signal backRequested()
    signal trialRequested(string trialId)

    onTrialIdChanged: {
        root.overall = 0
        root.preference = ""
        root.savedNote = ""
    }

    function variantLabel(id) {
        for (var index = 0; index < variants.length; index += 1) {
            if (String(variants[index].id) === String(id)) {
                return String(variants[index].label || id)
            }
        }
        return String(id)
    }

    function variantIndex(id) {
        for (var index = 0; index < variants.length; index += 1) {
            if (String(variants[index].id) === String(id)) {
                return index
            }
        }
        return -1
    }

    // ---- top bar --------------------------------------------------------------

    Item {
        id: bar

        width: parent.width
        height: root.theme.px(44)

        Row {
            anchors.left: parent.left
            anchors.leftMargin: root.theme.px(12)
            anchors.verticalCenter: parent.verticalCenter
            spacing: root.theme.px(10)

            StudioButton {
                theme: root.theme
                iconName: "chevron-left"
                label: "Results"
                onClicked: root.backRequested()
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: String(root.trial.caseId || "") + "  ·  repetition " + (Number(root.trial.repetition || 0) + 1)
                color: root.theme.appText
                font.family: root.theme.monospaceFontFamily
                font.pixelSize: root.theme.textCaptionSize
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: String(root.testCase.domain || "") + " · " + (root.testCase.tags || []).join(", ")
                color: root.theme.mutedText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.typeMicro
            }
        }

        Rectangle {
            anchors.bottom: parent.bottom
            width: parent.width
            height: 1
            color: root.theme.quietBorder
        }
    }

    Flickable {
        id: scroll

        anchors.top: bar.bottom
        anchors.bottom: parent.bottom
        width: parent.width
        contentWidth: width
        contentHeight: page.implicitHeight + root.theme.px(40)
        clip: true
        boundsBehavior: Flickable.StopAtBounds

        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

        Column {
            id: page

            x: root.theme.px(20)
            y: root.theme.px(16)
            width: scroll.width - root.theme.px(40)
            spacing: root.theme.px(16)

            // ---- the case ------------------------------------------------------

            Rectangle {
                width: page.width
                height: caseColumn.implicitHeight + root.theme.px(24)
                radius: root.theme.radiusMedium
                color: root.theme.workspaceBgDeep
                border.width: 1
                border.color: root.theme.quietBorder

                Column {
                    id: caseColumn

                    x: root.theme.px(14)
                    y: root.theme.px(12)
                    width: parent.width - root.theme.px(28)
                    spacing: root.theme.px(6)

                    Text {
                        width: parent.width
                        wrapMode: Text.WordWrap
                        text: String(root.testCase.question || root.trial.question || "")
                        color: root.theme.appText
                        font.family: root.theme.bodyFontFamily
                        font.pixelSize: root.theme.textControlSize
                        font.weight: root.theme.textWeightEmphasis
                    }
                    Text {
                        width: parent.width
                        wrapMode: Text.WordWrap
                        textFormat: Text.PlainText
                        text: {
                            var expected = root.testCase.expected || {}
                            var lines = []
                            if ((expected.answers || []).length > 0) {
                                lines.push("Expected: " + expected.answers.join(" or "))
                            }
                            if (expected.abstain === true) {
                                lines.push("Expected: say it isn't known")
                            }
                            if ((expected.facts || []).length > 0) {
                                lines.push("Must state: " + expected.facts.join("; "))
                            }
                            if ((expected.wrong || []).length > 0) {
                                lines.push("Wrong or outdated: " + expected.wrong.join(", "))
                            }
                            if (root.testCase.reference) {
                                lines.push("Reference: " + root.testCase.reference)
                            }
                            var relevant = ((root.testCase.sources || {}).relevant || [])
                            if (relevant.length > 0) {
                                lines.push("Relevant sources: " + relevant.join(", "))
                            }
                            var forbidden = ((root.testCase.sources || {}).forbidden || [])
                            if (forbidden.length > 0) {
                                lines.push("Outdated sources: " + forbidden.join(", "))
                            }
                            if (root.trial.hat && root.trial.hat.name) {
                                lines.push("Hat: " + root.trial.hat.name + (root.trial.hat.communication ? " (\"" + root.trial.hat.communication + "\")" : ""))
                            }
                            return lines.join("\n")
                        }
                        color: root.theme.mutedText
                        lineHeight: root.theme.textLineHeightCompact
                        font.family: root.theme.bodyFontFamily
                        font.pixelSize: root.theme.typeCaption
                    }
                }
            }

            // ---- side by side --------------------------------------------------

            Row {
                id: sides

                readonly property bool stacked: page.width < root.theme.px(720)

                width: page.width
                spacing: root.theme.px(14)

                LabTrialColumn {
                    theme: root.theme
                    width: sides.stacked ? page.width : (page.width - sides.spacing) / 2
                    trial: root.trial
                    testCase: root.testCase
                    catalog: Lab.capabilities.metrics || []
                    variantOptions: root.variantOptions
                    seriesColor: Fmt.seriesColor(root.theme, root.variantIndex(root.trial.variantId))
                    onVariantChosen: function(id) {
                        var paired = Lab.pairedTrialId(root.trialId, id)
                        if (paired.length > 0) {
                            root.trialRequested(paired)
                        }
                    }
                }
                LabTrialColumn {
                    visible: !sides.stacked && root.otherTrialId.length > 0
                    theme: root.theme
                    width: (page.width - sides.spacing) / 2
                    trial: root.other
                    testCase: root.testCase
                    catalog: Lab.capabilities.metrics || []
                    variantOptions: root.variantOptions
                    seriesColor: Fmt.seriesColor(root.theme, root.variantIndex(root.other.variantId))
                    onVariantChosen: function(id) { root.compareVariant = id }
                }
            }

            // ---- a person's rating -----------------------------------------------

            Rectangle {
                width: page.width
                height: rateColumn.implicitHeight + root.theme.px(24)
                radius: root.theme.radiusMedium
                color: root.theme.workspaceBgDeep
                border.width: 1
                border.color: root.theme.quietBorder

                Column {
                    id: rateColumn

                    x: root.theme.px(14)
                    y: root.theme.px(12)
                    width: parent.width - root.theme.px(28)
                    spacing: root.theme.px(8)

                    LabEyebrow { theme: root.theme; text: "Your judgement" }

                    Flow {
                        width: parent.width
                        spacing: root.theme.px(14)

                        Row {
                            spacing: root.theme.px(4)

                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                rightPadding: root.theme.px(4)
                                text: root.variantLabel(root.trial.variantId) + ", overall"
                                color: root.theme.mutedText
                                font.family: root.theme.bodyFontFamily
                                font.pixelSize: root.theme.typeCaption
                            }
                            Repeater {
                                model: 5

                                delegate: StudioButton {
                                    required property int index

                                    theme: root.theme
                                    width: root.theme.px(26)
                                    label: String(index + 1)
                                    checked: root.overall === index + 1
                                    tone: checked ? "accent" : "plain"
                                    tip: ["Wrong or useless", "Poor", "Acceptable", "Good", "Excellent"][index]
                                    onClicked: root.overall = index + 1
                                }
                            }
                        }

                        StudioSegmented {
                            visible: root.otherTrialId.length > 0
                            theme: root.theme
                            fill: false
                            current: root.preference
                            options: [
                                { id: "this", label: root.variantLabel(root.trial.variantId) + " is better" },
                                { id: "tie", label: "Same" },
                                { id: "other", label: root.variantLabel(root.other.variantId) + " is better" }
                            ]
                            onChosen: function(id) { root.preference = id }
                        }
                    }

                    Row {
                        width: parent.width
                        spacing: root.theme.px(8)

                        StudioField {
                            id: note

                            width: parent.width - saveRating.width - savedText.width - root.theme.px(16)
                            theme: root.theme
                            placeholder: "A note for the record (optional)"
                        }
                        StudioButton {
                            id: saveRating

                            anchors.verticalCenter: note.verticalCenter
                            theme: root.theme
                            tone: "accent"
                            label: "Record"
                            enabled: root.overall > 0 || root.preference.length > 0
                            tip: "Saved with the run; the results count it as a human evaluation"
                            onClicked: {
                                Lab.rate(root.runId, { trialId: root.trialId, overall: root.overall, preference: root.preference, against: root.otherTrialId, note: note.text })
                                root.savedNote = "Recorded"
                                note.setText("")
                            }
                        }
                        Text {
                            id: savedText

                            anchors.verticalCenter: note.verticalCenter
                            text: root.savedNote
                            color: root.theme.success
                            font.family: root.theme.bodyFontFamily
                            font.pixelSize: root.theme.typeMicro
                        }
                    }
                }
            }
        }
    }
}
