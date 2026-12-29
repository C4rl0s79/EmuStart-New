import QtQuick

// Deck (8-14): pasek zakładek u góry pulpitu i panel z zainstalowanymi grami, oba tuż nad tapetą i bez fokusu.
// Wymiary i zachowanie jak w PyLinksDeck.
Item {
    id: deck

    signal mainRequested(var game)  // pytanie albo błąd; `null` = samo okno, bez strony gry
    signal settingsRequested()
    signal exitRequested()

    property var allTabs: []  // także ukryte, w kolejności gracza: {key, label, name, games, logo, hidden, series, picture}
    readonly property var tabs: allTabs.filter(function (t) { return !t.hidden })
    readonly property int current: Math.max(0, tabs.findIndex(function (t) { return t.key === layout.active }))
    readonly property var tab: tabs.length > 0 ? tabs[current] : null
    readonly property string key: tab ? tab.key : ""
    property bool open: false
    property real openedAt: 0
    property bool hold: false       // trwa przeciąganie krawędzi: panel się nie zwija
    property bool dismissed: false  // zwinięty kliknięciem: otworzy się po ponownym najechaniu
    property var starting: null     // gra uruchomiona z Decka, od kliknięcia do jej zamknięcia
    property string note            // dlaczego kliknięcie nic nie uruchomiło

    // Układ: active, order, tabs[klucz] {cols, shape, fit, hidden, title}, options (wspólne) i screens[ekran]
    // {barWidth, barHeight, panelWidth, height}; szerokości i wysokość panelu to części obszaru roboczego.
    property var layout: ({active: "", order: [], tabs: {}, options: {}, screens: {}})
    readonly property var look: object(layout.tabs[key])
    readonly property int columns: number(look.cols, 1, 24, 8)
    readonly property bool square: look.shape === "square"
    readonly property string fit: ["stretch", "cover", "contain"].indexOf(look.fit) >= 0 ? look.fit : square ? "cover" : "stretch"
    readonly property bool labels: layout.options.labels !== false
    readonly property bool logos: layout.options.logos !== false
    readonly property bool pictures: layout.options.pictures !== false
    readonly property bool moving: open && layout.options.motion !== false
    readonly property bool autoHide: layout.options.autoHide !== false
    readonly property bool topmost: layout.options.topmost === true
    readonly property real cover: number(layout.options.opacity, 0.4, 1, 0.9)
    readonly property real scroll: number(layout.options.scroll, 0.1, 1, 0.28)
    readonly property var size: object(layout.screens[screenKey])
    readonly property real barShare: number(size.barWidth, 0.3, 1, 0.86)
    readonly property real panelShare: number(size.panelWidth, 0.3, 1, 0.94)
    readonly property real heightShare: number(size.height, 0.15, 1, 0.8)

    property rect area: desktop.area
    readonly property string screenKey: desktop.screenKey
    readonly property int stripWidth: Math.min(area.width, Math.max(240, Math.round(area.width * barShare)))
    readonly property int stripHeight: number(size.barHeight, 30, 120, 46)
    readonly property int panelWidth: Math.min(area.width, Math.max(320, Math.round(area.width * panelShare)))
    readonly property int panelY: area.y + stripHeight + 8
    readonly property int panelRoom: area.y + area.height - 8 - panelY
    readonly property int panelMax: Math.min(panelRoom, Math.max(160, Math.round(area.height * heightShare)))

    readonly property int windowFlags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowDoesNotAcceptFocus | Qt.NoDropShadowWindowHint

    function number(v, min, max, fallback) {
        return typeof v === "number" && isFinite(v) ? Math.max(min, Math.min(max, v)) : fallback
    }
    function object(v) { return v !== null && typeof v === "object" && !Array.isArray(v) ? v : {} }

    function load() {
        var saved = {}
        try { saved = object(JSON.parse(AppState.settings.deckLayout || "{}")) } catch (e) { saved = {} }
        layout = {active: typeof saved.active === "string" ? saved.active : "", order: Array.isArray(saved.order) ? saved.order : [],
                  tabs: object(saved.tabs), options: object(saved.options), screens: object(saved.screens)}
    }
    function change(part, name, field, value) {
        store(part, Object.assign({}, layout[part], {[name]: Object.assign({}, object(layout[part][name]), {[field]: value})}))
    }
    function store(part, value) {
        layout = Object.assign({}, layout, {[part]: value})
        saving.restart()
    }
    function save() { AppState.setSetting("deck.layout", JSON.stringify(layout)) }

    function select(name) {
        if (name === layout.active) return
        store("active", name)
    }

    // Nowe zakładki na końcu. Podmiana tylko przy zmianie: inaczej pasek budowałby się od nowa przy każdym ustawieniu.
    function arrange() {
        var place = function (t) { var i = layout.order.indexOf(t.key); return i < 0 ? layout.order.length : i }
        var next = AppState.deckTabs.map(function (t) {
            var own = object(layout.tabs[t.key])
            return {key: t.key, name: t.label, label: typeof own.title === "string" && own.title !== "" ? own.title : t.label,
                    games: t.games, logo: t.logo, series: t.series === true, picture: t.picture || "",
                    hidden: typeof own.hidden === "boolean" ? own.hidden : t.series === true}  // serie wybiera gracz
        })
        next = next.map(function (t, i) { return [place(t), i, t] }).sort(function (a, b) { return a[0] - b[0] || a[1] - b[1] })
                   .map(function (x) { return x[2] })
        if (JSON.stringify(next) !== JSON.stringify(allTabs)) allTabs = next
    }
    function move(name, to) {
        var names = allTabs.map(function (t) { return t.key })
        var from = names.indexOf(name)
        if (from < 0 || to < 0 || to >= names.length || to === from) return
        names.splice(to, 0, names.splice(from, 1)[0])
        // Zakładki, które teraz nie mają gier, nie tracą zapisu.
        store("order", names.concat(layout.order.filter(function (k) { return names.indexOf(k) < 0 })))
    }
    function eachTab(fields, skipSeries) {
        var next = Object.assign({}, layout.tabs)
        allTabs.forEach(function (t) { if (!skipSeries || !t.series) next[t.key] = Object.assign({}, object(next[t.key]), fields) })
        store("tabs", next)
    }

    function menuItems() {
        var now = function (kind, name, value, current, label) {
            return {label: label, id: kind + " " + name + " " + JSON.stringify(value),
                    checked: typeof value === "number" ? Math.abs(value - current) < 0.005 : value === current}
        }
        var pick = function (kind, name, current, values) {
            return values.map(function (v) { return now(kind, name, v[0], current, v[1]) })
        }
        var percent = function (values) { return values.map(function (v) { return [v, Math.round(v * 100) + " %"] }) }
        var plain = function (values, unit) { return values.map(function (v) { return [v, v + unit] }) }
        var toggle = function (name, on, label) { return {label: label, id: "option " + name + " " + !on, checked: on} }
        var line = {label: ""}
        var game = panel.pointedGame
        var moves = []  // 8-54: gra pod kursorem w zakładce serii
        if (tab && tab.series && game && AppState.deck.count > 1) {
            moves = [{label: "Wcześniej w serii: " + game.title, id: "series -1 " + game.gameId},
                     {label: "Później w serii: " + game.title, id: "series 1 " + game.gameId}]
            var order = AppState.settings.seriesOrder
            if (order && JSON.parse(order)[key.substring(4)] !== undefined)
                moves.push({label: "Przywróć kolejność według dat", id: "series 0 " + game.gameId})
            moves.push(line)
        }
        return moves.concat([{label: "Otwórz EmuStart", id: "open", main: true}, {label: "Grupy…", id: "groups"}]).concat(tab ? [
            {label: "Wygląd zakładki: " + tab.label, items: [
                {label: "Kształt kafla", items: pick("look", "shape", square ? "square" : "portrait", [["portrait", "Okładka 2:3"], ["square", "Kwadrat"]])},
                {label: "Kafli w wierszu", items: pick("look", "cols", columns, plain([3, 4, 5, 6, 8, 10, 12, 16], ""))},
                {label: "Dopasowanie okładki", items: pick("look", "fit", fit, [["stretch", "Rozciągnij, nic nie ucinaj"],
                    ["cover", "Wypełnij, utnij brzegi"], ["contain", "Pokaż całą"]])},
                line, {label: "Zastosuj do wszystkich zakładek", id: "all"}]}] : []).concat([
            line,
            {label: "Pasek", items: [{label: "Szerokość", items: pick("screen", "barWidth", barShare, percent([0.5, 0.7, 0.86, 1]))},
                                     {label: "Wysokość", items: pick("screen", "barHeight", stripHeight, plain([36, 46, 56, 72, 96], " px"))},
                                     toggle("logos", logos, "Logo zamiast nazw")]},
            {label: "Panel", items: [{label: "Szerokość", items: pick("screen", "panelWidth", panelShare, percent([0.7, 0.84, 0.94, 1]))},
                                     {label: "Największa wysokość", items: pick("screen", "height", heightShare, percent([0.5, 0.65, 0.8, 0.92]))},
                                     {label: "Przewijanie", items: pick("option", "scroll", scroll, [[0.15, "Wolne"], [0.28, "Normalne"], [0.45, "Szybkie"], [0.7, "Bardzo szybkie"]])},
                                     toggle("labels", labels, "Podpisy pod okładkami"),
                                     toggle("pictures", pictures, "Ilustracja serii w tle"),
                                     toggle("motion", layout.options.motion !== false, "Animowane okładki"), toggle("autoHide", autoHide, "Zwijaj po zjechaniu myszą")]},
            {label: "Krycie tła", items: pick("option", "opacity", cover, percent([0.5, 0.7, 0.8, 0.9, 1]))},
            toggle("topmost", topmost, "Zawsze na wierzchu"),
            {label: "Uruchamiaj z Windows", id: "autostart", checked: AppState.autostart},
            {label: "Ustaw wszystko od nowa", items: [{label: "Tak, przywróć domyślne zakładki i wygląd", id: "reset"}]},
            line, {label: "Ustawienia programu", id: "settings"}, {label: "Wyłącz Deck", id: "off"}, {label: "Zamknij EmuStart", id: "exit"}])
    }
    function menu() {
        hold = true  // panel czeka, aż menu się zamknie
        desktop.popup(menuItems())
        hold = false
    }
    function run(id) {
        var part = id.split(" ")
        if (part[0] === "look") change("tabs", key, part[1], JSON.parse(part[2]))
        else if (part[0] === "screen") change("screens", screenKey, part[1], JSON.parse(part[2]))
        else if (part[0] === "option") store("options", Object.assign({}, layout.options, {[part[1]]: JSON.parse(part[2])}))
        else if (part[0] === "series") AppState.moveInSeries(part[2], Number(part[1]), true)
        else if (id === "all") eachTab({cols: columns, shape: square ? "square" : "portrait", fit: fit})
        else if (id === "reset") layout = {active: "", order: [], tabs: {}, options: {}, screens: layout.screens}
        else if (id === "groups") openGroups()
        else if (id === "autostart") {
            var on = !AppState.autostart
            AppState.autostart = on
            if (AppState.autostart !== on) tell("Windows nie pozwolił zmienić uruchamiania przy starcie.")
        }
        else if (id === "open") mainRequested(null)
        else if (id === "settings") settingsRequested()
        else if (id === "exit") exitRequested()
        else if (id === "off") AppState.setSetting("deck.enabled", "0")
        if (id === "reset") saving.restart()
    }
    function tell(text) { note = text; noteTime.restart() }
    function openGroups() {
        groups.show()
        groups.raise()
        groups.requestActivate()
    }

    function step(by) {
        if (tabs.length > 0) select(tabs[(current + by + tabs.length) % tabs.length].key)
        show()
    }
    function show() {
        folding.away = 0
        if (open || tabs.length === 0 || panelRoom < 60) return
        open = true
        openedAt = Date.now()
        panel.visible = true
        desktop.pin(panel)
    }
    function fold() { open = false }
    function press(name) {  // kliknięcie zakładki: otwarta się zwija, ale nie ta, którą dopiero otworzyło najechanie
        if (open && name === key && Date.now() - openedAt < 400) return
        if (open && name === key) { dismissed = true; fold(); return }
        select(name)
        show()
    }
    function zoom(by) {
        change("tabs", key, "cols", Math.max(1, Math.min(24, columns + by)))
    }
    function play(game, tile) {
        if (starting) return
        if (AppState.jobActive && !AppState.jobBackground && AppState.jobTitle === "Gra uruchomiona") {  // pobieranie ustępuje (8-68)
            tell("Inna gra jest już uruchomiona.")
            return
        }
        starting = game
        if (tile && AppState.settings.animations !== "0") effect.run(tile, game.cover)
        fold()
        AppState.play(game.gameId)
    }

    onLayoutChanged: arrange()
    onMovingChanged: AppState.setDeckMoving(moving)
    onKeyChanged: AppState.showDeckTab(key)
    onTabsChanged: if (tabs.length === 0) fold()
    Component.onCompleted: {
        load()
        AppState.showDeckTab(key)
        strip.visible = true
        desktop.pin(strip)
    }
    Component.onDestruction: { AppState.setDeckMoving(false); if (saving.running) save() }

    Timer { id: saving; interval: 600; onTriggered: deck.save() }
    Timer { id: noteTime; interval: 6000; onTriggered: deck.note = "" }
    Timer {  // zwijanie: kursor poza paskiem i panelem przez ok. pół sekundy
        id: folding
        property int away: 0
        interval: 100
        repeat: true
        running: deck.open && deck.autoHide
        onTriggered: {
            away = deck.hold || desktop.hovered(strip, 8) || desktop.hovered(panel, 8) ? 0 : away + 1
            if (away >= 5) deck.fold()
        }
    }
    Connections {
        target: AppState
        function onDeckTabsChanged() { deck.arrange() }
        function onSettingsChanged() { if (!saving.running) deck.load() }
        function onPlayEnded(gameId, ok) {
            if (!deck.starting || gameId !== deck.starting.gameId) return
            var game = deck.starting
            deck.starting = null
            if (!ok) deck.mainRequested(game)
        }
        function onPhaseChanged() {  // koniec sesji wyrzuca grę, która czekała w kolejce
            if (AppState.phase === "enroll") deck.starting = null
        }
        function onSaveConflictChanged() {
            if (deck.starting && AppState.saveConflict.gameId === deck.starting.gameId) deck.mainRequested(null)
        }
    }

    function notice(text) { desktop.notice(text) }
    DeckDesktop {
        id: desktop
        topmost: deck.topmost
        onOpenRequested: deck.mainRequested(null)
        onMenuRequested: deck.menu()
        onChosen: (id) => deck.run(id)
    }

    DeckStrip {
        id: strip
        objectName: "deckStrip"
        host: deck
        x: deck.area.x + Math.round((deck.area.width - deck.stripWidth) / 2)
        y: deck.area.y
        width: deck.stripWidth
        height: deck.stripHeight
    }
    DeckGroups {
        id: groups
        objectName: "deckGroupsWindow"
        host: deck
    }
    DeckPanel {
        id: panel
        objectName: "deckPanel"
        host: deck
        x: deck.area.x + Math.round((deck.area.width - deck.panelWidth) / 2)
        y: deck.panelY
        width: deck.panelWidth
        height: Math.min(deck.panelMax, naturalHeight)
    }

    // Start gry: kafel rośnie na cały ekran i znika. Okno nie przyjmuje myszy.
    Window {
        id: effect
        transientParent: null
        flags: deck.windowFlags | Qt.WindowStaysOnTopHint | Qt.WindowTransparentForInput
        color: "transparent"
        title: "EmuStart Deck"
        x: desktop.screen.x
        y: desktop.screen.y
        width: desktop.screen.width
        height: desktop.screen.height
        property rect from
        property real grown: 0
        function run(tile, cover) {
            var at = tile.mapToGlobal(0, 0)
            from = Qt.rect(at.x - x, at.y - y, tile.width, tile.height)
            picture.source = cover
            visible = true
            growing.restart()
        }
        Image {
            id: picture
            x: effect.from.x * (1 - effect.grown)
            y: effect.from.y * (1 - effect.grown)
            width: effect.from.width + (effect.width - effect.from.width) * effect.grown
            height: effect.from.height + (effect.height - effect.from.height) * effect.grown
            fillMode: Image.PreserveAspectCrop
            opacity: 1 - effect.grown
        }
        NumberAnimation {
            id: growing
            target: effect
            property: "grown"
            from: 0
            to: 1
            duration: 340
            easing.type: Easing.OutCubic
            onFinished: { effect.visible = false; picture.source = "" }
        }
    }
}
