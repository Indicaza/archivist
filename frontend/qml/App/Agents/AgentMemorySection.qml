import QtQuick
import "../Workbench/Studio"

// What the Agent works from beyond the message: how it carries the
// conversation, whether it may look into the Library on its own, and how
// far its recall reaches. Files a person attaches are always included;
// reading the Library unasked needs the Library permission.
Column {
    id: root

    required property var theme
    required property var model
    property bool readOnly: false

    readonly property var definition: model ? (model.definition || ({})) : ({})
    readonly property var context: definition.context || ({})
    readonly property var compiler: context.compiler || ({})
    readonly property var config: context.config || ({})
    readonly property bool assembly: String(compiler.id || "") === "context-assembly"
    readonly property var granted: (definition.policy || ({})).permissions || []
    readonly property bool readsLibrary: granted.indexOf("library.read") >= 0

    // One setting at a time (AgentCommands context.set): everything else in
    // the configuration is kept.
    function setContext(compilerId, settings) {
        model.apply({ op: "context.set", compiler: compilerId, settings: settings || {} })
    }

    spacing: theme.px(12)

    Column {
        width: parent.width
        spacing: root.theme.px(4)

        Text {
            text: "CONVERSATION"
            color: root.theme.mutedText
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.typeEyebrow
            font.letterSpacing: root.theme.textTrackingCaps
        }
        StudioSegmented {
            theme: root.theme
            width: parent.width
            enabled: !root.readOnly
            current: root.assembly ? "context-assembly" : "recent-history"
            options: [
                { id: "recent-history", label: "Recent messages", tip: "The latest messages of the conversation, newest first" },
                { id: "context-assembly", label: "Assembled context", tip: "Attachments, Library evidence, recall and history, balanced to fit" }
            ]
            onChosen: function(id) { root.setContext(id, {}) }
        }
        Text {
            width: parent.width
            visible: !root.assembly
            wrapMode: Text.WordWrap
            text: "Doesn't use what Archivist remembers. Assembled context does."
            color: root.theme.mutedText
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.typeMicro
        }
    }

    Column {
        width: parent.width
        spacing: root.theme.px(4)
        visible: root.assembly

        Text {
            text: "RECALLS FROM"
            color: root.theme.mutedText
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.typeEyebrow
            font.letterSpacing: root.theme.textTrackingCaps
        }
        StudioSegmented {
            theme: root.theme
            width: parent.width
            enabled: !root.readOnly
            current: String(root.config.recallScope || "current-chat") === "all-chats" ? "all-chats" : "current-chat"
            options: [
                { id: "current-chat", label: "This conversation" },
                { id: "all-chats", label: "All its conversations", tip: "Earlier conversations with this Agent, never another Agent's" }
            ]
            onChosen: function(id) { root.setContext("context-assembly", { recallScope: id }) }
        }
    }

    // How it decides what to look up (Context/context_planner.h). Planning
    // costs one short model request before the answer.
    Column {
        width: parent.width
        spacing: root.theme.px(4)
        visible: root.assembly

        Text {
            text: "SEARCHES"
            color: root.theme.mutedText
            font.family: root.theme.bodyFontFamily
            font.pixelSize: root.theme.typeEyebrow
            font.letterSpacing: root.theme.textTrackingCaps
        }
        StudioSegmented {
            theme: root.theme
            width: parent.width
            enabled: !root.readOnly
            current: ["assisted", "adaptive"].indexOf(String(root.config.strategy || "")) >= 0 ? String(root.config.strategy) : "static"
            options: [
                { id: "static", label: "Directly", tip: "Searches with your words. Fastest" },
                { id: "adaptive", label: "When unsure", tip: "Plans its searches only when the first search falls short" },
                { id: "assisted", label: "Plans first", tip: "Plans its searches before every answer. One extra request" }
            ]
            onChosen: function(id) { root.setContext("context-assembly", { strategy: id }) }
        }
    }

    // Using memories is this Agent's choice; forming them is global
    // (the Memory view's Controls).
    StudioToggleRow {
        theme: root.theme
        width: parent.width
        visible: root.assembly
        title: "Use what it remembers"
        summary: String(root.config.memoryRetrieval || "auto") === "off"
            ? "Its remembered notes stay unused in its answers."
            : "Brings in its remembered notes when they bear on the request."
        checked: String(root.config.memoryRetrieval || "auto") !== "off"
        locked: root.readOnly
        onToggled: function(checked) { root.setContext("context-assembly", { memoryRetrieval: checked ? "auto" : "off" }) }
    }

    StudioToggleRow {
        theme: root.theme
        width: parent.width
        title: "Look things up in the Library"
        summary: root.readsLibrary
            ? "Reads the conversation's Library when it helps. Files you attach are always included."
            : "Only sees files you attach. Turning this on grants the Library permission."
        checked: root.readsLibrary
        locked: root.readOnly
        onToggled: function(checked) {
            var next = []
            for (var index = 0; index < root.granted.length; index += 1) {
                if (String(root.granted[index]) !== "library.read") {
                    next.push(String(root.granted[index]))
                }
            }
            if (checked) {
                next.push("library.read")
            }
            root.model.set("permissions", next)
        }
    }
}
