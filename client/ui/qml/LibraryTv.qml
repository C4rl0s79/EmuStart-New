import QtQuick

// Biblioteka w TV (decyzja 2026-12-02): Cover Flow, systemy przełączane LB/RB, sterowanie tylko padem. Rozmiary
// z wysokości ekranu (u = 1 przy 1080p, bez górnego limitu na 4K), marginesy 5% na overscan. Animacje tylko
// transformacji i przezroczystości.
FocusScope {
    id: page

    property string restoreKey  // zaznaczenie z poprzedniego pobytu (`library.keyAt`)
    property bool ready: false
    signal platformsRequested()
    signal opened(var game)
    signal settingsRequested(string section)

    readonly property real u: Theme.tvScale(width, height)
    readonly property real bodySize: Theme.tvText * u
    readonly property alias flow: flow
    property int systemIndex: 0
    property bool filterOpen: false
    property bool searchOpen: false  // lupa na pasku: od razu klawiatura
    readonly property bool touch: AppState.touch  // telefon i tablet: pasek u góry, płaskie okładki, litery pod palcem
    readonly property bool strip: touch && !AppState.padActive
    property string place: ""  // zaznaczona gra sprzed przeładowania listy
    property string filterFrom: ""  // zaznaczenie sprzed otwarcia filtrów

    function open() {
        if (AppState.library.enter(flow.currentIndex))  // seria albo kolekcja
            page.jumpTo(0)
        else if (flow.currentIndex >= 0 && AppState.library.count > 0)
            page.opened(AppState.library.get(flow.currentIndex))
    }
    // Skok bez animacji (5c-36): przy przywróceniu gry i zmianie systemu karuzela nie przejeżdża przez listę.
    function jumpTo(row) {
        var d = flow.highlightMoveDuration
        flow.highlightMoveDuration = 0
        flow.currentIndex = row
        flow.highlightMoveDuration = d
        settle.stop()  // skok to nie przewijanie: tło i logo tej gry od razu, bez migania pierwszą z listy
        settled = current
    }
    function keepSelection() {  // jak w SmoothWheel (8-4)
        if (flow.count > 0 && flow.currentIndex >= flow.count) page.jumpTo(0)
    }
    function selectSystem(i) {
        if (i < 0 || i >= AppState.navigation.count)
            return
        systemIndex = i
        AppState.navigation.choose(i)
        page.jumpTo(0)
    }

    // Jak na pulpicie: nowa lista źródeł, zaznaczenie idzie za filtrem albo wraca do „Wszystkie”.
    Connections {
        target: AppState.navigation
        function onMoved() { page.systemIndex = AppState.navigation.position }
    }

    // Klawisze na poziomie strony: fokus bywa na delegacie karuzeli, a zdarzenie i tak dochodzi tutaj.
    Keys.onPressed: (event) => {
        switch (Input.action(event)) {
        // Karuzela zawija się (widać koniec listy po lewej stronie początku), więc nawigacja też.
        case "left": flow.decrementCurrentIndex(); break
        case "right": flow.incrementCurrentIndex(); break
        case "accept": if (AppState.library.count === 0) empty.act(); else page.open(); break
        case "back":
            var row = AppState.library.leave()
            if (row >= 0) page.jumpTo(row)
            else page.platformsRequested()
            break
        case "options": filterFrom = currentKey; page.filterOpen = true; break
        case "prev": page.selectSystem(page.systemIndex - 1); break
        case "next": page.selectSystem(page.systemIndex + 1); break
        case "zoomOut": page.jumpTo(AppState.library.jump(flow.currentIndex, false)); break
        case "zoomIn": page.jumpTo(AppState.library.jump(flow.currentIndex, true)); break
        default: return
        }
        event.accepted = true
    }

    Component.onCompleted: {
        systemIndex = AppState.navigation.position
        var row = AppState.library.rowOf(restoreKey)
        if (row >= 0)
            page.jumpTo(row)
        regroup()
        ready = true
        flow.forceActiveFocus()
    }

    // Bieżąca gra (wiersz chwilowo pusty przy zmianie filtra = null).
    property var groups: []
    function regroup() { groups = strip ? AppState.library.groups() : [] }
    onStripChanged: regroup()
    property int revision: 0  // nowa lista o tej samej liczbie pozycji: indeks i `count` się nie zmieniają
    Connections {
        target: AppState.library
        function onModelReset() { ++page.revision; page.regroup() }
        function onDataChanged() { ++page.revision }
        // Lista zmieniona w tle (8-25): zaznaczona zostaje ta sama gra.
        function onModelAboutToBeReset() { page.place = AppState.library.keyAt(flow.currentIndex) }
        function onRefreshed() {
            var row = AppState.library.rowOf(page.place)
            if (row >= 0 && row !== flow.currentIndex) page.jumpTo(row)
        }
    }
    readonly property string currentKey: { page.revision; AppState.library.count; return AppState.library.keyAt(flow.currentIndex) }
    readonly property var current: {
        page.revision
        var g = AppState.library.count > 0 ? AppState.library.get(flow.currentIndex) : null
        return g && g.title !== undefined ? g : null
    }
    // Wiersz z kafelkami serii (8-6): odstępy jak na liście platform.
    readonly property bool wide: { page.revision; return AppState.library.count > 0 && AppState.library.get(0).wide === true }
    // Gra tła i logo: przy przewijaniu dopiero po 350 ms bez ruchu (6b-18), pojedynczy krok od razu.
    property var settled: null
    readonly property bool scrolling: settle.running
    onCurrentChanged: {
        if (!settle.running)
            settled = current
        settle.restart()
    }
    // Tablet: dwie linie opisu pod tytułem. Dane daje to samo zapytanie, co strona gry.
    readonly property bool described: touch && Math.min(width, height) >= 600 && !wide
    readonly property string about: described && settled && AppState.game.gameId === settled.gameId && AppState.game.description ? AppState.game.description.replace(/\s+/g, " ") : ""
    onSettledChanged: if (described) ask.restart()
    Timer { id: ask; interval: 400; onTriggered: if (page.settled && !page.settled.group && AppState.game.gameId !== page.settled.gameId
                                                      && (AppState.phase === "ready" || page.settled.status === "ready")) AppState.openGame(page.settled.gameId) }
    Timer { id: settle; interval: 350; onTriggered: page.settled = page.current }
    readonly property string heroUrl: settled && settled.hero ? settled.hero : ""

    // Tło hero (5c-19): grafika tła bieżącej gry, poprzednia zostaje pod spodem, nowa pojawia się po wczytaniu.
    onHeroUrlChanged: {
        heroPrev.source = heroCur.status === Image.Ready ? heroCur.source : heroPrev.source
        heroCur.opacity = 0
        heroCur.source = heroUrl
    }
    Backdrop {  // gra bez własnego tła albo z plikiem, którego nie da się wczytać
        anchors.fill: parent
        visible: !heroCur.ready && (page.heroUrl === "" || heroCur.status === Image.Error)
    }
    HeroImage {
        id: heroPrev
        anchors.fill: parent
        visible: page.heroUrl !== "" || heroCur.ready
        opacity: 1 - heroCur.opacity  // wyższe poprzednie tło nie wystaje spod nowego
    }
    HeroImage {
        id: heroCur
        objectName: "hero"
        anchors.fill: parent
        gameId: page.settled && !page.settled.group ? page.settled.gameId : ""
        title: page.settled ? page.settled.title : ""
        year: page.settled && page.settled.year ? page.settled.year : 0
        still: page.scrolling
        opacity: 0
        onStatusChanged: if (status === Image.Ready) heroFade.restart()
        onReadyChanged: if (ready) heroFade.restart()
        NumberAnimation on opacity { id: heroFade; running: false; to: 1; duration: 250 }
    }
    // Tylko pod tytułem i podpowiedziami: wysokie tło (16:9) sięga aż tam, zwykłe hero kończy się wyżej (7-33).
    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: parent.height * 0.24
        gradient: Gradient {
            GradientStop { position: 0.0; color: Qt.rgba(Theme.background.r, Theme.background.g, Theme.background.b, 0) }
            GradientStop { position: 0.4; color: Theme.background }
        }
    }

    Item {
        id: safe
        anchors.fill: parent
        anchors.leftMargin: parent.width * 0.05
        anchors.rightMargin: parent.width * 0.05
        anchors.topMargin: page.touch ? 0 : parent.height * 0.05
        anchors.bottomMargin: page.touch ? 6 : parent.height * 0.05

        Image {
            id: logo
            objectName: "gameLogo"
            anchors.left: parent.left
            anchors.top: parent.top
            // Rozmiar do wyboru w Ustawieniach (tymczasowo, 5c-21): małe / średnie / duże.
            readonly property real factor: AppState.settings.logoSize === "small" ? 0.8
                                           : AppState.settings.logoSize === "large" ? 1.5 : 1.15
            width: parent.width * 0.26 * factor
            height: parent.height * 0.2 * factor
            source: page.settled && !page.settled.group && page.settled.logo ? page.settled.logo : ""  // logo serii jest na kafelku
            visible: status === Image.Ready && !page.touch
            fillMode: Image.PreserveAspectFit
            horizontalAlignment: Image.AlignLeft
            verticalAlignment: Image.AlignTop
            asynchronous: true
            sourceSize.width: Math.ceil(width)
            sourceSize.height: Math.ceil(height)
        }

        Text {
            objectName: "offlineNote"
            style: Text.Outline
            styleColor: Theme.background
            anchors.top: parent.top
            anchors.topMargin: page.touch ? bar.height : 0
            anchors.horizontalCenter: parent.horizontalCenter
            width: Math.min(implicitWidth, parent.width)
            wrapMode: Text.WordWrap
            horizontalAlignment: Text.AlignHCenter
            z: 200
            visible: AppState.phase === "offline"
            text: "Brak połączenia z serwerem. Widać tylko zainstalowane gry." + (AppState.notice.length > 0 ? " " + AppState.notice : "")
            color: Theme.text
            font.family: Theme.bodyFont
            font.pixelSize: page.bodySize
            textFormat: Text.PlainText
        }

        PathView {
            id: flow
            onCountChanged: Qt.callLater(page.keepSelection)
            // Cover flow nisko, tuż nad tytułem i podpowiedziami (5c-19); góra ekranu dla tła i logo.
            anchors.bottom: info.top
            anchors.bottomMargin: 8 * page.u
            anchors.horizontalCenter: parent.horizontalCenter
            width: page.touch ? page.width : parent.width
            height: page.touch ? Math.max(80, info.y - bar.height - anchors.bottomMargin) : parent.height * 0.56
            model: AppState.library
            // Dotyk: tyle okładek, żeby rząd sięgał poza oba brzegi.
            readonly property real tile: coverHeight * (page.wide ? 20 / 9 : 0.75)
            readonly property real coverHeight: page.touch ? Math.min(height * 0.92, width * (page.wide ? 0.32 : 0.86))
                                                           : height * (page.wide ? 0.62 : 0.68)
            pathItemCount: page.touch ? 2 * Math.ceil(width / 2 / (tile * 0.83 + 12)) + 3 : page.wide ? 5 : 7
            preferredHighlightBegin: 0.5
            preferredHighlightEnd: 0.5
            highlightRangeMode: PathView.StrictlyEnforceRange
            highlightMoveDuration: 180
            interactive: AppState.pointer
            dragMargin: height  // przesuwanie działa też w przerwach między okładkami

            path: page.touch ? flat : deep
            FlatPath { id: flat; w: flow.width; h: flow.height; item: flow.tile; space: 12 + flow.tile * 0.03; count: Math.max(3, Math.min(flow.pathItemCount, flow.count)) }
            FlowPath {
                id: deep
                w: flow.width; h: flow.height
                gap: page.wide ? 0.31 : 0.08
                before: page.wide ? 0.3 : 0.42
                side: page.wide ? 0.45 : 0.85
                far: page.wide ? 0.3 : 0.6
            }

            delegate: FlowSlot {
                id: slot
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
                flat: page.touch
                height: page.touch ? coverHeight : flow.height
                coverHeight: flow.coverHeight
                width: coverHeight * (wide ? 20 / 9 : 0.75)
                moving: flow.moving
                mirrored: cover !== "" && !page.touch
                gap: 6 * page.u
                // Każda widoczna okładka otwiera się od pierwszego dotknięcia, ale nigdy podczas przewijania.
                TapHandler {
                    enabled: AppState.pointer
                    gesturePolicy: TapHandler.DragThreshold
                    onTapped: (point) => {
                        if (!flow.moving && !flow.dragging &&
                            Math.abs(point.position.x - point.pressPosition.x) < 12 &&
                            Math.abs(point.position.y - point.pressPosition.y) < 12) {
                            flow.forceActiveFocus(); page.jumpTo(slot.index); page.open()
                        }
                    }
                }
                SeriesTile {
                    visible: slot.wide
                    anchors.fill: parent
                    title: slot.title
                    picture: slot.wide ? slot.cover : ""
                    logo: slot.wide ? slot.logo : ""
                    bare: AppState.settings.seriesTv === "logo"
                    focused: !bare && slot.PathView.isCurrentItem && flow.activeFocus  // samo logo: bez ramki, jak platformy
                }
                CoverTile {
                    visible: !slot.wide
                    anchors.fill: parent
                    title: slot.title
                    system: slot.system
                    platformLogo: slot.platformLogo
                    cover: slot.wide ? "" : slot.cover
                    gameId: slot.gameId
                    still: flow.moving
                    textSize: 22 * page.u
                    named: slot.group
                    mark: AppState.settings.show === "installed" ? "" : slot.status
                    badge: AppState.library.filter.startsWith("grp:")
                    focused: slot.PathView.isCurrentItem && flow.activeFocus
                }
            }
        }

        Column {
            id: info
            anchors.bottom: page.strip ? letters.top : hints.top
            anchors.bottomMargin: page.touch ? 4 : 28 * page.u
            anchors.horizontalCenter: parent.horizontalCenter
            spacing: (page.touch ? 2 : 10) * page.u
            readonly property var game: page.current
            Text {
                objectName: "crumbs"
                anchors.horizontalCenter: parent.horizontalCenter
                width: safe.width
                horizontalAlignment: Text.AlignHCenter
                elide: Text.ElideLeft
                visible: text !== "" && (!page.touch || bar.cramped)  // tytuł nie mieści się na pasku telefonu w pionie
                text: AppState.navigation.place + (AppState.library.crumbs !== "" ? " › " + AppState.library.crumbs : "")
                color: Theme.accentPixel
                font.family: Theme.bodyFont
                font.pixelSize: page.bodySize
                textFormat: Text.PlainText
            }
            Text {
                id: focusedTitle
                objectName: "focusedTitle"
                anchors.horizontalCenter: parent.horizontalCenter
                width: safe.width
                horizontalAlignment: Text.AlignHCenter
                elide: Text.ElideRight
                text: parent.game ? parent.game.title.toUpperCase()
                      : ""  // powód pokazuje `EmptyLibrary`
                color: Theme.text
                font.family: parent.game ? Theme.displayFont : Theme.bodyFont
                font.pixelSize: 28 * page.u
                textFormat: Text.PlainText
            }
            Text {
                id: focusedMeta
                objectName: "focusedMeta"
                anchors.horizontalCenter: parent.horizontalCenter
                visible: parent.game !== null
                text: parent.game ? parent.game.system + (parent.game.year ? "  ·  " + parent.game.year : "")
                                    + (parent.game.group ? "" : parent.game.status === "ready" ? "  ·  Gotowa do gry" : parent.game.status === "paused" ? "  ·  Wstrzymana" : "  ·  Do pobrania") : ""
                color: Theme.text
                font.family: Theme.bodyFont
                font.pixelSize: page.bodySize
                textFormat: Text.PlainText
            }
            Text {
                objectName: "focusedAbout"
                anchors.horizontalCenter: parent.horizontalCenter
                visible: page.described && parent.game !== null
                width: Math.min(safe.width, 760)
                height: aboutLine.height * 2 + 4  // stałe miejsce: okładki nie skaczą, gdy opis dojdzie
                text: page.about
                wrapMode: Text.WordWrap
                maximumLineCount: 2
                elide: Text.ElideRight
                horizontalAlignment: Text.AlignHCenter
                color: Theme.text
                font.family: Theme.bodyFont
                font.pixelSize: 16
                textFormat: Text.PlainText
                FontMetrics { id: aboutLine; font.family: Theme.bodyFont; font.pixelSize: 16 }
            }
        }

        EmptyLibrary {
            id: empty
            objectName: "emptyLibrary"
            anchors.centerIn: parent
            width: parent.width * 0.6
            size: page.bodySize
        }

        HintsBar {
            id: hints
            visible: !page.strip
            anchors.bottom: parent.bottom
            anchors.horizontalCenter: parent.horizontalCenter
            textSize: page.bodySize
            hints: [{button: "A", label: !page.current && empty.action !== "" ? empty.action.charAt(0) + empty.action.slice(1).toLowerCase() : page.current && page.current.group ? "Otwórz" : "Szczegóły"}, {button: "LB RB", label: "Dział"},
                    {button: "LT RT", label: page.current && !page.current.group && (AppState.library.filter === "grp:series" || AppState.settings.sort === "new" || AppState.settings.sort === "old") ? "Rok" : "Litera"},
                    {button: "X", label: "Filtry" + (AppState.library.activeFilters > 0 ? " (" + AppState.library.activeFilters + ")" : "")},
                    Input.queueHint, {button: "START", label: "Ustawienia"},
                    {button: "B", label: AppState.library.crumbs !== "" ? "Poziom wyżej" : "Menu"}]
        }
        LetterStrip {
            id: letters
            objectName: "letters"
            anchors.bottom: parent.bottom
            anchors.horizontalCenter: parent.horizontalCenter
            width: Math.min(parent.width, groups.length * 56)
            groups: page.groups
            row: flow.currentIndex
            onPicked: (row) => page.jumpTo(row)
        }
    }

    TouchBar {
        id: bar
        objectName: "touchBar"
        elsewhere: true
        visible: page.touch
        width: parent.width
        title: AppState.library.crumbs !== "" ? AppState.library.crumbs : AppState.navigation.place
        note: AppState.library.count > 0 ? "" + AppState.library.count : ""
        buttons: (Math.min(page.width, page.height) < 600 ? [] : [{button: "", icon: "grid", label: "Lista i siatka"}]).concat([{button: "", icon: "search", label: "Szukaj"}, {button: "X", icon: "filter", label: "Filtry", badge: AppState.library.activeFilters},
                  {button: "Y", icon: "queue", label: "Pobieranie", badge: AppState.queue.length}, {button: "START", icon: "settings", label: "Ustawienia"}])
        onPressed: (icon) => {
            if (icon === "grid") { AppState.setSetting("look.touch_view", "board"); return }
            page.filterFrom = page.currentKey; page.searchOpen = true; page.filterOpen = true
        }
    }

    Loader {
        anchors.fill: parent
        active: page.filterOpen
        focus: active
        sourceComponent: LibraryFilter {
            size: page.bodySize * 1.25
            searching: page.searchOpen
            onDismissed: { page.filterOpen = false; page.searchOpen = false }
        }
        onLoaded: item.forceActiveFocus()
        onActiveChanged: if (!active) { page.jumpTo(Math.max(0, AppState.library.rowOf(page.filterFrom))); flow.forceActiveFocus() }
    }
}
