import QtQuick
import QtQuick.Window
import QtTest
import EmuStart

// Biblioteka bez myszy (SPECIFICATION §11): pulpit (panel + siatka) i TV (Cover Flow) samą klawiaturą
// odwzorowaną jak pad; model: filtr i wyszukiwanie. Dane: tst_main.cpp (70 gier).
TestCase {
    id: tc
    name: "Library"
    when: windowShown
    width: 1280
    height: 720

    property var win: null

    function init() {
        AppState.tv = false
        AppState.navigation.showAll()
        AppState.library.filter = ""
        AppState.library.search = ""
        AppState.setSetting("library.show", "all")
        AppState.setSetting("library.hidden", "")
        AppState.setSetting("library.hide", "")
        AppState.setSetting("library.sort", "title")
        AppState.setSetting("library.filters", "")
        AppState.setSetting("profile", "desktop")
        var component = Qt.createComponent("EmuStart", "Main")
        compare(component.status, Component.Ready, component.errorString())
        win = component.createObject(null)
        verify(win !== null)
        tryVerify(function () { return win.visible }, 5000)
        // Klawisze trafiają do aktywnego okna: bez tego trafiają do okna poprzedniego testu.
        win.requestActivate()
        tryVerify(function () { return win.active }, 5000)
        tryVerify(function () { return screen().item !== null })
    }

    function cleanup() {
        if (win) win.destroy()
        win = null
        AppState.setSetting("profile", "desktop")
        AppState.setSetting("look.touch_view", "board")
        AppState.touch = false
        AppState.tv = false
        AppState.foldersAsk = false
        AppState.folders = {}
    }

    function screen() { return findChild(win.contentItem, "screen") }

    function key(k) {
        keyClick(k)
        wait(0)
    }

    function shot(name) {
        if (Samples.shotDir() === "") return
        win.width = 1920; win.height = 1080
        wait(700)
        grabImage(win.contentItem).save(Samples.shotDir() + "/" + name + ".png")
    }
    // U3: tablet z listą i siatką, samym palcem.
    function test_tablet_data() { return [{tag: "tablet_poziom", w: 1100, h: 720}, {tag: "tablet_pion", w: 720, h: 1100}] }
    function test_tablet(row) {
        function tap(name) { var i = findChild(win.contentItem, name); verify(i && i.visible, "nie ma czego dotknąć: " + name); mouseClick(i); wait(0) }
        function pic(name) {
            if (Samples.shotDir() === "") return
            wait(700)
            grabImage(win.contentItem).save(Samples.shotDir() + "/" + row.tag + "_siatka_" + name + ".png")
        }
        Samples.showGroups(true, true)
        AppState.touch = true; AppState.tv = true
        win.width = row.w; win.height = row.h
        tryVerify(function () { return AppState.board && screen().item.grid !== undefined })
        AppState.navigation.showAll()
        var grid = screen().item.grid
        tryVerify(function () { return grid.activeFocus && grid.count > 0 })
        wait(50)
        verify(grid.columns >= 3, "kolumn: " + grid.columns)
        for (const n of ["searchField", "filterButton", "sortButton", "railQueue", "railTv", "railSettings", "rail_Serie"]) {
            var i = findChild(win.contentItem, n), p = i.mapToItem(win.contentItem, 0, 0)
            verify(p.x >= 0 && p.x + i.width <= row.w && p.y >= 0 && p.y + i.height <= row.h && i.height >= 48, n + " poza ekranem albo za mały")
        }
        pic("wszystkie")
        // Dział z platformami.
        tap("rail_PC")
        compare(AppState.library.filter, "fam:pc")
        tap("platform_src:gog")
        compare(AppState.library.filter, "src:gog")
        verify(findChild(win.contentItem, "rail_PC").current)
        pic("gog")
        var strip = findChild(win.contentItem, "platformChips")
        win.width = 620; win.height = 1100  // wąsko: wybrana platforma nie może zostać poza paskiem
        strip.width = 200
        tryVerify(function () { var c = findChild(win.contentItem, "platform_src:gog"); return c.x >= strip.contentX && c.x + c.width <= strip.contentX + strip.width + 1 }, 3000, "wybrana platforma poza paskiem")
        strip.width = Qt.binding(function () { return strip.parent.width })
        win.width = row.w; win.height = row.h
        mousePress(findChild(win.contentItem, "platform_src:gog"))
        tryVerify(function () { return findChild(win.contentItem, "platformMenu") !== null }, 3000, "przytrzymanie platformy")
        mouseRelease(findChild(win.contentItem, "platform_src:gog"))
        compare(AppState.library.filter, "src:gog")
        tap("bar_close")
        tryVerify(function () { return grid.activeFocus })
        // Szukanie w polu, bez osobnego okna.
        tap("searchField")
        verify(findChild(win.contentItem, "searchField").activeFocus)
        keyClick("0"); keyClick("1"); keyClick(Qt.Key_Return)
        compare(AppState.library.search, "01")
        verify(grid.activeFocus)
        tap("searchClear")
        compare(AppState.library.search, "")
        tap("sortButton")
        tryVerify(function () { return findChild(win.contentItem, "row_new") !== null })
        tap("bar_close"); tap("bar_close")
        tryVerify(function () { return grid.activeFocus })
        // Przytrzymanie gry: menu, a wybór otwiera od razu właściwe okno.
        mousePress(grid, 60, 80)
        tryVerify(function () { return findChild(win.contentItem, "heldMenu") !== null }, 3000, "przytrzymanie gry")
        mouseRelease(grid, 60, 80)
        verify(win.details === null, "przytrzymanie nie otwiera gry")
        pic("menu")
        tap("row_collections")
        tryVerify(function () { return win.details !== null && screen().item.grouping === "collections" })
        win.details = null
        tryVerify(function () { return screen().item.grid !== undefined })
        grid = screen().item.grid
        // Seria: wejście i powrót palcem.
        tap("rail_Serie")
        tryVerify(function () { return grid.count > 0 })
        pic("serie")
        mouseClick(grid, 60, 60)
        tryVerify(function () { return AppState.library.crumbs !== "" })
        pic("seria")
        tap("groupBack")
        compare(AppState.library.crumbs, "")
        // Jeden przycisk w obie strony.
        tap("railTv")
        tryVerify(function () { return !AppState.board && findChild(win.contentItem, "bar_grid") !== null })
        tap("bar_grid")
        tryVerify(function () { return AppState.board && screen().item.grid !== undefined })
        AppState.navigation.showAll()
        tap("railSettings")
        tryVerify(function () { return findChild(win.contentItem, "sectionTabs") !== null })
        tap("bar_back")
        tryVerify(function () { return screen().item.grid !== undefined })
        keyClick(Qt.Key_Back)
        tryVerify(function () { return win.exitOpen }, 3000, "„wstecz” na początku pyta o wyjście")
        win.exitOpen = false
        // Telefon nie ma tego widoku.
        win.width = 913; win.height = 420
        tryVerify(function () { return !AppState.board })
    }

    // A1-3: telefon i tablet w obu położeniach, samym palcem.
    function test_touch_data() {
        return [{tag: "telefon_poziom", w: 913, h: 420}, {tag: "telefon_pion", w: 420, h: 913},
                {tag: "tablet_poziom", w: 1100, h: 720}, {tag: "tablet_pion", w: 720, h: 1100}]
    }
    function test_touch(row) {
        function tap(item) { verify(item !== null && item.visible, "nie ma czego dotknąć"); mouseClick(item); wait(0) }
        function pic(name) {
            if (Samples.shotDir() === "") return
            wait(700)
            grabImage(win.contentItem).save(Samples.shotDir() + "/" + row.tag + "_" + name + ".png")
        }
        // Każdy przycisk ekranowy mieści się na ekranie i ma wysokość pod palec.
        function fits() {
            for (const b of ["touch_B", "touch_X", "touch_Y", "touch_START", "bar_back", "bar_exit", "bar_search", "bar_filter", "bar_queue", "bar_settings", "bar_close"]) {
                var i = findChild(win.contentItem, b)
                if (!i || !i.visible) continue
                var p = i.mapToItem(win.contentItem, 0, 0)
                verify(p.x >= 0 && p.x + i.width <= row.w + 1 && p.y >= 0 && p.y + i.height <= row.h + 1, b + " poza ekranem: " + p.x + "," + p.y)
                verify(i.height >= 44, b + " za niski")
            }
        }
        Samples.showGroups(true, true)
        AppState.setSetting("look.touch_view", "tv")
        AppState.touch = true
        AppState.tv = true
        AppState.navigation.reset()
        win.width = row.w; win.height = row.h
        tryVerify(function () { return screen().item.systems && screen().item.systems.activeFocus })
        wait(50)
        pic("menu"); fits()
        tap(findChild(win.contentItem, "bar_settings"))
        tryVerify(function () { return findChild(win.contentItem, "sectionTabs") !== null })
        AppState.setJobProgress("Pobieranie grafik", 1300, 5000, "items")
        var card = findChild(win.contentItem, "tvJob"), tabs = findChild(win.contentItem, "sectionTabs")
        tryVerify(function () { return card.visible })
        wait(0)
        verify(tabs.mapToItem(null, 0, 0).y >= card.y + card.height, "postęp zasłania ustawienia")
        pic("ustawienia"); fits()
        AppState.setJobFinished(true, "")
        tap(findChild(win.contentItem, "bar_back"))
        tryVerify(function () { return screen().item.systems && screen().item.systems.activeFocus })
        var at = AppState.navigation.position
        // A4-11: przewinięcie listy kategorii nie może jej otwierać.
        var sys = screen().item.systems
        mouseDrag(sys, sys.width * 0.75, sys.height * 0.5, -sys.width * 0.5, 0, Qt.LeftButton, Qt.NoModifier, 150)
        wait(200)
        verify(!screen().item.flow, "przewinięcie kategorii otworzyło ją zamiast tylko przewinąć")
        AppState.navigation.reset(); wait(200)
        mouseClick(screen().item.systems)  // środek karuzeli: otwiera
        wait(300)
        while (!screen().item.flow) { mouseClick(screen().item.systems); wait(300) }
        var flow = screen().item.flow
        tryVerify(function () { return flow.count > 0 })
        wait(300)
        // U4: opis zaznaczonej gry tylko na tablecie, bez ruszania okładek.
        var about = findChild(win.contentItem, "focusedAbout"), tall = flow.height
        compare(about.visible, row.tag.startsWith("tablet"))
        if (about.visible) {
            wait(500)
            var shown = AppState.library.get(flow.currentIndex).gameId
            Samples.takeGame({asked: shown, gameId: shown, description: "Opis gry z serwera.\n\nDrugi akapit. ".repeat(20)})
            tryVerify(function () { return about.text.startsWith("Opis gry z serwera. Drugi") }, 3000, "brak opisu")
            compare(flow.height, tall)
        }
        pic("gry"); fits()
        var first = flow.currentIndex
        mouseDrag(flow, flow.width * 0.85, flow.height * 0.4, -flow.width * 0.7, 0, Qt.LeftButton, Qt.NoModifier, 200)
        tryVerify(function () { return flow.currentIndex !== first && !flow.moving }, 3000, "przesunięcie palcem nie działa")
        AppState.setSetting("library.sort", "old")  // przykładowe gry mają jedną literę, ale różne lata
        wait(0)
        var letters = findChild(win.contentItem, "letters")
        verify(letters.groups.length > 1 && letters.visible, "brak paska liter")
        mouseClick(letters, letters.width - 3, letters.height / 2)
        compare(flow.currentIndex, letters.groups[letters.groups.length - 1].row)
        mouseDrag(letters, letters.width - 3, letters.height / 2, 6 - letters.width, 0)
        compare(flow.currentIndex, 0)
        pic("lata")
        AppState.padActive = true  // pad: wracają jego podpowiedzi, a pasek zostaje
        wait(0)
        verify(!letters.visible && findChild(win.contentItem, "touch_B") === null)
        AppState.padActive = false
        AppState.setSetting("library.sort", "title")
        tap(findChild(win.contentItem, "bar_search"))
        tryVerify(function () { return findChild(win.contentItem, "screenKeyboard") !== null })
        tap(findChild(findChild(win.contentItem, "screenKeyboard"), "bar_close"))
        tryVerify(function () { return flow.activeFocus }, 3000, "po szukaniu wraca lista gier")
        tap(findChild(win.contentItem, "bar_filter"))
        wait(200)
        pic("filtry")
        tap(findChild(win.contentItem, "row_search"))
        tryVerify(function () { return findChild(win.contentItem, "screenKeyboard") !== null })
        wait(0)
        pic("klawiatura")
        fits()
        verify(findChild(win.contentItem, "typedText").activeFocus, "systemowa klawiatura nie ma gdzie pisać")
        keyClick("p")
        compare(findChild(win.contentItem, "screenKeyboard").text, "p")
        tap(findChild(findChild(win.contentItem, "screenKeyboard"), "bar_close"))
        tryVerify(function () { return findChild(win.contentItem, "screenKeyboard") === null })
        keyClick(Qt.Key_Back)  // „wstecz” systemu
        tryVerify(function () { return flow.activeFocus })
        mouseClick(flow, flow.width / 2, flow.height * 0.4)
        tryVerify(function () { return win.details !== null }, 3000, "dotknięcie gry jej nie otwiera")
        pic("gra"); fits()
        AppState.touch = false
    }

    // A2-3: na niskim ekranie telefonu wiersz „Gdzie instalować gry” był przewinięty poza okno.
    function test_folders_touch_data() { return test_touch_data() }
    function test_folders_touch(row) {
        var root = "/storage/emulated/0"
        AppState.touch = true
        AppState.tv = true
        win.width = row.w; win.height = row.h
        AppState.folders = {"dir.roms": {path: root + "/EmuStartNew/roms"}, "dir.retroarch": {path: root + "/RetroArch"}, "dir.ps2": {path: root + "/Emu/Armsx2"}}
        AppState.foldersAsk = true
        var setup = findChild(win.contentItem, "folderSetup").item
        setup.read = function (p) { return {path: p || root, parent: root, folders: [root + "/Emu", root + "/RetroArch"], roots: [root]} }
        tryVerify(function () { return setup.activeFocus && !screen().enabled })
        var menuList = findChild(findChild(setup, "folderSetupMenu"), "moreList")
        tryVerify(function () { return findChild(setup, "row_go") !== null && menuList.contentHeight <= menuList.height + 1 }, 3000, "lista nie mieści się w oknie")
        if (Samples.shotDir() !== "") { wait(600); grabImage(win.contentItem).save(Samples.shotDir() + "/" + row.tag + "_foldery.png") }
        function whole(name, listOwner) {
            var i = findChild(setup, name), list = findChild(listOwner, "moreList")
            verify(i !== null, "nie ma wiersza " + name)
            var y = i.mapToItem(list, 0, 0).y
            verify(y >= -1 && y + i.height <= list.height + 1, name + " poza oknem: " + y + "+" + i.height + " z " + list.height)
            return i
        }
        for (const k of ["dir.roms", "dir.retroarch", "dir.ps2", "go"]) whole("row_" + k, findChild(setup, "folderSetupMenu"))
        mouseClick(findChild(setup, "row_dir.roms"))
        compare(setup.picking, "dir.roms")
        var browser = findChild(setup, "folderBrowserLoader").item
        wait(100)
        if (Samples.shotDir() !== "") { wait(600); grabImage(win.contentItem).save(Samples.shotDir() + "/" + row.tag + "_wybor.png") }
        whole("row_^", browser)
        mouseClick(whole("row_" + root + "/Emu", browser))
        mouseClick(whole("row_=", browser))
        compare(AppState.settings["dir.roms"], root + "/Emu")
        AppState.foldersAsk = false
        AppState.folders = {}
        tryVerify(function () { return screen().enabled })
    }

    function test_tv_menu_levels() {
        var nav = AppState.navigation
        Samples.showGroups(true, true)
        AppState.tv = true
        nav.reset()
        tryVerify(function () { return screen().item.systems && screen().item.systems.activeFocus })
        compare(nav.depth, 0)
        compare(nav.count, 8)
        shot("tv_menu")
        key(Qt.Key_Right)
        key(Qt.Key_Return)  // „Serie” od razu pokazują serie
        compare(AppState.library.filter, "grp:series")
        compare(nav.depth, 2)
        shot("tv_serie")
        key(Qt.Key_Escape)
        compare(nav.depth, 0)
        compare(nav.keyAt(nav.position), "grp:series")
        for (var n = nav.rowOf("fam:pc") - nav.position; n > 0; --n) key(Qt.Key_Right)
        key(Qt.Key_Return)
        compare(nav.heading, "PC")
        compare(nav.labelAt(0), "Wszystkie gry PC")
        shot("tv_pc")
        key(Qt.Key_Right)
        key(Qt.Key_Return)
        compare(nav.depth, 2)
        compare(AppState.library.filter, "src:steam")
        compare(findChild(screen().item, "crumbs").text, "PC › Steam")
        shot("tv_steam")
        key(Qt.Key_Escape)
        compare(nav.position, 1)
        key(Qt.Key_Escape)
        compare(nav.depth, 0)
        compare(nav.keyAt(nav.position), "fam:pc")
        Samples.showGroups(false)
        nav.showAll()
    }

    // 8-93: menu pulpitu stoi w miejscu, a otwarta kategoria ma pod sobą platformy.
    function test_desktop_menu_stays_and_opens_category() {
        var page = screen().item
        var nav = AppState.navigation
        Samples.showGroups(true, true)
        compare(nav.count, 8)
        var pick = function(key) {
            var row = nav.rowOf(key)
            verify(row >= 0)
            page.sidebar.forceLayout()
            var cell = page.sidebar.itemAtIndex(row)
            verify(cell !== null)
            mouseClick(cell, 60, cell.height / 2)
            wait(0)
        }
        shot("pulpit_wszystkie")
        pick("grp:series")
        compare(AppState.library.filter, "grp:series")
        shot("pulpit_serie")
        page.open(0)
        compare(findChild(page, "crumbs").text, "‹  Serie › " + AppState.library.crumbs)
        shot("pulpit_seria")
        pick("grp:collections")
        pick("fav:")
        compare(findChild(page, "crumbs").text, "Ulubione")
        verify(AppState.library.facet("platform").length > 1)
        pick("fam:console")
        verify(AppState.library.count > 20)
        verify(nav.count > 8 && nav.rowOf("grp:series") === 1)
        pick("sys:snes")
        compare(AppState.library.count, 20)
        compare(findChild(page, "crumbs").text, "Konsole › SNES")
        shot("pulpit_snes")
        AppState.setSetting("library.hide", "demo")
        compare(nav.gamesAt(nav.position), 19)
        AppState.library.genre = "platform"
        compare(nav.gamesAt(nav.position), AppState.library.count)
        Samples.showLibrary(false)
        compare(nav.keyAt(nav.position), "sys:snes")
        Samples.showLibrary(true)
        compare(nav.keyAt(nav.position), "sys:snes")
        AppState.setSetting("library.hidden", "sys:snes")
        compare(AppState.library.filter, "fam:console")
        compare(nav.keyAt(nav.position), "fam:console")
        compare(nav.gamesAt(nav.position), 8)
        compare(AppState.library.count, 8)
        Samples.showGroups(false)
    }

    // 8-93: długi tytuł traci środek, nie nazwę wydania na końcu.
    function test_desktop_caption_keeps_edition() {
        var page = screen().item
        tryVerify(function () { return page.grid.itemAtIndex(0) !== null })
        var caption = findChild(page.grid.itemAtIndex(0), "gameCaption")
        compare(caption.text, AppState.library.get(0).title)
        page.grid.itemAtIndex(0).title = "Bardzo Długi Tytuł Znanej Gry: Jeszcze Dłuższy Podtytuł Tej Gry - 30th Anniversary Edition"
        tryVerify(function () { return caption.text.endsWith("Edition") && caption.text.indexOf("…") > 0 })
        verify(!caption.truncated && caption.lineCount <= 2)
    }

    function test_model_filter_and_search() {
        compare(AppState.library.count, 70)
        compare(AppState.sources.labelAt(0), "Wszystkie")
        AppState.library.filter = "sys:snes"
        compare(AppState.library.count, 20)
        AppState.library.search = "sNeS 1"
        compare(AppState.library.count, 10)  // 10–19
        AppState.library.filter = "src:steam"
        AppState.library.search = ""
        compare(AppState.library.count, 12)
        compare(AppState.library.get(0).system, "Steam")
        compare(AppState.library.rowOf("gog:999"), -1)
    }

    // 8-110: pisanie nie przelicza biblioteki po każdej literze, a Enter szuka od razu.
    function test_desktop_search_waits_for_typing() {
        var page = screen().item
        var field = findChild(page, "searchField")
        verify(field)
        var changes = 0
        var count = function () { ++changes }
        AppState.library.searchChanged.connect(count)
        field.forceActiveFocus()
        for (var c of ["s", "n", "e", "s"])
            keyClick(c)
        compare(changes, 0)
        tryCompare(AppState.library, "search", "snes")
        compare(changes, 1)
        keyClick("1")
        keyClick(Qt.Key_Return)
        compare(AppState.library.search, "snes1")
        field.forceActiveFocus()
        keyClick("2")
        page.grid.forceActiveFocus()
        compare(AppState.library.search, "snes12")
        AppState.library.searchChanged.disconnect(count)
        AppState.library.search = ""
        compare(field.text, "")
    }

    function test_desktop_keyboard_walk_and_details() {
        var page = screen().item
        tryVerify(function () { return page.grid.activeFocus })
        compare(page.grid.currentIndex, 0)
        key(Qt.Key_Right); key(Qt.Key_Down)
        verify(page.grid.currentIndex === 1 + page.grid.columns)
        var expected = AppState.library.get(page.grid.currentIndex).title

        key(Qt.Key_Return)
        tryVerify(function () { return win.details !== null })
        var title = findChild(screen().item, "detailsTitle")
        compare(title.text, expected.toUpperCase())

        key(Qt.Key_Escape)
        tryVerify(function () { return win.details === null && screen().item.grid !== undefined })
        page = screen().item
        tryCompare(page.grid, "currentIndex", 1 + page.grid.columns)  // powrót na tę samą grę

        // Lewo z pierwszej kolumny → panel; Enter i kliknięcie zostają w panelu (8-123); prawo → siatka.
        key(Qt.Key_Left)
        key(Qt.Key_Left)
        verify(page.sidebar.activeFocus)
        for (var n = AppState.navigation.rowOf("fam:pc"); n > 0; --n) key(Qt.Key_Down)
        key(Qt.Key_Return)
        verify(page.sidebar.activeFocus)
        key(Qt.Key_Down); key(Qt.Key_Down)
        key(Qt.Key_Return)
        compare(AppState.library.filter, "src:gog")
        compare(AppState.library.count, 30)
        verify(page.sidebar.activeFocus)
        compare(page.sidebar.currentIndex, AppState.navigation.rowOf("src:gog"))
        page.grid.forceActiveFocus()
        page.sidebar.forceLayout()
        mouseClick(page.sidebar.itemAtIndex(AppState.navigation.rowOf("src:gog")))
        verify(page.sidebar.activeFocus)
        key(Qt.Key_Right)
        compare(AppState.library.filter, "src:gog")
        verify(page.grid.activeFocus)

        // Góra z pierwszego wiersza → wyszukiwanie; wpisany tekst filtruje.
        page.grid.currentIndex = 0
        key(Qt.Key_Up)
        verify(page.searchField.activeFocus)
        keyClick(Qt.Key_2); keyClick(Qt.Key_5)
        tryCompare(AppState.library, "count", 1)
        keyClick(" ")
        verify(page.searchField.activeFocus)
        compare(page.searchField.text, "25 ")
        compare(AppState.library.count, 1)
        key(Qt.Key_Down)
        verify(page.grid.activeFocus)
    }

    function test_tv_cover_flow_with_pad_keys_only() {
        AppState.tv = true
        tryVerify(function () { return screen().item.flow !== undefined })
        var page = screen().item
        tryVerify(function () { return page.flow.activeFocus })
        compare(page.flow.currentIndex, 0)
        key(Qt.Key_Right)
        compare(page.flow.currentIndex, 1, "po pierwszym")
        key(Qt.Key_Right)
        compare(page.flow.currentIndex, 2, "po drugim")
        key(Qt.Key_Left)
        compare(page.flow.currentIndex, 1)
        key(Qt.Key_Left); key(Qt.Key_Left)
        compare(page.flow.currentIndex, AppState.library.count - 1)  // zawija się jak karuzela

        // RB: następna pozycja, na końcu kategorii GOG; LB wraca do „Wszystkie”.
        var nav = AppState.navigation
        nav.back(); nav.choose(nav.rowOf("fam:pc")); nav.choose(0)
        tryVerify(function () { return screen().item && screen().item.flow !== undefined })
        page = screen().item
        var gog = nav.rowOf("src:gog")
        for (var n = 0; n < gog; ++n) key(Qt.Key_PageDown)
        compare(AppState.library.filter, "src:gog")
        compare(page.flow.currentIndex, 0)
        for (n = 0; n < gog; ++n) key(Qt.Key_PageUp)
        compare(AppState.library.filter, "fam:pc")
        AppState.navigation.showAll()

        // Kliknięcie myszą nie zmienia fokusu ani elementu (mysz nie steruje w TV).
        verify(!page.flow.interactive)
        mouseClick(page.flow, page.flow.width * 0.9, page.flow.height / 2)
        compare(page.flow.currentIndex, 0)

        key(Qt.Key_Return)
        tryVerify(function () { return win.details !== null })
        key(Qt.Key_Backspace)
        tryVerify(function () { return win.details === null && screen().item.flow !== undefined })
    }

    // 7-26: LT/RT skacze o literę, w liście po roku o rok, bez przewijania karuzeli; na pulpicie tak samo.
    function test_letter_jump() {
        AppState.library.filter = "src:gog"
        var grid = screen().item.grid
        tryVerify(function () { return grid.activeFocus })
        grid.currentIndex = 5
        key(Qt.Key_Plus)  // wszystkie na „G”: nie ma dokąd skoczyć
        compare(grid.currentIndex, 5)
        AppState.setSetting("library.sort", "old")
        grid.currentIndex = 0
        key(Qt.Key_Plus)
        compare(grid.currentIndex, 1)
        key(Qt.Key_Minus)
        compare(grid.currentIndex, 0)
        AppState.tv = true
        tryVerify(function () { return screen().item.flow !== undefined })
        var page = screen().item
        tryVerify(function () { return page.flow.activeFocus })
        page.jumpTo(5)
        key(Qt.Key_Plus)
        compare(page.flow.currentIndex, 6)
        verify(!page.flow.moving)
        key(Qt.Key_Minus)
        compare(page.flow.currentIndex, 5)
    }

    // 5c-36: powrót ze szczegółów stoi od razu na tej samej grze — bez przewijania karuzeli od pierwszej gry.
    function test_tv_return_from_details_without_scrolling() {
        AppState.tv = true
        tryVerify(function () { return screen().item.flow !== undefined })
        var page = screen().item
        var row = 40
        page.jumpTo(row)
        compare(page.flow.currentIndex, row)
        key(Qt.Key_Return)
        tryVerify(function () { return win.details !== null })
        key(Qt.Key_Backspace)
        tryVerify(function () { return win.details === null && screen().item.flow !== undefined })
        page = screen().item
        compare(page.flow.currentIndex, row)
        verify(!page.flow.moving, "karuzela nie animuje przejazdu")
        compare(page.flow.offset, (page.flow.count - row) % page.flow.count)
        compare(page.flow.highlightMoveDuration, 180)  // nawigacja lewo/prawo nadal z animacją
    }

    function test_tv_return_shows_background_of_same_game_at_once() {
        AppState.tv = true
        tryVerify(function () { return screen().item.flow !== undefined })
        var page = screen().item
        page.jumpTo(5)
        var id = AppState.library.get(5).gameId
        compare(page.settled.gameId, id)
        key(Qt.Key_Return)
        tryVerify(function () { return win.details !== null })
        key(Qt.Key_Escape)
        verify(win.details === null)
        verify(screen().item.flow !== undefined)
        compare(screen().item.settled.gameId, id)  // bez czekania: pierwsza gra z listy nie mignie
    }

    function test_desktop_return_from_details_shows_game() {
        var page = screen().item
        tryVerify(function () { return page.grid.activeFocus })
        page.grid.currentIndex = 69
        page.grid.positionViewAtIndex(69, GridView.Contain)
        key(Qt.Key_Return)
        tryVerify(function () { return win.details !== null })
        key(Qt.Key_Escape)
        tryVerify(function () { return win.details === null && screen().item.grid !== undefined })
        page = screen().item
        compare(page.grid.currentIndex, 69)
        var item = page.grid.itemAtIndex(69)
        verify(item !== null, "przywrócona gra w widoku")
        verify(item.y + item.height > page.grid.contentY && item.y < page.grid.contentY + page.grid.height)
    }

    // 7-20: przytrzymany klawisz (30 naciśnięć na sekundę) nie wyprowadza zaznaczenia poza ekran.
    function hold(view, k, times) {
        for (var i = 0; i < times; ++i) {
            keyClick(k)
            wait(33)
            var item = view.itemAtIndex(view.currentIndex)
            verify(item !== null, "wiersz " + view.currentIndex + " poza widokiem")
            verify(item.y + item.height > view.contentY && item.y < view.contentY + view.height,
                   "wiersz " + view.currentIndex + " poza ekranem")
        }
        wait(200)
        item = view.itemAtIndex(view.currentIndex)
        verify(item.y >= view.contentY - 1 && item.y + item.height <= view.contentY + view.height + 1, "wiersz ucięty")
    }

    // 8-25: okładki dochodzą w tle, a lista zostaje tam, gdzie gracz ją przewinął.
    function test_background_refresh_keeps_place() {
        var page = screen().item
        var grid = page.grid
        page.show(2)
        var chosen = page.currentKey
        grid.contentY = grid.cellHeight * 3 + 40
        var top = AppState.library.keyAt(3 * grid.columns)
        Samples.refreshLibrary(0)
        wait(50)
        compare(grid.contentY, grid.cellHeight * 3 + 40)
        compare(page.currentKey, chosen)
        Samples.refreshLibrary(grid.columns)
        wait(50)
        compare(AppState.library.count, 70 + grid.columns)
        compare(grid.contentY, grid.cellHeight * 4 + 40)
        compare(AppState.library.keyAt(4 * grid.columns), top)
        compare(page.currentKey, chosen)
        compare(grid.currentIndex, 2 + grid.columns)
        Samples.showLibrary(true)
        wait(50)
        compare(grid.contentY, grid.cellHeight * 3 + 40)
        AppState.tv = true
        tryVerify(function () { return screen().item && screen().item.flow !== undefined })
        page = screen().item
        page.jumpTo(5)
        chosen = page.currentKey
        Samples.refreshLibrary(3)
        wait(50)
        compare(page.currentKey, chosen)
        compare(page.flow.currentIndex, 8)
        Samples.showLibrary(true)
    }

    function test_desktop_selection_stays_on_screen() {
        win.height = 420
        var page = screen().item
        tryVerify(function () { return page.grid.activeFocus })
        verify(page.grid.contentHeight > page.grid.height)
        tryVerify(function () { return page.grid.cellHeight > page.grid.height })  // 8-28: rząd wyższy od okna też idzie za zaznaczeniem
        keyClick(Qt.Key_Down)
        compare(page.grid.contentY, page.grid.itemAtIndex(page.grid.currentIndex).y)
        keyClick(Qt.Key_Up)
        compare(page.grid.contentY, 0)
        win.height = 560
        tryVerify(function () { return page.grid.cellHeight < page.grid.height })
        hold(page.grid, Qt.Key_Down, 8)
        verify(page.grid.contentY > 0)
        hold(page.grid, Qt.Key_Up, 5)
        page.sidebar.forceActiveFocus()
        win.height = 272
        tryVerify(function () { return page.sidebar.contentHeight > page.sidebar.height })
        hold(page.sidebar, Qt.Key_Down, page.sidebar.count - 1)
        verify(page.sidebar.contentY > 0)
    }

    // 8-87: w TV kursor pojawia się po ruchu myszy i sam znika; na pulpicie jest zawsze.
    function test_tv_pointer_shows_on_move() {
        verify(!Samples.pointerHidden())
        AppState.tv = true
        verify(Samples.pointerHidden())
        mouseMove(win.contentItem, 300, 300)
        mouseMove(win.contentItem, 340, 320)
        tryVerify(function () { return !Samples.pointerHidden() })
        wait(1500)
        verify(!Samples.pointerHidden())
        tryVerify(function () { return Samples.pointerHidden() }, 4000)
        mouseMove(win.contentItem, 200, 200)
        tryVerify(function () { return !Samples.pointerHidden() })
        AppState.tv = false                 // zmiana widoku w trakcie: kursor zostaje na stałe
        wait(3300)
        verify(!Samples.pointerHidden())
    }

    // 8-113: Y otwiera kolejkę z każdego ekranu TV i wraca tam, skąd była otwarta.
    function test_queue_button_in_tv() {
        AppState.tv = true
        AppState.setQueue([{game: "gog:1", gameTitle: "Pierwsza gra", title: "Instalacja", state: "running", percent: 25, started: true},
                           {game: "gog:2", gameTitle: "Druga gra", title: "Instalacja", state: "paused", percent: 40, started: true}])
        compare(Input.queueHint.label, "Pobieranie (2)")
        tryVerify(function () { return screen().item && screen().item.flow !== undefined })
        shot("kolejka_tv_biblioteka")
        key(Qt.Key_Right)
        var row = screen().item.flow.currentIndex
        function openAndClose(name) {
            var before = screen().item
            key(Qt.Key_F3)
            tryVerify(function () { var q = findChild(win.contentItem, "queueMenu"); return q !== null && q.activeFocus }, 5000, name)
            compare(findChild(win.contentItem, "queueMenu").items.length, 2)
            shot("kolejka_tv_" + name)
            key(Qt.Key_Escape)
            tryVerify(function () { return findChild(win.contentItem, "queueMenu") === null && screen().activeFocus }, 5000, name)
            compare(screen().item, before)
        }
        openAndClose("z_biblioteki")
        compare(screen().item.flow.currentIndex, row)
        key(Qt.Key_Return)
        tryVerify(function () { return win.details !== null })
        openAndClose("ze_strony_gry")
        verify(win.details !== null)
        key(Qt.Key_Escape)
        tryVerify(function () { return win.details === null && screen().item.flow !== undefined })
        key(Qt.Key_Escape)
        tryVerify(function () { return screen().item.systems !== undefined })
        openAndClose("z_menu")
        AppState.tv = false                       // na pulpicie F3 niczego nie otwiera
        tryVerify(function () { return screen().item && screen().item.flow === undefined && screen().item.systems === undefined })
        key(Qt.Key_F3)
        verify(findChild(win.contentItem, "queueMenu") === null)
        AppState.setQueue([])
        compare(Input.queueHint.label, "Pobieranie")
    }

    // 8-66: kolejka z lewego panelu na pulpicie. W TV otwiera ją Y (8-113), jest też w Ustawieniach (8-87, tst_settings).
    function test_queue_entry() {
        AppState.tv = false
        AppState.setQueue([{game: "gog:1", gameTitle: "Pierwsza gra", title: "Instalacja", state: "running", percent: 25, started: true},
                           {game: "gog:2", gameTitle: "Druga gra", title: "Instalacja", state: "paused", percent: 40, started: true},
                           {game: "gog:3", gameTitle: "Trzecia gra", title: "Naprawa", state: "waiting", percent: -1, started: false}])
        tryVerify(function () { return screen() !== null && screen().item !== null })
        var page = screen().item
        compare(findChild(page, "queueLink").text, "Kolejka pobierania  (3)")
        mouseClick(findChild(page, "queueLink"))
        tryVerify(function () { return findChild(page, "queueMenu") !== null && findChild(page, "queueMenu").activeFocus })
        shot("kolejka_pulpit")
        key(Qt.Key_Down)
        key(Qt.Key_Return)
        shot("kolejka_pulpit_gra")
        key(Qt.Key_Escape)
        key(Qt.Key_Escape)
        tryVerify(function () { return findChild(page, "queueMenu") === null })
        AppState.setQueue([])
    }

    // 5c-35e: pulpit po powrocie ze szczegółów zostaje przy wybranym systemie (jak TV), nie wraca do „Wszystkie”.
    function test_desktop_return_from_details_keeps_filter() {
        var page = screen().item
        tryVerify(function () { return page.grid.activeFocus })
        AppState.library.filter = "fam:pc"
        page.choose(AppState.navigation.rowOf("src:gog"))
        compare(AppState.library.filter, "src:gog")
        key(Qt.Key_Return)
        tryVerify(function () { return win.details !== null })
        key(Qt.Key_Escape)
        tryVerify(function () { return win.details === null && screen().item.grid !== undefined })
        page = screen().item
        compare(AppState.library.filter, "src:gog")
        compare(page.sidebar.currentIndex, AppState.navigation.rowOf("src:gog"))
    }

    // 6b-18: filtr zainstalowanych i ukryte systemy.
    function test_show_filter_and_hidden_systems() {
        var page = screen().item
        tryVerify(function () { return page.grid.activeFocus })
        AppState.library.filter = ""
        findChild(page, "showFilter").activated()  // 8-37: lista wyboru zamiast ślepego przełączania
        tryVerify(function () { return findChild(page, "libraryFilter") !== null })
        compare(findChild(page, "libraryFilter").facet, "show")
        page.filterOpen = false
        function pick(v) { AppState.setSetting("library.show", v) }
        pick("installed")
        compare(AppState.library.count, 0)  // bez rdzenia nic nie jest zainstalowane
        var empty = findChild(page, "emptyLibrary")
        verify(empty.visible)
        compare(empty.reason, "filters")
        verify(findChild(page, "chip_show").visible)
        AppState.library.search = "zzz"
        empty.act()                          // „Resetuj widok”
        compare(AppState.settings.show, "all")
        compare(AppState.library.search, "")
        compare(AppState.library.count, 70)
        verify(!empty.visible && !findChild(page, "viewChips").visible)
        pick("missing")
        compare(AppState.library.count, 70)
        pick("played")
        compare(AppState.library.count, 0)
        pick("unplayed")
        compare(AppState.library.count, 70)
        pick("all")

        compare(AppState.systems.length, AppState.sources.count - 3)  // bez „Wszystkie”, PC i Konsol
        verify(!AppState.systems.some(function (s) { return s.key.startsWith("fam:") }))
        AppState.setSetting("library.hidden", "sys:snes")
        compare(AppState.library.count, 50)
        compare(AppState.sources.rowOf("sys:snes"), -1)
        verify(AppState.systems.some(function (s) { return s.key === "sys:snes" && !s.shown }))
        AppState.setSetting("library.hidden", "")
        compare(AppState.library.count, 70)
    }

    // 6b-20: ukrywane rodzaje gier, filtry i sortowanie w modelu.
    // 8-4: po zawężeniu listy zaznaczenie nie może zostać poza jej końcem.
    function test_desktop_selection_survives_shorter_list() {
        var page = screen().item
        tryVerify(function () { return page.grid.activeFocus })
        page.grid.currentIndex = 60
        AppState.library.search = "sNeS 1"
        tryCompare(page.grid, "count", 10)
        tryCompare(page.grid, "currentIndex", 0)
        verify(page.grid.currentItem)
        AppState.library.search = ""
        tryCompare(page.grid, "count", 70)
        page.grid.currentIndex = 60
        AppState.library.genre = "platform"
        tryCompare(page.grid, "count", 11)
        tryCompare(page.grid, "currentIndex", 0)
        page.grid.currentIndex = 5
        AppState.library.clearFilters()
        wait(50)
        compare(page.grid.currentIndex, 5)  // nadal na liście: zostaje
    }

    function test_tv_selection_survives_shorter_list() {
        AppState.setSetting("profile", "tv")
        tryVerify(function () { return screen().item && screen().item.flow !== undefined })
        var flow = screen().item.flow
        flow.currentIndex = 60
        AppState.library.genre = "platform"
        tryCompare(flow, "count", 11)
        tryCompare(flow, "currentIndex", 0)
        verify(screen().item.current !== null)
        AppState.library.clearFilters()
    }

    function test_hidden_kinds_filters_and_sort() {
        var lib = AppState.library
        AppState.setSetting("library.hide", "demo,beta")
        compare(lib.count, 69)
        compare(AppState.sources.gamesAt(AppState.sources.rowOf("sys:snes")), 19)
        AppState.setSetting("library.hide", "")
        compare(lib.count, 70)

        lib.genre = "platform"  // „Platform” z LaunchBox i „Platformer” z GOG to jeden gatunek
        compare(lib.count, 11)
        compare(lib.activeFilters, 1)
        lib.players = "2"
        compare(lib.count, 2)
        var genres = lib.facet("genre")  // liczby wśród gier z pozostałych filtrów
        compare(genres.map(function (g) { return g.key + g.games }).sort().join(), "action3,platform2,puzzle3")
        compare(lib.facetLabel("genre", "platform"), "Platformowe")
        lib.clearFilters()
        compare(lib.activeFilters, 0)
        lib.decade = "2020"
        compare(lib.count, 1)
        compare(lib.facetLabel("decade", "2020"), "2020–2029")
        lib.clearFilters()

        AppState.setSetting("library.sort", "new")
        compare(lib.get(0).year, 2020)
        AppState.setSetting("library.sort", "old")
        compare(lib.get(0).year, 1991)
        AppState.setSetting("library.sort", "title")
        compare(lib.get(0).title, "Gra GOG 01")
    }

    // 8-32: region, producent, grane, nowe sortowania i filtry pamiętane osobno dla platformy.
    function test_filters_per_platform_and_played() {
        var lib = AppState.library
        lib.filter = "sys:snes"
        var all = lib.count
        compare(lib.facet("developer").map(function (d) { return d.key + d.games }), ["Konami" + (all - 3), "Capcom3"])
        compare(lib.facet("region").map(function (r) { return r.label }), ["Japonia", "USA"])
        lib.developer = "Capcom"
        lib.region = "USA"
        compare(lib.count, 1)
        compare(lib.get(0).title, "Gra SNES 02")
        lib.filter = "sys:psx"
        compare(lib.activeFilters, 0)
        compare(lib.count, 8)
        lib.filter = "sys:snes"
        compare(lib.activeFilters, 2)
        compare(JSON.parse(AppState.settings.filters)["sys:snes"].region, "USA")
        lib.clearFilters()
        compare(AppState.settings.filters, "")
        AppState.setSetting("library.filters", JSON.stringify({"sys:snes": {developer: "Capcom"}}))  // z konta
        compare(lib.count, 3)
        lib.clearFilters()

        AppState.setSetting("library.sort", "size")
        verify(lib.get(0).title > lib.get(1).title)
        AppState.setPlayed(({}))
        var a = lib.keyAt(5), b = lib.keyAt(9), played = {}
        played[a] = [100, 50]
        played[b] = [200, 10]
        AppState.setPlayed(played)
        AppState.setSetting("library.sort", "recent")
        compare([lib.keyAt(0), lib.keyAt(1)], [b, a])
        verify(lib.get(2).title < lib.get(3).title)  // bez daty: według tytułu
        AppState.setSetting("library.sort", "time")
        compare([lib.keyAt(0), lib.keyAt(1)], [a, b])
        AppState.setSetting("library.show", "played")
        compare(lib.count, 2)
        AppState.setSetting("library.show", "unplayed")
        compare(lib.count, all - 2)
        AppState.setSetting("library.show", "all")
        AppState.setSetting("library.sort", "title")
        AppState.setPlayed(({}))
        lib.filter = ""
    }

    function test_filter_panel_with_pad_data() {
        return [{tag: "pulpit", tv: false}, {tag: "tv", tv: true}]
    }
    function test_filter_panel_with_pad(data) {
        AppState.setSetting("profile", data.tv ? "tv" : "desktop")
        tryVerify(function () { return screen().item && (data.tv ? screen().item.flow : screen().item.grid) })
        var page = screen().item
        if (data.tv) { tryVerify(function () { return page.flow.activeFocus }); key(Qt.Key_F2) }
        else { findChild(page, "filterButton").activated() }
        tryVerify(function () { return findChild(page, "libraryFilter") !== null })
        var panel = findChild(page, "libraryFilter")
        tryVerify(function () { return panel.activeFocus })
        // 8-87: okno na środku, „Pokazuj gry” pierwsze, bez kolejki i ukrytych platform.
        var box = findChild(panel, "morePanel")
        verify(Math.abs(box.x + box.width / 2 - panel.width / 2) < 1 && Math.abs(box.y + box.height / 2 - panel.height / 2) < 1)
        verify(box.x > 0 && box.y > 0)
        compare(panel.items.map(function (i) { return i.key }).filter(function (k) { return ["show", "search", "sort", "platform", "genre", "decade", "players", "region", "developer", "clear"].indexOf(k) < 0 }).length, 0)
        compare(panel.items[0].key, "show")
        if (Samples.shotDir() !== "") { wait(300); grabImage(win.contentItem).save(Samples.shotDir() + "/filtry_okno_" + data.tag + ".png") }
        if (data.tv) {  // 7-34: szukanie z pada; klawiatura pisze, START kończy
            key(Qt.Key_Down)
            key(Qt.Key_Return)
            tryVerify(function () { var k = findChild(page, "screenKeyboard"); return k && k.activeFocus })
            var board = findChild(page, "screenKeyboard")
            key(Qt.Key_Down); key(Qt.Key_Return); key(Qt.Key_Up)  // a
            compare(board.text, "a")
            key(Qt.Key_Minus); key(Qt.Key_Return); key(Qt.Key_F2); key(Qt.Key_F3)
            compare(board.text, "a ")
            if (Samples.shotDir() !== "") { wait(300); grabImage(win.contentItem).save(Samples.shotDir() + "/tv_klawiatura.png") }
            board.text = "Steam 0"
            key(Qt.Key_F10)
            tryVerify(function () { return panel.activeFocus && !panel.typing })
            compare(AppState.library.search, "Steam 0")
            verify(AppState.library.count > 0 && AppState.library.count < 70)
            compare(panel.current, 1)
            AppState.library.search = ""
            panel.current = 1
        }
        key(Qt.Key_Down); key(Qt.Key_Down); key(Qt.Key_Down); key(Qt.Key_Return)  // Gatunek
        compare(panel.facet, "genre")
        if (Samples.shotDir() !== "") { wait(300); grabImage(win.contentItem).save(Samples.shotDir() + "/filtry_" + data.tag + ".png") }
        key(Qt.Key_Escape)                                // B: poziom wyżej, panel zostaje
        compare(panel.facet, "")
        verify(page.filterOpen)
        compare(panel.current, data.tv ? 4 : 3)
        key(Qt.Key_Return); key(Qt.Key_Down); key(Qt.Key_Return)
        compare(AppState.library.genre, "action")
        compare(AppState.library.count, 10)
        compare(panel.current, data.tv ? 4 : 3)
        compare(panel.items[data.tv ? 4 : 3].value, "Akcja")
        if (Samples.shotDir() !== "") { wait(300); grabImage(win.contentItem).save(Samples.shotDir() + "/filtry_lista_" + data.tag + ".png") }
        key(Qt.Key_Escape)
        tryVerify(function () { return !page.filterOpen })
        AppState.library.clearFilters()
        compare(AppState.library.count, 70)
    }

    // 6b-14: bez serwera znikają źródła bez zainstalowanych gier; zaznaczenie i filtr zostają zgodne.
    function test_offline_library_keeps_selection_consistent_data() {
        return [{tag: "pulpit", tv: false}, {tag: "tv", tv: true}]
    }
    function test_offline_library_keeps_selection_consistent(row) {
        AppState.tv = row.tv
        tryVerify(function () { return screen().item[row.tv ? "flow" : "grid"] !== undefined })
        var page = screen().item
        var selected = function () { return row.tv ? page.systemIndex : page.sidebar.currentIndex }
        var note = findChild(page, "offlineNote")
        verify(!note.visible)

        AppState.library.filter = "src:gog"
        AppState.setPhase("offline")
        Samples.showLibrary(false)
        verify(note.visible)
        compare(AppState.library.filter, "src:gog")
        compare(selected(), AppState.navigation.rowOf("src:gog"))
        compare(AppState.library.count, 0)

        // Filtr, który został, ma ten sam klucz pod innym numerem po powrocie serwera.
        AppState.library.filter = "fam:console"
        var snes = AppState.navigation.rowOf("sys:snes")
        if (row.tv) page.selectSystem(snes)
        else page.choose(snes)
        compare(AppState.library.filter, "sys:snes")
        AppState.setPhase("ready")
        Samples.showLibrary(true)
        verify(!note.visible)
        compare(AppState.library.filter, "sys:snes")
        compare(AppState.navigation.keyAt(selected()), "sys:snes")
        compare(AppState.library.count, 20)
    }

    function test_cover_not_reloaded_on_focus_change() {
        // 5c-17: fokus zmienia ramkę kafelka; rozmiar dekodowania okładki musi zostać ten sam (inaczej miganie).
        var c = Qt.createComponent("EmuStart", "CoverTile")
        compare(c.status, Component.Ready, c.errorString())
        var tile = createTemporaryObject(c, win.contentItem, {width: 300, height: 400, title: "Gra"})
        var art = findChild(tile, "coverArt")
        var before = art.sourceSize
        tile.focused = true
        compare(art.sourceSize, before)
        verify(art.width < 300)  // ramka fokusu zmniejsza obszar, a dekodowanie zostaje
    }

    function test_cover_is_not_cropped() {
        // 7-9: pudełka bywają poziome; okładka widoczna w całości, ramka na jej brzegu.
        var c = Qt.createComponent("EmuStart", "CoverTile")
        var svg = "data:image/svg+xml;utf8,<svg xmlns='http://www.w3.org/2000/svg' width='600' height='400'><rect width='600' height='400' fill='red'/></svg>"
        var tile = createTemporaryObject(c, win.contentItem, {width: 300, height: 400, title: "Gra", cover: svg})
        var art = findChild(tile, "coverArt")
        tryCompare(art, "status", Image.Ready)
        verify(art.paintedWidth <= art.width)
        verify(Math.abs(art.paintedWidth / art.paintedHeight - 1.5) < 0.02)
        compare(tile.border.width, 0)
    }

    function test_platform_badge_on_cover() {
        // 7-22: nazwa platformy na okładce, także długa i na poziomym pudełku; bez `badge` jej nie ma.
        var c = Qt.createComponent("EmuStart", "CoverTile")
        var row = createTemporaryQmlObject("import QtQuick; Row { x: 300; y: 150; spacing: 24 }", win.contentItem)
        var names = [["GOG", 300, 400], ["MASTERSYSTEM", 600, 400], ["BARDZO DŁUGA NAZWA PLATFORMY", 300, 400]]
        for (var i = 0; i < names.length; ++i) {
            var svg = "data:image/svg+xml;utf8,<svg xmlns='http://www.w3.org/2000/svg' width='" + names[i][1] + "' height='" + names[i][2]
                      + "'><rect width='600' height='400' fill='steelblue'/></svg>"
            var tile = c.createObject(row, {width: 160, height: 240, title: "Gra", system: names[i][0], cover: svg, textSize: 17, badge: true})
            tryCompare(findChild(tile, "coverArt"), "status", Image.Ready)
            var badge = findChild(tile, "platformBadge")
            verify(badge.visible)
            verify(badge.width <= tile.width)
        }
        if (Samples.shotDir() !== "") { wait(300); grabImage(win.contentItem).save(Samples.shotDir() + "/plakietka.png") }
        // 8-89: logo zamiast napisu, na całą szerokość okładki; bez okładki też, a zepsute logo zostawia napis.
        var logo = "data:image/svg+xml;utf8,<svg xmlns='http://www.w3.org/2000/svg' width='300' height='60'><rect width='300' height='60' fill='white'/></svg>"
        for (var k = 0; k < row.children.length; ++k) {
            var t = row.children[k], strip = findChild(t, "platformBadge")
            t.platformLogo = logo
            tryVerify(function () { return t.logoShown })
            compare(Math.round(strip.width), Math.round(findChild(t, "coverArt").paintedWidth))
            verify(strip.height < t.height / 5)
        }
        if (Samples.shotDir() !== "") { wait(300); grabImage(win.contentItem).save(Samples.shotDir() + "/logo_platformy.png") }
        var bare = c.createObject(row, {width: 160, height: 240, title: "Gra", system: "SNES", platformLogo: logo})
        tryVerify(function () { return bare.logoShown })
        verify(findChild(bare, "platformBadge").visible)
        bare.platformLogo = "data:image/png;base64,AAAA"
        tryVerify(function () { return !bare.logoShown })
        verify(!findChild(bare, "platformBadge").visible)
        tile.platformLogo = ""
        verify(!findChild(tile, "groupName").visible)
        // 7-23: kafelek grupy ma na okładce nazwę, najwyżej w dwóch wierszach, i liczbę gier.
        tile.system = "12 gier"
        tile.title = "Bardzo długa nazwa serii gier, która nie mieści się w dwóch wierszach"
        tile.named = true
        verify(findChild(tile, "groupName").visible)
        compare(findChild(tile, "groupName").lineCount, 2)
        verify(badge.width <= tile.width && badge.height < tile.height / 2)
        if (Samples.shotDir() !== "") { wait(300); grabImage(win.contentItem).save(Samples.shotDir() + "/nazwa_serii.png") }
        tile.badge = false
        verify(!badge.visible)
    }

    // 7-12: obok siebie ruszają się wszystkie wybrane animowane okładki, nie tylko zaznaczona.
    function motionOf(item, gameId) {
        if (item.objectName === "coverMotion" && item.gameId === gameId)
            return item
        for (var i = 0; i < item.children.length; ++i) {
            var found = motionOf(item.children[i], gameId)
            if (found)
                return found
        }
        return null
    }
    function bothMove() {
        var a = motionOf(screen().item, "gog:1"), b = motionOf(screen().item, "gog:2")
        if (!a || !b || !a.ready || !b.ready || a.paused || b.paused)
            return false
        var fa = a.shownFrames, fb = b.shownFrames
        for (var i = 0; i < 20 && (a.shownFrames === fa || b.shownFrames === fb); ++i)
            wait(20)
        return a.shownFrames !== fa || b.shownFrames !== fb
    }
    function test_all_visible_animated_covers_move() {
        Samples.motion(true)
        for (var tv = 0; tv < 2; ++tv) {
            AppState.tv = tv === 1
            tryVerify(function () { return screen().item && (screen().item.flow !== undefined) === (tv === 1) })
            if (tv === 1)
                screen().item.flow.currentIndex = AppState.library.rowOf("gog:1")
            tryVerify(bothMove, 5000)
            verify(!motionOf(screen().item, "gog:3").ready)  // bez wyboru okładka stoi
            // 8-28: okładka zostaje pod animacją, aż ta całkiem ją zasłoni; inaczej kafelek miga na czarno.
            var moving = motionOf(screen().item, "gog:1"), art = findChild(moving.parent, "coverArt")
            compare(art.visible, art.status === Image.Ready && moving.opacity < 1)
            tryCompare(moving, "opacity", 1)
            verify(!art.visible)
        }
        Samples.motionActive(false)  // gra albo nieaktywne okno
        verify(motionOf(screen().item, "gog:1").paused && motionOf(screen().item, "gog:2").paused)
        Samples.motionActive(true)
        verify(!motionOf(screen().item, "gog:1").paused)
        AppState.setSetting("look.animations", "0")
        compare(motionOf(screen().item, "gog:1").source.toString(), "")
        AppState.setSetting("look.animations", "1")
        Samples.motion(false)
    }
    function test_tv_hero_moves_unless_player_chose_still() {
        AppState.tv = true
        tryVerify(function () { return screen().item.flow !== undefined })
        var page = screen().item
        page.flow.currentIndex = AppState.library.rowOf("gog:1")
        Samples.motion(true)
        var motion = findChild(findChild(page, "hero"), "heroMotion")
        tryVerify(function () { return motion.ready && !motion.paused }, 5000)
        Samples.motion(true, true)
        verify(!AppState.motion.may("gog:1", "hero"))
        compare(motion.source.toString(), "")
        Samples.motion(false)
    }
    // Serwis prosi o przerwę: następna gra już go nie pyta.
    function test_animations_respect_service_pause() {
        AppState.library.filter = "sys:psx"
        AppState.setSetting("look.animations", "1")
        Samples.motionRefused()
        AppState.motion.want("gog:1", "Gra", 0, "hero")
        tryVerify(function () { return Samples.motionAsked() === 1 && AppState.motion.preparing === 0 })
        AppState.motion.want("gog:2", "Gra druga", 0, "hero")
        tryCompare(AppState.motion, "preparing", 0)
        compare(Samples.motionAsked(), 1)
        Samples.motion(false)
    }
    // Uruchomienie gry przerywa zaczęte przygotowanie, a po powrocie animacja przygotuje się od nowa.
    function test_starting_game_stops_preparation() {
        AppState.library.filter = "sys:psx"
        Samples.motionSlow()
        AppState.motion.want("gog:1", "Gra", 0, "cover")
        tryVerify(function () { return Samples.motionDownloading() === 1 })
        Samples.motionActive(false)
        Samples.motionRelease()
        tryCompare(AppState.motion, "preparing", 0)
        compare(Samples.motionDecoded(), 0)
        Samples.motionActive(true)
        AppState.motion.want("gog:1", "Gra", 0, "cover")
        tryVerify(function () { return AppState.motion.file("gog:1", "cover").toString() !== "" })
        Samples.motion(false)
    }
    function test_animations_keep_disk_limit() {
        AppState.library.filter = "sys:psx"  // widok nie zgłasza okładek z wyborem
        Samples.motion(true)
        AppState.motion.want("gog:1", "Gra", 0, "cover")
        tryVerify(function () { return AppState.motion.file("gog:1", "cover").toString() !== "" })
        Samples.motionLimit()
        AppState.motion.want("gog:2", "Gra", 0, "cover")
        tryVerify(function () { return AppState.motion.file("gog:2", "cover").toString() !== "" })
        compare(AppState.motion.file("gog:1", "cover").toString(), "")
        compare(Samples.motionFiles(), 1)
        Samples.motion(false)
    }

    function test_tv_hero_logo_and_low_cover_flow() {
        // 5c-19: tło i logo bieżącej gry, cover flow tuż nad tytułem, linia systemu biała.
        AppState.tv = true
        tryVerify(function () { return screen().item.flow !== undefined })
        var page = screen().item
        page.flow.currentIndex = AppState.library.rowOf("gog:1")
        tryVerify(function () { return findChild(page, "gameLogo").source.toString() === "image://es/" + "c".repeat(64) })
        // 5c-21: domyślnie średnie logo (1,15 × 26% szerokości bezpiecznego obszaru).
        var logo = findChild(page, "gameLogo")
        verify(Math.abs(logo.width - logo.parent.width * 0.26 * 1.15) < 1)
        compare(findChild(page, "hero").source.toString(), "image://es/" + "b".repeat(64))
        page.flow.currentIndex = AppState.library.rowOf("gog:2")
        verify(page.scrolling)                // 6b-18: szybkie kroki nie wczytują tła i logo
        compare(findChild(page, "gameLogo").source.toString(), "image://es/" + "c".repeat(64))
        tryVerify(function () { return findChild(page, "gameLogo").source.toString() === "" })
        compare(findChild(page, "focusedMeta").color, Theme.text)
        var title = findChild(page, "focusedTitle")
        verify(page.flow.mapToItem(null, 0, page.flow.height).y <= title.mapToItem(null, 0, 0).y)
        verify(page.flow.mapToItem(null, 0, 0).y > page.height * 0.2)  // góra ekranu wolna dla tła i logo
    }

    // 7-0: B w bibliotece TV otwiera wybór platformy, A pokazuje jej gry, logo gdy jest na dysku.
    function test_tv_platforms() {
        AppState.tv = true
        tryVerify(function () { return screen().item.flow !== undefined })
        key(Qt.Key_Escape)
        tryVerify(function () { return screen().item.systems !== undefined })
        var page = screen().item
        compare(page.systems.count, 8)
        compare(page.systems.currentIndex, 0)
        // 8-87: każda pozycja ma własne logo.
        var picture = findChild(page.systems.currentItem, "platformLogo")
        compare(picture.source.toString(), "qrc:/emustart/menu/all.png")
        tryCompare(picture, "status", Image.Ready)
        for (var n = AppState.navigation.rowOf("fam:pc"); n > 0; --n) key(Qt.Key_Right)
        compare(AppState.navigation.keyAt(page.systems.currentIndex), "fam:pc")
        picture = findChild(page.systems.currentItem, "platformLogo")
        compare(picture.source.toString(), "qrc:/emustart/menu/pc.png")
        tryCompare(picture, "status", Image.Ready)
        if (Samples.shotDir() !== "") {
            win.width = 1920; win.height = 1080
            wait(700)
            grabImage(win.contentItem).save(Samples.shotDir() + "/platformy_kategorie.png")
        }
        key(Qt.Key_Return)
        // 8-84: w kategorii każda pozycja ma swój napis, nie powtórzone logo kategorii.
        for (const [entry, name] of [["fam:pc", "pc-all"]]) {
            page.systems.currentIndex = AppState.navigation.rowOf(entry)
            compare(findChild(page.systems.currentItem, "platformLogo").source.toString(), "qrc:/emustart/menu/" + name + ".png")
        }
        if (Samples.shotDir() !== "") { wait(700); grabImage(win.contentItem).save(Samples.shotDir() + "/platformy_pc.png") }
        page.systems.currentIndex = AppState.navigation.rowOf("src:gog")
        compare(AppState.navigation.keyAt(page.systems.currentIndex), "src:gog")
        picture = findChild(page.systems.currentItem, "platformLogo")
        compare(picture.source.toString(), "image://es/" + "d".repeat(64))  // prawdziwe logo, bez własnego rysunku
        if (Samples.shotDir() !== "") {
            win.width = 1920; win.height = 1080
            wait(500)
            grabImage(win.contentItem).save(Samples.shotDir() + "/platformy_gog.png")
        }
        key(Qt.Key_Escape)
        page.systems.currentIndex = AppState.navigation.rowOf("fam:console")
        key(Qt.Key_Return)
        page.systems.currentIndex = AppState.navigation.rowOf("sys:snes")
        compare(findChild(page.systems.currentItem, "platformLogo").source.toString(), "image://es/" + "e".repeat(64))
        var info = findChild(page, "platformInfo")
        verify(info.text.indexOf("20") >= 0)
        win.width = 1920; win.height = 1080
        tryCompare(info.font, "pixelSize", 18)
        win.width = 3840; win.height = 2160
        tryCompare(info.font, "pixelSize", 36)
        win.width = 1280; win.height = 720
        key(Qt.Key_Return)
        tryVerify(function () { return screen().item.flow !== undefined })
        compare(AppState.library.filter, "sys:snes")
        compare(AppState.library.count, 20)
        key(Qt.Key_Escape)  // powrót na wybraną platformę
        tryVerify(function () { return screen().item.systems !== undefined })
        compare(AppState.navigation.keyAt(screen().item.systems.currentIndex), "sys:snes")
        AppState.navigation.showAll()
    }

    // 8-87: każda pozycja menu ma swoje logo w programie (literówka w nazwie dałaby puste miejsce).
    function test_menu_logos_load() {
        var names = ["all", "favorites", "series", "collections"]
        for (const f of ["pc", "console", "computer", "arcade"]) names = names.concat([f, f + "-all"])
        for (const n of names) {
            var image = createTemporaryQmlObject('import QtQuick; Image { source: "qrc:/emustart/menu/' + n + '.png" }', tc)
            compare(image.status, Image.Ready, n)
        }
    }

    // 6b-18: B na wyborze platformy pyta o wyjście; B zamyka pytanie i fokus wraca do listy.
    function test_tv_exit_question() {
        AppState.tv = true
        tryVerify(function () { return screen().item.flow !== undefined })
        verify(win.fullscreen)
        win.manageFullscreen = true
        win.applyFullscreen()
        compare(win.visibility, Window.FullScreen)
        key(Qt.Key_F11)
        verify(!win.fullscreen)
        compare(win.visibility, Window.Windowed)
        key(Qt.Key_Escape)
        tryVerify(function () { return screen().item.systems !== undefined && screen().item.systems.activeFocus })
        compare(AppState.navigation.depth, 0)
        key(Qt.Key_Escape)
        tryVerify(function () { return win.exitOpen })
        var dialog = findChild(win.contentItem, "exitDialog")
        tryVerify(function () { return dialog.item && findChild(dialog.item, "dialogConfirm").activeFocus })
        key(Qt.Key_Escape)
        verify(!win.exitOpen)
        tryVerify(function () { return screen().item.systems.activeFocus })
        key(Qt.Key_Right)
        compare(screen().item.systems.currentIndex, 1)
        AppState.navigation.showAll()
        AppState.tv = false
        AppState.tv = true
        compare(win.visibility, Window.FullScreen)
        AppState.tv = false
        compare(win.visibility, Window.Windowed)
    }

    // 8-100: zgoda na urządzenie nad pytaniem o wyjście oddaje sterowanie temu pytaniu.
    function test_closing_one_window_returns_focus_to_the_other() {
        win.requestActivate()
        tryVerify(function () { return win.active })
        win.exitOpen = true
        var dialog = findChild(win.contentItem, "exitDialog")
        tryVerify(function () { return dialog.item && findChild(dialog.item, "dialogConfirm").activeFocus })
        AppState.setPendingDevices([{id: 7, login: "ola", deviceName: "Laptop"}])
        tryVerify(function () { return findChild(win.contentItem, "deny").activeFocus })
        AppState.setPendingDevices([])
        tryVerify(function () { return dialog.item.activeFocus })
        key(Qt.Key_Escape)
        verify(!win.exitOpen)
        tryVerify(function () { return screen().activeFocus })
    }

    SignalSpy { id: updateSpy; target: AppState; signalName: "installProgramRequested" }
    // 8-1: propozycja nowej wersji raz, w bibliotece; potem z ustawień.
    function test_new_program_version_is_offered_once() {
        win.requestActivate()
        tryVerify(function () { return win.active })
        AppState.setNewVersion("0.1.999", 80000000)
        tryVerify(function () { return win.updateOpen })
        var dialog = findChild(win.contentItem, "updateDialog")
        tryVerify(function () { return dialog.item && findChild(dialog.item, "dialogConfirm").activeFocus })
        key(Qt.Key_Escape)
        verify(!win.updateOpen)
        win.settingsOpen = true
        tryVerify(function () { return screen().item.sections !== undefined })
        screen().item.programRequested()
        tryVerify(function () { return dialog.item && findChild(dialog.item, "dialogConfirm").activeFocus })
        updateSpy.clear()
        key(Qt.Key_Return)
        compare(updateSpy.count, 1)
        verify(!win.updateOpen)
        win.settingsOpen = false
        wait(50)
        verify(!win.updateOpen)  // bez ponownego pytania
        AppState.setNewVersion("", 0)
    }

    // 7-7j: szerokie tło w całości, w górnej części ekranu.
    function test_tv_hero_is_not_cropped() {
        AppState.tv = true
        tryVerify(function () { return screen().item.flow !== undefined })
        win.width = 1920; win.height = Samples.shotDir() !== "" ? 1080 : 1400  // obraz zapasowy to 16:9: miejsce pod nim
        var page = screen().item
        tryVerify(function () { return !page.scrolling })
        page.settled = {title: "Gra", hero: Samples.shotDir() !== "" ? "file:///" + Samples.shotDir() + "/hero.png" : "qrc:/emustart/hall-backdrop.jpg"}
        var hero = findChild(page, "hero")
        tryCompare(hero, "status", Image.Ready)
        compare(hero.width, page.width)
        verify(hero.paintedWidth <= hero.width + 1 && hero.paintedHeight <= hero.height + 1)
        tryCompare(hero, "opacity", 1)
        var fade = findChild(hero, "heroFade")  // 7-33: przejście pod obrazem, nie na nim
        verify(fade.visible && fade.y >= Math.floor(hero.paintedHeight) && fade.height > 0)
        if (Samples.shotDir() !== "") { wait(300); grabImage(win.contentItem).save(Samples.shotDir() + "/tv_hero.png") }
        AppState.tv = false
    }

    // 6b-21: menu nad grą, której emulator nie ma własnego.
    function test_game_menu_over_everything() {
        AppState.tv = true
        tryVerify(function () { return screen().item.flow !== undefined })
        win.width = 1920; win.height = 1080
        var loader = findChild(win.contentItem, "gameMenu")
        verify(!loader.active)
        AppState.setGameMenu("menu")
        tryVerify(function () { return loader.item && loader.item.activeFocus })
        compare(loader.item.items.map(function (i) { return i.key }), ["back", "exit"])
        AppState.setGameMenu("menu save")  // hardcore: bez wczytywania stanów
        compare(loader.item.items.map(function (i) { return i.key }), ["back", "save", "exit"])
        AppState.setGameMenu("menu save load")
        compare(loader.item.items.map(function (i) { return i.key }), ["back", "save", "load", "exit"])
        compare(loader.item.note, "")
        AppState.setGameMenu("menu save load save_exit")  // 8-69
        compare(loader.item.items.map(function (i) { return i.key }), ["back", "save", "load", "save_exit", "exit"])
        verify(loader.item.note.indexOf("następnym razem") > 0)
        AppState.setGameMenu("menu save load save_exit failed")
        verify(loader.item.note.indexOf("Nie udało się") === 0)
        if (Samples.shotDir() !== "") { wait(300); grabImage(win.contentItem).save(Samples.shotDir() + "/tv_menu_gry.png") }
        AppState.setGameMenu("")
        tryVerify(function () { return !loader.active && screen().activeFocus })
        AppState.tv = false
    }

    SignalSpy { id: conflictSpy; target: AppState; signalName: "saveConflictChanged" }
    // 6c-2: zapisy zmienione w dwóch miejscach; wybór padem, zaznaczona nowsza wersja, Esc zamyka bez gry.
    function test_save_conflict_asks_before_game() {
        AppState.tv = true
        tryVerify(function () { return screen().item.flow !== undefined })
        win.width = 1920; win.height = 1080
        var loader = findChild(win.contentItem, "saveConflictDialog")
        verify(!loader.active)
        var conflict = {gameId: "rom:1", localAt: 1000000, serverAt: 2000000, device: "Laptop"}
        AppState.saveConflict = conflict
        tryVerify(function () { return loader.item && findChild(loader.item, "dialogConfirm").activeFocus })
        compare(loader.item.chosen.saves, ["remote"])
        key(Qt.Key_Up)
        verify(findChild(loader.item, "opt_saves_local").activeFocus)
        key(Qt.Key_Return)
        compare(loader.item.chosen.saves, ["local"])
        if (Samples.shotDir() !== "") { wait(300); grabImage(win.contentItem).save(Samples.shotDir() + "/tv_zapisy_wybor.png") }
        key(Qt.Key_Escape)
        tryVerify(function () { return !loader.active && screen().activeFocus })
        AppState.saveConflict = conflict
        tryVerify(function () { return loader.item && findChild(loader.item, "dialogConfirm").activeFocus })
        conflictSpy.clear()
        key(Qt.Key_Return)
        compare(conflictSpy.count, 1)  // GRAJ zamyka pytanie
        tryVerify(function () { return !loader.active })
        AppState.tv = false
    }

    // 7-7e: w TV widać, co robi program; na pulpicie robi to pasek na dole biblioteki.
    function test_tv_shows_job_progress() {
        AppState.tv = true
        tryVerify(function () { return screen().item.flow !== undefined })
        win.width = 1920; win.height = 1080
        var box = findChild(win.contentItem, "tvJob")
        var label = findChild(box, "jobLabel")
        verify(!box.visible)
        AppState.setJobProgress("Szukanie brakujących grafik", 370, 33761, "items")
        verify(box.visible)
        tryCompare(label.font, "pixelSize", 15)
        verify(label.text.indexOf("370 z 33761") > 0)
        verify(!label.truncated && box.x + box.width <= win.width * 0.951)
        if (Samples.shotDir() !== "") { wait(400); grabImage(win.contentItem).save(Samples.shotDir() + "/tv_postep.png") }
        key(Qt.Key_Escape)
        tryVerify(function () { return screen().item.systems !== undefined })
        verify(box.visible)
        if (Samples.shotDir() !== "") { wait(400); grabImage(win.contentItem).save(Samples.shotDir() + "/tv_postep_platformy.png") }
        key(Qt.Key_F10)
        tryVerify(function () { return win.settingsOpen })
        verify(box.visible)
        if (Samples.shotDir() !== "") { wait(400); grabImage(win.contentItem).save(Samples.shotDir() + "/tv_postep_ustawienia.png") }
        AppState.setJobFinished(false, "brak miejsca")
        verify(box.visible && label.text === "Błąd: brak miejsca")
        AppState.setJobFinished(true, "")
        verify(!box.visible)
        AppState.setJobProgress("Instalacja", 1, 2, "items")
        AppState.tv = false
        verify(!box.visible)
        AppState.setJobFinished(true, "")
    }

    // 8-5: zaznaczenie z listy zostaje po wyjściu z ustawień, nie tylko po otwarciu gry.
    function throughSettings() {
        key(Qt.Key_F10)
        tryVerify(function () { return win.settingsOpen })
        key(Qt.Key_Escape)
        tryVerify(function () { return !win.settingsOpen && screen().item !== null })
        return screen().item
    }

    function test_tv_selection_survives_settings() {
        Samples.showGroups(true)
        AppState.tv = true
        tryVerify(function () { return screen().item.flow !== undefined })
        screen().item.jumpTo(40)
        compare(throughSettings().flow.currentIndex, 40)
        key(Qt.Key_Right)
        compare(throughSettings().flow.currentIndex, 41)
        key(Qt.Key_PageDown)  // serie: kafelek nie ma identyfikatora gry
        key(Qt.Key_Right)
        compare(screen().item.current.title, "Kraina")
        compare(throughSettings().current.title, "Kraina")
        key(Qt.Key_Return)
        key(Qt.Key_Right)
        compare(throughSettings().current.title, "Kraina Saga Morza")
        compare(AppState.library.crumbs, "Kraina")
        Samples.showGroups(false)
    }

    function test_tv_platform_selection_survives_settings() {
        AppState.tv = true
        tryVerify(function () { return screen().item.flow !== undefined })
        key(Qt.Key_Escape)
        tryVerify(function () { return screen().item.systems !== undefined })
        key(Qt.Key_Right)
        key(Qt.Key_Right)
        var chosen = screen().item.systems.currentIndex
        compare(chosen, 2)
        compare(throughSettings().systems.currentIndex, chosen)
        Samples.showGroups(true)  // lista platform wczytana od nowa
        var page = screen().item
        tryVerify(function () { return page.systems.count === AppState.navigation.count })
        compare(AppState.navigation.keyAt(page.systems.currentIndex), AppState.navigation.keyAt(chosen))
        Samples.showGroups(false)
        AppState.navigation.showAll()
    }

    function test_desktop_selection_and_search_survive_settings() {
        var page = screen().item
        page.searchField.text = "Gra"
        page.grid.forceActiveFocus()
        page.show(30)
        page = throughSettings()
        compare(page.searchField.text, "Gra")
        compare(page.grid.currentIndex, 30)
        AppState.tv = true  // ta sama gra po zmianie widoku
        tryVerify(function () { return screen().item.flow !== undefined })
        compare(screen().item.flow.currentIndex, 30)
    }

    function test_tv_text_scales_with_screen_height() {
        AppState.tv = true
        tryVerify(function () { return screen().item.flow !== undefined })
        win.width = 1920; win.height = 1080
        var meta = findChild(screen().item, "focusedMeta")
        tryCompare(meta.font, "pixelSize", 18)
        win.width = 3840; win.height = 2160
        tryCompare(meta.font, "pixelSize", 36)  // bez górnego limitu na 4K
    }

    // 7-7b: serie i kolekcje samym padem; B cofa o poziom na kafel, z którego wszedł gracz.
    function test_tv_series_levels_with_pad() {
        Samples.showGroups(true)
        AppState.tv = true
        tryVerify(function () { return screen().item.flow !== undefined })
        win.width = 1920; win.height = 1080
        compare(AppState.sources.keyAt(1), "grp:series")
        compare(AppState.sources.keyAt(2), "grp:collections")
        key(Qt.Key_PageDown)
        var page = screen().item
        var lib = AppState.library
        compare(lib.count, 3)  // „Gra SNES”, „Kraina”, „Saga”
        compare(page.current.title, "Gra SNES")
        compare(page.current.system, "20 gier")  // 7-25: trzy mają serię, reszta ten sam początek tytułu
        key(Qt.Key_Plus)  // 7-26: następna litera
        compare(page.current.title, "Kraina")
        compare(page.current.system, "30 gier")
        if (Samples.shotDir() !== "") { wait(700); grabImage(win.contentItem).save(Samples.shotDir() + "/tv_serie.png") }
        key(Qt.Key_Return)
        compare(lib.crumbs, "Kraina")
        compare(lib.count, 2)
        key(Qt.Key_Right)
        key(Qt.Key_Return)
        compare(lib.crumbs, "Kraina › Kraina Saga Morza")
        compare(lib.count, 15)
        compare(page.current.title, "Gra GOG 30")  // najstarsza pierwsza
        if (Samples.shotDir() !== "") { wait(700); grabImage(win.contentItem).save(Samples.shotDir() + "/tv_seria.png") }
        key(Qt.Key_Right)
        key(Qt.Key_Return)  // szczegóły i powrót na tę samą grę w tej samej serii
        tryVerify(function () { return win.details !== null })
        win.details = null
        tryVerify(function () { return screen().item.flow !== undefined })
        page = screen().item
        compare(lib.crumbs, "Kraina › Kraina Saga Morza")
        compare(page.current.title, "Gra GOG 29")
        key(Qt.Key_Escape)
        compare(page.current.title, "Kraina Saga Morza")
        key(Qt.Key_Escape)
        compare(page.current.title, "Kraina")
        compare(lib.crumbs, "")
        key(Qt.Key_Escape)
        tryVerify(function () { return screen().item.systems !== undefined })
        compare(findChild(screen().item, "platformInfo").text, "serie: 3")
        if (Samples.shotDir() !== "") { wait(700); grabImage(win.contentItem).save(Samples.shotDir() + "/tv_platforma_serie.png") }
        AppState.navigation.showAll()
        Samples.showGroups(false)
        compare(AppState.sources.keyAt(1), "fam:pc")
        compare(lib.filter, "")
    }

    // 8-6: kafelek serii poziomy 20:9, ilustracja wczytana, sąsiedzi nie zachodzą na środkowy.
    function test_series_tiles_are_wide() {
        Samples.showGroups(true)
        AppState.setSetting("profile", "tv")
        tryVerify(function () { return screen().item.flow !== undefined })
        win.width = 1920; win.height = 1080
        AppState.library.filter = "grp:series"
        var page = screen().item
        verify(page.wide)
        var tile = page.flow.currentItem
        verify(Math.abs(tile.width / tile.coverHeight - 20 / 9) < 0.01)
        verify(tile.width < page.flow.width * 0.5)
        var picture = findChild(tile, "seriesPicture")
        tryCompare(picture, "status", Image.Ready)
        verify(findChild(tile, "seriesName").visible)  // próbka nie ma logo
        verify(page.flow.path.gap * page.flow.width > tile.width * 0.5 * (1 + page.flow.path.side * 0.77))
        AppState.setSetting("look.series_tv", "logo")  // 8-12: samo logo, tylko w tym widoku
        verify(!findChild(tile, "seriesScene").visible)
        verify(findChild(tile, "seriesName").visible)
        if (Samples.shotDir() !== "") { wait(500); grabImage(win.contentItem).save(Samples.shotDir() + "/tv_serie_logo.png") }
        AppState.library.enter(AppState.library.rowOf("grp:Gra SNES"))
        verify(!page.wide)  // same gry: karuzela okładek jak dotąd
        verify(page.flow.currentItem.width < page.flow.currentItem.coverHeight)
        AppState.library.filter = "grp:collections"
        verify(!page.wide)

        AppState.setSetting("profile", "desktop")
        tryVerify(function () { return screen().item.grid !== undefined })
        page = screen().item
        page.choose(AppState.navigation.rowOf("grp:series"))
        page.grid.forceLayout()
        verify(page.grid.cellWidth >= 368 && page.grid.width - page.grid.columns * page.grid.cellWidth < page.grid.columns)
        var cell = page.grid.itemAtIndex(0)
        tryCompare(findChild(cell, "seriesPicture"), "status", Image.Ready)
        compare(findChild(cell, "seriesCaption").text, "Gra SNES  ·  20 gier")
        verify(findChild(cell, "seriesScene").visible)  // wybór dla TV nie zmienia pulpitu
        AppState.setSetting("look.series_desktop", "logo")
        verify(!findChild(cell, "seriesScene").visible)
        AppState.setSetting("look.series_desktop", "picture")
        AppState.setSetting("look.series_tv", "picture")
        if (Samples.shotDir() !== "") { wait(500); grabImage(win.contentItem).save(Samples.shotDir() + "/pulpit_serie.png") }
        AppState.library.filter = ""
        verify(page.grid.cellWidth >= 184 && page.grid.width - page.grid.columns * page.grid.cellWidth < page.grid.columns)
        Samples.showGroups(false)
    }
    // 7-24: litery w TV zależą też od szerokości. 8-13: logo i ramka przy górnej krawędzi, a najdłuższy zestaw czynności
    // mieści się obok ramki i zostawia miejsce na opis.
    function test_tv_details_layout() {
        compare(Theme.tvScale(1920, 1080), 1)
        compare(Theme.tvScale(1920, 1200), 1)
        compare(Theme.tvScale(2560, 1080), 1)
        AppState.tv = true
        tryVerify(function () { return screen().item.flow !== undefined })
        win.width = 1920; win.height = 1200
        screen().item.open()
        tryVerify(function () { return win.details !== null && findChild(screen().item, "detailsTitle") !== null })
        var page = screen().item
        page.game = {gameId: page.game.gameId, system: "AMIGA", year: 1991, title: "Bardzo długi tytuł gry, który zajmuje więcej niż jeden wiersz - część pierwsza"}
        var title = findChild(page, "detailsTitle")
        var facts = findChild(page, "facts")
        var top = function (item) { return item.mapToItem(page, 0, 0).y }
        verify(title.visible)
        tryCompare(title.font, "pixelSize", 30)  // po zmianie rozmiaru okna
        verify(top(title) <= 24 && top(facts) <= 24)
        page.view = {gameId: page.game.gameId, package: "rom:7", state: "installed", emulated: true, emulator: "RetroArch (PUAE)",
                     version: "(Europe) (Disk 1)", versions: [{key: "7", label: "(Europe) (Disk 1)"}, {key: "8", label: "(USA)"}],
                     description: "Opis gry pobrany z serwera. ".repeat(60), developer: "Studio", publisher: "Wydawca",
                     releaseDate: "1991-02-09", genres: ["Akcja", "Przygodowa"]}
        page.game = Object.assign({}, page.game, {logo: "data:image/svg+xml;utf8,<svg xmlns='http://www.w3.org/2000/svg' width='400' height='100'><rect width='400' height='100' fill='gold'/></svg>"})
        var logo = findChild(page, "detailsLogo")
        tryCompare(logo, "status", Image.Ready)
        verify(logo.visible && !title.visible && top(logo) <= 24)
        wait(50)
        for (const b of page.buttons())
            verify(!b.visible || b.mapToItem(page, b.width, 0).x <= facts.mapToItem(page, 0, 0).x, b.objectName)
        verify(top(findChild(page, "descriptionPanel")) < page.height * 0.35)  // opis zaraz pod przyciskami
        verify(!findChild(page, "descriptionArea").scrollable)
        if (Samples.shotDir() !== "") { wait(500); grabImage(win.contentItem).save(Samples.shotDir() + "/tv_strona_gry.png") }
    }

    function test_desktop_series_and_search() {
        Samples.showGroups(true)
        var page = screen().item
        var lib = AppState.library
        page.choose(AppState.navigation.rowOf("grp:series"))
        page.grid.forceActiveFocus()
        compare(lib.count, 3)
        lib.search = "kraina"  // nazwa grupy pokazuje całą grupę
        compare(lib.count, 2)
        compare(lib.get(0).system, "30 gier")
        page.grid.forceLayout()
        verify(page.grid.itemAtIndex(0).children[0].named)  // 7-23
        lib.search = "GOG 0"  // tytuł gry: tylko grupy z trafieniem; jedyna podgrupa otwiera się od razu
        compare(lib.count, 2)
        compare(lib.get(0).title, "Kraina Saga Lasu")
        lib.search = ""
        page.open(1)
        page.open(0)
        compare(lib.crumbs, "Kraina › Kraina Saga Lasu")
        page.grid.forceLayout()
        var tile = page.grid.itemAtIndex(0).children[0]
        verify(tile.badge)  // 7-22: platforma na kafelku serii
        verify(!tile.named)
        compare(tile.system, "GOG")
        verify(findChild(page, "crumbs").visible)
        compare(lib.facet("genre").length, 1)  // filtry liczą tylko gry tej serii
        if (Samples.shotDir() !== "") { wait(300); grabImage(win.contentItem).save(Samples.shotDir() + "/pulpit_seria.png") }
        key(Qt.Key_Escape)
        key(Qt.Key_Escape)
        compare(lib.crumbs, "")
        compare(page.grid.currentIndex, 1)
        AppState.library.filter = "grp:collections"
        compare(lib.count, 1)
        compare(lib.get(0).system, "4 gry")
        Samples.showGroups(false)
        compare(lib.filter, "grp:collections")  // menu stoi w miejscu (8-93)
        lib.filter = ""
        tryVerify(function () { return page.grid.itemAtIndex(0) !== null })
        verify(!page.grid.itemAtIndex(0).children[0].badge)
    }

    // 8-71: ulubione mają w opcjach tylko eksport; start dopiero po pokazaniu rozmiaru.
    Component { id: favoritesMenu; PlatformMenu { width: 1280; height: 720; platform: "fav:"; label: "Ulubione" } }
    function test_favorites_export_menu() {
        var page = favoritesMenu.createObject(tc)
        var menu = findChild(page, "platformMenu")
        compare(menu.items.map(function (i) { return i.key }), ["batocera"])
        menu.chosen("batocera")
        tryVerify(function () { menu = findChild(page, "batoceraMenu"); return menu !== null })
        AppState.batocera = {}
        compare(menu.items.map(function (i) { return i.key }), ["close"])
        AppState.batocera = {games: 3, missing: 2, bytes: 2.5e9, skipped: 1, drive: "D:", free: 9e9, fits: true, dir: "D:/x"}
        compare(menu.items.map(function (i) { return i.key }), ["start", "close"])
        verify(menu.note.indexOf("Do pobrania: 2 (2,5 GB)") >= 0, menu.note)
        AppState.batocera = {games: 3, missing: 2, bytes: 2.5e9, skipped: 0, drive: "D:", free: 1e9, fits: false, dir: "D:/x"}
        compare(menu.items.map(function (i) { return i.key }), ["close"])
        AppState.batocera = {running: true}
        compare(menu.items.map(function (i) { return i.key }), ["stop"])
        AppState.batocera = {}
        page.destroy()
    }

    // 8-31: opcje platformy z listy platform (X) i prawym przyciskiem na pulpicie; emulator wybiera gracz.
    function test_platform_options() {
        AppState.systemEmulators = {items: [{id: "snes", label: "Super Nintendo", choice: "", options: [
            {key: "snes9x||stable", label: "Snes9x", standard: true},
            {key: "retroarch|snes9x|nightly", label: "RetroArch: Snes9x", standard: false}]}]}
        AppState.setSetting("profile", "tv")
        tryVerify(function () { return screen().item.flow !== undefined })
        key(Qt.Key_Escape)
        tryVerify(function () { return screen().item.systems !== undefined })
        var page = screen().item
        key(Qt.Key_F2)  // „Wszystkie”: to nie platforma, więc bez opcji
        verify(!page.optionsOpen)
        page.systems.currentIndex = AppState.navigation.rowOf("fam:console")
        key(Qt.Key_Return)
        page.systems.currentIndex = AppState.navigation.rowOf("sys:snes")
        key(Qt.Key_F2)
        var menu
        tryVerify(function () { menu = findChild(page, "platformMenu"); return menu !== null && menu.activeFocus })
        compare(menu.items.map(function (i) { return i.key }), ["emulator", "open", "hide"])
        compare(menu.items[1].value, "Snes9x")  // bez wyboru gracza: domyślny
        compare(menu.items[0].value, "Automatycznie")
        if (Samples.shotDir() !== "") { win.width = 1920; win.height = 1080; wait(300); grabImage(win.contentItem).save(Samples.shotDir() + "/tv_opcje_platformy.png") }
        key(Qt.Key_Return)
        tryVerify(function () { menu = findChild(page, "platformEmulators"); return menu !== null && menu.activeFocus })
        compare(menu.items.map(function (i) { return i.label }), ["Automatycznie", "Snes9x", "RetroArch: Snes9x"])
        compare(menu.items.map(function (i) { return i.value }), ["wybrany", "domyślny", ""])
        key(Qt.Key_Escape)
        tryVerify(function () { menu = findChild(page, "platformMenu"); return menu !== null && menu.activeFocus })
        key(Qt.Key_Down); key(Qt.Key_Down); key(Qt.Key_Return)  // ukrycie
        tryVerify(function () { return AppState.sources.rowOf("sys:snes") < 0 })
        verify(!page.optionsOpen)
        tryVerify(function () { return page.systems.activeFocus })
        AppState.setSetting("library.hidden", "")
        tryVerify(function () { return AppState.sources.rowOf("sys:snes") >= 0 })
        AppState.navigation.showAll()

        AppState.setSetting("profile", "desktop")
        tryVerify(function () { return screen().item.openPlatform !== undefined })
        page = screen().item
        page.openPlatform(0)
        compare(page.platformKey, "")
        AppState.library.filter = "fam:pc"
        page.openPlatform(AppState.navigation.rowOf("src:gog"))
        tryVerify(function () { menu = findChild(page, "platformMenu"); return menu !== null && menu.activeFocus })
        compare(menu.items.map(function (i) { return i.key }), ["hide"])  // sklep nie ma emulatora
        key(Qt.Key_Escape)
        tryVerify(function () { return findChild(page, "platformMenu") === null })
        AppState.systemEmulators = {}
    }

    function test_game_group_menus() {
        Samples.showGroups(true)
        AppState.tv = true
        tryVerify(function () { return screen().item.flow !== undefined })
        win.width = 1920; win.height = 1080
        screen().item.open()  // Gra GOG 01
        tryVerify(function () { return win.details !== null && screen().item.runOption !== undefined })
        var page = screen().item
        page.runOption("collections")
        var menu
        tryVerify(function () { menu = findChild(page, "groupMenu"); return menu !== null && menu.activeFocus })
        compare(menu.items.length, 1)
        compare(menu.items[0].value, "✓")
        key(Qt.Key_Down)  // za ostatnią pozycją jest pole nowej kolekcji
        verify(findChild(menu, "moreField").activeFocus)
        keyClick("a"); keyClick(Qt.Key_Space); keyClick("b")
        compare(findChild(menu, "moreField").text, "a b")
        if (Samples.shotDir() !== "") { wait(300); grabImage(win.contentItem).save(Samples.shotDir() + "/tv_kolekcje.png") }
        key(Qt.Key_Backspace)
        compare(findChild(menu, "moreField").text, "a ")
        key(Qt.Key_Up)
        verify(!findChild(menu, "moreField").activeFocus)
        key(Qt.Key_Escape)
        tryVerify(function () { return page.grouping === "" })
        page.runOption("series")
        tryVerify(function () { menu = findChild(page, "groupMenu"); return menu !== null && menu.activeFocus })
        compare(menu.items.map(function (i) { return i.label }).slice(0, 6),
                ["Automatycznie", "Bez serii", "Wcześniej w serii", "Później w serii", "Kraina Saga Lasu", "Gra SNES"])
        // 8-54: gra 01 jest najnowsza w swojej serii; przesunięcie nie zamyka menu.
        compare(menu.items[2].value, "15 z 15")
        key(Qt.Key_Down); key(Qt.Key_Down); key(Qt.Key_Return)
        compare(menu.items[2].value, "14 z 15")
        compare(menu.items[4].label, "Przywróć kolejność według dat")
        compare(page.grouping, "series")
        menu.chosen("move:0")
        compare(menu.items[2].value, "15 z 15")
        compare(menu.items[0].value, "✓")
        verify(!findChild(menu, "moreField").activeFocus)  // start na liście
        if (Samples.shotDir() !== "") { wait(300); grabImage(win.contentItem).save(Samples.shotDir() + "/tv_seria_menu.png") }
        key(Qt.Key_Escape)
        Samples.showGroups(false)
        win.details = null
    }
}
