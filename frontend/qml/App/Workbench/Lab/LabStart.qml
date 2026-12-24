import QtQuick
import QtQuick.Controls
import Archivist.Services 1.0
import "../../Icons"
import "../Studio"
import "LabFormat.js" as Fmt

// The Lab with nothing open: what it is, the saved experiments, recent runs.
Item {
    id: root

    required property var theme

    signal newRequested()
    signal experimentRequested(string path)
    signal runRequested(string runId)

    Flickable {
        id: scroll

        anchors.fill: parent
        contentWidth: width
        contentHeight: page.implicitHeight + root.theme.px(48)
        clip: true
        boundsBehavior: Flickable.StopAtBounds

        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

        Column {
            id: page

            x: Math.max(root.theme.px(24), (scroll.width - width) / 2)
            y: root.theme.px(28)
            width: Math.min(scroll.width - root.theme.px(48), root.theme.px(720))
            spacing: root.theme.px(18)

            Column {
                width: parent.width
                spacing: root.theme.px(6)

                Text {
                    text: "Experiments on Archivist's intelligence"
                    color: root.theme.appText
                    font.family: root.theme.titleFontFamily
                    font.pixelSize: root.theme.typeTitle
                    font.weight: root.theme.textWeightEmphasis
                }
                Text {
                    width: parent.width
                    wrapMode: Text.WordWrap
                    lineHeight: root.theme.textLineHeightCompact
                    text: "Change one thing, such as a context budget, a prompt, a model or a Hat, and measure what it does on a fixed dataset, repeated, against a baseline. Every trial runs through the real chat path in a disposable profile with synthetic libraries. Scripted models are free; paid models need a spending limit you set when the run starts."
                    color: root.theme.mutedText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.textCaptionSize
                }
            }

            Row {
                spacing: root.theme.px(8)

                StudioButton {
                    theme: root.theme
                    height: root.theme.px(30)
                    tone: "accent"
                    iconName: "add"
                    label: "New experiment"
                    onClicked: root.newRequested()
                }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: "or from a terminal: npm run lab -- capabilities"
                    color: Qt.rgba(root.theme.mutedText.r, root.theme.mutedText.g, root.theme.mutedText.b, 0.8)
                    font.family: root.theme.monospaceFontFamily
                    font.pixelSize: root.theme.typeMicro
                }
            }

            LabEyebrow {
                theme: root.theme
                visible: Lab.experiments.length > 0
                text: "Saved experiments"
            }

            Flow {
                width: parent.width
                spacing: root.theme.px(10)
                visible: Lab.experiments.length > 0

                Repeater {
                    model: Lab.experiments

                    delegate: Rectangle {
                        id: card

                        required property var modelData

                        width: (page.width - root.theme.px(10)) / 2
                        height: cardColumn.implicitHeight + root.theme.px(24)
                        radius: root.theme.radiusMedium
                        color: cardHover.hovered ? root.theme.hoverBg : root.theme.workspaceBgDeep
                        border.width: 1
                        border.color: cardHover.hovered ? root.theme.panelBorder : root.theme.quietBorder

                        Behavior on color { ColorAnimation { duration: root.theme.motionHover } }

                        Column {
                            id: cardColumn

                            x: root.theme.px(14)
                            y: root.theme.px(12)
                            width: parent.width - root.theme.px(28)
                            spacing: root.theme.px(5)

                            Text {
                                width: parent.width
                                text: String(card.modelData.title || card.modelData.id)
                                elide: Text.ElideRight
                                color: root.theme.appText
                                font.family: root.theme.bodyFontFamily
                                font.pixelSize: root.theme.textControlSize
                                font.weight: root.theme.textWeightEmphasis
                            }
                            Text {
                                width: parent.width
                                text: String(card.modelData.hypothesis || card.modelData.error || "")
                                wrapMode: Text.WordWrap
                                maximumLineCount: 3
                                elide: Text.ElideRight
                                lineHeight: root.theme.textLineHeightCompact
                                color: card.modelData.error ? root.theme.danger : root.theme.mutedText
                                font.family: root.theme.bodyFontFamily
                                font.pixelSize: root.theme.textCaptionSize
                            }
                            Text {
                                text: String(card.modelData.source || "") === "repository" ? "In the repository" : "Saved in the lab folder"
                                color: Qt.rgba(root.theme.mutedText.r, root.theme.mutedText.g, root.theme.mutedText.b, 0.75)
                                font.family: root.theme.bodyFontFamily
                                font.pixelSize: root.theme.typeMicro
                            }
                        }

                        HoverHandler { id: cardHover; cursorShape: Qt.PointingHandCursor }
                        TapHandler { onTapped: root.experimentRequested(String(card.modelData.path)) }
                    }
                }
            }

            LabEyebrow {
                theme: root.theme
                visible: Lab.runs.length > 0
                text: "Recent runs"
            }

            Column {
                width: parent.width
                visible: Lab.runs.length > 0

                Repeater {
                    model: Lab.runs.slice(0, 6)

                    delegate: LabRailRow {
                        required property var modelData

                        theme: root.theme
                        width: page.width
                        title: String(modelData.title || modelData.experimentId)
                        detail: Fmt.statusWord(modelData.status) + " · " + Fmt.when(modelData.finishedAt || modelData.createdAt) + " · " + String(modelData.runId)
                        dotColor: Fmt.statusColor(root.theme, modelData.status)
                        pulsing: Fmt.isActive(modelData.status)
                        verdicts: modelData.verdicts || []
                        onActivated: root.runRequested(String(modelData.runId))
                    }
                }
            }

            Text {
                width: parent.width
                wrapMode: Text.WordWrap
                text: "Records live in " + Lab.labRoot + ". Mock results measure the context pipeline (what reached the model, at what cost), not a real model's intelligence."
                color: Qt.rgba(root.theme.mutedText.r, root.theme.mutedText.g, root.theme.mutedText.b, 0.7)
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.typeMicro
            }
        }
    }
}
