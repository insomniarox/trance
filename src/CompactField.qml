import QtQuick

// A one-line text box small enough to sit in a row of settings. Formulas
// and numbers are set in the fixed-width font; a name is not.
Rectangle {
    id: box
    property alias text: input.text
    property bool invalid: false
    property bool mono: true
    property string placeholder
    // Room on the leading side, for an icon laid over the box.
    property real inset: 9
    // Room on the trailing side, for a button laid over the box.
    property real trail: 9
    property int textSize: Ui.body
    property int textWeight: Font.Normal
    readonly property bool editing: input.activeFocus
    // Something was typed since the box was last left or Enter pressed.
    property bool typed: false
    signal committed(string text)
    signal cancelled()
    // Enter, and the arrow keys a list beside the box may want.
    signal accepted()
    signal stepped(int direction)

    function take() {
        input.forceActiveFocus()
        input.selectAll()
    }
    // Lets the cursor go, which applies what was typed (committed).
    function leave() { input.focus = false }

    implicitHeight: Ui.control
    radius: Math.min(4, Theme.radius)
    color: input.activeFocus ? Ui.fieldActive : hover.hovered ? Ui.fieldHover : Ui.field
    border.width: 1
    border.color: invalid ? Ui.danger : input.activeFocus ? Theme.accent : "transparent"
    clip: true

    HoverHandler { id: hover; cursorShape: Qt.IBeamCursor }

    Text {
        anchors.fill: input
        verticalAlignment: Text.AlignVCenter
        visible: input.text.length === 0
        text: box.placeholder
        color: Ui.textFaint
        font: input.font
        elide: Text.ElideRight
    }
    TextInput {
        id: input
        anchors.fill: parent
        anchors.leftMargin: box.inset
        anchors.rightMargin: box.trail
        // Long text scrolls inside the margins, not under the icons.
        clip: true
        verticalAlignment: TextInput.AlignVCenter
        color: Ui.text
        selectionColor: Theme.accent
        selectedTextColor: Theme.accentForeground
        selectByMouse: true
        font.family: box.mono ? Ui.mono : Application.font.family
        font.pixelSize: box.textSize
        font.weight: box.textWeight
        onTextEdited: box.typed = true
        onEditingFinished: { box.committed(text); box.typed = false }
        onAccepted: box.accepted()
        Keys.onDownPressed: box.stepped(1)
        Keys.onUpPressed: box.stepped(-1)
        Keys.onEscapePressed: { box.cancelled(); focus = false }
        // Nothing else in a row of settings takes the cursor, so Tab leaves
        // the box, which applies what was typed, as a click elsewhere does.
        Keys.onTabPressed: focus = false
    }
}
