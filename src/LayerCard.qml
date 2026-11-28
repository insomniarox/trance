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
    readonly property var fields: Backend.schema.layers[type] || []
    // Each binding that asks Backend for a value reads Backend.revision
    // (never below 0) or Backend.problems in a way that is used, so that it
    // runs again after an edit, an undo or another preset. A bare read, or
    // one into an unused name, is left out when the QML is compiled, and the
    // binding then never runs again; windowLoadsEveryPanel checks a row.
    readonly property var enabledValue: Backend.revision >= 0 ? Backend.param(base + "enabled") : undefined
    readonly property bool on: enabledValue !== false && enabledValue !== 0
    readonly property var kind: Backend.schema.types[type] || ({ label: type, help: "" })
    // Anything in this layer differs from the saved preset.
    readonly property bool edited: Backend.revision >= 0 ? Backend.isEdited("layers." + layerIndex) : false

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
                    color: card.edited ? Theme.accent : Ui.text
                    opacity: card.on ? 1 : 0.5
                    elide: Text.ElideRight
                }
                // The mark of a layer that has been changed since the save.
                Rectangle {
                    visible: card.edited
                    anchors { left: title.right; leftMargin: 7; verticalCenter: parent.verticalCenter }
                    width: 6
                    height: 6
                    radius: 3
                    color: Theme.accent
                }
                TapHandler { onTapped: card.toggled() }
                HoverHandler {
                    onHoveredChanged: hovered ? Ui.window.showHelp(title, card.kind.label, card.kind.help, "") : Ui.window.hideHelp(title)
                }
            }
            IconButton { glyph: "up"; tip: qsTr("Move up"); glyphSize: 14; enabled: card.layerIndex > 0; onClicked: Backend.moveLayer(card.layerIndex, -1) }
            IconButton { glyph: "down"; tip: qsTr("Move down"); glyphSize: 14; enabled: card.layerIndex < card.total - 1; onClicked: Backend.moveLayer(card.layerIndex, 1) }
            IconButton { glyph: "copy"; tip: qsTr("Duplicate"); glyphSize: 14; onClicked: Backend.duplicateLayer(card.layerIndex) }
            IconButton { glyph: "trash"; tip: qsTr("Remove"); glyphSize: 14; onClicked: Backend.removeLayer(card.layerIndex) }
            Toggle {
                Layout.leftMargin: 6
                Layout.rightMargin: 4
                checked: card.on
                onToggled: Backend.setParam(card.base + "enabled", checked)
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
                                                    : qsTr("runs for every point: t, i, v, x, y, r g b a")
                    }
                }
            }
        }
    }
}
