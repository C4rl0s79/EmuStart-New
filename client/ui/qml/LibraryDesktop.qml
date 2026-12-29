import QtQuick

// Biblioteka na pulpicie (decyzja 2026-12-02): panel boczny źródeł i systemów, wyszukiwanie, wirtualizowana siatka,
// pasek zadań na dole. Klawiatura: strzałki między strefami, Enter otwiera szczegóły.
FocusScope {
    id: page

    property string restoreKey  // zaznaczenie z poprzedniego pobytu (`library.keyAt`)
    property bool ready: false
    property int revision: 0  // nowa lista o tej samej liczbie pozycji
    readonly property string currentKey: { page.revision; AppState.library.count; return AppState.library.keyAt(grid.currentIndex) }
    Connections {
        target: AppState.library
        function onModelReset() { ++page.revision }
        // Lista zmieniona w tle (8-25): to samo miejsce i ta sama zaznaczona gra.
        function onModelAboutToBeReset() {
            var y = gridWheel.animating ? gridWheel.destY : grid.contentY
            var line = Math.max(0, Math.floor(y / grid.cellHeight))
            page.place = {current: AppState.library.keyAt(grid.currentIndex), y: y, line: line,
                          top: AppState.library.keyAt(line * grid.columns)}
        }
        function onRefreshed() {
            var was = page.place
            var current = AppState.library.rowOf(was.current)
            if (current >= 0) grid.currentIndex = current
            var top = AppState.library.rowOf(was.top)
            var line = top >= 0 ? Math.floor(top / grid.columns) : was.line
            grid.forceLayout()
            gridWheel.stop()
            grid.contentY = Math.max(0, Math.min(grid.contentHeight - grid.height, was.y + (line - was.line) * grid.cellHeight))
        }
    }
    signal opened(var game)
    signal settingsRequested(string section)
    property string filterFacet: ""  // filtr otwarty od razu

    readonly property alias grid: grid
    readonly property alias sidebar: sidebar
    readonly property alias searchField: search
    property bool filterOpen: false
    property bool queueOpen: false
    property var place: null  // miejsce na liście sprzed przeładowania

    function show(row) {
        grid.currentIndex = row
        grid.positionViewAtIndex(row, GridView.Contain)
    }
    function leaveGroup() {
        var row = AppState.library.leave()
        if (row >= 0) page.show(row)
        return row >= 0
    }
    function open(row) {
        if (AppState.library.enter(row))  // seria albo kolekcja
            page.show(0)
        else if (row >= 0 && row < AppState.library.count)
            page.opened(AppState.library.get(row))
    }

    function choose(row) {
        AppState.navigation.choose(row)
        page.show(0)
    }
    Connections {
        target: AppState.navigation
        function onMoved() { sidebar.currentIndex = AppState.navigation.position }
    }

    Component.onCompleted: {
        sidebar.currentIndex = AppState.navigation.position
        search.text = AppState.library.search
        var row = AppState.library.rowOf(restoreKey)
        if (row >= 0)
            page.show(row)  // 5c-36: przywrócona gra widoczna
        ready = true
        grid.forceActiveFocus()
    }

    Rectangle {
        id: side
        width: 260
        anchors.top: parent.top
        anchors.bottom: jobs.top
        color: Theme.surface

        Text {
            id: logo
            x: 24; y: 20
            text: "EMUSTART"
            color: Theme.accentPixel
            font.family: Theme.displayFont
            font.pixelSize: 28
            textFormat: Text.PlainText
        }

        Text {
            id: settingsLink
            objectName: "settingsLink"
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 16
            x: 24
            text: "Ustawienia  (F10)"
            color: Theme.textMuted
            font.family: Theme.bodyFont
            font.pixelSize: 16
            textFormat: Text.PlainText
            MouseArea {
                anchors.fill: parent
                enabled: !AppState.tv
                onClicked: page.settingsRequested("")
            }
        }

        Text {
            id: queueLink
            objectName: "queueLink"
            anchors.bottom: settingsLink.top
            anchors.bottomMargin: 12
            x: 24
            text: "Kolejka pobierania" + (AppState.queue.length > 0 ? "  (" + AppState.queue.length + ")" : "")
            color: AppState.queue.length > 0 ? Theme.text : Theme.textMuted
            font.family: Theme.bodyFont
            font.pixelSize: 16
            textFormat: Text.PlainText
            MouseArea {
                anchors.fill: parent
                enabled: !AppState.tv
                onClicked: page.queueOpen = true
            }
        }

        Text {
            id: offlineNote
            objectName: "offlineNote"
            anchors.bottom: connectNow.top
            anchors.bottomMargin: visible ? 12 : 0
            x: 24
            width: parent.width - 48
            height: visible ? implicitHeight : 0
            visible: AppState.phase === "offline"
            text: "Brak połączenia z serwerem. Widać tylko zainstalowane gry." + (AppState.notice.length > 0 ? " " + AppState.notice : "")
            wrapMode: Text.WordWrap
            color: Theme.text
            font.family: Theme.bodyFont
            font.pixelSize: 16
            textFormat: Text.PlainText
        }

        ActionButton {
            id: connectNow
            objectName: "connectNow"
            anchors.bottom: queueLink.top
            anchors.bottomMargin: visible ? 16 : 0
            x: 24
            height: visible ? implicitHeight : 0
            visible: AppState.phase === "offline"
            primary: false
            size: 15
            text: "Połącz teraz"
            onActivated: AppState.connectNow()
        }

        ListView {
            id: sidebar
            anchors.top: logo.bottom
            anchors.topMargin: 20
            anchors.bottom: offlineNote.top
            anchors.bottomMargin: 16
            width: parent.width
            clip: true
            model: AppState.navigation
            keyNavigationEnabled: false
            boundsBehavior: Flickable.StopAtBounds
            highlightFollowsCurrentItem: false
            SmoothWheel { id: sideWheel; target: sidebar }
            onCurrentIndexChanged: sideWheel.follow()

            delegate: Rectangle {
                required property int index
                required property string label
                required property int games
                required property bool child
                width: ListView.view.width
                height: 44
                color: ListView.isCurrentItem ? Theme.secondary : "transparent"
                border.color: ListView.isCurrentItem && sidebar.activeFocus ? Theme.focusRing : "transparent"
                border.width: 2
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    x: child ? 44 : 24
                    width: parent.width - x - 76
                    elide: Text.ElideRight
                    text: label
                    color: Theme.text
                    font.family: Theme.bodyFont
                    font.pixelSize: child ? 16 : 17
                    textFormat: Text.PlainText
                }
                Text {
                    textFormat: Text.PlainText
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.right: parent.right
                    anchors.rightMargin: 20
                    text: games
                    color: parent.ListView.isCurrentItem ? Theme.text : Theme.textMuted
                    font.family: Theme.bodyFont
                    font.pixelSize: 15
                }
                MouseArea {
                    anchors.fill: parent
                    enabled: !AppState.tv
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    onClicked: (mouse) => {
                        if (mouse.button === Qt.RightButton) { page.openPlatform(index); return }
                        sidebar.forceActiveFocus()
                        page.choose(index)
                    }
                }
            }

            Keys.onPressed: (event) => {
                switch (Input.action(event)) {
                case "up": decrementCurrentIndex(); break
                case "down": incrementCurrentIndex(); break
                case "accept": page.choose(currentIndex); break
                case "right": page.choose(currentIndex); grid.forceActiveFocus(); break
                case "options": page.openPlatform(currentIndex); break
                default: return
                }
                event.accepted = true
            }
        }
    }
    // Prawy przycisk albo F2 na platformie (8-31); klucz zapamiętany, bo lista może się w tym czasie zmienić.
    property string platformKey: ""
    property string platformLabel: ""
    function openPlatform(row) {
        var key = AppState.navigation.keyAt(row)
        if (!key.startsWith("sys:") && !key.startsWith("src:") && !key.startsWith("fav:")) return
        platformLabel = AppState.navigation.labelAt(row)
        platformKey = key
    }
    Loader {
        anchors.fill: parent
        z: 100
        active: page.platformKey !== ""
        sourceComponent: PlatformMenu {
            size: 18
            platform: page.platformKey
            label: page.platformLabel
            onClosed: page.platformKey = ""
        }
        onLoaded: item.forceActiveFocus()
        onActiveChanged: if (!active) sidebar.forceActiveFocus()
    }

    Rectangle {
        id: searchBox
        anchors.left: side.right
        anchors.right: showButton.left
        anchors.top: parent.top
        anchors.margins: 16
        height: 48
        radius: 8
        color: Theme.surface
        border.color: search.activeFocus ? Theme.focusRing : Theme.surfaceRaised
        border.width: 2

        TextInput {
            id: search
            objectName: "searchField"
            activeFocusOnTab: true
            anchors.fill: parent
            anchors.leftMargin: 16
            anchors.rightMargin: 48
            verticalAlignment: TextInput.AlignVCenter
            color: Theme.text
            font.family: Theme.bodyFont
            font.pixelSize: 18
            selectByMouse: !AppState.tv
            Component.onCompleted: text = AppState.library.search  // wpisane w TV
            function apply() { typed.stop(); AppState.library.search = text }
            onTextChanged: activeFocus ? typed.restart() : apply()
            onActiveFocusChanged: if (typed.running) apply()  // wyjście z pola nie gubi wpisanego tekstu
            Timer { id: typed; interval: 200; onTriggered: search.apply() }  // nie po każdej literze (8-110)
            Connections {  // „Resetuj widok”
                target: AppState.library
                function onSearchChanged() { if (search.text !== AppState.library.search) search.text = AppState.library.search }
            }
            Keys.onPressed: (event) => {
                if (event.key === Qt.Key_Space) return  // tu spacja pisze, a nie zatwierdza
                var a = Input.action(event)
                if (a === "right" && cursorPosition === text.length) {
                    showButton.forceActiveFocus()
                    event.accepted = true
                } else if (a === "down" || a === "accept" || (a === "back" && text.length === 0)) {
                    apply()
                    grid.forceActiveFocus()
                    event.accepted = true
                }
            }
        }
        Text {
            objectName: "searchClear"
            anchors.right: parent.right
            width: 48
            height: parent.height
            visible: search.text.length > 0
            text: "✕"
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            color: Theme.text
            font.family: Theme.bodyFont
            font.pixelSize: 18
            textFormat: Text.PlainText
            Accessible.role: Accessible.Button
            Accessible.name: "Wyczyść wyszukiwanie"
            MouseArea { anchors.fill: parent; enabled: !AppState.tv; onClicked: { search.text = ""; search.forceActiveFocus() } }
        }
        Text {
            anchors.verticalCenter: parent.verticalCenter
            x: 16
            visible: search.text.length === 0
            text: "Szukaj gry…"
            color: Theme.textMuted
            font.family: Theme.bodyFont
            font.pixelSize: 18
        }
    }

    // Filtr zainstalowanych (6b-18): zapamiętany w ustawieniach, wspólny z widokiem TV.
    ActionButton {
        id: showButton
        objectName: "showFilter"
        readonly property var modes: [["all", "WSZYSTKIE"], ["installed", "ZAINSTALOWANE"], ["missing", "NIEZAINSTALOWANE"], ["played", "GRANE"], ["unplayed", "NIEGRANE"]]
        readonly property int mode: Math.max(0, modes.findIndex(function (m) { return m[0] === AppState.settings.show }))
        anchors.right: filterButton.left
        anchors.rightMargin: 8
        anchors.verticalCenter: searchBox.verticalCenter
        text: "POKAŻ: " + modes[mode][1]
        primary: mode > 0
        size: 16
        onActivated: { page.filterFacet = "show"; page.filterOpen = true }
        Keys.onLeftPressed: search.forceActiveFocus()
        Keys.onRightPressed: filterButton.forceActiveFocus()
        Keys.onDownPressed: grid.forceActiveFocus()
    }
    ActionButton {
        id: filterButton
        objectName: "filterButton"
        anchors.right: parent.right
        anchors.rightMargin: 16
        anchors.verticalCenter: searchBox.verticalCenter
        text: "FILTRY" + (AppState.library.activeFilters > 0 ? " (" + AppState.library.activeFilters + ")" : "")
        primary: AppState.library.activeFilters > 0
        size: 16
        onActivated: { page.filterFacet = ""; page.filterOpen = true }
        Keys.onLeftPressed: showButton.forceActiveFocus()
        Keys.onDownPressed: grid.forceActiveFocus()
    }

    EmptyLibrary {
        id: empty
        visible: AppState.library.count === 0
        objectName: "emptyLibrary"
        z: 1
        anchors.centerIn: grid
        width: Math.min(grid.width - 32, 560)
    }
    ViewChips {
        id: chips
        objectName: "viewChips"
        anchors.left: searchBox.left
        anchors.top: searchBox.bottom
        anchors.topMargin: visible ? 12 : 0
        width: filterButton.x + filterButton.width - searchBox.x
        onRemoved: grid.forceActiveFocus()
    }

    // Oglądane miejsce; w serii albo kolekcji kliknięcie albo Esc = poziom wyżej.
    Text {
        id: crumbs
        objectName: "crumbs"
        anchors.left: searchBox.left
        anchors.right: filterButton.right
        anchors.top: chips.bottom
        anchors.topMargin: 12
        readonly property bool inside: AppState.library.crumbs !== ""
        text: (inside ? "‹  " : "") + AppState.navigation.place + (inside ? " › " + AppState.library.crumbs : "")
        elide: Text.ElideLeft
        color: Theme.accentPixel
        font.family: Theme.bodyFont
        font.pixelSize: 18
        textFormat: Text.PlainText
        MouseArea { anchors.fill: parent; enabled: crumbs.inside && !AppState.tv; onClicked: { page.leaveGroup(); grid.forceActiveFocus() } }
    }

    GridView {
        id: grid
        anchors.left: side.right
        anchors.right: parent.right
        anchors.top: crumbs.bottom
        anchors.bottom: jobs.top
        anchors.margins: 16
        clip: true
        // Kafelki serii (8-6) są szerokie; obok gier w jednej serii komórka mieści jedno i drugie.
        property int revision: 0
        Connections { target: AppState.library; function onModelReset() { ++grid.revision } }
        readonly property int total: AppState.library.count
        readonly property bool wide: { grid.revision; return total > 0 && AppState.library.get(0).wide === true }
        readonly property bool onlyWide: { grid.revision; return wide && AppState.library.get(total - 1).wide === true }
        // Kolumny dzielą całą szerokość (8-28), więc kafelki rosną zamiast zostawiać pusty pas po prawej.
        readonly property int baseWidth: wide ? 368 : 184
        readonly property int columns: Math.max(1, Math.floor(width / baseWidth))
        readonly property real coverHeight: 240 * cellWidth / baseWidth
        cellWidth: Math.max(baseWidth, Math.floor(width / columns))
        cellHeight: Math.round(onlyWide ? (cellWidth - 24) * 9 / 20 + 55 : coverHeight + 24 + 46)  // 46 = tytuł gry w dwóch liniach
        model: AppState.library
        keyNavigationEnabled: false
        highlightFollowsCurrentItem: false
        cacheBuffer: cellHeight * 2
        boundsBehavior: Flickable.StopAtBounds
        SmoothWheel { id: gridWheel; target: grid }
        onCurrentIndexChanged: gridWheel.follow()

        delegate: Item {
            required property int index
            required property string title
            required property string system
            required property string cover
            required property string gameId
            required property bool group
            required property bool wide
            required property string logo
            required property string status
            required property string platformLogo
            width: GridView.view.cellWidth
            height: GridView.view.cellHeight
            CoverTile {
                visible: !parent.wide
                y: 12
                height: parent.height - 24 - 46
                width: height * 2 / 3
                anchors.horizontalCenter: parent.horizontalCenter
                title: parent.title
                system: parent.system
                platformLogo: parent.platformLogo
                cover: parent.wide ? "" : parent.cover
                gameId: parent.gameId
                still: grid.moving || parent.y + parent.height <= grid.contentY || parent.y >= grid.contentY + grid.height
                textSize: 17
                named: parent.group
                badge: AppState.library.filter.startsWith("grp:")
                mark: AppState.settings.show === "installed" ? "" : parent.status
                focused: parent.GridView.isCurrentItem && grid.activeFocus
            }
            TextMetrics {  // skrót w środku: na końcu tytułu jest nazwa wydania
                id: shortTitle
                font: gameCaption.font
                text: gameCaption.visible ? title : ""
                elide: Text.ElideMiddle
                elideWidth: gameCaption.width * 1.75  // dwie linie, z zapasem na zawijanie całych słów
            }
            Text {
                id: gameCaption
                objectName: "gameCaption"
                visible: !parent.wide && !parent.group
                anchors.bottom: parent.bottom
                anchors.bottomMargin: 4
                x: 8
                width: parent.width - 16
                height: 44
                text: shortTitle.elidedText
                wrapMode: Text.Wrap
                maximumLineCount: 2
                elide: Text.ElideRight
                horizontalAlignment: Text.AlignHCenter
                color: parent.GridView.isCurrentItem ? Theme.text : Theme.textMuted
                font.family: Theme.bodyFont
                font.pixelSize: 15
                textFormat: Text.PlainText
            }
            SeriesTile {
                visible: parent.wide
                x: 12
                y: parent.height - height - 40
                width: parent.width - 24
                height: width * 9 / 20
                title: parent.title
                picture: parent.wide ? parent.cover : ""
                logo: parent.wide ? parent.logo : ""
                bare: AppState.settings.seriesDesktop === "logo"
                focused: parent.GridView.isCurrentItem && grid.activeFocus
            }
            Text {
                objectName: "seriesCaption"
                visible: parent.wide
                anchors.bottom: parent.bottom
                anchors.bottomMargin: 10
                x: 12
                width: parent.width - 24
                text: parent.title + "  ·  " + parent.system
                color: Theme.textMuted
                font.family: Theme.bodyFont
                font.pixelSize: 16
                elide: Text.ElideRight
                horizontalAlignment: Text.AlignHCenter
                textFormat: Text.PlainText
            }
            MouseArea {
                anchors.fill: parent
                enabled: !AppState.tv
                onClicked: { grid.currentIndex = index; grid.forceActiveFocus(); page.open(index) }
            }
        }

        Keys.onPressed: (event) => {
            switch (Input.action(event)) {
            case "left":
                if (currentIndex % columns === 0) sidebar.forceActiveFocus()
                else moveCurrentIndexLeft()
                break
            case "right": moveCurrentIndexRight(); break
            case "up":
                if (currentIndex < columns) search.forceActiveFocus()
                else moveCurrentIndexUp()
                break
            case "down": moveCurrentIndexDown(); break
            case "accept": if (AppState.library.count === 0) empty.act(); else page.open(currentIndex); break
            case "zoomOut": page.show(AppState.library.jump(currentIndex, false)); break
            case "zoomIn": page.show(AppState.library.jump(currentIndex, true)); break
            case "back": if (!page.leaveGroup()) sidebar.forceActiveFocus(); break
            default: return
            }
            event.accepted = true
        }
    }

    Rectangle {
        id: jobs
        z: 3
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 48
        color: Theme.surface
        border.color: Theme.surfaceRaised
        JobBar {
            anchors.verticalCenter: parent.verticalCenter
            x: 24
            width: parent.width - 48
        }
    }

    Loader {
        anchors.fill: parent
        z: 5
        active: page.filterOpen
        focus: active
        sourceComponent: LibraryFilter {
            size: 22
            Component.onCompleted: if (page.filterFacet !== "") enter(page.filterFacet)
            onDismissed: page.filterOpen = false
        }
        onLoaded: item.forceActiveFocus()
        onActiveChanged: if (!active) filterButton.forceActiveFocus()
    }

    Loader {
        anchors.fill: parent
        z: 5
        active: page.queueOpen
        focus: active
        sourceComponent: QueueMenu {
            size: 18
            onDismissed: page.queueOpen = false
        }
        onLoaded: item.forceActiveFocus()
        onActiveChanged: if (!active) filterButton.forceActiveFocus()
    }
}
