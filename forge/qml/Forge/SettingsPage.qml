import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Dialogs
import QtQuick.Layouts

Item {
    id: page
    property string layoutDirection: "hero"
    property bool reduceMotion: false
    signal layoutChosen(string name)
    signal reduceMotionChosen(bool value)

    readonly property var s: forge.settings
    readonly property var limits: s.limits || ({})
    readonly property bool hasStable: forge.stable && forge.stable.id !== undefined

    Flickable {
        anchors.fill: parent
        contentHeight: col.implicitHeight + Theme.s8 * 2
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar { width: 6 }

        ColumnLayout {
            id: col
            x: Theme.s6
            y: Theme.s5
            width: Math.min(760, parent.width - Theme.s6 * 2)
            spacing: Theme.s5

            TextLabel { role: "title"; text: "Settings" }

            Group {
                title: "Development checkout"
                caption: "Forge builds from here, in its own folders. It never changes this checkout."
                RowLayout {
                    Layout.fillWidth: true
                    Field { id: repo; Layout.fillWidth: true; text: page.s.repository || ""; placeholderText: "/path/to/archivist"; font.family: Theme.mono; font.pixelSize: Theme.fontSm }
                    FButton { text: "Choose…"; iconName: "folder"; onClicked: folderDialog.open() }
                    FButton { kind: "primary"; text: "Save"; enabled: repo.text !== (page.s.repository || ""); onClicked: forge.updateSettings({ repository: repo.text }) }
                }
                TextLabel {
                    Layout.fillWidth: true
                    visible: !!forge.status.environment && forge.status.environment.repositoryOk === false && (page.s.repository || "").length > 0
                    color: Theme.bad
                    wrapMode: Text.WordWrap
                    text: forge.status.environment && forge.status.environment.repositoryError ? forge.status.environment.repositoryError.message : ""
                }
                Row2 { label: "Remote"; Field { Layout.preferredWidth: 160; text: page.s.remote || "origin"; onEditingFinished: if (text !== page.s.remote) forge.updateSettings({ remote: text }) } }
            }

            Group {
                title: "Builds"
                caption: "Forge runs builds at low priority so your computer stays usable."
                Row2 {
                    label: "Cores per build"
                    detail: "Automatic leaves two cores free (" + (page.s.effectiveParallelism || "?") + " now)."
                    NumberField { value: page.limits.buildParallelism || 0; zeroText: "Auto"; onCommitted: v => forge.updateSettings({ limits: { buildParallelism: v } }) }
                }
                Row2 {
                    label: "Builds at once"
                    NumberField { value: page.limits.concurrentBuilds || 1; minimum: 1; maximum: 4; onCommitted: v => forge.updateSettings({ limits: { concurrentBuilds: v } }) }
                }
                Row2 {
                    label: "Warm build folders"
                    detail: "Kept for fast incremental builds. More use more disk."
                    NumberField { value: page.limits.keepWorkSlots || 3; minimum: 1; maximum: 12; onCommitted: v => forge.updateSettings({ limits: { keepWorkSlots: v } }) }
                }
                Row2 {
                    label: "Experimental builds kept"
                    detail: "Clean-up offers older ones. Pinned and running builds are always kept."
                    NumberField { value: page.limits.keepExperimental || 6; minimum: 1; maximum: 50; onCommitted: v => forge.updateSettings({ limits: { keepExperimental: v } }) }
                }
            }

            Group {
                title: "Stable"
                caption: (page.hasStable ? "Stable uses " : "Your first Stable will use ") + ((page.s.stableProfile || {}).mode === "directory" ? (page.s.stableProfile || {}).path : "Archivist's normal profile location") + "." + (page.hasStable ? "" : " Set another with archivist-forge-cli settings before promoting.")
                FCheckBox {
                    text: "Keep an Archivist shortcut pointing at Stable"
                    detail: Qt.platform.os === "osx" ? "~/Applications/Archivist.app" : Qt.platform.os === "windows" ? "Start menu: Archivist" : "Applications menu: Archivist"
                    checked: page.s.desktopShortcut !== false
                    onToggled: forge.updateSettings({ desktopShortcut: checked })
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.topMargin: Theme.s2
                    spacing: Theme.s2
                    TextLabel { text: "Bring in your development data"; font.weight: Font.Medium }
                    TextLabel {
                        Layout.fillWidth: true
                        role: "secondary"
                        wrapMode: Text.WordWrap
                        text: "Upgrades a private copy before importing the database and vault into Stable. The original stays unchanged. Only possible before Stable has data of its own."
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        Field { id: importPath; Layout.fillWidth: true; placeholderText: (page.s.repository || "<checkout>") + "/backend/data/archivist.db"; font.family: Theme.mono; font.pixelSize: Theme.fontSm }
                        FButton {
                            text: "Import…"
                            enabled: page.hasStable
                            tip: page.hasStable ? "" : "Promote a first Stable, then import"
                            onClicked: importDialog.open()
                        }
                    }
                }
            }

            Group {
                title: "Appearance"
                caption: "Two ways to lay out Installations."
                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.s3
                    LayoutChoice { name: "hero"; title: "Stable first"; detail: "Stable across the top; builds and detail below."; chosen: page.layoutDirection === "hero"; onPicked: page.layoutChosen("hero") }
                    LayoutChoice { name: "panes"; title: "Three panes"; detail: "Every installation, the selection, and activity side by side."; chosen: page.layoutDirection === "panes"; onPicked: page.layoutChosen("panes") }
                }
                FCheckBox { text: "Reduce motion"; checked: page.reduceMotion; onToggled: page.reduceMotionChosen(checked) }
            }

            Group {
                title: "Agents"
                caption: "Rules Forge enforces itself, whatever an agent is told."
                Repeater {
                    model: [
                        ["check", "Build, launch, verify, compare and clean up Experimental installations"],
                        ["check", "Read status, logs, manifests and diagnostics"],
                        ["check", "Ask for a promotion or rollback, which waits for you in Approvals"],
                        ["cross", "Approve anything, or touch Stable and its data"],
                        ["cross", "Change these settings or import data"]
                    ]
                    delegate: RowLayout {
                        required property var modelData
                        spacing: Theme.s2
                        Icon { name: modelData[0]; size: 12; weight: 2.2; color: modelData[0] === "check" ? Theme.good : Theme.bad }
                        TextLabel { text: modelData[1]; color: Theme.textSecondary }
                    }
                }
                TextLabel {
                    Layout.fillWidth: true
                    Layout.topMargin: 4
                    role: "mono"
                    color: Theme.textTertiary
                    text: "archivist-forge-cli agent < request.json     archivist-forge-cli capabilities --json"
                }
            }

            TextLabel {
                role: "caption"
                font.letterSpacing: 0
                text: "Archivist Forge " + forgeVersion + "  ·  " + forge.home
            }
        }
    }

    FolderDialog {
        id: folderDialog
        title: "Choose your Archivist checkout"
        onAccepted: repo.text = decodeURIComponent(selectedFolder.toString().replace(/^file:\/\//, ""))
    }

    FDialog {
        id: importDialog
        title: "Import development data into Stable?"
        width: 520
        TextLabel {
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            color: Theme.textSecondary
            text: "Forge copies " + (importPath.text || importPath.placeholderText) + " and the credential vault beside it into Stable's profile, then upgrades the copy to Stable's schema. Stable must be closed and empty."
        }
        footer: [
            FButton { text: "Cancel"; kind: "quiet"; onClicked: importDialog.close() },
            FButton { text: "Import"; kind: "primary"; iconName: "import"; onClicked: { forge.importDevelopmentData(importPath.text || importPath.placeholderText, false); importDialog.close(); window.go("activity") } }
        ]
    }

    component Group: ColumnLayout {
        id: group
        property string title
        property string caption
        default property alias content: inner.data
        Layout.fillWidth: true
        spacing: Theme.s2
        SectionLabel { text: group.title }
        Panel {
            Layout.fillWidth: true
            implicitHeight: inner.implicitHeight + Theme.s5 * 2
            ColumnLayout {
                id: inner
                anchors { left: parent.left; right: parent.right; top: parent.top; margins: Theme.s5 }
                spacing: Theme.s3
                TextLabel { Layout.fillWidth: true; role: "secondary"; wrapMode: Text.WordWrap; text: group.caption; visible: group.caption.length > 0 }
            }
        }
    }

    component Row2: RowLayout {
        id: r
        property string label
        property string detail
        default property alias content: slot.data
        Layout.fillWidth: true
        spacing: Theme.s3
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 1
            TextLabel { Layout.fillWidth: true; text: r.label }
            TextLabel { Layout.fillWidth: true; visible: r.detail.length > 0; role: "caption"; font.letterSpacing: 0; text: r.detail; wrapMode: Text.WordWrap }
        }
        RowLayout { id: slot }
    }

    component NumberField: Field {
        id: nf
        property int value: 0
        property int minimum: 0
        property int maximum: 64
        property string zeroText: ""
        signal committed(int v)
        Layout.preferredWidth: 80
        horizontalAlignment: Text.AlignRight
        text: value === 0 && zeroText.length > 0 ? zeroText : String(value)
        validator: RegularExpressionValidator { regularExpression: /^(\d{0,2}|Auto)$/ }
        onEditingFinished: {
            const n = text === zeroText ? 0 : parseInt(text)
            if (!isNaN(n) && n >= minimum && n <= maximum && n !== value) committed(n)
            else text = value === 0 && zeroText.length > 0 ? zeroText : String(value)
        }
    }

    component LayoutChoice: AbstractButton {
        id: choice
        property string name
        property string title
        property string detail
        property bool chosen: false
        signal picked()
        onClicked: picked()
        Layout.fillWidth: true
        implicitHeight: 150
        hoverEnabled: true
        background: Rectangle {
            radius: Theme.radius
            color: choice.chosen ? Theme.copperWash : choice.hovered ? Theme.hover : Theme.sunken
            border.width: 1
            border.color: choice.chosen ? Qt.rgba(0.76, 0.45, 0.24, 0.5) : Theme.hairline
        }
        contentItem: ColumnLayout {
            spacing: Theme.s2
            // A miniature of the layout.
            Item {
                Layout.fillWidth: true
                Layout.preferredHeight: 74
                Layout.margins: Theme.s3
                Layout.bottomMargin: 0
                readonly property color fill: Qt.rgba(1, 1, 1, 0.07)
                Rectangle { visible: choice.name === "hero"; x: 0; y: 0; width: parent.width; height: 20; radius: 3; color: Qt.rgba(0.76, 0.45, 0.24, 0.3) }
                Rectangle { visible: choice.name === "hero"; x: 0; y: 26; width: parent.width * 0.32; height: 48; radius: 3; color: parent.fill }
                Rectangle { visible: choice.name === "hero"; x: parent.width * 0.35; y: 26; width: parent.width * 0.65; height: 48; radius: 3; color: parent.fill }
                Rectangle { visible: choice.name === "panes"; x: 0; y: 0; width: parent.width * 0.26; height: 74; radius: 3; color: parent.fill
                    Rectangle { x: 4; y: 4; width: parent.width - 8; height: 8; radius: 2; color: Qt.rgba(0.76, 0.45, 0.24, 0.4) } }
                Rectangle { visible: choice.name === "panes"; x: parent.width * 0.29; y: 0; width: parent.width * 0.46; height: 74; radius: 3; color: parent.fill }
                Rectangle { visible: choice.name === "panes"; x: parent.width * 0.78; y: 0; width: parent.width * 0.22; height: 74; radius: 3; color: parent.fill }
            }
            TextLabel { Layout.leftMargin: Theme.s3; text: choice.title; font.weight: Font.Medium }
            TextLabel { Layout.leftMargin: Theme.s3; Layout.rightMargin: Theme.s3; Layout.fillWidth: true; role: "caption"; font.letterSpacing: 0; text: choice.detail; wrapMode: Text.WordWrap }
        }
    }
}
