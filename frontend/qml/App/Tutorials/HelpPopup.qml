import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Archivist.Services 1.0
import "../Workbench/Dock"

// Help: search the lessons, take the quick tour, work through the deep
// tour's chapters, resume a paused lesson, run setup again or reset
// progress. Opened from the top bar's Help button and F1.
Popup {
    id: root

    required property var theme
    property string query: ""

    readonly property var results: {
        Tutorials.completed
        return Tutorials.search(root.query)
    }
    readonly property var tourLesson: {
        Tutorials.completed
        return Tutorials.lesson(Tutorials.tourLessonId)
    }

    function startLesson(id) {
        root.close()
        Tutorials.start(id)
    }

    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(parent ? parent.width - 80 : 560, 560)
    height: Math.min(parent ? parent.height - 80 : 600, 600)
    modal: true
    focus: true
    padding: 0
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    onOpened: {
        searchField.text = ""
        searchField.forceActiveFocus()
    }

    enter: Transition {
        NumberAnimation { property: "opacity"; from: 0.0; to: 1.0; duration: root.theme.motionFast; easing.type: Easing.OutCubic }
    }

    exit: Transition {
        NumberAnimation { property: "opacity"; from: 1.0; to: 0.0; duration: root.theme.motionFast; easing.type: Easing.InCubic }
    }

    background: Rectangle {
        color: root.theme.surfaceBg
        border.width: 1
        border.color: root.theme.panelBorder
        radius: root.theme.radiusPanel
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 18
        spacing: 10

        RowLayout {
            Layout.fillWidth: true

            Text {
                Layout.fillWidth: true
                text: "Help and tutorials"
                color: root.theme.appText
                font.family: root.theme.titleFontFamily
                font.pixelSize: root.theme.textControlSize + 2
                font.weight: root.theme.textWeightEmphasis
            }

            Text {
                text: "F1"
                color: root.theme.mutedText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.typeMicro
            }
        }

        TextField {
            id: searchField

            Layout.fillWidth: true
            Layout.preferredHeight: 32
            placeholderText: "Search lessons: terminal, API key, layouts…"
            placeholderTextColor: root.theme.composerPlaceholder
            color: root.theme.appText
            font.pixelSize: root.theme.typeLabel
            leftPadding: 10
            rightPadding: 10
            Accessible.name: "Search lessons"
            onTextChanged: root.query = text
            onAccepted: {
                if (root.results.length > 0) {
                    root.startLesson(String(root.results[0].id))
                }
            }
            Keys.onDownPressed: lessonList.forceActiveFocus()

            background: Rectangle {
                color: searchField.activeFocus ? "#211f1b" : root.theme.controlSurfaceBg
                border.width: 1
                border.color: searchField.activeFocus ? "#5a4d8c" : root.theme.quietBorder
                radius: 4
            }
        }

        // Quick tour, resume and setup, when not searching.
        Flow {
            Layout.fillWidth: true
            visible: root.query.trim().length === 0
            spacing: 6

            DockDialogButton {
                theme: root.theme
                primary: true
                visible: Tutorials.tourLessonId.length > 0
                text: root.tourLesson.completed ? "Take the quick tour again" : "Take the quick tour"
                onClicked: root.startLesson(Tutorials.tourLessonId)
            }

            DockDialogButton {
                theme: root.theme
                visible: Tutorials.resumeLessonId.length > 0
                text: "Resume: " + Tutorials.resumeLessonTitle
                onClicked: {
                    root.close()
                    Tutorials.resume()
                }
            }

            DockDialogButton {
                theme: root.theme
                text: "Set up my workspace"
                onClicked: {
                    root.close()
                    Onboarding.restart()
                }
            }
        }

        ListView {
            id: lessonList

            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            spacing: 2
            model: root.results
            keyNavigationEnabled: true
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

            delegate: ItemDelegate {
                id: lessonRow

                required property var modelData
                required property int index

                width: ListView.view.width
                implicitHeight: rowColumn.implicitHeight + 16
                highlighted: ListView.isCurrentItem && lessonList.activeFocus
                Accessible.name: String(modelData.title) + (modelData.completed ? ", done" : "")
                Accessible.description: String(modelData.summary || "")
                onClicked: root.startLesson(String(modelData.id))
                Keys.onReturnPressed: root.startLesson(String(modelData.id))

                contentItem: RowLayout {
                    spacing: 10

                    ColumnLayout {
                        id: rowColumn

                        Layout.fillWidth: true
                        spacing: 2

                        Text {
                            Layout.fillWidth: true
                            visible: text.length > 0
                            text: lessonRow.modelData.kind === "tour" ? "QUICK TOUR"
                                : String(lessonRow.modelData.chapter || "").toUpperCase()
                            color: root.theme.mutedText
                            font.family: root.theme.bodyFontFamily
                            font.pixelSize: root.theme.typeMicro
                        }

                        Text {
                            Layout.fillWidth: true
                            text: String(lessonRow.modelData.title)
                            color: root.theme.appText
                            font.family: root.theme.bodyFontFamily
                            font.pixelSize: root.theme.textCaptionSize + 1
                            font.weight: root.theme.textWeightEmphasis
                            elide: Text.ElideRight
                        }

                        Text {
                            Layout.fillWidth: true
                            text: String(lessonRow.modelData.summary || "")
                            color: root.theme.mutedText
                            font.family: root.theme.bodyFontFamily
                            font.pixelSize: root.theme.textCaptionSize
                            wrapMode: Text.Wrap
                            maximumLineCount: 2
                            elide: Text.ElideRight
                        }
                    }

                    Text {
                        text: lessonRow.modelData.completed ? "Done" : lessonRow.modelData.stepCount + " steps"
                        Layout.alignment: Qt.AlignTop
                        color: lessonRow.modelData.completed ? root.theme.accentBright : root.theme.mutedText
                        font.family: root.theme.bodyFontFamily
                        font.pixelSize: root.theme.typeMicro
                    }
                }

                background: Rectangle {
                    radius: root.theme.radiusSmall
                    color: lessonRow.down ? root.theme.activeBg
                        : lessonRow.hovered || lessonRow.highlighted ? root.theme.hoverBg : "transparent"
                }
            }

            Text {
                anchors.centerIn: parent
                visible: lessonList.count === 0
                text: "No lesson matches \"" + root.query.trim() + "\"."
                color: root.theme.mutedText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.textCaptionSize
            }
        }

        RowLayout {
            Layout.fillWidth: true

            Text {
                Layout.fillWidth: true
                text: Tutorials.completed.length + " of " + Tutorials.lessons.length + " lessons done"
                color: root.theme.mutedText
                font.family: root.theme.bodyFontFamily
                font.pixelSize: root.theme.typeMicro
            }

            DockDialogButton {
                theme: root.theme
                visible: Tutorials.completed.length > 0 || Tutorials.resumeLessonId.length > 0
                text: "Reset progress"
                onClicked: Tutorials.resetProgress()
            }
        }
    }
}
