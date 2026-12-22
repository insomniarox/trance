pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material

// A short menu where the pointer is, looking like the pickers' lists: each
// entry says what it does, with a tick where one is on, and a line between
// groups. Entries are { text, ticked, danger, run } or { line: true }; one
// that can't be undone is `danger`, on red as its dialog's button is.
Popup {
    id: menu
    property var entries: []
    // The chosen entry runs once the menu has finished closing: a dialog it
    // opens during the fade would lose the keyboard when the fade ends, as
    // Qt hands focus back to the window then.
    property var pending: null
    onClosed: {
        const run = pending
        pending = null
        if (run)
            run()
    }

    // Opens at (x, y) in that item. Qt keeps it inside the window, by its
    // margins, once its entries are laid out and its height is known.
    function show(item, x, y, list) {
        entries = list
        const at = item.mapToItem(parent, x, y)
        menu.x = at.x
        menu.y = at.y
        open()
    }

    parent: Overlay.overlay
    // Drawn in the window like everything else, as the pickers' lists are.
    popupType: Popup.Item
    width: 230
    padding: 4
    margins: 8
    // Takes the keys while it is up, so Esc closes it, not what is behind.
    focus: true
    background: Rectangle {
        radius: Math.min(4, Theme.radius)
        color: Ui.popup
        border.width: 1
        border.color: Ui.line
    }
    // One longer than the window scrolls.
    height: Math.min(implicitHeight, (parent ? parent.height : 0) - 2 * margins)
    contentItem: Flickable {
        implicitHeight: column.height
        contentHeight: column.height
        clip: true
        interactive: contentHeight > height
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar {}
        Column {
            id: column
            width: parent.width
            Repeater {
                model: menu.entries
                delegate: Item {
                    id: entry
                    required property var modelData
                    width: menu.availableWidth
                    height: modelData.line ? 9 : 30
                    Rectangle {
                        visible: !!entry.modelData.line
                        y: 4
                        width: parent.width
                        height: 1
                        color: Ui.line
                    }
                    Rectangle {
                        visible: !entry.modelData.line
                        anchors.fill: parent
                        radius: Math.min(4, Theme.radius)
                        color: entry.modelData.danger ? (hover.hovered ? Qt.lighter(Ui.dangerFill, 1.15) : Ui.dangerFill)
                             : hover.hovered ? Ui.fieldHover : "transparent"
                        Label {
                            anchors { left: parent.left; right: tick.left; leftMargin: 10; rightMargin: 6; verticalCenter: parent.verticalCenter }
                            text: entry.modelData.text || ""
                            font.pixelSize: Ui.body
                            font.weight: entry.modelData.danger ? Font.DemiBold : Font.Normal
                            color: Ui.text
                            elide: Text.ElideRight
                        }
                        Glyph {
                            id: tick
                            anchors { right: parent.right; rightMargin: 9; verticalCenter: parent.verticalCenter }
                            name: "check"
                            size: 14
                            color: Theme.accent
                            visible: !!entry.modelData.ticked
                        }
                    }
                    HoverHandler { id: hover; enabled: !entry.modelData.line }
                    TapHandler {
                        enabled: !entry.modelData.line
                        // Takes the press. By default a TapHandler only watches
                        // it, and the preset's row under the menu is tapped too.
                        gesturePolicy: TapHandler.ReleaseWithinBounds
                        onTapped: {
                            menu.pending = entry.modelData.run
                            menu.close()
                        }
                    }
                }
            }
        }
    }
    enter: Transition { NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 90 } }
    exit: Transition { NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 90 } }
}
