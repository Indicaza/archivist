import QtQuick
import QtQuick.Controls
import Archivist.Services 1.0
import "../../Icons"

// Where a Studio session starts: pick up a draft, or begin a swarm or a
// single agent. Shown over the canvas when no draft is open, and from the
// draft's name in the header.
Item {
    id: root

    required property var theme
    required property var tokens
    property bool dismissible: false

    signal chosen()
    signal dismissed()
    signal leaveRequested()

    function begin(kind) {
        var id = Studio.createDraft("", kind)
        if (String(id).length > 0) {
            root.chosen()
        }
    }

    onVisibleChanged: {
        if (visible) {
            Studio.refreshDrafts()
        }
    }
    Component.onCompleted: Studio.refreshDrafts()

    Rectangle {
        anchors.fill: parent
        color: Qt.rgba(0.03, 0.03, 0.03, root.dismissible ? 0.62 : 0.35)
    }

    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.AllButtons
        hoverEnabled: true
        onClicked: {
            if (root.dismissible) {
                root.dismissed()
            }
        }
        onWheel: function(wheel) { wheel.accepted = true }
    }

    Rectangle {
        id: sheet

        anchors.centerIn: parent
        width: Math.min(root.theme.px(460), root.width - root.theme.px(32))
        height: Math.min(content.implicitHeight + root.theme.px(36), root.height - root.theme.px(24))
        radius: root.theme.radiusLarge
        gradient: Gradient {
            GradientStop { position: 0; color: Qt.rgba(root.tokens.glassTop.r, root.tokens.glassTop.g, root.tokens.glassTop.b, 0.98) }
            GradientStop { position: 1; color: Qt.rgba(root.tokens.glassBottom.r, root.tokens.glassBottom.g, root.tokens.glassBottom.b, 0.98) }
        }
        border.width: 1
        border.color: root.tokens.glassBorder

        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.AllButtons
        }

        Rectangle {
            x: parent.radius
            y: 1
            width: parent.width - parent.radius * 2
            height: 1
            color: Qt.rgba(1, 1, 1, root.tokens.bevelLightOpacity)
        }

        Flickable {
            anchors.fill: parent
            anchors.margins: root.theme.px(18)
            contentWidth: width
            contentHeight: content.implicitHeight
            clip: true
            boundsBehavior: Flickable.StopAtBounds

            Column {
                id: content

                width: parent.width
                spacing: root.theme.px(12)

                Text {
                    text: "Agent and Swarm Studio"
                    color: root.theme.appText
                    font.family: root.theme.titleFontFamily
                    font.pixelSize: root.theme.typeTitle
                }
                Text {
                    width: parent.width
                    wrapMode: Text.WordWrap
                    lineHeight: root.theme.textLineHeightCompact
                    text: "Design agents and the way they work together, on a canvas, as YAML, or by describing what you want in the conversation. All three edit the same draft."
                    color: root.theme.mutedText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.textCaptionSize
                }

                Row {
                    width: parent.width
                    spacing: root.theme.px(8)

                    component Choice: Rectangle {
                        id: choice

                        property string title: ""
                        property string line: ""
                        property string icon: ""

                        signal picked()

                        width: (content.width - root.theme.px(8)) / 2
                        height: root.theme.px(78)
                        radius: root.theme.radiusMedium
                        color: choiceArea.containsMouse ? root.theme.hoverBg : Qt.rgba(1, 1, 1, 0.03)
                        border.width: 1
                        border.color: choiceArea.containsMouse ? root.theme.accent : root.theme.panelBorder
                        activeFocusOnTab: true
                        Accessible.role: Accessible.Button
                        Accessible.name: title
                        Keys.onReturnPressed: choice.picked()

                        Behavior on border.color { ColorAnimation { duration: root.theme.motionFast } }

                        AppIcon {
                            x: root.theme.px(12)
                            y: root.theme.px(12)
                            name: choice.icon
                            tone: choiceArea.containsMouse ? "accent" : "muted"
                            iconSize: 16
                        }
                        Text {
                            x: root.theme.px(36)
                            y: root.theme.px(10)
                            text: choice.title
                            color: root.theme.appText
                            font.family: root.theme.bodyFontFamily
                            font.pixelSize: root.theme.textControlSize
                            font.weight: root.theme.textWeightEmphasis
                        }
                        Text {
                            x: root.theme.px(12)
                            y: root.theme.px(36)
                            width: parent.width - root.theme.px(24)
                            wrapMode: Text.WordWrap
                            maximumLineCount: 2
                            elide: Text.ElideRight
                            text: choice.line
                            color: root.theme.mutedText
                            font.family: root.theme.bodyFontFamily
                            font.pixelSize: root.theme.typeEyebrow
                        }
                        MouseArea {
                            id: choiceArea

                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: choice.picked()
                        }
                    }

                    Choice {
                        title: "New swarm"
                        icon: "graph"
                        line: "Several agents and how work moves between them."
                        onPicked: root.begin("swarm")
                    }
                    Choice {
                        title: "New agent"
                        icon: "agent"
                        line: "One agent: its engine, identity, tools and memory."
                        onPicked: root.begin("agent")
                    }
                }

                Text {
                    visible: Studio.drafts.length > 0
                    topPadding: root.theme.px(4)
                    text: "Drafts"
                    color: root.theme.mutedText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeEyebrow
                    font.letterSpacing: root.theme.textTrackingCaps
                    font.capitalization: Font.AllUppercase
                }

                Column {
                    width: parent.width
                    spacing: 2

                    Repeater {
                        model: Studio.drafts.slice(0, 12)

                        delegate: Rectangle {
                            id: row

                            required property var modelData

                            readonly property bool current: String(modelData.id) === Studio.draftId

                            width: content.width
                            height: root.theme.px(34)
                            radius: root.theme.radiusSmall
                            color: rowArea.containsMouse ? root.theme.hoverBg : "transparent"

                            AppIcon {
                                x: root.theme.px(8)
                                anchors.verticalCenter: parent.verticalCenter
                                name: String(row.modelData.kind) === "agent" ? "agent" : "graph"
                                tone: row.current ? "accent" : "muted"
                                iconSize: 14
                            }
                            Text {
                                x: root.theme.px(30)
                                anchors.verticalCenter: parent.verticalCenter
                                width: parent.width - x - meta.width - archive.width - root.theme.px(20)
                                elide: Text.ElideRight
                                text: String(row.modelData.title || "Untitled")
                                color: root.theme.appText
                                font.family: root.theme.bodyFontFamily
                                font.pixelSize: root.theme.textCaptionSize
                            }
                            Text {
                                id: meta

                                anchors.right: archive.left
                                anchors.rightMargin: root.theme.px(8)
                                anchors.verticalCenter: parent.verticalCenter
                                text: row.current ? "open" : Number(row.modelData.savedVersion || 0) > 0 ? "v" + row.modelData.savedVersion : "draft"
                                color: row.current ? root.theme.accentBright : root.theme.mutedText
                                font.family: root.theme.monospaceFontFamily
                                font.pixelSize: root.theme.typeMicro
                            }
                            MouseArea {
                                id: rowArea

                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: {
                                    if (row.current || Studio.openDraft(String(row.modelData.id))) {
                                        root.chosen()
                                    }
                                }
                            }
                            StudioButton {
                                id: archive

                                anchors.right: parent.right
                                anchors.rightMargin: root.theme.px(4)
                                anchors.verticalCenter: parent.verticalCenter
                                theme: root.theme
                                width: root.theme.px(24)
                                height: root.theme.px(24)
                                opacity: rowArea.containsMouse || hovered ? 1 : 0
                                visible: !row.current
                                iconName: "archive"
                                tip: "Put this draft away"
                                onClicked: Studio.archiveDraft(String(row.modelData.id))
                            }
                        }
                    }
                }

                Row {
                    spacing: root.theme.px(6)

                    StudioButton {
                        theme: root.theme
                        visible: root.dismissible
                        label: "Back to the canvas"
                        onClicked: root.dismissed()
                    }
                    StudioButton {
                        theme: root.theme
                        label: "Leave the Studio"
                        tip: "Put the workspace back as it was"
                        onClicked: root.leaveRequested()
                    }
                }
            }
        }
    }
}
