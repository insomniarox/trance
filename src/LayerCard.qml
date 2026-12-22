pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// One layer of a preset: fold it open to change its settings, or use the
// buttons to reorder, copy, and remove it.
Rectangle {
    id: card
    property int layerIndex
    property string type
    property bool expanded: false
    property int total: 1
    signal toggled()

    readonly property string base: "layers." + layerIndex + "."
    readonly property var fields: Editor.schema.layers[type] || []
    // The settings as the Editor keeps them, which say only what changed.
    readonly property var enabledValue: Editor.field(base + "enabled").value
    readonly property bool on: enabledValue !== false && enabledValue !== 0
    readonly property var kind: Editor.schema.types[type] || ({ label: type, help: "" })
    // Anything in this layer differs from the saved preset.
    readonly property bool edited: Editor.field("layers." + layerIndex).edited
    // The worst problem in the layer, so a folded card still shows one:
    // 0 none, 1 a warning, 2 an error.
    readonly property int problemLevel: {
        let level = 0
        for (const problem of Editor.problems)
            if (problem.path === "layers." + layerIndex || problem.path.startsWith(base))
                level = Math.max(level, problem.error ? 2 : 1)
        return level
    }

    implicitHeight: column.implicitHeight
    radius: Math.min(4, Theme.radius)
    color: Ui.card

    ColumnLayout {
        id: column
        anchors { left: parent.left; right: parent.right; top: parent.top }
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: 40
            Layout.leftMargin: 8
            Layout.rightMargin: 6
            spacing: 2
            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Glyph {
                    id: fold
                    anchors.verticalCenter: parent.verticalCenter
                    name: "chevron-right"
                    size: 14
                    color: Ui.textDim
                    rotation: card.expanded ? 90 : 0
                    Behavior on rotation { NumberAnimation { duration: 120 } }
                }
                Label {
                    id: title
                    anchors { left: fold.right; leftMargin: 8; verticalCenter: parent.verticalCenter }
                    width: Math.min(implicitWidth, parent.width - fold.width - 26)
                    text: card.kind.label
                    font.weight: Font.DemiBold
                    font.pixelSize: Ui.body
                    color: Ui.text
                    opacity: card.on ? 1 : 0.5
                    elide: Text.ElideRight
                }
                // The mark of a layer that has been changed since the save.
                Rectangle {
                    id: editedMark
                    visible: card.edited
                    anchors { left: title.right; leftMargin: 7; verticalCenter: parent.verticalCenter }
                    width: visible ? 6 : 0
                    height: 6
                    radius: 3
                    color: Theme.accent
                }
                // The mark of a layer with a problem in it, in the problem's color.
                Glyph {
                    visible: card.problemLevel > 0
                    anchors { left: editedMark.right; leftMargin: 7; verticalCenter: parent.verticalCenter }
                    name: "alert"
                    size: 13
                    color: card.problemLevel > 1 ? Ui.danger : Ui.warning
                }
                TapHandler { onTapped: card.toggled() }
                HoverHandler {
                    onHoveredChanged: hovered ? Ui.window.showHelp(title, card.kind.label, card.kind.help, "") : Ui.window.hideHelp(title)
                }
            }
            IconButton { glyph: "up"; tip: qsTr("Move up"); glyphSize: 14; enabled: card.layerIndex > 0; onClicked: { Ui.window.leaveBox(); Editor.moveLayer(card.layerIndex, -1) } }
            IconButton { glyph: "down"; tip: qsTr("Move down"); glyphSize: 14; enabled: card.layerIndex < card.total - 1; onClicked: { Ui.window.leaveBox(); Editor.moveLayer(card.layerIndex, 1) } }
            IconButton { glyph: "copy"; tip: qsTr("Duplicate"); glyphSize: 14; onClicked: { Ui.window.leaveBox(); Editor.duplicateLayer(card.layerIndex) } }
            IconButton { glyph: "trash"; tip: qsTr("Remove"); glyphSize: 14; onClicked: { Ui.window.leaveBox(); Editor.removeLayer(card.layerIndex) } }
            Toggle {
                Layout.leftMargin: 6
                Layout.rightMargin: 4
                checked: card.on
                onToggled: Editor.setParam(card.base + "enabled", checked)
            }
        }

        Loader {
            Layout.fillWidth: true
            Layout.leftMargin: 12
            Layout.rightMargin: 12
            Layout.bottomMargin: active ? 12 : 0
            active: card.expanded
            visible: active
            sourceComponent: ColumnLayout {
                spacing: 6
                Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; Layout.bottomMargin: 4; color: Ui.line }
                Repeater {
                    model: card.fields.filter(function (f) { return f.type !== "code" && f.key !== "enabled" })
                    ParamRow {
                        required property var modelData
                        Layout.fillWidth: true
                        path: card.base + modelData.key
                        field: modelData
                    }
                }
                Repeater {
                    model: card.fields.filter(function (f) { return f.type === "code" })
                    CodeField {
                        required property var modelData
                        Layout.fillWidth: true
                        path: card.base + modelData.key
                        label: modelData.key
                        help: modelData.help
                        hint: card.type === "shape" ? qsTr("runs for every copy: n, count, x, y, radius, angle, r g b a")
                            : card.type === "bars" ? qsTr("runs for every bar: t, i, v, r g b a")
                            : card.type === "wave" ? qsTr("runs for every point: t, i, v, x, y, size, r g b a")
                                                   : qsTr("runs for every point: t, i, v, x, y, z, r g b a")
                    }
                }
            }
        }
    }
}
