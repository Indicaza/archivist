import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Archivist.Services 1.0
import "../Workbench/Dock"
import "../Dialogs"

// Help: search the lessons, take the quick tour, work through the deep
// tour's chapters, resume a paused lesson, run setup again or reset
// progress. Opened from the top bar's Help button and F1.
AppDialog {
    id: root

    eyebrow: "Help"
    title: "Tours and lessons"
    preferredWidth: 640
    preferredHeight: 640

    function visibleLessons(rows, tourId, query) {
        if (query.trim().length > 0) return rows
        return rows.filter(function(row) { return row.id !== tourId })
    }

    function chapter(row) {
        return String(row.chapter || "More lessons")
    }

    property string query: ""

    readonly property var results: {
        Tutorials.completed
        return visibleLessons(Tutorials.search(root.query), Tutorials.tourLessonId, root.query)
    }
    readonly property var tourLesson: {
        Tutorials.completed
        return Tutorials.lesson(Tutorials.tourLessonId)
    }

    function startLesson(id) {
        root.close()
        Tutorials.start(id)
    }

    onOpened: {
        searchField.text = ""
        searchField.forceActiveFocus()
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: root.theme.px(18)
        spacing: 10

        TextField {
            id: searchField

            Layout.fillWidth: true
            Layout.preferredHeight: root.theme.px(32)
            placeholderText: "Search lessons by topic…"
            placeholderTextColor: root.theme.composerPlaceholder
            color: root.theme.appText
            font.pixelSize: root.theme.typeLabel
            leftPadding: 10
            rightPadding: 10
            Accessible.name: "Search lessons"
            onTextChanged: {
                root.query = text
                lessonList.currentIndex = root.results.length ? 0 : -1
            }
            // Enter with nothing typed takes the tour (the primary button);
            // with a search, it opens the best match.
            onAccepted: {
                if (root.query.trim().length === 0 && Tutorials.tourLessonId.length > 0) {
                    root.startLesson(Tutorials.tourLessonId)
                } else if (root.results.length > 0) {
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
            Keys.onReturnPressed: {
                if (currentIndex >= 0 && currentIndex < count) root.startLesson(String(root.results[currentIndex].id))
            }
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

            delegate: Column {
                id: lessonGroup

                required property var modelData
                required property int index

                width: ListView.view.width

                Text {
                    width: parent.width
                    visible: root.query.trim().length === 0 && (lessonGroup.index === 0
                        || root.chapter(root.results[lessonGroup.index - 1] || {}) !== text)
                    text: root.chapter(lessonGroup.modelData)
                    topPadding: 10
                    bottomPadding: 4
                    leftPadding: 8
                    color: root.theme.accentBright
                    font.family: root.theme.bodyFontFamily
                    font.pixelSize: root.theme.typeLabel
                    font.weight: root.theme.textWeightEmphasis
                    Accessible.role: Accessible.Heading
                }

                ItemDelegate {
                    id: lessonRow

                    readonly property var modelData: lessonGroup.modelData

                    width: parent.width
                    implicitHeight: rowColumn.implicitHeight + 16
                    highlighted: lessonGroup.ListView.isCurrentItem && lessonList.activeFocus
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

                        // A lesson saved from chat can be removed again.
                        TutorialLink {
                            Layout.alignment: Qt.AlignTop
                            theme: root.theme
                            visible: lessonRow.modelData.saved === true
                            text: "Remove"
                            toolTip: "Remove this saved lesson"
                            onActivated: Tutorials.forgetLesson(String(lessonRow.modelData.id))
                        }

                        Text {
                            text: lessonRow.modelData.completed ? "✓ Done" : lessonRow.modelData.stepCount + " steps"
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
            }

            Text {
                anchors.centerIn: parent
                visible: lessonList.count === 0
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WrapAnywhere
                textFormat: Text.PlainText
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

            Text {
                text: Qt.platform.os === "osx" ? "F1 or ⌥⌘/" : "F1 or Ctrl+Alt+/"
                color: root.theme.mutedText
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
