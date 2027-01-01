import QtQuick

// Biblioteka na tablecie, odpowiednik widoku z komputera od nowa pod palec: działy po lewej, u góry szukanie, filtry
// i platformy, niżej siatka dużych okładek. Przytrzymanie gry albo platformy otwiera jej menu.
FocusScope {
    id: page

    property string restoreKey  // zaznaczenie z poprzedniego pobytu (`library.keyAt`)
    property bool ready: false
    property int revision: 0
    readonly property string currentKey: { page.revision; AppState.library.count; return AppState.library.keyAt(grid.currentIndex) }
    readonly property alias grid: grid
    readonly property alias searchField: search
    readonly property real textSize: Theme.tvText * Theme.tvScale(width, height)
    readonly property string section: AppState.navigation.place.split(" › ")[0]
    readonly property var icons: ({"": "grid", "fam:pc": "tv", "fam:console": "emulator", "fam:computer": "computer", "fam:arcade": "arcade",
                                   "Serie": "series", "Kolekcje": "collections", "Ulubione": "favorite"})
    readonly property var sorts: ({title: "Według tytułu", new: "Od najnowszych", old: "Od najstarszych", recent: "Ostatnio grane", time: "Najdłużej grane", size: "Największe"})
    property string filterFacet: ""
    property bool filterOpen: false
    property var held: null           // przytrzymana gra
    property string platformKey: ""   // przytrzymana platforma
    property string platformLabel: ""
    property var place: null          // miejsce na liście sprzed przeładowania

    signal opened(var game, string option)
    signal settingsRequested()
    signal queueRequested()
    signal exitRequested()

    function show(row) { grid.currentIndex = row; grid.positionViewAtIndex(Math.max(0, row), GridView.Contain) }
    function open(row) {
        if (AppState.library.enter(row)) page.show(0)  // seria albo kolekcja
        else if (row >= 0 && row < AppState.library.count) page.opened(AppState.library.get(row), "")
    }
    function choose(row) { search.focus = false; AppState.navigation.choose(row); page.show(0); grid.forceActiveFocus() }
    function back() {
        var row = AppState.library.leave()
        if (row >= 0) page.show(row)
        else page.exitRequested()
    }
    function openFilter(facet) { filterFacet = facet; filterOpen = true }
    function openPlatform(key, label) {
        if (!key.startsWith("sys:") && !key.startsWith("src:") && !key.startsWith("fav:")) return
        platformLabel = label
        platformKey = key
    }

    Component.onCompleted: {
        var row = AppState.library.rowOf(restoreKey)
        if (row >= 0) page.show(row)
        ready = true
        grid.forceActiveFocus()
    }
    Connections {
        target: AppState.library
        function onModelReset() { ++page.revision }
        // Lista zmieniona w tle: to samo miejsce i ta sama gra.
        function onModelAboutToBeReset() {
            var line = Math.max(0, Math.floor(grid.contentY / grid.cellHeight))
            page.place = {current: AppState.library.keyAt(grid.currentIndex), y: grid.contentY, line: line, top: AppState.library.keyAt(line * grid.columns)}
        }
        function onRefreshed() {
            var was = page.place
            var current = AppState.library.rowOf(was.current), top = AppState.library.rowOf(was.top)
            if (current >= 0) grid.currentIndex = current
            grid.forceLayout()
            var line = top >= 0 ? Math.floor(top / grid.columns) : was.line
            grid.contentY = Math.max(0, Math.min(grid.contentHeight - grid.height, was.y + (line - was.line) * grid.cellHeight))
        }
    }
    Keys.onPressed: (event) => {
        switch (Input.action(event)) {
        case "back": page.back(); break
        case "options": page.openFilter(""); break
        default: return
        }
        event.accepted = true
    }

    component RailRow: Rectangle {
        id: rail
        property string icon
        property string label
        property string note
        property bool current: false
        signal picked()
        signal heldDown()
        x: 12
        width: 208
        height: 52
        radius: 12
        color: current || finger.pressed ? Theme.surfaceRaised : "transparent"
        border.color: activeFocus && !Theme.finger ? Theme.focusRing : "transparent"
        border.width: 2
        Accessible.role: Accessible.Button
        Accessible.name: label + (note !== "" ? ", " + note : "")
        Accessible.onPressAction: picked()
        TouchIcon { x: 12; anchors.verticalCenter: parent.verticalCenter; name: rail.icon }
        Text {
            x: 48
            width: count.x - x - 8
            anchors.verticalCenter: parent.verticalCenter
            elide: Text.ElideRight
            text: rail.label
            color: Theme.text
            font.family: Theme.bodyFont
            font.pixelSize: 17
            textFormat: Text.PlainText
        }
        Text {
            id: count
            anchors.right: parent.right
            anchors.rightMargin: 12
            anchors.verticalCenter: parent.verticalCenter
            text: rail.note
            color: Theme.textMuted
            font.family: Theme.bodyFont
            font.pixelSize: 15
            textFormat: Text.PlainText
        }
        MouseArea { id: finger; anchors.fill: parent; onClicked: rail.picked(); onPressAndHold: rail.heldDown() }
    }

    Rectangle {
        id: side
        width: 232
        height: parent.height
        color: Theme.surface
        Text {
            id: logo
            x: 24; y: 22
            text: "EMUSTART"
            color: Theme.accentPixel
            font.family: Theme.displayFont
            font.pixelSize: 22
            textFormat: Text.PlainText
        }
        Flickable {
            anchors.top: logo.bottom
            anchors.topMargin: 14
            anchors.bottom: status.top
            anchors.bottomMargin: 8
            width: parent.width
            clip: true
            contentHeight: sections.height
            boundsBehavior: Flickable.StopAtBounds
            Column {
                id: sections
                width: parent.width
                Repeater {
                    model: AppState.navigation
                    RailRow {
                        required property int index
                        required property var model
                        objectName: "rail_" + model.label
                        visible: !model.child
                        label: model.label
                        note: "" + model.games
                        icon: page.icons[model.key] || page.icons[model.label] || "grid"
                        current: model.label === page.section
                        onPicked: page.choose(index)
                        onHeldDown: page.openPlatform(model.key, model.label)
                    }
                }
            }
        }
        // Brak serwera albo postęp zadania: nad stałymi przyciskami.
        Column {
            id: status
            anchors.bottom: fixed.top
            anchors.bottomMargin: 8
            x: 20
            width: parent.width - 40
            spacing: 8
            Text {
                objectName: "offlineNote"
                visible: AppState.phase === "offline"
                width: parent.width
                text: "Brak połączenia z serwerem. Widać tylko zainstalowane gry."
                wrapMode: Text.WordWrap
                color: Theme.text
                font.family: Theme.bodyFont
                font.pixelSize: 15
                textFormat: Text.PlainText
            }
            ActionButton {
                objectName: "connectNow"
                visible: AppState.phase === "offline"
                primary: false
                size: 15
                text: "Połącz teraz"
                onActivated: AppState.connectNow()
            }
            JobBar { objectName: "railJob"; width: parent.width; wrap: true; visible: AppState.jobActive || animating || AppState.jobMessage.length > 0 }
        }
        Column {
            id: fixed
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 10
            width: parent.width
            RailRow { objectName: "railQueue"; icon: "queue"; label: "Pobieranie"; note: AppState.queue.length > 0 ? "" + AppState.queue.length : ""; onPicked: page.queueRequested() }
            RailRow { objectName: "railTv"; icon: "tv"; label: "Widok TV"; onPicked: AppState.setSetting("look.touch_view", "tv") }
            RailRow { objectName: "railSettings"; icon: "settings"; label: "Ustawienia"; onPicked: page.settingsRequested() }
        }
    }

    Item {
        id: main
        anchors.left: side.right
        anchors.leftMargin: 20
        anchors.right: parent.right
        anchors.rightMargin: 20
        height: parent.height

        Rectangle {
            id: searchBox
            y: 14
            anchors.left: parent.left
            anchors.right: tools.left
            anchors.rightMargin: 8
            height: 48
            radius: 12
            color: Theme.surface
            border.color: search.activeFocus ? Theme.focusRing : Theme.surfaceRaised
            border.width: search.activeFocus ? 2 : 1
            TouchIcon { x: 14; anchors.verticalCenter: parent.verticalCenter; name: "search" }
            TextInput {
                id: search
                objectName: "searchField"
                anchors.fill: parent
                anchors.leftMargin: 50
                anchors.rightMargin: 48
                verticalAlignment: TextInput.AlignVCenter
                clip: true
                text: AppState.library.search
                inputMethodHints: Qt.ImhNoPredictiveText
                EnterKey.type: Qt.EnterKeySearch
                color: Theme.text
                font.family: Theme.bodyFont
                font.pixelSize: 18
                Accessible.role: Accessible.EditableText
                Accessible.name: "Szukaj gry"
                function apply() { typed.stop(); AppState.library.search = text }
                onTextEdited: typed.restart()
                onActiveFocusChanged: if (typed.running) apply()
                onAccepted: { apply(); grid.forceActiveFocus() }
                Timer { id: typed; interval: 200; onTriggered: search.apply() }
                Connections {
                    target: AppState.library
                    function onSearchChanged() { if (search.text !== AppState.library.search) search.text = AppState.library.search }
                }
                Keys.onPressed: (event) => {
                    if (event.key !== Qt.Key_Space && Input.action(event) === "back") { apply(); grid.forceActiveFocus(); event.accepted = true }
                }
            }
            Text {
                anchors.fill: search
                visible: search.text === "" && search.preeditText === ""
                verticalAlignment: Text.AlignVCenter
                text: "Szukaj gry"
                color: Theme.textMuted
                font: search.font
                textFormat: Text.PlainText
            }
            TouchBar.IconButton {
                objectName: "searchClear"
                visible: search.text !== ""
                anchors.right: parent.right
                color: "transparent"
                icon: "close"
                label: "Wyczyść wyszukiwanie"
                onPressed: { search.text = ""; search.apply() }
            }
        }
        ButtonRow {
            id: tools
            y: 14
            width: filters.width + sorting.width + spacing
            anchors.right: parent.right
            spacing: 8
            ActionButton {
                id: filters
                objectName: "filterButton"
                height: 48
                size: 16
                primary: AppState.library.activeFilters > 0
                quiet: !primary
                text: "Filtry" + (AppState.library.activeFilters > 0 ? " (" + AppState.library.activeFilters + ")" : "")
                onActivated: page.openFilter("")
            }
            ActionButton {
                id: sorting
                objectName: "sortButton"
                height: 48
                size: 16
                primary: false
                quiet: true
                text: page.sorts[AppState.settings.sort] || page.sorts.title
                onActivated: page.openFilter("sort")
            }
        }

        // Platformy otwartego działu.
        Flickable {
            id: platforms
            objectName: "platformChips"
            readonly property bool used: platformRow.width > 0
            anchors.top: searchBox.bottom
            anchors.topMargin: used ? 10 : 0
            width: parent.width
            height: used ? 48 : 0
            clip: true
            contentWidth: platformRow.width
            function reveal() {  // wybrana platforma widoczna, też po powrocie z gry
                var it = platformList.itemAt(AppState.navigation.position)
                if (it && it.visible) contentX = Math.max(0, Math.min(contentWidth - width, Math.max(it.x + it.width - width, Math.min(contentX, it.x))))
            }
            onContentWidthChanged: Qt.callLater(reveal)
            onWidthChanged: Qt.callLater(reveal)
            Connections { target: AppState.navigation; function onMoved() { Qt.callLater(platforms.reveal) } }
            boundsBehavior: Flickable.StopAtBounds
            Row {
                id: platformRow
                spacing: 8
                Repeater {
                    id: platformList
                    model: AppState.navigation
                    Rectangle {
                        id: chip
                        required property int index
                        required property var model
                        readonly property bool whole: model.key.startsWith("fam:") && model.label === page.section
                        readonly property bool current: index === AppState.navigation.position
                        objectName: "platform_" + model.key
                        visible: model.child || whole
                        width: chipLabel.implicitWidth + 32
                        height: 48
                        radius: 24
                        color: current ? Theme.secondary : chipArea.pressed ? Theme.surfaceRaised : Theme.surface
                        border.color: current ? Theme.accentPixel : Theme.surfaceRaised
                        Accessible.role: Accessible.Button
                        Accessible.name: chipLabel.text
                        Accessible.onPressAction: page.choose(index)
                        Text {
                            id: chipLabel
                            anchors.centerIn: parent
                            text: chip.whole ? "Wszystkie" : chip.model.label
                            color: Theme.text
                            font.family: Theme.bodyFont
                            font.pixelSize: 16
                            textFormat: Text.PlainText
                        }
                        MouseArea {
                            id: chipArea
                            anchors.fill: parent
                            onClicked: if (!platforms.moving && !platforms.dragging) page.choose(chip.index)
                            onPressAndHold: if (!platforms.moving && !platforms.dragging) page.openPlatform(chip.model.key, chip.model.label)
                        }
                    }
                }
            }
        }
        ViewChips {
            id: chips
            objectName: "viewChips"
            anchors.top: platforms.bottom
            anchors.topMargin: visible ? 10 : 0
            width: parent.width
            onRemoved: grid.forceActiveFocus()
        }
        Row {  // wnętrze serii albo kolekcji
            id: crumbs
            objectName: "crumbs"
            anchors.top: chips.bottom
            anchors.topMargin: visible ? 10 : 0
            visible: AppState.library.crumbs !== ""
            height: visible ? 48 : 0
            spacing: 12
            TouchBar.IconButton { objectName: "groupBack"; icon: "back"; label: "Wstecz"; onPressed: page.back() }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                width: Math.min(implicitWidth, main.width - 60)
                elide: Text.ElideRight
                text: AppState.library.crumbs
                color: Theme.accentPixel
                font.family: Theme.bodyFont
                font.pixelSize: 20
                textFormat: Text.PlainText
            }
        }

        EmptyLibrary { id: empty; z: 1; anchors.centerIn: grid; width: Math.min(grid.width - 32, 520); size: page.textSize }

        GridView {
            id: grid
            objectName: "tabletGrid"
            anchors.top: crumbs.bottom
            anchors.topMargin: 12
            anchors.bottom: parent.bottom
            width: parent.width
            clip: true
            readonly property int total: AppState.library.count
            readonly property bool wide: { page.revision; return total > 0 && AppState.library.get(0).wide === true }
            readonly property bool onlyWide: { page.revision; return wide && AppState.library.get(total - 1).wide === true }
            readonly property int columns: Math.max(1, Math.floor(width / (wide ? 270 : 140)))
            readonly property real coverHeight: wide && !onlyWide ? 200 : (cellWidth - 16) / 0.75
            cellWidth: Math.floor(width / columns)
            cellHeight: Math.round((onlyWide ? (cellWidth - 16) * 9 / 20 : coverHeight) + 62)
            model: AppState.library
            keyNavigationEnabled: false
            highlightFollowsCurrentItem: false
            cacheBuffer: cellHeight * 2
            boundsBehavior: Flickable.StopAtBounds

            delegate: Item {
                id: cell
                required property int index
                required property string title
                required property string system
                required property int year
                required property string cover
                required property string gameId
                required property bool group
                required property bool wide
                required property string logo
                required property string status
                required property string platformLogo
                width: grid.cellWidth
                height: grid.cellHeight
                opacity: touchArea.pressed ? 0.75 : 1
                CoverTile {
                    visible: !cell.wide
                    height: grid.coverHeight
                    width: height * 0.75
                    anchors.horizontalCenter: parent.horizontalCenter
                    title: cell.title
                    system: cell.system
                    platformLogo: cell.platformLogo
                    cover: cell.wide ? "" : cell.cover
                    gameId: cell.gameId
                    still: grid.moving || cell.y + cell.height <= grid.contentY || cell.y >= grid.contentY + grid.height
                    named: cell.group
                    badge: AppState.library.filter.startsWith("grp:")
                    mark: AppState.settings.show === "installed" ? "" : cell.status
                    focused: cell.GridView.isCurrentItem && grid.activeFocus && !Theme.finger
                }
                SeriesTile {
                    visible: cell.wide
                    x: 8
                    width: parent.width - 16
                    height: width * 9 / 20
                    title: cell.title
                    picture: cell.wide ? cell.cover : ""
                    logo: cell.wide ? cell.logo : ""
                    bare: AppState.settings.seriesDesktop === "logo"
                    focused: cell.GridView.isCurrentItem && grid.activeFocus && !Theme.finger
                }
                Column {
                    y: (cell.wide ? (cell.width - 16) * 9 / 20 : grid.coverHeight) + 6
                    x: 8
                    width: parent.width - 16
                    Text {
                        width: parent.width
                        elide: Text.ElideRight
                        text: cell.title
                        color: Theme.text
                        font.family: Theme.bodyFont
                        font.pixelSize: 16
                        textFormat: Text.PlainText
                    }
                    Text {
                        width: parent.width
                        elide: Text.ElideRight
                        text: cell.system + (cell.year > 0 ? " · " + cell.year : "")
                        color: Theme.textMuted
                        font.family: Theme.bodyFont
                        font.pixelSize: 14
                        textFormat: Text.PlainText
                    }
                }
                MouseArea {
                    id: touchArea
                    anchors.fill: parent
                    onClicked: if (!grid.moving && !grid.dragging) { grid.currentIndex = cell.index; grid.forceActiveFocus(); page.open(cell.index) }
                    onPressAndHold: if (!grid.moving && !grid.dragging && !cell.group && !cell.wide) { grid.currentIndex = cell.index; page.held = AppState.library.get(cell.index) }
                }
            }
            Keys.onPressed: (event) => {  // pad podłączony do tabletu
                switch (Input.action(event)) {
                case "left": moveCurrentIndexLeft(); break
                case "right": moveCurrentIndexRight(); break
                case "up": moveCurrentIndexUp(); break
                case "down": moveCurrentIndexDown(); break
                case "accept": if (count === 0) empty.act(); else page.open(currentIndex); break
                case "prev": page.step(-1); break
                case "next": page.step(1); break
                default: return
                }
                positionViewAtIndex(Math.max(0, currentIndex), GridView.Contain)
                event.accepted = true
            }
        }
    }
    function step(by) {  // LB/RB: sąsiedni dział albo platforma
        var row = AppState.navigation.position + by
        if (row >= 0 && row < AppState.navigation.count) page.choose(row)
    }

    Loader {
        anchors.fill: parent
        z: 5
        active: page.filterOpen
        focus: active
        sourceComponent: LibraryFilter {
            size: page.textSize
            Component.onCompleted: if (page.filterFacet !== "") enter(page.filterFacet)
            onDismissed: page.filterOpen = false
        }
        onLoaded: item.forceActiveFocus()
        onActiveChanged: if (!active) grid.forceActiveFocus()
    }
    Loader {
        anchors.fill: parent
        z: 5
        active: page.platformKey !== ""
        sourceComponent: PlatformMenu {
            size: page.textSize
            platform: page.platformKey
            label: page.platformLabel
            onClosed: page.platformKey = ""
        }
        onLoaded: item.forceActiveFocus()
        onActiveChanged: if (!active) grid.forceActiveFocus()
    }
    Loader {
        anchors.fill: parent
        z: 5
        active: page.held !== null
        sourceComponent: MoreMenu {
            objectName: "heldMenu"
            readonly property bool favorite: AppState.library.collectionChoices(page.held.gameId).some(function (c) { return c.on && c.key.toLowerCase() === "ulubione" })
            centered: true
            size: page.textSize
            title: page.held.title.toUpperCase()
            items: [{key: "open", label: "Otwórz stronę gry"}, {key: "favorite", label: favorite ? "Usuń z ulubionych" : "Dodaj do ulubionych"},
                    {key: "collections", label: "Kolekcje"}, {key: "series", label: "Seria"}, {key: "art", label: "Grafiki"}]
            onChosen: (key) => {
                var game = page.held
                var on = !favorite
                page.held = null
                if (key === "favorite") AppState.setCollection(game.gameId, "Ulubione", on)
                else page.opened(game, key === "open" ? "" : key)
            }
            onClosed: page.held = null
        }
        onLoaded: item.forceActiveFocus()
        onActiveChanged: if (!active) grid.forceActiveFocus()
    }
}
