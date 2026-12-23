import QtQuick
import QtQuick.Controls
import "../../Icons"

// A compact button in the Studio's own voice: quiet until hovered, with an
// optional icon. `tone` is "plain", "accent" or "danger".
Item {
    id: root

    required property var theme
    property string label: ""
    property string iconName: ""
    property string tone: "plain"
    property string tip: ""
    property bool checked: false
    property bool busy: false

    readonly property bool hovered: area.containsMouse && enabled
    readonly property color ink: !enabled ? Qt.rgba(theme.mutedText.r, theme.mutedText.g, theme.mutedText.b, 0.5)
        : tone === "accent" ? theme.accentBright
        : tone === "danger" ? theme.danger
        : hovered || checked ? theme.appText : theme.mutedText

    signal clicked()

    implicitWidth: row.implicitWidth + theme.px(label.length > 0 ? 18 : 12)
    implicitHeight: theme.px(26)
    width: implicitWidth
    height: implicitHeight
    activeFocusOnTab: true
    Accessible.role: Accessible.Button
    Accessible.name: label.length > 0 ? label : tip
    Accessible.onPressAction: root.clicked()
    Keys.onReturnPressed: root.clicked()
    Keys.onSpacePressed: root.clicked()

    Rectangle {
        anchors.fill: parent
        radius: root.theme.radiusSmall
        color: area.pressed ? root.theme.activeBg
            : root.tone === "accent" ? Qt.rgba(root.theme.accent.r, root.theme.accent.g, root.theme.accent.b, root.hovered ? 0.26 : 0.16)
            : root.hovered || root.checked ? root.theme.hoverBg : "transparent"
        border.width: 1
        border.color: root.activeFocus ? root.theme.accent
            : root.tone === "accent" ? Qt.rgba(root.theme.accent.r, root.theme.accent.g, root.theme.accent.b, 0.5)
            : root.hovered || root.checked ? root.theme.panelBorder : root.theme.quietBorder

        Behavior on color { ColorAnimation { duration: root.theme.motionFast } }
    }

    Row {
        id: row

        anchors.centerIn: parent
        spacing: root.theme.px(5)

        AppIcon {
            visible: root.iconName.length > 0
            anchors.verticalCenter: parent.verticalCenter
            name: root.iconName
            tone: !root.enabled ? "muted" : root.tone === "accent" ? "accent" : root.tone === "danger" ? "danger" : root.hovered || root.checked ? "normal" : "muted"
            iconSize: 13
        }
        Text {
            visible: root.label.length > 0
            anchors.verticalCenter: parent.verticalCenter
            text: root.label
            color: root.ink
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.textCaptionSize
            font.weight: root.tone === "accent" ? root.theme.textWeightEmphasis : root.theme.textWeightRegular
        }
    }

    MouseArea {
        id: area

        anchors.fill: parent
        hoverEnabled: true
        cursorShape: root.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
        onClicked: {
            if (root.enabled) {
                root.clicked()
            }
        }

        ToolTip.visible: containsMouse && !pressed && root.tip.length > 0
        ToolTip.delay: 600
        ToolTip.text: root.tip
    }
}
