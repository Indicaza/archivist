import QtQuick
import QtQuick.Controls
import "../../Icons"

// One agent on the canvas: a raised pane of smoked glass under three
// lights. A warm key light falls from the upper left, a cool fill lifts the
// lower right, and a thin rim catches the top edge. Hovering tilts the pane
// toward the pointer and slides a soft highlight across it.
//
// The card draws what it is given (`agent`, a node from Studio.nodes) and
// the state it is in. It doesn't decide anything: selection, validity and
// activity are passed in. Nothing here animates while the card is at rest.
Item {
    id: root

    required property var theme
    required property var tokens
    property var agent: ({})
    property bool selected: false
    property bool hovered: false
    property bool pressed: false
    property bool dragging: false
    // "", "running" or "reviewing": a task of a real run is active.
    property string activity: ""
    // A connect drag is over this card: it would become the target.
    property bool targeted: false
    property bool dimmed: false
    // A lone agent leads nobody: the host hides the badge then.
    property bool showLead: true
    // Briefly true after something changed this agent.
    property bool touched: false
    // The pointer inside the card, each from -1 to 1.
    property real pointerX: 0
    property real pointerY: 0

    readonly property string agentId: String(agent.id || "")
    readonly property string severity: String(agent.severity || "")
    readonly property bool invalid: severity === "error"
    readonly property bool active: activity.length > 0
    readonly property bool raised: hovered || dragging || selected
    readonly property color hue: theme.agentHue(agentId)
    readonly property color stateColor: invalid ? tokens.invalid
        : active ? tokens.active
        : selected ? tokens.selected
        : targeted ? tokens.selected
        : "transparent"
    readonly property real lift: dragging ? tokens.liftHover + 5 : hovered ? tokens.liftHover : tokens.liftRest
    readonly property bool motion: theme.motionSpeed > 0

    width: tokens.cardWidth * tokens.unit
    height: tokens.cardHeight * tokens.unit
    opacity: dimmed ? 0.42 : 1

    Behavior on opacity { NumberAnimation { duration: root.tokens.hoverDuration } }

    // ---- the shadow it casts on the floor: three soft layers, no blur ----
    Repeater {
        model: 3

        delegate: Rectangle {
            required property int index

            x: -index * 2 + root.lift * 0.35
            y: root.lift * (0.55 + index * 0.35) - index
            width: root.width + index * 4
            height: root.height + index * 4
            radius: root.tokens.cardRadius + index * 2
            color: Qt.rgba(0, 0, 0, root.tokens.shadowOpacity / (index + 1.4))

            Behavior on y { enabled: root.motion; NumberAnimation { duration: root.tokens.hoverDuration; easing.type: Easing.OutCubic } }
            Behavior on x { enabled: root.motion; NumberAnimation { duration: root.tokens.hoverDuration; easing.type: Easing.OutCubic } }
        }
    }

    // ---- the pane ---------------------------------------------------------
    Item {
        id: pane

        width: root.width
        height: root.height
        y: root.dragging ? -4 : root.hovered ? -2 : 0

        Behavior on y { enabled: root.motion; NumberAnimation { duration: root.tokens.hoverDuration; easing.type: Easing.OutCubic } }

        transform: [
            Rotation {
                origin.x: pane.width / 2
                origin.y: pane.height / 2
                axis { x: 1; y: 0; z: 0 }
                angle: root.motion && root.hovered && !root.dragging ? -root.pointerY * root.tokens.tiltMax : 0

                Behavior on angle { NumberAnimation { duration: 140; easing.type: Easing.OutCubic } }
            },
            Rotation {
                origin.x: pane.width / 2
                origin.y: pane.height / 2
                axis { x: 0; y: 1; z: 0 }
                angle: root.motion && root.hovered && !root.dragging ? root.pointerX * root.tokens.tiltMax : 0

                Behavior on angle { NumberAnimation { duration: 140; easing.type: Easing.OutCubic } }
            }
        ]

        // A ring for the state it is in, outside the glass.
        Rectangle {
            anchors.fill: parent
            anchors.margins: -4
            radius: root.tokens.cardRadius + 4
            color: "transparent"
            border.width: 2
            border.color: root.stateColor
            opacity: root.stateColor.a > 0 ? (root.selected || root.targeted ? 0.95 : 0.8) : 0
            visible: opacity > 0.01

            Behavior on opacity { NumberAnimation { duration: root.tokens.hoverDuration } }
        }
        Rectangle {
            anchors.fill: parent
            anchors.margins: -8
            radius: root.tokens.cardRadius + 8
            color: "transparent"
            border.width: 4
            border.color: root.stateColor
            opacity: root.stateColor.a > 0 ? 0.16 : 0
            visible: opacity > 0.01

            // A running agent breathes; nothing else moves on its own.
            SequentialAnimation on scale {
                running: root.active && root.motion && root.visible
                loops: Animation.Infinite
                alwaysRunToEnd: true
                NumberAnimation { from: 1; to: 1.035; duration: 900; easing.type: Easing.InOutSine }
                NumberAnimation { from: 1.035; to: 1; duration: 900; easing.type: Easing.InOutSine }
            }
        }

        // Smoked glass.
        Rectangle {
            id: glass

            anchors.fill: parent
            radius: root.tokens.cardRadius
            gradient: Gradient {
                GradientStop { position: 0; color: Qt.rgba(root.tokens.glassTop.r, root.tokens.glassTop.g, root.tokens.glassTop.b, root.tokens.glassOpacity) }
                GradientStop { position: 1; color: Qt.rgba(root.tokens.glassBottom.r, root.tokens.glassBottom.g, root.tokens.glassBottom.b, root.tokens.glassOpacity) }
            }
            border.width: 1
            border.color: root.raised ? root.tokens.glassBorderHover : root.tokens.glassBorder

            Behavior on border.color { ColorAnimation { duration: root.tokens.hoverDuration } }
        }

        // The lights, clipped to the pane.
        Item {
            anchors.fill: parent
            anchors.margins: 1
            clip: true

            // Key: warm, from the upper left.
            Rectangle {
                x: -parent.width * 0.35
                y: -parent.height * 0.9
                width: parent.width * 1.1
                height: parent.height * 1.9
                rotation: -32
                gradient: Gradient {
                    orientation: Gradient.Horizontal
                    GradientStop { position: 0; color: Qt.rgba(root.tokens.keyLight.r, root.tokens.keyLight.g, root.tokens.keyLight.b, root.raised ? 0.15 : 0.10) }
                    GradientStop { position: 0.55; color: Qt.rgba(root.tokens.keyLight.r, root.tokens.keyLight.g, root.tokens.keyLight.b, 0.025) }
                    GradientStop { position: 1; color: "transparent" }
                }
            }
            // Fill: cool, from the lower right.
            Rectangle {
                x: parent.width * 0.42
                y: parent.height * 0.1
                width: parent.width * 0.9
                height: parent.height * 1.7
                rotation: -32
                gradient: Gradient {
                    orientation: Gradient.Horizontal
                    GradientStop { position: 0; color: "transparent" }
                    GradientStop { position: 1; color: Qt.rgba(root.tokens.fillLight.r, root.tokens.fillLight.g, root.tokens.fillLight.b, 0.085) }
                }
            }
            // The highlight that follows the pointer.
            Rectangle {
                visible: root.hovered && root.motion
                x: parent.width * (0.5 + root.pointerX * 0.55) - width / 2
                y: -parent.height * 0.5
                width: parent.width * 0.34
                height: parent.height * 2
                rotation: 18
                gradient: Gradient {
                    orientation: Gradient.Horizontal
                    GradientStop { position: 0; color: "transparent" }
                    GradientStop { position: 0.5; color: Qt.rgba(1, 1, 1, root.tokens.shimmerOpacity) }
                    GradientStop { position: 1; color: "transparent" }
                }
            }
        }

        // Bevels: the top edge catches the rim light, the bottom falls dark.
        Rectangle {
            x: root.tokens.cardRadius
            y: 1
            width: parent.width - root.tokens.cardRadius * 2
            height: 1
            gradient: Gradient {
                orientation: Gradient.Horizontal
                GradientStop { position: 0; color: "transparent" }
                GradientStop { position: 0.25; color: Qt.rgba(root.tokens.rimLight.r, root.tokens.rimLight.g, root.tokens.rimLight.b, root.tokens.bevelLightOpacity + (root.raised ? 0.10 : 0)) }
                GradientStop { position: 0.75; color: Qt.rgba(root.tokens.rimLight.r, root.tokens.rimLight.g, root.tokens.rimLight.b, root.tokens.bevelLightOpacity * 0.6) }
                GradientStop { position: 1; color: "transparent" }
            }
        }
        Rectangle {
            x: root.tokens.cardRadius
            y: parent.height - 2
            width: parent.width - root.tokens.cardRadius * 2
            height: 1
            color: Qt.rgba(0, 0, 0, root.tokens.bevelDarkOpacity)
        }
        Rectangle {
            x: 1
            y: root.tokens.cardRadius
            width: 1
            height: parent.height - root.tokens.cardRadius * 2
            color: Qt.rgba(root.tokens.keyLight.r, root.tokens.keyLight.g, root.tokens.keyLight.b, 0.07)
        }

        // A flash when something changed this agent (an edit from the
        // conversation, the YAML or the inspector).
        Rectangle {
            id: flash

            anchors.fill: parent
            radius: root.tokens.cardRadius
            color: root.tokens.selected
            opacity: 0

            SequentialAnimation {
                id: flashAnimation

                NumberAnimation { target: flash; property: "opacity"; from: 0; to: 0.22; duration: 120 }
                NumberAnimation { target: flash; property: "opacity"; to: 0; duration: 620; easing.type: Easing.OutCubic }
            }
        }

        // ---- what it says -------------------------------------------------
        // The emblem: a small beveled disc in the agent's own hue.
        Rectangle {
            id: emblem

            x: 13
            y: 13
            width: 34
            height: 34
            radius: 10
            gradient: Gradient {
                GradientStop { position: 0; color: Qt.rgba(root.hue.r, root.hue.g, root.hue.b, 0.34) }
                GradientStop { position: 1; color: Qt.rgba(root.hue.r, root.hue.g, root.hue.b, 0.14) }
            }
            border.width: 1
            border.color: Qt.rgba(root.hue.r, root.hue.g, root.hue.b, 0.55)

            Rectangle {
                x: 5
                y: 1
                width: parent.width - 10
                height: 1
                color: Qt.rgba(1, 1, 1, 0.22)
            }

            Text {
                anchors.centerIn: parent
                text: String(root.agent.name || "?").trim().charAt(0).toUpperCase()
                color: Qt.lighter(root.hue, 1.45)
                font.family: root.theme.titleFontFamily
                font.pixelSize: root.theme.typeBody
                font.weight: root.theme.textWeightStrong
            }
        }

        Text {
            id: nameText

            x: emblem.x + emblem.width + 10
            y: 12
            width: parent.width - x - (badges.width + 14)
            text: String(root.agent.name || root.agentId)
            color: root.theme.appText
            elide: Text.ElideRight
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.typeControl
            font.weight: root.theme.textWeightEmphasis
        }

        Text {
            x: nameText.x
            y: nameText.y + nameText.height + 1
            width: parent.width - x - 12
            text: String(root.agent.role || "").length > 0 ? String(root.agent.role) : "No role yet"
            color: String(root.agent.role || "").length > 0 ? root.theme.mutedText : Qt.rgba(root.theme.mutedText.r, root.theme.mutedText.g, root.theme.mutedText.b, 0.6)
            elide: Text.ElideRight
            wrapMode: Text.WordWrap
            maximumLineCount: 2
            lineHeight: 1.08
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.textCaptionSize
        }

        // Badges in the top right: lead, problems, activity.
        Row {
            id: badges

            anchors.right: parent.right
            anchors.rightMargin: 11
            y: 12
            spacing: 5

            Rectangle {
                visible: root.agent.coordinator === true && root.showLead
                width: leadText.implicitWidth + 12
                height: 17
                radius: 8.5
                color: Qt.rgba(root.tokens.coordinator.r, root.tokens.coordinator.g, root.tokens.coordinator.b, 0.16)
                border.width: 1
                border.color: Qt.rgba(root.tokens.coordinator.r, root.tokens.coordinator.g, root.tokens.coordinator.b, 0.5)

                Text {
                    id: leadText

                    anchors.centerIn: parent
                    text: "LEAD"
                    color: root.tokens.coordinator
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeMicro
                    font.weight: root.theme.textWeightStrong
                    font.letterSpacing: 0.8
                }
            }

            Rectangle {
                visible: root.active
                width: 9
                height: 9
                radius: 4.5
                anchors.verticalCenter: parent.verticalCenter
                color: root.tokens.active
            }

            AppIcon {
                visible: root.severity === "error" || root.severity === "warning"
                anchors.verticalCenter: parent.verticalCenter
                name: "warning"
                tone: root.severity === "error" ? "danger" : "warning"
                iconSize: 14
            }
        }

        // The footer: what it runs on and what it can reach.
        Rectangle {
            x: 12
            y: parent.height - 34
            width: parent.width - 24
            height: 1
            color: Qt.rgba(1, 1, 1, 0.06)
        }

        Row {
            x: 13
            y: parent.height - 26
            spacing: 6

            Rectangle {
                width: Math.min(modelText.implicitWidth + 14, 118)
                height: 18
                radius: 5
                color: Qt.rgba(1, 1, 1, 0.055)
                border.width: 1
                border.color: Qt.rgba(1, 1, 1, 0.07)

                Text {
                    id: modelText

                    anchors.verticalCenter: parent.verticalCenter
                    x: 7
                    width: parent.width - 14
                    text: root.agent.bound === true ? "existing Agent" : String(root.agent.model || "no model")
                    color: root.theme.mutedText
                    elide: Text.ElideRight
                    font.family: root.theme.monospaceFontFamily
                    font.pixelSize: root.theme.typeMicro
                }
            }
        }

        Row {
            anchors.right: parent.right
            anchors.rightMargin: 12
            y: parent.height - 26
            height: 18
            spacing: 9

            component Count: Row {
                property string icon: ""
                property int count: 0

                visible: count > 0
                height: 18
                spacing: 3

                AppIcon {
                    anchors.verticalCenter: parent.verticalCenter
                    name: parent.icon
                    tone: "muted"
                    iconSize: 12
                }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: parent.count
                    color: root.theme.mutedText
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeMicro
                }
            }

            Count { icon: "tools"; count: (root.agent.permissions || []).length }
            Count { icon: "library"; count: (root.agent.scopes || []).length }
            Count { icon: "variants"; count: Number(root.agent.variantCount || 0) }
        }
    }

    onTouchedChanged: {
        if (touched && motion) {
            flashAnimation.restart()
        }
    }
}
