import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Archivist.Services 1.0

Rectangle {
    id: root

    required property var theme
    required property bool filePreviewActive
    property string fileAccessLabel: ""
    property string fileTypeLabel: ""
    property string filePath: ""
    property string fileMetrics: ""
    property bool fileAttached: false
    property bool librarySelected: false
    property bool libraryFilesLoading: false
    property int libraryFileCount: 0

    function compactTypeLabel(value) {
        var label = String(value || "").trim().toUpperCase()
        var suffixes = [
            " SPREADSHEET",
            " PRESENTATION",
            " DOCUMENT",
            " IMAGE",
            " FILE"
        ]

        for (
            var index = 0;
            index < suffixes.length;
            index += 1
        ) {
            var suffix = suffixes[index]

            if (
                label.length > suffix.length
                && label.lastIndexOf(suffix)
                    === label.length - suffix.length
            ) {
                return label.slice(
                    0,
                    label.length - suffix.length
                )
            }
        }

        return label
    }

    readonly property string compactFileType:
        compactTypeLabel(fileTypeLabel)

    height: theme.statusBarHeight
    color: theme.workspaceBgDeep
    clip: true

    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: 1
        color: root.theme.quietBorder
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 8
        anchors.rightMargin: 10
        spacing: 7

        Rectangle {
            Layout.preferredWidth: 6
            Layout.preferredHeight: 6
            radius: 3
            color: root.theme.success
        }

        Text {
            text: "Local"
            color: root.theme.mutedText
            font.pixelSize: root.theme.textCaptionSize
            font.weight: Font.DemiBold
        }

        Rectangle {
            visible: root.librarySelected
            Layout.preferredWidth: 1
            Layout.preferredHeight: 12
            color: root.theme.quietBorder
        }

        Text {
            visible: root.librarySelected
            text: root.libraryFilesLoading
                ? "Library …"
                : String(root.libraryFileCount) + " files"
            color: root.theme.mutedText
            font.pixelSize: root.theme.textMetadataSize
            font.weight: Font.DemiBold
        }

        Rectangle {
            visible: root.filePreviewActive
            Layout.preferredWidth: 1
            Layout.preferredHeight: 12
            color: root.theme.quietBorder
        }

        Text {
            visible: root.filePreviewActive
            text: [
                root.fileAccessLabel,
                root.compactFileType,
                root.fileMetrics
            ].filter(function(value) {
                return String(value || "").length > 0
            }).join("  ·  ")
            color: root.theme.mutedText
            font.pixelSize: root.theme.textMetadataSize
            font.weight: Font.DemiBold
        }

        Text {
            visible: root.filePreviewActive
            Layout.fillWidth: true
            Layout.minimumWidth: 40
            text: root.filePath
            color: root.theme.appText
            font.pixelSize: root.theme.textCaptionSize
            elide: Text.ElideMiddle
            opacity: 0.84
        }

        Text {
            visible: root.filePreviewActive
                && root.fileAttached
            text: "✓ Attached"
            color: root.theme.accentBright
            font.pixelSize: root.theme.textMetadataSize
            font.weight: Font.DemiBold
        }

        Item {
            visible: !root.filePreviewActive
            Layout.fillWidth: true
        }

        // Background preparation: quiet unless something is under way or
        // needs a person. Opens Background Activity.
        Item {
            id: activity

            readonly property var overview: {
                Preparation.revision
                return Preparation.ready ? Preparation.overview() : ({})
            }
            readonly property int active: (overview.active || []).length
            readonly property int attention: (overview.attention || []).length

            objectName: "statusBar.backgroundActivity"
            visible: Preparation.ready
            Layout.preferredWidth: activityRow.implicitWidth + 10
            Layout.fillHeight: true

            Rectangle {
                anchors.fill: parent
                anchors.topMargin: 3
                anchors.bottomMargin: 3
                radius: root.theme.radiusSmall
                color: activityMouse.containsMouse ? root.theme.hoverBg : "transparent"
            }

            Row {
                id: activityRow

                anchors.centerIn: parent
                spacing: 5

                Rectangle {
                    anchors.verticalCenter: parent.verticalCenter
                    width: 6
                    height: 6
                    radius: 3
                    color: activity.attention > 0 ? root.theme.warning : activity.active > 0 ? root.theme.accent : root.theme.mutedText
                    opacity: activity.active > 0 || activity.attention > 0 ? 1 : 0.5

                    SequentialAnimation on opacity {
                        running: activity.active > 0 && activity.attention === 0 && !root.theme.reducedMotion
                        loops: Animation.Infinite
                        NumberAnimation { to: 0.35; duration: 900; easing.type: Easing.InOutSine }
                        NumberAnimation { to: 1.0; duration: 900; easing.type: Easing.InOutSine }
                    }
                }

                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: activity.attention > 0
                        ? (activity.attention === 1 ? "1 Library needs you" : activity.attention + " Libraries need you")
                        : activity.active > 0
                        ? (activity.active === 1 ? "Preparing 1 Library" : "Preparing " + activity.active + " Libraries")
                        : "Background"
                    color: root.theme.mutedText
                    font.pixelSize: root.theme.textMetadataSize
                    font.weight: Font.DemiBold
                }
            }

            MouseArea {
                id: activityMouse

                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: Preparation.showActivity("")
            }

            ToolTip.visible: activityMouse.containsMouse
            ToolTip.delay: 600
            ToolTip.text: "Background activity"
        }
    }
}
