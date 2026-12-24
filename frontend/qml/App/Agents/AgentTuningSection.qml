import QtQuick
import "../Workbench/Studio"

// Personality tuning: each personality extension the app knows (from the
// registry, never hardcoded here) with its switch, presets and dimensions.
// Off or neutral adds nothing to what the Agent is told; the written
// personality always wins where the two disagree.
Column {
    id: root

    required property var theme
    // The editor's model: definition, setTrait, resetTraits,
    // enableExtension, applyPreset (AgentDraftStore or a Studio member).
    required property var model
    property bool readOnly: false
    property var catalog: []
    // Extensions on the definition this build can't interpret.
    property var inert: []

    readonly property var extensions: {
        var definition = model ? model.definition : null
        var personality = definition && definition.personality ? definition.personality : ({})
        return personality.extensions || ({})
    }

    spacing: theme.px(14)

    Repeater {
        model: root.catalog

        delegate: Column {
            id: extension

            required property var modelData
            readonly property string extensionId: String(modelData.id)
            readonly property var settings: root.extensions[extensionId] || ({})
            readonly property bool enabled: settings.enabled === true
            readonly property var traits: settings.traits || ({})
            readonly property bool twoColumns: width >= root.theme.px(460)

            width: root.width
            spacing: root.theme.px(10)

            StudioToggleRow {
                theme: root.theme
                width: parent.width
                title: String(extension.modelData.title)
                summary: String(extension.modelData.summary)
                checked: extension.enabled
                locked: root.readOnly
                onToggled: function(checked) { root.model.enableExtension(extension.extensionId, checked) }
            }

            Flow {
                width: parent.width
                spacing: root.theme.px(4)
                visible: !root.readOnly

                Repeater {
                    // Neutral is what "Reset all" does.
                    model: (extension.modelData.presets || []).filter(function(preset) { return String(preset.id) !== "neutral" })

                    delegate: StudioButton {
                        required property var modelData

                        theme: root.theme
                        label: String(modelData.title)
                        tip: "Set every trait from this starting point"
                        onClicked: root.model.applyPreset(extension.extensionId, String(modelData.id))
                    }
                }
                StudioButton {
                    theme: root.theme
                    iconName: "undo"
                    label: "Reset all"
                    tip: "Every trait back to neutral"
                    enabled: extension.enabled
                    onClicked: root.model.resetTraits(extension.extensionId)
                }
            }

            Grid {
                id: grid

                width: parent.width
                columns: extension.twoColumns ? 2 : 1
                columnSpacing: root.theme.px(22)
                rowSpacing: root.theme.px(12)
                opacity: extension.enabled ? 1 : 0.45

                Behavior on opacity { NumberAnimation { duration: root.theme.motionFast } }

                Repeater {
                    model: extension.modelData.dimensions || []

                    delegate: AgentTraitSlider {
                        required property var modelData

                        theme: root.theme
                        width: extension.twoColumns ? (grid.width - grid.columnSpacing) / 2 : grid.width
                        dimension: modelData
                        readOnly: root.readOnly
                        value: {
                            var stored = extension.traits[String(modelData.id)]
                            return stored === undefined || stored === null ? Number(modelData.neutral) : Number(stored)
                        }
                        onCommitted: function(value) { root.model.setTrait(extension.extensionId, String(modelData.id), value) }
                        onResetRequested: root.model.setTrait(extension.extensionId, String(modelData.id), null)
                    }
                }
            }

            Text {
                width: parent.width
                visible: !extension.enabled
                wrapMode: Text.WordWrap
                text: "Off: these settings are kept but add nothing to what the Agent is told."
                color: root.theme.mutedText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.typeMicro
            }
        }
    }

    Text {
        width: parent.width
        visible: root.inert.length > 0
        wrapMode: Text.WordWrap
        text: "Also kept from elsewhere, unused here: " + root.inert.join(", ") + "."
        color: root.theme.mutedText
        font.family: root.theme.bodyFontFamily
        font.pixelSize: root.theme.typeMicro
    }
}
