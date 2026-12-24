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

    function setContext(compilerId, nextConfig) {
        var base = {
            totalTokens: Number(config.totalTokens || 32000),
            responseTokenReserve: Number(config.responseTokenReserve || 4000)
        }
        for (var key in nextConfig) {
            base[key] = nextConfig[key]
        }
        model.set("context", {
            compiler: compilerId === "context-assembly" ? { id: "context-assembly", version: 3 } : { id: "recent-history", version: 1 },
            config: base
        })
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
            onChosen: function(id) { root.setContext(id, id === "context-assembly" ? { recallScope: "current-chat" } : {}) }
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
