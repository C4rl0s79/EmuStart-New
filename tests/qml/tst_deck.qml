import QtQuick
import QtQuick.Window
import QtTest
import EmuStart

// Deck (8-14): zakładki tylko z zainstalowanych gier, panel, kolumny, start gry i chowanie głównego okna.
// Dane: tst_main.cpp (gog:1–30 GOG, 43–62 SNES, 63–70 PSX).
TestCase {
    id: tc
    name: "Deck"
    when: windowShown
    width: 400
    height: 300

    property var deck: null
    property var win: null
    property bool motionBefore: true

    function init() {
        motionBefore = AppState.motion.active
        AppState.tv = false
        AppState.setSetting("library.hidden", "")
        AppState.setSetting("library.hide", "")
        AppState.setSetting("library.sort", "title")
        AppState.setSetting("deck.layout", "")
        AppState.setSetting("deck.enabled", "1")
        var ids = ["gog:1", "gog:2"]
        for (var i = 43; i <= 62; ++i) ids.push("gog:" + i)
        AppState.setInstalled(ids)
    }
    function cleanup() {
        if (deck) deck.destroy()
        if (win) win.destroy()
        deck = win = null
        AppState.saveConflict = ({})
        AppState.setInstalled([])
        AppState.setSetting("deck.enabled", "0")
        AppState.setSetting("deck.layout", "")
        Samples.showGroups(false)
        AppState.setJobFinished(true, "")
        wait(0)
        Samples.motionActive(motionBefore)
    }
    function make() {
        var c = Qt.createComponent("EmuStart", "Deck")
        compare(c.status, Component.Ready, c.errorString())
        deck = c.createObject(tc)
        deck.area = Qt.rect(0, 0, 1000, 800)
        deck.hold = true  // kursor testu nie leży nad paskiem
    }
    function window(name) {
        for (var i = 0; i < deck.data.length; ++i)
            if (deck.data[i].objectName === name) return deck.data[i]
        return null
    }
    function keys() { return deck.tabs.map(function (t) { return t.key + "=" + t.games }).join(" ") }

    function test_tabs_only_installed() {
        make()
        compare(keys(), "sys:snes=20 src:gog=2")
        compare(deck.tabs[1].logo, "image://es/" + "d".repeat(64))  // 8-22: prawdziwe logo GOG
        compare(AppState.deck.count, 20)
        AppState.setInstalled(["gog:63"])
        compare(keys(), "sys:psx=1")
        compare(AppState.deck.count, 1)
        AppState.setSetting("library.hidden", "sys:psx")
        compare(keys(), "")
        tryVerify(function () { return findChild(window("deckStrip").contentItem, "deckStatus").visible })
        deck.show()
        verify(!deck.open)
        AppState.setSetting("deck.enabled", "0")
        compare(AppState.deck.count, 0)
    }

    function test_collection_tabs() {
        Samples.showGroups(true)
        var ids = []
        for (var i = 1; i <= 70; ++i) ids.push("gog:" + i)
        AppState.setInstalled(ids)
        make()
        var first = deck.tabs[0]
        verify(first.key.indexOf("col:") === 0, first.key)
        compare(AppState.deck.count, first.games)
        verify(first.games < 70)
        deck.press("sys:snes")
        compare(AppState.deck.count, 20)
        deck.press(first.key)
        compare(AppState.deck.count, first.games)
    }

    function test_open_and_tabs() {
        make()
        var strip = window("deckStrip"), panel = window("deckPanel")
        verify(strip.visible)
        compare(strip.width, 860)
        compare(strip.x, 70)
        verify(!panel.visible)
        deck.show()
        tryCompare(panel, "shown", 1)
        compare(panel.width, 940)
        compare(panel.y, 54)
        verify(panel.height <= 640 && panel.y + panel.height <= 792, panel.height)
        deck.step(1)
        compare(deck.key, "src:gog")
        deck.step(1)
        compare(deck.key, "sys:snes")
        deck.show()
        deck.openedAt = Date.now()
        deck.press("sys:snes")  // kliknięcie zaraz po najechaniu: zostaje otwarty
        verify(deck.open)
        deck.openedAt = 0
        deck.press("sys:snes")  // otwarta zakładka: panel się zwija
        verify(deck.dismissed)
        tryCompare(panel, "visible", false)
        deck.press("src:gog")
        verify(deck.open)
        deck.hold = false       // kursor poza paskiem: zwija się sam
        tryCompare(deck, "open", false, 3000)
    }

    function test_mouse_on_tab() {
        make()
        var strip = window("deckStrip")
        var tab = null
        tryVerify(function () { tab = findChild(strip.contentItem, "deckTab_src:gog"); return tab !== null && tab.width > 0 })
        mousePress(tab)
        compare(deck.key, "src:gog")
        verify(deck.open)
        mouseRelease(tab)
        mouseWheel(tab, 10, 10, 0, -120)
        compare(deck.key, "sys:snes")
    }

    function test_columns_and_height_are_kept() {
        make()
        var panel = window("deckPanel")
        deck.show()
        tryCompare(panel, "shown", 1)
        compare(deck.columns, 8)
        var games = findChild(panel.contentItem, "deckGames")
        mouseWheel(games, 50, 50, 0, 120, Qt.NoButton, Qt.ControlModifier)
        compare(deck.columns, 7)
        fuzzyCompare(panel.tileWidth * 7 + 8 * 6, games.width, 0.01)
        deck.step(1)
        compare(deck.columns, 8)  // każda zakładka ma swoje
        deck.step(-1)
        deck.change("screens", deck.screenKey, "height", 0.5)
        compare(deck.panelMax, 400)
        tryVerify(function () { return AppState.settings.deckLayout !== "" }, 2000)
        deck.destroy()
        wait(0)
        make()
        compare(deck.columns, 7)
        compare(deck.heightShare, 0.5)
        AppState.setSetting("deck.layout", "{\"tabs\":[1],\"screens\":{\"x\":null},\"active\":7}")  // uszkodzony wpis
        compare(deck.columns, 8)
        compare(deck.key, "sys:snes")
    }

    function test_play() {
        make()
        var panel = window("deckPanel")
        var asked = []
        deck.mainRequested.connect(function (game) { asked.push(game ? game.gameId : "") })
        deck.show()
        tryCompare(panel, "shown", 1)
        var id = AppState.deck.get(0).gameId
        var tile = findChild(panel.contentItem, "deckGame_" + id)
        verify(tile !== null)
        if (Samples.shotDir() !== "") {
            wait(300)
            grabImage(panel.contentItem).save(Samples.shotDir() + "/deck_panel.png")
            grabImage(window("deckStrip").contentItem).save(Samples.shotDir() + "/deck_pasek.png")
        }
        mouseDoubleClickSequence(tile, tile.width / 2, 40)
        compare(deck.starting.gameId, id)
        verify(!deck.open)
        var status = findChild(window("deckStrip").contentItem, "deckStatusText")
        verify(status.text.indexOf(deck.starting.title) > 0, status.text)
        deck.play(AppState.deck.get(1), null)  // drugi start w trakcie: nic
        compare(deck.starting.gameId, id)
        AppState.playEnded("gog:2", false)     // cudza gra
        compare(deck.starting.gameId, id)
        AppState.playEnded(id, true)
        compare(deck.starting, null)
        compare(asked.length, 0)

        deck.play(AppState.deck.get(0), null)
        AppState.saveConflict = ({gameId: id, localAt: 1, serverAt: 2})
        AppState.playEnded(id, true)
        compare(asked.join("|"), "")  // samo okno z pytaniem
        compare(asked.length, 1)
        AppState.saveConflict = ({})

        deck.play(AppState.deck.get(0), null)
        AppState.playEnded(id, false)
        compare(asked[1], id)

        var phase = AppState.phase
        deck.play(AppState.deck.get(0), null)  // 8-116: koniec sesji wyrzuca grę z kolejki
        AppState.setPhase("enroll")
        compare(deck.starting, null)
        AppState.setPhase(phase)

        AppState.setJobProgress("Instalacja", 1, 2, "bytes")
        deck.play(AppState.deck.get(0), null)  // 8-68: pobieranie ustępuje
        compare(deck.starting.gameId, id)
        AppState.playEnded(id, true)
        AppState.setJobProgress("Gra uruchomiona", 0, 0, "", false)
        deck.play(AppState.deck.get(0), null)
        compare(deck.starting, null)
        verify(deck.note.indexOf("Inna gra") >= 0, deck.note)
    }

    function test_groups_window() {
        AppState.setInstalled(["gog:1", "gog:43", "gog:44", "gog:63", "gog:64", "gog:65"])
        make()
        compare(keys(), "sys:psx=3 sys:snes=2 src:gog=1")
        deck.run("groups")
        var win = window("deckGroupsWindow")
        tryVerify(function () { return win.visible && findChild(win.contentItem, "deckGroup_2") !== null })
        var list = findChild(win.contentItem, "deckGroupList")
        compare(win.chosen, "sys:psx")
        // przeciągnięcie pierwszej zakładki na koniec
        mousePress(list, 200, 20)
        mouseMove(list, 200, 60)
        mouseMove(list, 200, 100)
        mouseRelease(list, 200, 100)
        compare(keys(), "sys:snes=2 src:gog=1 sys:psx=3")
        compare(win.chosen, "sys:psx")
        mouseClick(list, 20, 60)                  // ptaszek przy drugiej
        compare(keys(), "sys:snes=2 sys:psx=3")
        compare(deck.allTabs.length, 3)
        list.forceActiveFocus()
        win.requestActivate()
        win.pick(0)
        win.rename()
        findChild(win.contentItem, "deckGroupName").text = "  Moje SNES "
        if (Samples.shotDir() !== "") { wait(200); grabImage(win.contentItem).save(Samples.shotDir() + "/deck_grupy.png") }
        win.finish(true)
        compare(deck.tabs[0].label, "Moje SNES")
        // kliknięcie innego wiersza w trakcie zmiany nazwy: nazwa trafia do właściwej zakładki
        win.rename()
        findChild(win.contentItem, "deckGroupName").text = "SNES dwa"
        mouseClick(list, 200, 60)
        verify(!win.renaming)
        compare(deck.allTabs[0].label, "SNES dwa")
        compare(deck.allTabs[1].label, deck.allTabs[1].name)
        win.pick(0)
        win.rename()
        findChild(win.contentItem, "deckGroupName").text = "Moje SNES"
        win.finish(true)
        // zakładka bez gier wraca z nazwą i miejscem; nowa staje na końcu
        AppState.setInstalled(["gog:63"])
        compare(keys(), "sys:psx=1")
        AppState.setInstalled(["gog:43", "gog:63"])
        compare(keys(), "sys:snes=1 sys:psx=1")
        compare(deck.tabs[0].label, "Moje SNES")
        win.pick(0)
        win.rename()
        findChild(win.contentItem, "deckGroupName").text = ""
        win.finish(true)
        compare(deck.tabs[0].label, deck.tabs[0].name)
        deck.eachTab({hidden: true})
        compare(keys(), "")
        tryVerify(function () { return findChild(window("deckStrip").contentItem, "deckStatusText").text.indexOf("ukryte") > 0 })
        deck.run("reset")
        compare(keys(), "sys:psx=1 sys:snes=1")  // własna kolejność znika
    }

    function test_series() {
        Samples.showGroups(true)
        // Pełna biblioteka zna świat „Kraina”; na komputerze jest z niego jedna i dwie gry.
        AppState.setInstalled(["gog:20", "gog:3", "gog:43", "gog:63"])
        make()
        compare(keys().indexOf("ser:"), -1)         // serie wybiera gracz
        var all = deck.allTabs.filter(function (t) { return t.series })
        verify(all.length > 0)
        compare(all[0].key, "ser:Kraina")
        compare(all[0].games, 2)
        verify(all[0].picture !== "")
        deck.eachTab({hidden: false}, true)
        compare(keys().indexOf("ser:"), -1)
        deck.change("tabs", "ser:Kraina", "hidden", false)
        verify(keys().indexOf("ser:Kraina=2") > 0)
        deck.select("ser:Kraina")
        compare(AppState.deck.count, 2)
        compare(AppState.deck.get(0).gameId, "gog:20")  // od najstarszej premiery
        deck.show()
        var picture = findChild(window("deckPanel").contentItem, "deckPicture")
        verify(picture.source.toString() !== "")
        tryCompare(window("deckPanel"), "shown", 1)
        if (Samples.shotDir() !== "") { wait(400); grabImage(window("deckPanel").contentItem).save(Samples.shotDir() + "/deck_seria.png") }
        choose("Ilustracja serii")
        compare(picture.source.toString(), "")
        // 8-54: przesuwanie gry spod kursora; druga gra zakładki przechodzi na początek i wraca do dat.
        var pane = window("deckPanel")
        compare(find(deck.menuItems(), "Wcześniej w serii"), null)
        pane.pointedGame = AppState.deck.get(1)
        compare(find(deck.menuItems(), "Przywróć kolejność"), null)
        choose("Wcześniej w serii")
        compare(AppState.deck.get(0).gameId, "gog:3")
        pane.pointedGame = AppState.deck.get(0)  // nowa lista zaczyna bez wskazanej gry
        choose("Przywróć kolejność")
        compare(AppState.deck.get(0).gameId, "gog:20")
        pane.pointedGame = null
        AppState.setInstalled(["gog:3", "gog:4", "gog:20", "gog:43"])
        compare(AppState.deck.count, 3)             // otwarta seria widzi nową grę
        deck.select("sys:snes")
        compare(AppState.deck.count, 1)
        // Bez serwera program ma tylko zainstalowane gry; serie Decka zostają.
        var before = deck.allTabs.filter(function (t) { return t.key === "ser:Gra SNES" }).length
        compare(before, 1)
        Samples.showLibrary(false)
        compare(deck.allTabs.filter(function (t) { return t.key === "ser:Gra SNES" }).length, 1)
        verify(deck.allTabs.every(function (t) { return t.key !== "ser:Kraina" }))  // jej gier wtedy nie ma na liście
        Samples.showLibrary(true)
        AppState.setSetting("library.hidden_series", "*")
        verify(deck.allTabs.some(function (t) { return t.key === "ser:Kraina" }))  // Deck ma własny wybór serii
        AppState.setSetting("library.hidden_series", "")
    }

    function test_motion_only_in_open_panel() {
        make()
        Samples.motionActive(false)
        verify(!AppState.motion.deck)
        deck.show()
        verify(AppState.motion.deck)
        deck.fold()
        AppState.setJobProgress("Gra uruchomiona", 0, 0, "", false)
        deck.show()
        verify(!AppState.motion.deck)               // w trakcie gry wszystko stoi
        deck.fold()
        AppState.setJobFinished(true, "")
        deck.show()
        verify(AppState.motion.deck)
        choose("Animowane okładki")
        verify(!AppState.motion.deck)
        choose("Animowane okładki")
        verify(AppState.motion.deck)
        deck.fold()
        verify(!AppState.motion.deck)
    }

    function find(items, label) {
        for (var i = 0; i < items.length; ++i) {
            if (items[i].label.indexOf(label) === 0) return items[i]
            var inner = items[i].items ? find(items[i].items, label) : null
            if (inner) return inner
        }
        return null
    }
    function checked(label) { return find(deck.menuItems(), label).checked }
    function choose(label) { deck.run(find(deck.menuItems(), label).id) }

    function test_menu() {
        make()
        var panel = window("deckPanel"), strip = window("deckStrip")
        deck.show()
        tryCompare(panel, "shown", 1)
        verify(checked("Okładka 2:3") && checked("Rozciągnij") && !checked("Kwadrat"))
        choose("Kwadrat")
        verify(checked("Kwadrat") && checked("Wypełnij"))  // kwadrat domyślnie nie zniekształca okładek
        compare(find(deck.menuItems(), "Kafli w wierszu").items.filter(function (i) { return i.checked }).length, 1)
        deck.run("look cols 5")
        compare(deck.columns, 5)
        var tile = findChild(panel.contentItem, "deckGame_" + AppState.deck.get(0).gameId)
        tryVerify(function () { return Math.abs(tile.width - panel.tileWidth) < 1 })
        choose("Podpisy")
        verify(!checked("Podpisy"))
        tryVerify(function () { return Math.abs(tile.height - Math.round(tile.width)) <= 1 })
        deck.step(1)
        verify(!deck.square)                      // wygląd jest osobny dla zakładki
        deck.step(-1)
        choose("Zastosuj do wszystkich")
        deck.step(1)
        verify(deck.square)
        compare(deck.columns, 5)
        deck.run("screen barWidth 0.5")
        deck.run("screen barHeight 72")
        compare(strip.width, 500)
        compare(strip.height, 72)
        compare(panel.y, 80)
        verify(panel.y + panel.height <= 792)
        choose("Zwijaj po")
        deck.hold = false
        wait(900)
        verify(deck.open)                         // bez zwijania po zjechaniu myszą
        choose("Zawsze na wierzchu")
        verify(deck.topmost)
        choose("Tak, przywróć")
        verify(!deck.topmost && !deck.square && deck.labels && deck.autoHide)
        compare(strip.width, 500)                 // wymiary ekranu zostają
        choose("Wyłącz Deck")
        compare(AppState.settings.deck, "0")
    }

    // Start z Windows: okno zostaje schowane, dopóki nie jest potrzebne.
    function test_starts_hidden() {
        var c = Qt.createComponent("EmuStart", "Main")
        AppState.setPhase("loading")
        win = c.createObject(null, {startHidden: true})
        AppState.setPhase("ready")
        wait(50)
        compare(win.visible, false)
        // 8-104: program nie ma na czym działać: okno wraca z powodem, a Deck się nie pokazuje.
        AppState.setPhase("failed")
        compare(win.visible, true)
        tryVerify(function () { return findChild(win.contentItem, "failedRetry") !== null })
        tryCompare(findChild(win.contentItem, "failedRetry"), "activeFocus", true)
        compare(win.deckOn, false)
        AppState.setPhase("enroll")
        compare(win.visible, true)
        win.destroy()
        AppState.setPhase("loading")
        AppState.setSetting("deck.enabled", "0")
        win = c.createObject(null, {startHidden: true})
        compare(win.visible, false)
        AppState.setPhase("ready")
        compare(win.visible, true)                  // bez Decka nie byłoby jak otworzyć programu
    }

    // 8-108: tryb TV z włączonym Deckiem chowa się i wraca; Deck widać tylko przy schowanym oknie.
    function test_tv_hides_to_tray() {
        var c = Qt.createComponent("EmuStart", "Main")
        AppState.tv = true
        AppState.setPhase("ready")
        win = c.createObject(null)
        tryCompare(win, "visible", true)
        compare(win.deckOn, false)
        win.exitOpen = true
        var dialog = findChild(win.contentItem, "exitDialog")
        tryVerify(function () { return dialog.item !== null })
        verify(findChild(dialog.item, "dialogOther").visible)
        dialog.item.confirmed({})
        compare(win.visible, false)
        compare(win.exitOpen, false)
        compare(win.deckOn, true)
        AppState.setGameMenu("menu")
        compare(win.visible, true)
        AppState.setGameMenu("")
        compare(win.visible, false)
        compare(win.deckOn, true)
        win.reveal()
        compare(win.visible, true)
        compare(win.deckOn, false)
        win.close()
        compare(win.visible, false)
        AppState.setSetting("deck.enabled", "0")   // bez Decka okno wraca, a pytanie ma tylko WYJDŹ
        compare(win.visible, true)
        win.exitOpen = true
        tryVerify(function () { return dialog.item !== null })
        verify(!findChild(dialog.item, "dialogOther").visible)
        win.destroy()
        AppState.setPhase("loading")
        AppState.setSetting("deck.enabled", "1")
        win = c.createObject(null, {startHidden: true})
        AppState.setPhase("ready")
        wait(50)
        compare(win.visible, false)
    }

    function test_main_window_hides() {
        var c = Qt.createComponent("EmuStart", "Main")
        win = c.createObject(null)
        tryCompare(win, "visible", true)
        win.close()
        tryCompare(win, "visible", false)
        AppState.setGameMenu("menu")   // Home w grze: okno na czas menu
        compare(win.visible, true)
        AppState.setGameMenu("")
        compare(win.visible, false)
        AppState.setSetting("deck.enabled", "0")
        compare(win.visible, true)
    }
}
