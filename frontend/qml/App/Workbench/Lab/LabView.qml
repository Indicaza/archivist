import QtQuick
import QtQuick.Controls
import Archivist.Services 1.0
import "../../Icons"
import "../Studio"
import "LabFormat.js" as Fmt

// The Intelligence Lab in a panel (LAB.md). A rail of saved experiments and
// runs beside one of three pages: designing an experiment, a run (progress,
// comparison and cases) and one trial in detail. Everything here goes
// through the same engine and records as `npm run lab`, so a run started
// here shows up in the CLI and the other way round.
Item {
    id: root

    required property var theme

    // "start" | "design" | "run"
    property string page: Lab.selectedRunId.length > 0 ? "run" : "start"
    property string trialId: ""
    readonly property bool narrow: width < theme.px(760)

    function openRun(runId) {
        root.trialId = ""
        Lab.selectRun(runId)
        root.page = "run"
    }

    function design(text, path) {
        Lab.selectRun("")
        designer.load(text, path || "")
        root.page = "design"
    }

    function newExperiment() {
        design(Lab.newDefinition("my-experiment").yaml, "")
    }

    Component.onCompleted: Lab.refresh()

    Connections {
        target: Lab
        function onRunStarted(runId) { root.openRun(runId) }
    }

    Rectangle {
        anchors.fill: parent
        color: root.theme.workspaceBg
    }

    // ---- rail --------------------------------------------------------------

    Rectangle {
        id: rail

        width: root.narrow ? 0 : root.theme.px(232)
        visible: !root.narrow
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        color: root.theme.workspaceBgDeep

        Rectangle {
            anchors.right: parent.right
            width: 1
            height: parent.height
            color: root.theme.quietBorder
        }

        Column {
            id: railHead

            x: root.theme.px(12)
            y: root.theme.px(12)
            width: rail.width - root.theme.px(24)
            spacing: root.theme.px(10)

            Row {
                spacing: root.theme.px(7)

                AppIcon {
                    anchors.verticalCenter: parent.verticalCenter
                    name: "flask"
                    tone: "accent"
                    iconSize: root.theme.px(14)
                }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: "Intelligence Lab"
                    color: root.theme.appText
                    font.family: root.theme.titleFontFamily
                    font.pixelSize: root.theme.textControlSize
                    font.weight: root.theme.textWeightEmphasis
                }
            }

            StudioButton {
                theme: root.theme
                width: parent.width
                height: root.theme.px(28)
                tone: "accent"
                iconName: "add"
                label: "New experiment"
                tip: "Start from a small working definition"
                onClicked: root.newExperiment()
            }
        }

        Flickable {
            id: railScroll

            anchors.top: railHead.bottom
            anchors.topMargin: root.theme.px(12)
            anchors.bottom: parent.bottom
            width: rail.width - 1
            contentWidth: width
            contentHeight: railColumn.implicitHeight + root.theme.px(16)
            clip: true
            boundsBehavior: Flickable.StopAtBounds

            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

            Column {
                id: railColumn

                width: railScroll.width
                spacing: root.theme.px(2)

                LabEyebrow {
                    theme: root.theme
                    x: root.theme.px(12)
                    text: "Experiments"
                }

                Repeater {
                    model: Lab.experiments

                    delegate: LabRailRow {
                        required property var modelData

                        theme: root.theme

                        width: railColumn.width
                        title: String(modelData.title || modelData.id)
                        detail: modelData.error ? String(modelData.error) : String(modelData.id)
                        detailColor: modelData.error ? root.theme.danger : root.theme.mutedText
                        current: root.page === "design" && designer.path === String(modelData.path)
                        onActivated: {
                            var loaded = Lab.loadExperiment(String(modelData.path))
                            root.design(String(loaded.text || ""), String(modelData.path))
                        }
                    }
                }

                Item { width: 1; height: root.theme.px(10) }

                LabEyebrow {
                    theme: root.theme
                    x: root.theme.px(12)
                    text: Lab.runs.length === 0 ? "No runs yet" : "Runs"
                }

                Repeater {
                    model: Lab.runs

                    delegate: LabRailRow {
                        required property var modelData

                        theme: root.theme

                        readonly property var progress: modelData.progress || ({})
                        readonly property bool active: Fmt.isActive(modelData.status)

                        width: railColumn.width
                        title: String(modelData.title || modelData.experimentId)
                        detail: active
                            ? Fmt.statusWord(modelData.status) + " · " + Number(progress.done || 0) + " of " + Number(progress.total || 0)
                            : Fmt.statusWord(modelData.status) + " · " + Fmt.when(modelData.finishedAt || modelData.createdAt)
                        dotColor: Fmt.statusColor(root.theme, modelData.status)
                        pulsing: active
                        current: root.page === "run" && Lab.selectedRunId === String(modelData.runId)
                        verdicts: modelData.verdicts || []
                        onActivated: root.openRun(String(modelData.runId))
                    }
                }
            }
        }
    }

    // ---- pages -------------------------------------------------------------

    Item {
        id: content

        anchors.left: rail.right
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom

        LabStart {
            anchors.fill: parent
            visible: root.page === "start"
            theme: root.theme
            onNewRequested: root.newExperiment()
            onExperimentRequested: function(path) {
                var loaded = Lab.loadExperiment(path)
                root.design(String(loaded.text || ""), path)
            }
            onRunRequested: function(runId) { root.openRun(runId) }
        }

        LabDesigner {
            id: designer

            anchors.fill: parent
            visible: root.page === "design"
            theme: root.theme
        }

        LabRun {
            anchors.fill: parent
            visible: root.page === "run" && root.trialId.length === 0
            theme: root.theme
            onTrialRequested: function(trialId) { root.trialId = trialId }
            onRefineRequested: function(text) { root.design(text, "") }
        }

        LabTrial {
            anchors.fill: parent
            visible: root.page === "run" && root.trialId.length > 0
            theme: root.theme
            trialId: root.trialId
            onBackRequested: root.trialId = ""
            onTrialRequested: function(trialId) { root.trialId = trialId }
        }
    }

    // Errors from the store, quietly at the bottom until dismissed.
    Rectangle {
        anchors.horizontalCenter: content.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: root.theme.px(14)
        visible: Lab.errorMessage.length > 0
        width: Math.min(content.width - root.theme.px(40), errorText.implicitWidth + root.theme.px(48))
        height: errorText.implicitHeight + root.theme.px(16)
        radius: root.theme.radiusSmall
        color: root.theme.controlSurfaceBg
        border.width: 1
        border.color: Qt.rgba(root.theme.danger.r, root.theme.danger.g, root.theme.danger.b, 0.5)

        Text {
            id: errorText

            x: root.theme.px(12)
            anchors.verticalCenter: parent.verticalCenter
            width: parent.width - root.theme.px(44)
            text: Lab.errorMessage
            wrapMode: Text.WordWrap
            color: root.theme.appText
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.textCaptionSize
        }
        StudioButton {
            anchors.right: parent.right
            anchors.rightMargin: root.theme.px(4)
            anchors.verticalCenter: parent.verticalCenter
            theme: root.theme
            iconName: "close"
            tip: "Dismiss"
            onClicked: Lab.clearError()
        }
    }
}
