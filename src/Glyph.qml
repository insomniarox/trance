import QtQuick
import QtQuick.Shapes

// A small line icon, drawn rather than taken from a font, so it is the same
// on every machine and takes any color. The shapes are on a 24-unit grid.
Item {
    id: glyph
    property string name
    property color color: Ui.text
    property real size: 16
    // Filled in its color as well as drawn round, for one that is on.
    property bool filled: false
    implicitWidth: size
    implicitHeight: size

    readonly property var shapes: ({
        "close": "M6 6 18 18 M18 6 6 18",
        "check": "M20 6 9 17 4 12",
        "plus": "M12 5v14 M5 12h14",
        "chevron-down": "M6 9l6 6 6-6",
        "chevron-right": "M9 6l6 6-6 6",
        "up": "M12 19V5 M5 12l7-7 7 7",
        "down": "M12 5v14 M19 12l-7 7-7-7",
        "copy": "M10 8h10a2 2 0 0 1 2 2v10a2 2 0 0 1-2 2H10a2 2 0 0 1-2-2V10a2 2 0 0 1 2-2z M4 16a2 2 0 0 1-2-2V4a2 2 0 0 1 2-2h10a2 2 0 0 1 2 2",
        "trash": "M3 6h18 M19 6v14a2 2 0 0 1-2 2H7a2 2 0 0 1-2-2V6 M8 6V4a2 2 0 0 1 2-2h4a2 2 0 0 1 2 2v2 M10 11v6 M14 11v6",
        "undo": "M9 14 4 9l5-5 M4 9h10.5a5.5 5.5 0 0 1 0 11H11",
        "redo": "M15 14l5-5-5-5 M20 9H9.5a5.5 5.5 0 0 0 0 11H13",
        "search": "M3 11a8 8 0 1 0 16 0a8 8 0 1 0-16 0 M21 21l-4.3-4.3",
        "list": "M8 6h13 M8 12h13 M8 18h13 M3 6h.5 M3 12h.5 M3 18h.5",
        "previous": "M19 20 9 12l10-8z M5 19V5",
        "next": "M5 4l10 8-10 8z M19 5v14",
        "shuffle": "M2 18h1.4c1.3 0 2.5-.6 3.3-1.7l6.1-8.6c.7-1.1 2-1.7 3.3-1.7H22 M18 2l4 4-4 4 M2 6h1.9c1.5 0 2.9.9 3.6 2.2 M22 18h-5.9c-1.3 0-2.6-.7-3.3-1.8l-.5-.8 M18 14l4 4-4 4",
        "edit": "M12 20h9 M16.5 3.5a2.12 2.12 0 0 1 3 3L7 19l-4 1 1-4z",
        "settings": "M21 4h-7 M10 4H3 M21 12h-9 M8 12H3 M21 20h-5 M12 20H3 M14 2v4 M8 10v4 M16 18v4",
        "info": "M2 12a10 10 0 1 0 20 0a10 10 0 1 0-20 0 M12 16v-5 M12 8h.01",
        "alert": "M2 12a10 10 0 1 0 20 0a10 10 0 1 0-20 0 M12 8v5 M12 16h.01",
        "folder": "M3 7a2 2 0 0 1 2-2h4l2 2h8a2 2 0 0 1 2 2v8a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2z",
        "help": "M2 12a10 10 0 1 0 20 0a10 10 0 1 0-20 0 M9.1 9a3 3 0 0 1 5.8 1c0 2-3 3-3 3 M12 17h.01",
        "fullscreen": "M8 3H5a2 2 0 0 0-2 2v3 M21 8V5a2 2 0 0 0-2-2h-3 M3 16v3a2 2 0 0 0 2 2h3 M16 21h3a2 2 0 0 0 2-2v-3",
        "skip": "M2 12a10 10 0 1 0 20 0a10 10 0 1 0-20 0 M4.9 4.9l14.2 14.2",
        "person": "M19 21v-2a4 4 0 0 0-4-4H9a4 4 0 0 0-4 4v2 M8 7a4 4 0 1 0 8 0a4 4 0 1 0-8 0",
        "star": "M12 2.5l2.9 6 6.6.9-4.8 4.6 1.2 6.5L12 17.4l-5.9 3.1 1.2-6.5-4.8-4.6 6.6-.9z",
        "windowed": "M8 3v3a2 2 0 0 1-2 2H3 M21 8h-3a2 2 0 0 1-2-2V3 M3 16h3a2 2 0 0 1 2 2v3 M16 21v-3a2 2 0 0 1 2-2h3",
        "wave": "M2 12c1.7-4.7 3.3-4.7 5 0s3.3 4.7 5 0 3.3-4.7 5 0 3.3 4.7 5 0",
        "bars": "M4 20v-5 M9 20V8 M14 20v-8 M19 20V4",
        "shape": "M3 11h10v10H3z M11 8a5 5 0 1 0 10 0a5 5 0 1 0-10 0",
        "terrain": "M2 20l6.5-11 4 6.5 2.5-4 7 8.5z",
        "wireframe": "M8 4.5h8 M5.3 11.5h13.4 M2 20h20 M8 4.5 2 20 M12 4.5V20 M16 4.5l6 15.5",
        "mesh": "M12 2.5l8.5 4.75v9.5L12 21.5l-8.5-4.75v-9.5z M3.5 7.25 12 12l8.5-4.75 M12 12v9.5",
        "particles": "M3.3 6.5a2.2 2.2 0 1 0 4.4 0a2.2 2.2 0 1 0 -4.4 0 M13.7 4.5a1.3 1.3 0 1 0 2.6 0a1.3 1.3 0 1 0 -2.6 0 M17.5 11.5a2 2 0 1 0 4 0a2 2 0 1 0 -4 0 M9 13a1.5 1.5 0 1 0 3 0a1.5 1.5 0 1 0 -3 0 M3.2 18.5a1.3 1.3 0 1 0 2.6 0a1.3 1.3 0 1 0 -2.6 0 M12.3 19a2.2 2.2 0 1 0 4.4 0a2.2 2.2 0 1 0 -4.4 0",
        "vectors": "M3 6h10 M10 3l3 3-3 3 M8 12h13 M18 9l3 3-3 3 M3 18h10 M10 15l3 3-3 3",
        "ranges": "M3 10v4 M6.6 7v10 M10.2 3.5v17 M13.8 6v12 M17.4 8.5v7 M21 10.5v3",
        "stages": "M2 12a3 3 0 1 0 6 0a3 3 0 1 0-6 0 M16 12a3 3 0 1 0 6 0a3 3 0 1 0-6 0 M6.5 6.5c3-3 8-3 11 0 M17.5 2.5v4h-4 M17.5 17.5c-3 3-8 3-11 0 M6.5 21.5v-4h4"
    })

    Shape {
        anchors.centerIn: parent
        width: 24
        height: 24
        scale: glyph.size / 24
        preferredRendererType: Shape.CurveRenderer
        ShapePath {
            strokeColor: glyph.color
            strokeWidth: glyph.size < 18 ? 2.2 : 2
            fillColor: glyph.filled ? glyph.color : "transparent"
            capStyle: ShapePath.RoundCap
            joinStyle: ShapePath.RoundJoin
            PathSvg { path: glyph.shapes[glyph.name] || "" }
        }
    }
}
