pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// The list of presets down the left side: type to find one, Enter to show
// it. Under the search, filters by color and by what a preset is made of;
// kept to, the presets change among those that match.
SidePanel {
    id: browser
    title: qsTr("Presets")
    scope: Catalog.filtering ? qsTr("%1 of %2").arg(Catalog.matchCount).arg(Ui.count(Catalog.count, qsTr("1 preset"), qsTr("%1 presets")))
                             : Ui.count(Catalog.count, qsTr("1 preset"), qsTr("%1 presets"))
    pictureOnLeft: false
    readonly property bool searching: search.editing
    // A preset clicked in the list, after which the keys go back to the
    // shortcuts.
    signal picked()
    // The row that stands for the preset on screen: its own, or for a
    // mash-up the row of the preset its motion came from, which shows the
    // second part's name beside it.
    readonly property string shownName: Show.mashupParts.length > 0 ? Show.mashupParts[0] : Editor.name
    // Opened, the list shows the preset on screen, if it is in it. While it
    // is up it follows the preset as it changes, unless the row of the one
    // before was out of sight: scrolled away to look for another, it stays
    // where it was put, as it does when a star or a list changes a row. One
    // before that has no row (one the filters leave out, or a file from
    // elsewhere) was scrolled away from by nobody, so the list follows.
    onVisibleChanged: if (visible) {
        list.followed = shownName
        Qt.callLater(list.showCurrent)
    }
    // Once a change has settled: a mash-up names itself before its parts
    // are known, and the name in between has no row.
    onShownNameChanged: Qt.callLater(list.follow)

    // The preset and the list it was just put in or taken out of, lit for
    // a moment so the change is seen where it happened.
    property string flashPreset
    property string flashList
    function flash(listName, preset) {
        flashPreset = preset
        flashList = listName
        flashTimer.restart()
    }
    Timer {
        id: flashTimer
        interval: 450
        onTriggered: {
            browser.flashPreset = ""
            browser.flashList = ""
        }
    }

    // What the presets are picked by. While it stays the same, the list
    // starting over (a save, a delete) leaves it where it was; a new search
    // or filter starts it from the top. A function rather than a binding,
    // so it is never read before it has caught up with a change.
    function query() {
        return [Catalog.search.trim().toLowerCase(), Catalog.filterColor,
                Catalog.filterFeatures.join(","), Catalog.filterList].join("|")
    }

    // A round swatch for a family of colors: one color, or several round
    // the circle.
    component Swatch: AbstractButton {
        id: swatch
        required property var modelData
        readonly property var family: modelData
        readonly property bool chosen: Catalog.filterColor === family.name
        implicitWidth: 26
        implicitHeight: 26
        focusPolicy: Qt.NoFocus
        hoverEnabled: true
        onClicked: Catalog.filterColor = chosen ? "" : family.name
        background: Rectangle {
            radius: width / 2
            color: "transparent"
            border.width: 2
            border.color: swatch.chosen ? Ui.text : swatch.hovered ? Ui.textFaint : "transparent"
        }
        contentItem: Canvas {
            readonly property var colors: swatch.family.colors
            onColorsChanged: requestPaint()
            onPaint: {
                const ctx = getContext("2d")
                ctx.reset()
                const r = width / 2 - 5
                ctx.beginPath()
                ctx.arc(width / 2, height / 2, r, 0, 2 * Math.PI)
                if (colors.length > 1) {
                    const g = ctx.createConicalGradient(width / 2, height / 2, 0)
                    for (let i = 0; i <= colors.length; ++i)
                        g.addColorStop(i / colors.length, colors[i % colors.length])
                    ctx.fillStyle = g
                } else {
                    ctx.fillStyle = colors.length > 0 ? colors[0] : "#808080"
                }
                ctx.fill()
            }
        }
    }

    // A thin row naming the group of chips under it.
    component GroupTitle: RowLayout {
        property alias text: groupLabel.text
        Layout.fillWidth: true
        Layout.leftMargin: 12
        Layout.rightMargin: 12
        Layout.topMargin: 12
        spacing: 8
        Label {
            id: groupLabel
            font.pixelSize: Ui.tiny
            font.weight: Font.DemiBold
            font.capitalization: Font.AllUppercase
            font.letterSpacing: 0.8
            color: Ui.textFaint
        }
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 1
            color: Ui.field
        }
    }

    // A feature to filter by, lit while it is: its icon alone, its name in
    // the tooltip, as on the icon buttons.
    component Chip: AbstractButton {
        id: chip
        required property var modelData
        readonly property var feature: modelData
        readonly property bool chosen: Catalog.filterFeatures.indexOf(feature.name) >= 0
        implicitWidth: 28
        implicitHeight: 24
        // Custom, the user's own presets, while there are any.
        visible: feature.name !== "custom" || Catalog.customCount > 0
        focusPolicy: Qt.NoFocus
        hoverEnabled: true
        onClicked: Catalog.toggleFeature(feature.name)
        ToolTip.visible: hovered
        ToolTip.delay: 600
        ToolTip.text: feature.label
        readonly property bool trait: feature.kind === "trait"
        background: Rectangle {
            radius: Math.min(height / 2, Math.max(4, Theme.radius))
            color: chip.chosen ? Theme.accent : chip.hovered ? Ui.fieldHover : chip.trait ? "transparent" : Ui.field
            border.width: chip.trait && !chip.chosen ? 1 : 0
            border.color: Ui.fieldHover
        }
        contentItem: Item {
            Glyph {
                anchors.centerIn: parent
                path: chip.feature.icon || shapes["person"]
                size: 14
                color: chip.chosen ? Theme.accentForeground : chip.hovered ? Ui.text : Ui.textDim
            }
        }
    }

    // One of the user's lists, picked like a filter. Right-click to rename
    // or delete it; Favorites and Skipped are always there.
    component ListChip: AbstractButton {
        id: listChip
        required property var modelData
        readonly property bool chosen: Catalog.filterList === modelData.name
        readonly property bool flashing: browser.flashList === modelData.name
        implicitWidth: listMark.implicitWidth + listLabel.implicitWidth + listCount.implicitWidth + 31
        implicitHeight: 24
        focusPolicy: Qt.NoFocus
        hoverEnabled: true
        onClicked: Catalog.filterList = chosen ? "" : modelData.name
        background: Rectangle {
            radius: Math.min(height / 2, Math.max(4, Theme.radius))
            color: listChip.chosen ? Theme.accent : listChip.hovered ? Ui.fieldHover : Ui.field
            Rectangle {
                anchors.fill: parent
                radius: parent.radius
                color: listChip.chosen ? Theme.accentForeground : Ui.text
                opacity: listChip.flashing ? 0.3 : 0
                Behavior on opacity { NumberAnimation { duration: listChip.flashing ? 80 : 600; easing.type: Easing.OutQuad } }
            }
        }
        contentItem: Row {
            spacing: 5
            leftPadding: 9
            Glyph {
                id: listMark
                anchors.verticalCenter: parent.verticalCenter
                name: ({ favorites: "star", skipped: "skip" })[listChip.modelData.kind] || "list"
                filled: listChip.modelData.kind === "favorites"
                size: 12
                color: listChip.chosen ? Theme.accentForeground : Ui.textFaint
            }
            Label {
                id: listLabel
                anchors.verticalCenter: parent.verticalCenter
                text: listChip.modelData.name
                font.pixelSize: Ui.small
                font.weight: listChip.chosen ? Font.DemiBold : Font.Normal
                color: listChip.chosen ? Theme.accentForeground : Ui.textDim
            }
            Label {
                id: listCount
                anchors.verticalCenter: parent.verticalCenter
                text: listChip.modelData.count
                font.pixelSize: Ui.tiny
                color: listChip.chosen ? Theme.accentForeground : Ui.textFaint
                opacity: listChip.chosen ? 0.75 : 1
            }
        }
        TapHandler {
            acceptedButtons: Qt.RightButton
            enabled: listChip.modelData.kind === "list"
            onTapped: function (point) {
                const name = listChip.modelData.name
                menu.show(listChip, point.position.x, point.position.y, [
                    { text: qsTr("Rename…"), run: function () {
                        Ui.window.askName(qsTr("Rename list"), name, function (to) { Catalog.renameList(name, to) })
                    } },
                    { text: qsTr("Delete…"), danger: true, run: function () {
                        Ui.window.confirm(qsTr("Delete list"), qsTr("Delete the list %1? The presets in it stay.").arg(name),
                                    qsTr("Delete"), function () { Catalog.deleteList(name) })
                    } }
                ])
            }
        }
    }

    // Every list a preset can be put in, ticked where it is, and a new one.
    // The name is taken now: the row may be gone, the list rebuilt, by the
    // time an entry is chosen.
    function listEntries(preset) {
        const presetName = preset.name
        const entries = Catalog.presetLists.map(function (list) {
            return { text: list.name, ticked: preset.lists.indexOf(list.name) >= 0,
                     run: function () {
                         if (Catalog.toggleInList(list.name, presetName))
                             browser.flash(list.name, presetName)
                     } }
        })
        entries.push({ line: true })
        entries.push({ text: qsTr("New list…"), run: function () {
            Ui.window.askName(qsTr("New list"), "", function (name) { Catalog.newList(name, presetName) })
        } })
        return entries
    }

    PopupMenu { id: menu }

    function focusSearch() {
        search.take()
    }
    function pick(name) {
        Ui.window.guarded(function () { Show.select(name) })
    }
    // The one showing keeps what was changed in it; another is shown first,
    // as a pick would.
    function edit(name, current) {
        if (current)
            Ui.window.sidePanel = "editor"
        else
            Ui.window.guarded(function () {
                Show.select(name)
                Ui.window.sidePanel = "editor"
            })
    }

    tools: IconButton { glyph: "plus"; tip: qsTr("New preset"); onClicked: Ui.window.newPreset() }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        CompactField {
            id: search
            Layout.fillWidth: true
            Layout.margins: 12
            mono: false
            placeholder: qsTr("Search presets")
            inset: 32
            trail: clear.visible ? clear.width : 9
            onTextChanged: {
                Catalog.search = text
                list.currentIndex = 0
            }
            // With nothing typed, the arrows go on from the preset on screen.
            onEditingChanged: if (editing && text.length === 0)
                                  list.currentIndex = list.rowOf(browser.shownName)
            Component.onCompleted: Catalog.search = text
            onStepped: function (direction) {
                if (direction > 0)
                    list.incrementCurrentIndex()
                else
                    list.decrementCurrentIndex()
            }
            onAccepted: if (list.currentIndex >= 0 && list.currentIndex < list.count)
                            browser.pick(Catalog.presets.nameAt(list.currentIndex))
            Glyph { x: 10; anchors.verticalCenter: parent.verticalCenter; name: "search"; size: 14; color: Ui.textFaint }
            // Empties the box and takes the cursor out of it.
            IconButton {
                id: clear
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                glyph: "close"
                visible: search.text.length > 0
                onClicked: {
                    search.text = ""
                    search.leave()
                }
                // Over the box's text cursor, the pointer a button has.
                HoverHandler { cursorShape: Qt.ArrowCursor }
            }
        }

        GroupTitle { text: qsTr("Filters") }
        Row {
            Layout.leftMargin: 9
            Layout.rightMargin: 9
            Layout.topMargin: 4
            spacing: 2
            Repeater {
                model: Catalog.colorFamilies
                delegate: Swatch {}
            }
        }
        Flow {
            Layout.fillWidth: true
            Layout.leftMargin: 12
            Layout.rightMargin: 12
            Layout.topMargin: 8
            spacing: 6
            Repeater {
                model: Catalog.featureList
                delegate: Chip {}
            }
        }
        GroupTitle { text: qsTr("Lists"); Layout.topMargin: 14 }
        Flow {
            Layout.fillWidth: true
            Layout.leftMargin: 12
            Layout.rightMargin: 12
            Layout.topMargin: 8
            spacing: 6
            Repeater {
                model: Catalog.presetLists
                delegate: ListChip {}
            }
            IconButton {
                implicitWidth: 24
                implicitHeight: 24
                glyph: "plus"
                glyphSize: 14
                tip: qsTr("New list")
                onClicked: Ui.window.askName(qsTr("New list"), "", function (name) { Catalog.newList(name) })
            }
        }
        ColumnLayout {
            visible: Catalog.filtering
            Layout.fillWidth: true
            Layout.leftMargin: 12
            Layout.rightMargin: 12
            Layout.topMargin: 8
            spacing: 4
            RowLayout {
                Layout.fillWidth: true
                Label {
                    Layout.fillWidth: true
                    text: Catalog.matchCount === 0 ? qsTr("Nothing matches")
                        : Ui.count(Catalog.matchCount, qsTr("1 matches"), qsTr("%1 match"))
                    font.pixelSize: Ui.small
                    color: Ui.textDim
                }
                TextButton { text: qsTr("Clear"); implicitHeight: 24; onClicked: Catalog.clearFilter() }
            }
            RowLayout {
                Layout.fillWidth: true
                Label {
                    Layout.fillWidth: true
                    text: qsTr("Cycle through these only")
                    font.pixelSize: Ui.small
                    color: Ui.text
                    elide: Text.ElideRight
                }
                Toggle {
                    checked: Catalog.keepToFilter
                    enabled: Catalog.matchCount > 0
                    onToggled: Catalog.keepToFilter = checked
                }
            }
        }
        Item { Layout.preferredHeight: 8 }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Ui.line }

        ListView {
            id: list
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.leftMargin: 8
            clip: true
            // A star or a list changes a row of the presets, or takes one
            // out or puts it in. Anything more starts them over, which on
            // its own would take the list back to the top.
            model: Catalog.presets
            objectName: "presetList"
            readonly property int rowHeight: 32
            property string shownFor
            // While the rows start over: where the list was, and whether the
            // row it last showed was in sight, or there was none to be
            // scrolled away from.
            property bool startingOver
            property real keptY
            property bool following
            // The preset the list last showed as the one on screen.
            property string followed
            function rowOf(name) {
                for (let row = 0; row < count; ++row) {
                    if (Catalog.presets.nameAt(row) === name)
                        return row
                }
                return -1
            }
            function inSight(row) {
                return row >= 0 && row * rowHeight >= contentY && (row + 1) * rowHeight <= contentY + height
            }
            // The row of the preset on screen brought into the middle, unless
            // it is in sight already.
            function showCurrent() {
                const row = rowOf(browser.shownName)
                if (row >= 0 && !inSight(row))
                    positionViewAtIndex(row, ListView.Center)
            }
            function follow() {
                if (followed === browser.shownName)
                    return
                const row = rowOf(followed)
                if (browser.visible && (row < 0 || inSight(row)))
                    showCurrent()
                followed = browser.shownName
            }
            Component.onCompleted: shownFor = browser.query()
            Connections {
                target: Catalog.presets
                function onModelAboutToBeReset() {
                    if (list.startingOver)
                        return
                    list.startingOver = true
                    list.keptY = list.contentY
                    const row = list.rowOf(list.followed)
                    list.following = row < 0 || list.inSight(row)
                    Qt.callLater(list.settle)
                }
            }
            // The rows started over, and the list has taken them in, which it
            // does after it hears of it, and from the top: it is put back.
            function settle() {
                startingOver = false
                const same = shownFor === browser.query()
                shownFor = browser.query()
                forceLayout()
                contentY = same ? Math.min(keptY, Math.max(0, count * rowHeight - height)) : 0
                // Saved, the preset on screen may have a row for the first
                // time, or in another place: the list shows it, unless it was
                // scrolled away from. Back to every preset, from a filter or a
                // search, it shows it too, as when opened: left at the top,
                // the row would be out of sight, which reads as scrolled away,
                // and the list would stop following it.
                if (browser.visible && (same ? following : !Catalog.filtering && Catalog.search.trim() === ""))
                    showCurrent()
            }
            // No rows made ahead, out of sight: a search that starts the
            // rows over while one is being made has Qt warn that it is gone
            // (DelegateModel::cancel). A row is light to make as it scrolls in.
            cacheBuffer: 0
            // The arrows, held, are never ahead of the view.
            highlightMoveDuration: 0
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar {}
            Label {
                visible: list.count === 0
                anchors.centerIn: parent
                width: parent.width - 32
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                // The list picked, if nothing has been put in it yet, rather
                // than everything in it filtered out.
                readonly property var emptyList: Catalog.presetLists.find(function (list) {
                    return list.name === Catalog.filterList && list.count === 0
                }) || null
                text: Catalog.search.trim().length > 0 ? qsTr("No preset by that name here")
                    : emptyList && emptyList.name === Catalog.favorites
                      ? qsTr("Nothing in %1 yet: star a preset to put it here").arg(emptyList.name)
                    : emptyList && emptyList.name === Catalog.skipped
                      ? qsTr("Nothing in %1: the button beside a preset's star keeps it out of the changes").arg(emptyList.name)
                    : emptyList
                      ? qsTr("Nothing in %1 yet: put a preset in it with the button beside its star").arg(emptyList.name)
                    : qsTr("No preset has all of these")
                font.pixelSize: Ui.small
                color: Ui.textFaint
            }
            delegate: Item {
                id: entry
                required property int index
                required property string name
                required property bool builtin
                required property bool shadowsBuiltin
                required property bool duplicate
                required property bool favorite
                required property bool skipped
                required property var lists
                width: list.width
                height: list.rowHeight
                readonly property bool current: name === Editor.name
                // Lit as the one on screen: itself, or the first part of a
                // mash-up, which then names the second in the accent.
                readonly property bool lit: name === browser.shownName
                readonly property string partner: lit && Show.mashupParts.length > 1 ? Show.mashupParts[1] : ""
                readonly property bool flashing: browser.flashPreset === name
                // The lists it is in besides Favorites and Skipped, which have
                // buttons of their own. A row the model has just let go of,
                // while it was still being made, has no lists at all.
                readonly property var inLists: (lists || []).filter(function (other) {
                    return other !== Catalog.favorites && other !== Catalog.skipped
                })
                Rectangle {
                    anchors.fill: parent
                    anchors.rightMargin: 8
                    radius: Math.min(4, Theme.radius)
                    color: entry.lit ? Ui.fieldActive : list.currentIndex === entry.index && search.editing ? Ui.fieldHover
                         : hover.hovered ? Ui.hover : "transparent"
                    // The preset on screen.
                    Rectangle {
                        visible: entry.lit
                        width: 3
                        height: parent.height - 12
                        anchors.verticalCenter: parent.verticalCenter
                        radius: Math.min(1.5, Theme.radius)
                        color: Theme.accent
                    }
                    Rectangle {
                        anchors.fill: parent
                        radius: parent.radius
                        color: Ui.text
                        opacity: entry.flashing ? 0.2 : 0
                        Behavior on opacity { NumberAnimation { duration: entry.flashing ? 80 : 600; easing.type: Easing.OutQuad } }
                    }
                }
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 12
                    anchors.rightMargin: 18
                    spacing: 8
                    Label {
                        Layout.fillWidth: entry.partner === ""
                        text: entry.name
                        elide: Text.ElideRight
                        font.pixelSize: Ui.body
                        color: entry.lit || hover.hovered ? Ui.text : entry.skipped ? Ui.textFaint : Ui.textDim
                        font.weight: entry.lit ? Font.DemiBold : Font.Normal
                    }
                    // The mash-up's second part, in the bar's color.
                    Label {
                        visible: entry.partner !== ""
                        Layout.fillWidth: true
                        text: "× " + entry.partner
                        elide: Text.ElideRight
                        font.pixelSize: Ui.body
                        font.weight: Font.DemiBold
                        color: Theme.accent
                    }
                    // A second file under a taken name says so in words.
                    Label {
                        visible: entry.duplicate
                        text: qsTr("duplicate")
                        font.pixelSize: Ui.tiny
                        color: Ui.warning
                    }
                    // The user's own, as the Custom filter has them, which
                    // kind in its tip; opens it in the editor.
                    IconButton {
                        visible: !entry.builtin
                        implicitWidth: 20
                        implicitHeight: 20
                        glyph: "person"
                        glyphSize: 14
                        tint: hovered ? Ui.text : Ui.textDim
                        tip: entry.shadowsBuiltin ? qsTr("Your copy of a built-in: edit it, or delete it to have the built-in back")
                                                  : qsTr("Your own preset: edit it")
                        onClicked: browser.edit(entry.name, entry.current)
                    }
                    // Skipped, or not, which shows while pointed at.
                    IconButton {
                        implicitWidth: 20
                        implicitHeight: 20
                        glyph: "skip"
                        glyphSize: 14
                        tint: entry.skipped ? Theme.accent : hovered ? Ui.text : Ui.textFaint
                        tip: entry.skipped ? qsTr("Let it come by itself again") : qsTr("Skip: never comes by itself")
                        opacity: entry.skipped || hover.hovered ? 1 : 0
                        onClicked: {
                            if (Catalog.toggleInList(Catalog.skipped, entry.name))
                                browser.flash(Catalog.skipped, entry.name)
                        }
                    }
                    // In other lists, and how many; shows while pointed at
                    // when in none. Opens the same menu as a right-click.
                    // Made like an IconButton, which can't hold the count.
                    AbstractButton {
                        id: listMark
                        implicitWidth: listMarkRow.implicitWidth + 6
                        implicitHeight: 20
                        focusPolicy: Qt.NoFocus
                        hoverEnabled: true
                        opacity: entry.inLists.length > 0 || hover.hovered ? 1 : 0
                        onClicked: menu.show(listMark, 0, height, browser.listEntries(entry))
                        ToolTip.visible: hovered
                        ToolTip.delay: 600
                        ToolTip.text: qsTr("Put it in a list")
                        background: Rectangle {
                            radius: Math.min(4, Theme.radius)
                            color: listMark.down ? Ui.fieldActive : listMark.hovered ? Ui.hover : "transparent"
                        }
                        contentItem: Row {
                            id: listMarkRow
                            spacing: 3
                            leftPadding: 3
                            opacity: listMark.hovered ? 1 : 0.78
                            readonly property color tint: entry.inLists.length > 0 ? Theme.accent
                                                        : listMark.hovered ? Ui.text : Ui.textFaint
                            Glyph {
                                anchors.verticalCenter: parent.verticalCenter
                                name: "list"
                                size: 14
                                color: listMarkRow.tint
                            }
                            // Laid out on every row, shown only on those in a
                            // list, so the icon, and the skip button before
                            // it, stand in the same place on every row.
                            Label {
                                opacity: entry.inLists.length > 0 ? 1 : 0
                                anchors.verticalCenter: parent.verticalCenter
                                text: Math.max(1, entry.inLists.length)
                                font.pixelSize: Ui.tiny
                                color: listMarkRow.tint
                            }
                        }
                    }
                    // In Favorites, or not yet, which shows while pointed at.
                    IconButton {
                        implicitWidth: 20
                        implicitHeight: 20
                        glyph: "star"
                        glyphSize: 14
                        filled: entry.favorite
                        tint: entry.favorite ? Theme.accent : hovered ? Ui.text : Ui.textFaint
                        tip: entry.favorite ? qsTr("Take it out of Favorites") : qsTr("Favorite: put it in Favorites")
                        opacity: entry.favorite || hover.hovered ? 1 : 0
                        onClicked: {
                            if (Catalog.toggleFavorite(entry.name))
                                browser.flash(Catalog.favorites, entry.name)
                        }
                    }
                }
                HoverHandler { id: hover }
                TapHandler {
                    onTapped: {
                        browser.picked()
                        browser.pick(entry.name)
                    }
                }
                // The lists, copying the preset, and for one of the user's,
                // deleting it: the one place it is done.
                TapHandler {
                    acceptedButtons: Qt.RightButton
                    onTapped: function (point) {
                        const entries = browser.listEntries(entry)
                        const name = entry.name
                        entries.push({ line: true })
                        entries.push({ text: qsTr("Copy as JSON"), run: function () { App.copyPreset(name) } })
                        if (!entry.builtin) {
                            const shadows = entry.shadowsBuiltin
                            entries.push({ line: true })
                            entries.push({ text: qsTr("Delete…"), danger: true, run: function () {
                                Ui.window.askDelete(name, shadows)
                            } })
                        }
                        menu.show(entry, point.position.x, point.position.y, entries)
                    }
                }
            }
        }
    }
}
