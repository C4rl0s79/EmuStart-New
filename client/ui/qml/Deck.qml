import QtQuick

// Deck (8-14): pasek zakładek u góry pulpitu i panel z zainstalowanymi grami, oba tuż nad tapetą i bez fokusu.
// Wymiary i zachowanie jak w PyLinksDeck.
Item {
    id: deck

    signal mainRequested(var game)  // pytanie albo błąd; `null` = samo okno, bez strony gry
    signal settingsRequested()
    signal exitRequested()

    readonly property var tabs: AppState.deckTabs
    readonly property int current: Math.max(0, tabs.findIndex(function (t) { return t.key === layout.active }))
    readonly property var tab: tabs.length > 0 ? tabs[current] : null
    readonly property string key: tab ? tab.key : ""
    property bool open: false
    property real openedAt: 0
    property bool hold: false       // trwa przeciąganie krawędzi: panel się nie zwija
    property bool dismissed: false  // zwinięty kliknięciem: otworzy się po ponownym najechaniu
    property var starting: null     // gra uruchomiona z Decka, od kliknięcia do jej zamknięcia
    property string note            // dlaczego kliknięcie nic nie uruchomiło

    // Układ: active, tabs[klucz].cols, screens[ekran].height (część wysokości obszaru roboczego).
    property var layout: ({active: "", tabs: {}, screens: {}})
    readonly property int columns: number((layout.tabs[key] || {}).cols, 1, 24, 8)
    readonly property real heightShare: number((layout.screens[screenKey] || {}).height, 0.15, 1, 0.8)

    property rect area: desktop.area
    readonly property string screenKey: desktop.screenKey
    readonly property int stripWidth: Math.min(area.width, Math.max(240, Math.round(area.width * 0.86)))
    readonly property int stripHeight: 46
    readonly property int panelWidth: Math.min(area.width, Math.max(320, Math.round(area.width * 0.94)))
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
        layout = {active: typeof saved.active === "string" ? saved.active : "", tabs: object(saved.tabs), screens: object(saved.screens)}
    }
    function change(part, name, field, value) {
        var next = {active: layout.active, tabs: Object.assign({}, layout.tabs), screens: Object.assign({}, layout.screens)}
        next[part][name] = Object.assign({}, next[part][name])
        next[part][name][field] = value
        layout = next
        saving.restart()
    }
    function save() { AppState.setSetting("deck.layout", JSON.stringify(layout)) }

    function select(name) {
        if (name === layout.active) return
        layout = {active: name, tabs: layout.tabs, screens: layout.screens}
        saving.restart()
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
        if (AppState.jobActive && !AppState.jobBackground) {
            note = "Trwa: " + AppState.jobTitle + ". Grę uruchomisz, gdy się skończy."
            noteTime.restart()
            return
        }
        starting = game
        if (tile && AppState.settings.animations !== "0") effect.run(tile, game.cover)
        fold()
        AppState.play(game.gameId)
    }

    onKeyChanged: AppState.showDeckTab(key)
    onTabsChanged: if (tabs.length === 0) fold()
    Component.onCompleted: {
        load()
        AppState.showDeckTab(key)
        strip.visible = true
        desktop.pin(strip)
    }
    Component.onDestruction: if (saving.running) save()

    Timer { id: saving; interval: 600; onTriggered: deck.save() }
    Timer { id: noteTime; interval: 6000; onTriggered: deck.note = "" }
    Timer {  // zwijanie: kursor poza paskiem i panelem przez ok. pół sekundy
        id: folding
        property int away: 0
        interval: 100
        repeat: true
        running: deck.open
        onTriggered: {
            away = deck.hold || desktop.hovered(strip, 8) || desktop.hovered(panel, 8) ? 0 : away + 1
            if (away >= 5) deck.fold()
        }
    }
    Connections {
        target: AppState
        function onSettingsChanged() { if (!saving.running) deck.load() }
        function onPlayEnded(gameId, ok) {
            if (!deck.starting || gameId !== deck.starting.gameId) return
            var game = deck.starting
            deck.starting = null
            if (!ok) deck.mainRequested(game)
        }
        function onSaveConflictChanged() {
            if (deck.starting && AppState.saveConflict.gameId === deck.starting.gameId) deck.mainRequested(null)
        }
    }

    DeckDesktop {
        id: desktop
        onOpenRequested: deck.mainRequested(null)
        onSettingsRequested: deck.settingsRequested()
        onOffRequested: AppState.setSetting("deck.enabled", "0")
        onExitRequested: deck.exitRequested()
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
