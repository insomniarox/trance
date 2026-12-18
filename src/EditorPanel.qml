pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// The editor for the preset that is showing. Everything here belongs to
// that one preset and is saved with it; the app's own settings have a panel
// of their own. Changes show in the picture as they are made, and nothing
// is written to disk until the preset is saved.
SidePanel {
    id: panel
    title: qsTr("Preset")
    scope: Editor.dirty ? qsTr("Unsaved changes")
         : Editor.shadowsBuiltin ? qsTr("Your copy, in place of the built-in. Delete it to get the built-in back.")
         : Editor.yours ? qsTr("Yours, saved") : qsTr("Built-in. Changes are saved as your own copy.")

    // Which layer cards are folded open, by position.
    property var open: ({})
    // A layer moved, duplicated or removed takes its card's folding along,
    // and a copy opens beside its original.
    function reshape(kind, index, delta) {
        const was = open
        const count = Editor.layers.length
        if (kind === "move")
            Editor.moveLayer(index, delta)
        else if (kind === "duplicate")
            Editor.duplicateLayer(index)
        else
            Editor.removeLayer(index)
        if (kind !== "move" && Editor.layers.length === count)
            return // refused: a preset holds at most 24 layers
        const next = {}
        for (const key in was) {
            if (was[key] !== true)
                continue
            let at = Number(key)
            if (kind === "move")
                at = at === index ? index + delta : at === index + delta ? index : at
            else if (kind === "duplicate")
                at = at > index ? at + 1 : at
            else if (at === index)
                continue
            else if (at > index)
                at -= 1
            next[at] = true
        }
        if (kind === "duplicate")
            next[index + 1] = true
        open = next
    }
    readonly property var schema: Editor.schema
    property int knownLayers: 0
    Component.onCompleted: knownLayers = Editor.layers.length

    readonly property var tabNames: [qsTr("Motion"), qsTr("Layers"), qsTr("Look"), "JSON"]
    // Which tabs hold something that differs from the saved preset, from
    // the Editor's fields for whole sections, which say when that changes.
    readonly property var tabEdited: {
        const edited = [false, false, false, false]
        for (const path of ["feedback", "pixel", "init", "frame", "layers", "palette", "background", "post", "shade"])
            edited[tabOf(path)] = edited[tabOf(path)] || Editor.field(path).edited
        return edited
    }
    // The tab that shows what a path names, by its first part: the parts
    // a mash-up swaps, in the order of the pages below.
    function tabOf(path) {
        const head = path.split(".")[0]
        if (head === "feedback" || head === "pixel")
            return 0
        if (head === "init" || head === "frame" || head === "layers")
            return 1
        if (head === "palette" || head === "post" || head === "shade" || head === "background")
            return 2
        return head === "name" || head === "" ? -1 : 3
    }
    // Where a problem is, in the editor's words rather than the file's
    // ("Motion · Zoom", "Layers · Layer 3, Shape · Copy code"), with the
    // tab and the layer that hold it, -1 for none.
    function placeOf(path) {
        if (path === "")
            return { tab: -1, layer: -1, text: qsTr("The preset") }
        if (path === "name")
            return { tab: -1, layer: -1, text: qsTr("Name") }
        const parts = path.split(".")
        const tab = tabOf(path)
        const label = function (fields, key) {
            const field = (fields || []).find(function (f) { return f.key === key })
            return field ? field.label : key
        }
        const words = [tabNames[tab]]
        let layer = -1
        if (parts[0] === "layers" && parts.length > 1) {
            layer = Number(parts[1])
            const type = Editor.layers[layer] ? Editor.layers[layer].type : ""
            const kind = schema.types[type] ? schema.types[type].label : type
            words.push(qsTr("Layer %1, %2").arg(layer + 1).arg(kind))
            if (parts.length > 2)
                words.push(label(schema.layers[type], parts[2]))
        } else if (["feedback", "post", "background"].indexOf(parts[0]) >= 0 && parts.length > 1) {
            words.push(label(schema[parts[0]], parts[1]))
        } else if (parts[0] === "palette") {
            words.push(qsTr("Palette"))
        } else if (schema.code[parts[0]] || (tab === 3 && parts[0] !== "json")) {
            words.push(parts[0])
        }
        return { tab: tab, layer: layer, text: words.join(" · ") }
    }
    // Shows what a problem is about: its tab, its layer folded open, and
    // the row or box scrolled into view.
    function reveal(path) {
        const place = placeOf(path)
        if (place.tab < 0)
            return
        tabPicked(place.tab)
        if (place.layer >= 0 && open[place.layer] !== true) {
            const next = Object.assign({}, open)
            next[place.layer] = true
            open = next
        }
        revealLater.path = path
        revealLater.restart()
    }
    // After the tab and the card have laid themselves out.
    Timer {
        id: revealLater
        property string path
        interval: 50
        onTriggered: {
            const page = pages.children[pages.currentIndex]
            const target = panel.findPath(page, path) || panel.findPath(page, path.split(".").slice(0, 2).join("."))
            if (!target || !page.contentItem)
                return
            const y = target.mapToItem(page.contentItem, 0, 0).y
            page.contentY = Math.max(0, Math.min(y - 24, page.contentHeight - page.height))
        }
    }
    // The row, code box or layer card that shows a path.
    function findPath(item, path) {
        if (!item)
            return null
        if (item.path === path || (item.layerIndex !== undefined && "layers." + item.layerIndex === path))
            return item
        const children = item.contentItem && item.contentItem !== item ? item.contentItem.children : item.children
        for (let i = 0; i < children.length; ++i) {
            const found = findPath(children[i], path)
            if (found)
                return found
        }
        return null
    }
    // The settings of one heading, in the schema's order. The headings and
    // the order they come in are the engine's (sectionsRunInOrder checks
    // them); the pages below lay them out.
    function group(fields, name) {
        return fields.filter(function (field) { return field.group === name })
    }
    // Which tab shows. The window keeps it, so it is asked to change it.
    property int tab: 0
    signal tabPicked(int index)

    // A heading, with a hairline above it that sets it off from the section
    // before; the first thing on a page needs none.
    component SectionTitle: ColumnLayout {
        id: heading
        property alias text: headingLabel.text
        Layout.fillWidth: true
        Layout.topMargin: 18
        spacing: 8
        Rectangle {
            visible: heading.parent !== null && heading.parent.children[0] !== heading
            Layout.fillWidth: true
            implicitHeight: 1
            color: Ui.line
        }
        Label {
            id: headingLabel
            Layout.fillWidth: true
            font.pixelSize: Ui.tiny
            font.weight: Font.DemiBold
            font.capitalization: Font.AllUppercase
            font.letterSpacing: 0.8
            color: Ui.textDim
        }
    }
    component Note: Label {
        Layout.fillWidth: true
        wrapMode: Text.WordWrap
        font.pixelSize: Ui.small
        color: Ui.textFaint
    }
    component Page: Flickable {
        default property alias content: pageColumn.data
        clip: true
        contentHeight: pageColumn.implicitHeight + Ui.pad
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar {}
        ColumnLayout {
            id: pageColumn
            x: Ui.pad
            width: parent.width - 2 * Ui.pad
            spacing: 6
        }
    }

    tools: [
        IconButton { glyph: "undo"; tip: qsTr("Undo"); enabled: Editor.canUndo; onClicked: Editor.undo() },
        IconButton { glyph: "redo"; tip: qsTr("Redo"); enabled: Editor.canRedo; onClicked: Editor.redo() }
    ]

    Connections {
        target: Editor
        // A layer that was just added opens, ready to be changed.
        function onLayersChanged() {
            if (Editor.layers.length > panel.knownLayers) {
                const next = {}
                next[Editor.layers.length - 1] = true
                panel.open = next
            }
            panel.knownLayers = Editor.layers.length
        }
        // Another preset, not a save or a rename, folds the layers again.
        function onDocumentChanged(kind) {
            if (kind !== Editor.Replaced)
                return
            panel.open = ({})
            panel.knownLayers = Editor.layers.length
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // The preset's name, and keeping it.
        ColumnLayout {
            Layout.fillWidth: true
            Layout.margins: Ui.pad
            Layout.bottomMargin: 10
            spacing: 8
            RowLayout {
                Layout.fillWidth: true
                spacing: 10
                CompactField {
                    id: nameBox
                    Layout.fillWidth: true
                    mono: false
                    placeholder: qsTr("Name")
                    textSize: 14
                    textWeight: Font.DemiBold
                    implicitHeight: 34
                    readonly property var current: Editor.field("name").value
                    onCurrentChanged: if (!editing) text = current
                    // Another preset: what was typed for the one before isn't for it.
                    Connections {
                        target: Editor
                        function onDocumentChanged(kind) { if (kind === Editor.Replaced) nameBox.text = nameBox.current }
                    }
                    Component.onCompleted: text = current
                    onCommitted: function (text) { Editor.setParam("name", text) }
                    onCancelled: text = current
                }
                LevelMeter { barHeight: 30 }
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                TextButton { text: qsTr("Save"); primary: true; enabled: Editor.dirty; onClicked: Ui.window.save() }
                TextButton { text: qsTr("Save as"); onClicked: Ui.window.saveAs() }
                Item { Layout.fillWidth: true }
                TextButton { text: qsTr("Revert"); enabled: Editor.dirty; onClicked: Editor.revert() }
            }
        }

        // Motion, layers, look, or the whole preset as text.
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: 36
            Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: Ui.line }
            Row {
                x: Ui.pad - 10
                height: parent.height
                Repeater {
                    model: panel.tabNames
                    AbstractButton {
                        id: tabButton
                        required property string modelData
                        required property int index
                        readonly property bool current: panel.tab === index
                        height: parent.height
                        width: tabLabel.implicitWidth + 20
                        focusPolicy: Qt.NoFocus
                        hoverEnabled: true
                        onClicked: panel.tabPicked(index)
                        contentItem: Item {
                            Label {
                                id: tabLabel
                                anchors.centerIn: parent
                                text: tabButton.modelData
                                font.pixelSize: Ui.body
                                font.weight: tabButton.current ? Font.DemiBold : Font.Normal
                                color: tabButton.current ? Ui.text : tabButton.hovered ? Ui.text : Ui.textDim
                            }
                            // Something on this tab has been changed since the save.
                            Rectangle {
                                visible: panel.tabEdited[tabButton.index]
                                anchors { left: tabLabel.right; leftMargin: 3; top: tabLabel.top }
                                width: 5
                                height: 5
                                radius: 2.5
                                color: Theme.accent
                            }
                            Rectangle {
                                anchors { bottom: parent.bottom; left: parent.left; right: parent.right; leftMargin: 10; rightMargin: 10 }
                                height: 2
                                color: Theme.accent
                                visible: tabButton.current
                            }
                        }
                    }
                }
            }
        }

        StackLayout {
            id: pages
            Layout.fillWidth: true
            Layout.fillHeight: true
            currentIndex: panel.tab

            // How last frame's picture is bent before this one is drawn on it.
            Page {
                Note {
                    Layout.topMargin: 14
                    text: qsTr("Each frame, the last one is carried along the flow and its trail fades, then the layers are drawn over it. The headings run top to bottom. Type a formula in any box to make it follow the music. Rest the pointer on a name to see what it does; a name with a bar beside it has been changed since the save.")
                }
                SectionTitle { text: qsTr("Flow") }
                Repeater {
                    model: panel.group(panel.schema.feedback, "flow")
                    ParamRow {
                        required property var modelData
                        Layout.fillWidth: true
                        path: "feedback." + modelData.key
                        field: modelData
                    }
                }
                CodeField {
                    Layout.fillWidth: true
                    path: "pixel"
                    label: "pixel"
                    help: panel.schema.code.pixel.help
                    hint: qsTr("per pixel: read x, y, rad, ang, your variables; change zoom, zoomexp, rot, cx, cy, dx, dy, warp, warpScale, sx, sy, lightFlow, rippleFlow, decay, blur, drain, sharpen, hueshift, colorFade")
                }
                SectionTitle { text: qsTr("Trail") }
                Repeater {
                    model: panel.group(panel.schema.feedback, "trail")
                    ParamRow {
                        required property var modelData
                        Layout.fillWidth: true
                        path: "feedback." + modelData.key
                        field: modelData
                    }
                }
            }

            // What is drawn on top each frame.
            Page {
                SectionTitle { text: qsTr("Variables") }
                Note { text: qsTr("init runs once, first. frame runs every frame after the Motion boxes and before everything else. Boxes only read what they make; the Motion boxes read it as the last frame left it.") }
                CodeField {
                    Layout.fillWidth: true
                    path: "init"
                    label: "init"
                    help: panel.schema.code.init.help
                    hint: qsTr("once, when the preset starts")
                }
                CodeField {
                    Layout.fillWidth: true
                    path: "frame"
                    label: "frame"
                    help: panel.schema.code.frame.help
                    hint: qsTr("once a frame; your variables, kept and read everywhere")
                }
                SectionTitle { text: qsTr("Add a layer") }
                Flow {
                    Layout.fillWidth: true
                    spacing: 6
                    Repeater {
                        model: panel.schema.layerTypes
                        TextButton {
                            id: addButton
                            required property string modelData
                            readonly property var kind: panel.schema.types[modelData]
                            text: kind.label
                            leftPadding: 22
                            onHoveredChanged: hovered ? Ui.window.showHelp(addButton, kind.label, kind.help, "") : Ui.window.hideHelp(addButton)
                            implicitWidth: implicitContentWidth + 40
                            onClicked: Editor.addLayer(modelData)
                            Glyph { x: 9; anchors.verticalCenter: parent.verticalCenter; name: "plus"; size: 12; color: Ui.textDim }
                        }
                    }
                }
                SectionTitle { text: qsTr("Layers") }
                Note {
                    visible: Editor.layers.length === 0
                    text: qsTr("Nothing is drawn yet. Add a layer above.")
                }
                Repeater {
                    model: Editor.layers
                    LayerCard {
                        required property var modelData
                        required property int index
                        Layout.fillWidth: true
                        layerIndex: index
                        type: modelData.type
                        total: Editor.layers.length
                        expanded: panel.open[index] === true
                        onToggled: {
                            const next = Object.assign({}, panel.open)
                            next[index] = !expanded
                            panel.open = next
                        }
                        onReshape: function (kind, delta) { panel.reshape(kind, index, delta) }
                    }
                }
                SectionTitle { text: qsTr("Reference") }
                Note { text: qsTr("Variables") + ": " + panel.schema.variables.join("  ") }
                Note { text: qsTr("Functions") + ": " + panel.schema.functions.join("  ") }
                Note { text: qsTr("Colors") + ": #rrggbb  palette(t)  hsv(h, s, v)  rgb(r, g, b)  " + panel.schema.themeColors.slice(0, 13).join("  ") }
            }

            // Colors, and what happens on the way to the screen.
            Page {
                SectionTitle { text: qsTr("Palette") }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Picker {
                        Layout.preferredWidth: 130
                        model: panel.schema.palettes
                        readonly property var current: Editor.field("palette").value
                        onCurrentChanged: currentIndex = panel.schema.palettes.indexOf(current)
                        Component.onCompleted: currentIndex = panel.schema.palettes.indexOf(current)
                        displayText: currentIndex < 0 ? qsTr("Custom") : currentText
                        onActivated: Editor.setParam("palette", currentText)
                    }
                    CompactField {
                        id: stopsBox
                        Layout.fillWidth: true
                        readonly property var current: Editor.field("palette").value
                        invalid: Editor.field("palette").error
                        onCurrentChanged: if (!editing) text = current
                        Connections {
                            target: Editor
                            function onDocumentChanged(kind) { if (kind === Editor.Replaced) stopsBox.text = stopsBox.current }
                        }
                        Component.onCompleted: text = current
                        onCommitted: function (text) { Editor.setParam("palette", text) }
                        onCancelled: text = current
                    }
                }
                Row {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 10
                    Repeater {
                        model: Show.paletteColors
                        Rectangle {
                            required property string modelData
                            width: parent.width / Math.max(1, Show.paletteColors.length)
                            height: 10
                            color: modelData
                        }
                    }
                }
                Note { text: qsTr("A name from the list, or your own colors separated by commas. Theme names such as accent follow your desktop.") }

                Note {
                    Layout.topMargin: 10
                    text: qsTr("The palette colors every part. The headings below run top to bottom, on the way to the screen.")
                }
                SectionTitle { text: qsTr("Fold and copy") }
                Repeater {
                    model: panel.group(panel.schema.post, "fold")
                    ParamRow {
                        required property var modelData
                        Layout.fillWidth: true
                        path: "post." + modelData.key
                        field: modelData
                    }
                }
                SectionTitle { text: qsTr("Light") }
                Repeater {
                    model: panel.group(panel.schema.post, "light")
                    ParamRow {
                        required property var modelData
                        Layout.fillWidth: true
                        path: "post." + modelData.key
                        field: modelData
                    }
                }
                SectionTitle { text: qsTr("Color") }
                Repeater {
                    model: panel.group(panel.schema.post, "color")
                    ParamRow {
                        required property var modelData
                        Layout.fillWidth: true
                        path: "post." + modelData.key
                        field: modelData
                    }
                }
                SectionTitle { text: qsTr("Code") }
                CodeField {
                    Layout.fillWidth: true
                    path: "shade"
                    label: "shade"
                    help: panel.schema.code.shade.help
                    hint: qsTr("per pixel: change r, g, b; read x, y, lum, your variables")
                }
                SectionTitle { text: qsTr("Background") }
                Note { text: qsTr("Shows where the picture is dark. It is drawn fresh every frame, so it never smears.") }
                Item { Layout.preferredHeight: 2 }
                Repeater {
                    model: panel.schema.background
                    ParamRow {
                        required property var modelData
                        Layout.fillWidth: true
                        path: "background." + modelData.key
                        field: modelData
                    }
                }
                SectionTitle { text: qsTr("Screen") }
                Repeater {
                    model: panel.group(panel.schema.post, "screen")
                    ParamRow {
                        required property var modelData
                        Layout.fillWidth: true
                        path: "post." + modelData.key
                        field: modelData
                    }
                }
            }

            // The whole preset as text, for everything at once.
            ColumnLayout {
                spacing: 6
                Rectangle {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.margins: Ui.pad
                    Layout.bottomMargin: jsonProblem.visible ? 0 : Ui.pad
                    radius: Math.min(4, Theme.radius)
                    color: jsonEdit.activeFocus ? Ui.fieldHover : Ui.field
                    border.width: 1
                    border.color: jsonProblem.setting.error ? Ui.danger : jsonEdit.activeFocus ? Theme.accent : "transparent"
                    Flickable {
                        id: jsonView
                        anchors.fill: parent
                        anchors.margins: 10
                        clip: true
                        contentWidth: width
                        contentHeight: jsonEdit.implicitHeight
                        boundsBehavior: Flickable.StopAtBounds
                        ScrollBar.vertical: ScrollBar {}
                        TextEdit {
                            id: jsonEdit
                            width: jsonView.width - 12
                            color: Ui.text
                            selectionColor: Theme.accent
                            selectedTextColor: Theme.accentForeground
                            selectByMouse: true
                            wrapMode: TextEdit.Wrap
                            font.family: Ui.mono
                            font.pixelSize: Ui.small
                            // Only while its tab shows: set to the preset's
                            // text, the box lays all of it out again, and the
                            // tabs all exist at once.
                            readonly property string current: panel.tab === 3 ? Editor.presetText : ""
                            onCurrentChanged: if (!activeFocus) text = current
                            Component.onCompleted: text = current
                            onTextChanged: if (activeFocus) jsonApply.restart()
                            // Leaving the box applies what was typed, as the
                            // code boxes do, before it shows the preset again.
                            onActiveFocusChanged: {
                                if (activeFocus)
                                    return
                                if (jsonApply.running) {
                                    jsonApply.stop()
                                    Editor.setPresetText(text)
                                }
                                text = current
                            }
                            // Esc puts back what was there, rather than applying what was typed.
                            Keys.onEscapePressed: {
                                text = current
                                jsonApply.stop()
                                focus = false
                            }
                            Connections {
                                target: Editor
                                function onDocumentChanged(kind) {
                                    if (kind !== Editor.Replaced)
                                        return
                                    jsonApply.stop()
                                    jsonEdit.text = jsonEdit.current
                                }
                            }
                            // Keep the cursor in view while typing.
                            onCursorRectangleChanged: {
                                if (cursorRectangle.y < jsonView.contentY)
                                    jsonView.contentY = cursorRectangle.y
                                else if (cursorRectangle.y + cursorRectangle.height > jsonView.contentY + jsonView.height)
                                    jsonView.contentY = cursorRectangle.y + cursorRectangle.height - jsonView.height
                            }
                            Timer { id: jsonApply; interval: 700; onTriggered: Editor.setPresetText(jsonEdit.text) }
                        }
                    }
                }
                Label {
                    id: jsonProblem
                    readonly property EditorField setting: Editor.field("json")
                    visible: setting.problem.length > 0
                    text: setting.problem
                    color: setting.error ? Ui.danger : Ui.warning
                    wrapMode: Text.WordWrap
                    font.pixelSize: Ui.small
                    Layout.fillWidth: true
                    Layout.margins: Ui.pad
                    Layout.topMargin: 0
                }
            }
        }

        // Everything wrong with the preset as it stands.
        Rectangle {
            Layout.fillWidth: true
            visible: Editor.problems.length > 0
            implicitHeight: problemList.implicitHeight + 20
            color: "#14ff8a8a"
            Rectangle { width: parent.width; height: 1; color: Ui.line }
            ColumnLayout {
                id: problemList
                anchors { left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter; margins: Ui.pad }
                spacing: 3
                Repeater {
                    model: Editor.problems.slice(0, 4)
                    Label {
                        id: problemLine
                        required property var modelData
                        readonly property var place: panel.placeOf(modelData.path)
                        Layout.fillWidth: true
                        text: place.text + ": " + modelData.message
                        color: modelData.error ? Ui.danger : Ui.warning
                        font.underline: place.tab >= 0 && lineHover.hovered
                        wrapMode: Text.WordWrap
                        maximumLineCount: 3
                        elide: Text.ElideRight
                        font.pixelSize: Ui.small
                        // A click shows the setting the problem is about.
                        HoverHandler {
                            id: lineHover
                            enabled: problemLine.place.tab >= 0
                            cursorShape: Qt.PointingHandCursor
                        }
                        TapHandler {
                            enabled: problemLine.place.tab >= 0
                            onTapped: panel.reveal(problemLine.modelData.path)
                        }
                    }
                }
            }
        }
    }
}
