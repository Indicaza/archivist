import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    id: root

    required property var theme
    required property string heading
    required property string description
    required property var items
    required property var selectedIds
    required property var itemLabel
    property bool busy: false
    property bool showDefaultAgent: false
    property var defaultAgentOptions: []
    property string defaultAgentId: ""

    signal itemToggled(string itemId, bool checked)
    signal defaultAgentSelected(string agentId)

    Layout.fillWidth: true
    Layout.preferredHeight: 270
    color: root.theme.controlSurfaceBg
    border.width: 1
    border.color: root.theme.quietBorder
    radius: root.theme.radiusMedium

    function containsId(id) {
        var normalizedId = String(id || "")
        var values = selectedIds || []

        for (var index = 0; index < values.length; index += 1) {
            if (String(values[index]) === normalizedId) {
                return true
            }
        }

        return false
    }

    function defaultAgentIndex() {
        var options = defaultAgentOptions || []

        for (var index = 0; index < options.length; index += 1) {
            if (String(options[index].id || "") === defaultAgentId) {
                return index
            }
        }

        return 0
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 10
        spacing: 6

        Text {
            text: root.heading + "  " + String((root.selectedIds || []).length)
            color: root.theme.accentBright
            font.pixelSize: root.theme.typeSize(9)
            font.weight: Font.Bold
            font.letterSpacing: 0.6
        }

        Text {
            Layout.fillWidth: true
            text: root.description
            color: root.theme.mutedText
            font.pixelSize: root.theme.typeSize(8)
            wrapMode: Text.Wrap
        }

        ListView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            spacing: 2
            model: root.items

            delegate: CheckBox {
                id: memberBox

                required property var modelData

                width: ListView.view.width
                height: root.showDefaultAgent ? 32 : 34
                text: String(root.itemLabel(modelData))
                checked: root.containsId(modelData.id)
                enabled: !root.busy
                hoverEnabled: true
                font.pixelSize: root.theme.typeSize(10)
                onToggled: root.itemToggled(String(modelData.id), checked)

                // The Basic style draws a white box and palette-coloured text,
                // which is unreadable on the dark Theme.
                indicator: Rectangle {
                    x: memberBox.leftPadding
                    anchors.verticalCenter: parent.verticalCenter
                    width: 14
                    height: 14
                    radius: 3
                    color: memberBox.checked ? root.theme.accent : "transparent"
                    border.width: 1
                    border.color: memberBox.checked
                        ? root.theme.accent
                        : memberBox.hovered ? root.theme.mutedText : root.theme.panelBorder
                    opacity: memberBox.enabled ? 1 : 0.5

                    Text {
                        anchors.centerIn: parent
                        visible: memberBox.checked
                        text: "\u2713"
                        color: root.theme.appText
                        font.pixelSize: root.theme.textMetadataSize
                        font.weight: Font.DemiBold
                    }
                }

                contentItem: Text {
                    leftPadding: memberBox.indicator.width + memberBox.spacing
                    text: memberBox.text
                    font: memberBox.font
                    color: memberBox.enabled ? root.theme.appText : root.theme.mutedText
                    verticalAlignment: Text.AlignVCenter
                    elide: Text.ElideRight
                }
            }
        }

        ComboBox {
            id: defaultAgentField

            Layout.fillWidth: true
            Layout.preferredHeight: root.showDefaultAgent ? 34 : 0
            visible: root.showDefaultAgent
            enabled: !root.busy
            model: root.defaultAgentOptions
            textRole: "name"
            valueRole: "id"
            font.pixelSize: root.theme.typeSize(9)

            Binding {
                target: defaultAgentField
                property: "currentIndex"
                value: root.defaultAgentIndex()
            }

            // ComboBox moves to the first entry by itself when its model
            // changes, which the Binding above doesn't undo; it would then
            // show an entry that isn't the selected one. Put it back.
            function syncCurrentIndex() {
                var wanted = root.defaultAgentIndex()
                if (currentIndex !== wanted) {
                    currentIndex = wanted
                }
            }
            onCountChanged: syncCurrentIndex()
            onCurrentIndexChanged: Qt.callLater(syncCurrentIndex)

            onActivated: root.defaultAgentSelected(String(currentValue || ""))

            background: Rectangle {
                color: root.theme.surfaceBg
                border.width: 1
                border.color: root.theme.quietBorder
                radius: 4
            }
        }
    }
}
