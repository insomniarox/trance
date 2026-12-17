import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material

// The explanation that comes up when the pointer rests on a setting's
// name: what it is called, what it does, and what it is called in the file.
// One of these serves the whole window; whatever is hovered borrows it.
Popup {
    id: tip
    property string title
    property string body
    property string detail
    // The item it is showing for, so a later item can't close it by leaving.
    property Item owner: null
    // If what it was showing for goes away (the editor closing with the
    // pointer still on a name), so does the tip.
    onOwnerChanged: if (!owner) { wait.stop(); close() }

    function show(item, title, body, detail) {
        owner = item
        tip.title = title
        tip.body = body
        tip.detail = detail
        wait.restart()
    }
    // Below the name, or above it where the window has no room below, and
    // where it fits on neither side, on the side with more room. Qt would
    // move a tip that runs off the window up over the name, where it takes
    // the pointer from the name, which closes it again at once.
    function place() {
        const above = owner.mapToItem(null, 0, 0).y
        const below = owner.Window.height - above - owner.height
        const fitsBelow = below >= 6 + implicitHeight + margins
        y = fitsBelow || below >= above ? owner.height + 6 : -implicitHeight - 6
    }
    // The tip only shows text, so it doesn't take the pointer: where it
    // fits on neither side it covers the name, and the name keeps its
    // hover. contentItem.parent is the popup's own item, which takes hover
    // by default. QML knows it only as an Item (a cast to Control gives
    // null), so qmllint can't see the property it has.
    onAboutToShow: contentItem.parent.hoverEnabled = false // qmllint disable missing-property
    // A longer text, or another window size, while it shows.
    onImplicitHeightChanged: if (opened && owner) place()
    Connections {
        target: tip.owner ? tip.owner.Window.window : null
        function onHeightChanged() { if (tip.opened && tip.owner) tip.place() }
    }
    function hide(item) {
        if (owner !== item)
            return
        wait.stop()
        owner = null
        close()
    }

    popupType: Popup.Item
    closePolicy: Popup.NoAutoClose
    modal: false
    focus: false
    width: 340
    padding: 12
    margins: 8
    parent: owner
    enter: Transition { NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 90 } }
    exit: Transition { NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 90 } }

    Timer { id: wait; interval: 450; onTriggered: if (tip.owner) { tip.place(); tip.open() } }

    background: Rectangle {
        radius: Math.min(4, Theme.radius)
        color: Ui.popup
        border.width: 1
        border.color: Ui.line
    }
    contentItem: Column {
        spacing: 5
        Text {
            width: parent.width
            text: tip.title
            color: Ui.text
            font.pixelSize: Ui.body
            font.weight: Font.DemiBold
            wrapMode: Text.WordWrap
        }
        Text {
            width: parent.width
            visible: text.length > 0
            text: tip.body
            color: Ui.textDim
            font.pixelSize: Ui.small
            lineHeight: 1.15
            wrapMode: Text.WordWrap
        }
        Text {
            width: parent.width
            visible: text.length > 0
            text: tip.detail
            color: Ui.textFaint
            font.family: Ui.mono
            font.pixelSize: Ui.tiny
            wrapMode: Text.WordWrap
        }
    }
}
