import QtQuick

// The text box of one setting of the preset, by its path. What is typed in it
// goes to the Editor when the box is left or Enter is pressed, and only then
// and only if something was typed; whatever else changes the setting shows in
// the box at once, in place of what was typed there before.
CompactField {
    id: box
    required property string path
    readonly property EditorField setting: Editor.field(box.path)
    // The setting as the box writes it.
    readonly property string shown: {
        const value = setting.value
        if (typeof value === "number")
            return String(Number(value.toFixed(5)))
        return value === undefined || value === null ? "" : String(value)
    }
    function show() {
        typed = false
        text = shown
    }
    invalid: setting.error
    onShownChanged: show()
    Component.onCompleted: show()
    onTypedChanged: Editor.typed = typed
    onCommitted: function (text) {
        if (typed) {
            // Said first: a box can go with the change it makes, as a
            // switch's does when its formula becomes a number.
            Editor.typed = false
            Editor.setParam(path, text)
        }
        show()
    }
    onCancelled: show()
    // Another preset: what was typed for the one before isn't for it.
    Connections {
        target: Editor
        function onDocumentChanged(kind) { if (kind === Editor.Replaced) box.show() }
    }
}
