import QtQuick
import QtQuick.Shapes

// Stroke icons drawn on a 24-unit grid, so they take any colour and stay
// crisp at any scale. Names are listed in `paths`.
Item {
    id: icon
    property string name
    property color color: Theme.textSecondary
    property real size: 16
    property real weight: 1.6
    implicitWidth: size
    implicitHeight: size

    readonly property var paths: ({
        "installations": "M4 6.5 12 3l8 3.5v11L12 21l-8-3.5z M4 6.5 12 10l8-3.5 M12 10v11",
        "build": "M14.5 4.5 19.5 9.5 M12 7l5 5 M13.5 5.5 6 13l-2.5 6.5L10 17l7.5-7.5",
        "activity": "M3 12h4l2.5-6 5 12 2.5-6h4",
        "storage": "M4 6c0-1.7 3.6-3 8-3s8 1.3 8 3-3.6 3-8 3-8-1.3-8-3z M4 6v12c0 1.7 3.6 3 8 3s8-1.3 8-3V6 M4 12c0 1.7 3.6 3 8 3s8-1.3 8-3",
        "approvals": "M12 3 5 6v5c0 4.4 3 8.3 7 10 4-1.7 7-5.6 7-10V6z M9 12l2.2 2.2L15.5 10",
        "settings": "M12 9a3 3 0 1 0 0 6 3 3 0 0 0 0-6z M12 2.5v3 M12 18.5v3 M4.6 6.1l2.1 2.1 M17.3 15.8l2.1 2.1 M2.5 12h3 M18.5 12h3 M4.6 17.9l2.1-2.1 M17.3 8.2l2.1-2.1",
        "play": "M7 4.5v15L19 12z",
        "stop": "M6.5 6.5h11v11h-11z",
        "verify": "M4 12.5 9 17.5 20 6.5",
        "promote": "M12 20V5 M6 11l6-6 6 6",
        "rollback": "M9 14 4 9l5-5 M4 9h10a6 6 0 0 1 0 12h-3",
        "pin": "M9 3h6l-1 6 4 3v2H6v-2l4-3z M12 14v7",
        "trash": "M4 7h16 M9 7V4h6v3 M6 7l1 13h10l1-13",
        "compare": "M8 4v16 M16 4v16 M4 8h8 M12 16h8",
        "copy": "M8 8h11v12H8z M5 16V4h11",
        "folder": "M3 6.5h6l2 2h10v10H3z",
        "refresh": "M20 11a8 8 0 1 0-2.3 5.7 M20 4v7h-7",
        "search": "M10.5 4a6.5 6.5 0 1 0 0 13 6.5 6.5 0 0 0 0-13z M15.5 15.5 20 20",
        "close": "M6 6l12 12 M18 6 6 18",
        "branch": "M7 4v16 M7 4a2 2 0 1 0 0 .1 M17 6a2 2 0 1 0 0 .1 M17 8c0 5-10 4-10 9",
        "pr": "M7 5v14 M17 19v-8a4 4 0 0 0-4-4h-3 M12 4 9.5 7l2.5 3",
        "commit": "M12 9a3 3 0 1 0 0 6 3 3 0 0 0 0-6z M3 12h6 M15 12h6",
        "worktree": "M4 20V8l8-5 8 5v12 M9 20v-6h6v6",
        "warning": "M12 3.5 2.5 20h19z M12 10v4.5 M12 17.2v.1",
        "info": "M12 3a9 9 0 1 0 0 18 9 9 0 0 0 0-18z M12 11v5.5 M12 7.6v.1",
        "check": "M5 12.5 10 17.5 19 7",
        "cross": "M7 7l10 10 M17 7 7 17",
        "clock": "M12 3a9 9 0 1 0 0 18 9 9 0 0 0 0-18z M12 7v5l3.5 2",
        "chevron": "M9 6l6 6-6 6",
        "chevronDown": "M6 9l6 6 6-6",
        "external": "M14 4h6v6 M20 4l-9 9 M18 14v6H4V6h6",
        "shield": "M12 3 5 6v5c0 4.4 3 8.3 7 10 4-1.7 7-5.6 7-10V6z",
        "flame": "M12 3c.5 3.5 4.5 5 4.5 10a4.5 4.5 0 0 1-9 0c0-2 1-3.2 2-4 .2 1.6 1 2.6 2 3-.5-3 0-6 .5-9z",
        "layout": "M3.5 4.5h17v15h-17z M9 4.5v15 M9 10h11.5",
        "agent": "M8 8h8v8H8z M12 4v4 M12 16v4 M4 12h4 M16 12h4",
        "dot": "M12 11a1 1 0 1 0 0 2 1 1 0 0 0 0-2z",
        "log": "M5 5h14 M5 10h14 M5 15h9 M5 20h6",
        "backup": "M12 3v10 M8 9l4 4 4-4 M4 15v5h16v-5",
        "import": "M12 21V11 M8 15l4-4 4 4 M4 9V4h16v5",
        "plus": "M12 5v14 M5 12h14"
    })

    Shape {
        anchors.centerIn: parent
        width: 24
        height: 24
        scale: icon.size / 24
        preferredRendererType: Shape.CurveRenderer
        ShapePath {
            strokeColor: icon.color
            strokeWidth: icon.weight * 1.5 // 1.6 px at 16 px, scaling with size
            fillColor: icon.name === "play" || icon.name === "dot" ? icon.color : "transparent"
            capStyle: ShapePath.RoundCap
            joinStyle: ShapePath.RoundJoin
            PathSvg { path: icon.paths[icon.name] || "" }
        }
    }
}
