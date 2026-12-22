import QtQuick

// The text of a box that applies itself a moment after typing stops, so the
// picture follows along: preset code, and the whole preset as text. While the
// cursor is in it the text is left as typed; otherwise it shows `current`.
TextEdit {
    id: edit
    property string current
    // How long typing has to stop for, in milliseconds.
    property alias pause: wait.interval
    // Typed and not applied yet.
    readonly property alias typed: wait.running
    property bool applying: false
    signal applied(string text)

    function apply() {
        wait.stop()
        applying = true
        applied(text)
        applying = false
    }
    function show() {
        wait.stop()
        text = current
    }

    color: Ui.text
    selectionColor: Theme.accent
    selectedTextColor: Theme.accentForeground
    selectByMouse: true
    wrapMode: TextEdit.Wrap
    font.family: Ui.mono
    font.pixelSize: Ui.body

    onCurrentChanged: if (!typed && !applying) show()
    Component.onCompleted: show()
    onTextChanged: if (activeFocus && text !== current) wait.restart()
    onTypedChanged: Editor.typed = typed
    // Left, it applies what was typed, and shows what came of it.
    onActiveFocusChanged: {
        if (activeFocus)
            return
        if (typed)
            apply()
        show()
    }
    // Esc puts back what was there, rather than applying what was typed.
    Keys.onEscapePressed: {
        show()
        focus = false
    }
    Timer { id: wait; onTriggered: edit.apply() }
    // Another preset: what was typed for the one before isn't for it. A
    // broken file typed right is another too, and is left as typed.
    Connections {
        target: Editor
        function onDocumentChanged(kind) { if (kind === Editor.Replaced && !edit.applying) edit.show() }
    }
}
