pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// A block of preset code. It applies itself a moment after typing stops, so
// the picture follows along; a mistake shows underneath and the last
// working version keeps running.
ColumnLayout {
    id: block
    property string path
    property string label
    property string hint
    // What this block is for, shown when the pointer rests on its name.
    property string help
    // The setting as the Editor keeps it, which says only what changed: a
    // slider tick elsewhere leaves this row alone. windowLoadsEveryPanel
    // checks a row follows an edit and an undo.
    readonly property EditorField setting: Editor.field(block.path)
    readonly property bool edited: setting.edited
    spacing: 4
    Layout.topMargin: 4

    readonly property var current: setting.value
    readonly property string problem: setting.problem
    // An error stops the preset and shows red; a warning only says so, in yellow.
    readonly property bool problemStops: setting.error
    onCurrentChanged: if (!edit.activeFocus) edit.text = current === undefined ? "" : String(current)
    Component.onCompleted: edit.text = current === undefined ? "" : String(current)

    RowLayout {
        Layout.fillWidth: true
        Label {
            id: name
            text: block.label
            font.family: Ui.mono
            font.pixelSize: Ui.body
            font.weight: block.edited ? Font.DemiBold : Font.Normal
            color: Ui.text
            HoverHandler {
                enabled: block.help.length > 0
                onHoveredChanged: hovered ? Ui.window.showHelp(name, block.label, block.help, "") : Ui.window.hideHelp(name)
            }
        }
        // The mark of code that has been changed since the save, as on a
        // layer's card.
        Rectangle {
            visible: block.edited
            Layout.preferredWidth: 6
            Layout.preferredHeight: 6
            radius: 3
            color: Theme.accent
        }
        Label {
            Layout.fillWidth: true
            text: block.hint
            wrapMode: Text.WordWrap
            color: Ui.textFaint
            font.pixelSize: Ui.small
        }
    }
    Rectangle {
        Layout.fillWidth: true
        implicitHeight: Math.max(52, edit.implicitHeight + 16)
        radius: Math.min(4, Theme.radius)
        color: edit.activeFocus ? Ui.fieldActive : Ui.field
        border.width: 1
        border.color: block.problemStops ? Ui.danger : edit.activeFocus ? Theme.accent : "transparent"
        TextEdit {
            id: edit
            anchors.fill: parent
            anchors.margins: 8
            color: Ui.text
            selectionColor: Theme.accent
            selectedTextColor: Theme.accentForeground
            selectByMouse: true
            wrapMode: TextEdit.Wrap
            font.family: Ui.mono
            font.pixelSize: Ui.body
            onTextChanged: if (activeFocus) apply.restart()
            onActiveFocusChanged: if (!activeFocus && apply.running) { apply.stop(); Editor.setParam(block.path, text) }
            // Esc puts back what was there, rather than applying what was typed.
            Keys.onEscapePressed: {
                edit.text = block.current === undefined ? "" : String(block.current)
                apply.stop()
                focus = false
            }
            Timer { id: apply; interval: 450; onTriggered: Editor.setParam(block.path, edit.text) }
            // Another preset: what was typed for the one before isn't for it.
            Connections {
                target: Editor
                function onDocumentChanged(kind) {
                    if (kind !== Editor.Replaced)
                        return
                    apply.stop()
                    edit.text = block.current === undefined ? "" : String(block.current)
                }
            }
        }
    }
    Label {
        visible: block.problem.length > 0
        text: block.problem
        color: block.problemStops ? Ui.danger : Ui.warning
        wrapMode: Text.WordWrap
        font.pixelSize: Ui.small
        Layout.fillWidth: true
    }
}
