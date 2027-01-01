import QtQuick
import QtTest
import EmuStart

// Ustawienia i nakładka zatwierdzania urządzeń — sama klawiatura (jak pad). Bez rdzenia: AppState zapisuje
// ustawienia w pamięci.
Item {
    id: host
    width: 1280
    height: 720
    // Zrzuty jak w programie: tło okna i systemowa czcionka (offscreen jej nie zna).
    Rectangle { anchors.fill: parent; color: Theme.background }
    FontLoader { source: Samples.shotDir() === "" ? "" : "file:///C:/Windows/Fonts/segoeui.ttf" }

    Component { id: settingsC; SettingsScreen { anchors.fill: parent } }
    Component { id: playersC; PlayersScreen { anchors.fill: parent } }
    Component { id: enrollC; EnrollScreen { anchors.fill: parent } }
    Component { id: approvalC; DeviceApproval { anchors.fill: parent } }
    SignalSpy { id: spy }

    Component { id: pickerC; SeriesPicker { anchors.fill: parent; size: 24 } }

    TestCase {
        name: "Settings"
        when: windowShown

        function cleanup() {
            host.width = 1280
            AppState.setSetting("profile", "desktop")
            AppState.setSetting("updates.check_interval", "daily")
            AppState.setSetting("updates.apply_policy", "ask")
            AppState.setSetting("library.show", "all")
            AppState.setSetting("library.hidden", "")
            AppState.setSetting("library.hide", "")
            AppState.setSetting("library.hidden_series", "")
            AppState.setSetting("library.series_saved", "")
            Samples.showGroups(false)
            AppState.tv = false
        }

        function open(section) {
            var page = createTemporaryObject(settingsC, host)
            tryVerify(function () { return page.activeFocus })
            for (var i = 0; page.sections[page.section].key !== section && i < page.sections.length; ++i) keyClick(Qt.Key_Down)
            compare(page.sections[page.section].key, section)
            return page
        }

        // 8-99: platforma, której nie ma teraz na liście (praca bez serwera), pozostaje ukryta.
        function test_hidden_systems_not_listed_stay_hidden() {
            var keys = AppState.systems.map(function (s) { return s.key })
            verify(keys.length > 1)
            AppState.setSetting("library.hidden", "sys:nieobecny," + keys[0])
            AppState.showSystems(keys)
            compare(AppState.settings.hidden, "sys:nieobecny")
            AppState.showSystems(keys.slice(1))
            compare(AppState.settings.hidden, "sys:nieobecny," + keys[0])
        }

        // 6d-1: wybór gracza i PIN samą klawiaturą; dział „Gracz” zależy od liczby graczy i PIN-u.
        function test_players() {
            AppState.setPlayers([{id: 1, name: "ala", pin: false, last: false}, {id: 2, name: "", pin: true, last: true}])
            var page = createTemporaryObject(playersC, host)
            tryVerify(function () { return page.activeFocus })
            compare(page.rows.map(function (r) { return r.label }), ["ala", "Gracz 2", "Nowy gracz"])
            compare(findChild(page, "playersList").currentIndex, 1)  // ostatnio wybrany
            if (Samples.shotDir() !== "") { wait(300); grabImage(host).save(Samples.shotDir() + "/gracze.png") }
            keyClick(Qt.Key_Return)
            var pin = findChild(page, "pinLoader").item
            verify(pin)
            tryVerify(function () { return findChild(pin, "pinField").activeFocus })
            keyClick(Qt.Key_1)
            keyClick(Qt.Key_Return)
            compare(findChild(pin, "pinMessage").text, "PIN to 4–8 cyfr.")
            keyClick(Qt.Key_2); keyClick(Qt.Key_3); keyClick(Qt.Key_4)
            keyClick(Qt.Key_Return)
            AppState.setPlayers(AppState.players, "Zły PIN.")
            compare(findChild(pin, "pinMessage").text, "Zły PIN.")
            findChild(pin, "pinForgot").activated()
            tryVerify(function () { return findChild(page, "forgottenLoader").item !== null })
            page.forgotten = null
            tryVerify(function () { return page.activeFocus })
            AppState.setPlayers([])
        }
        function test_sections_scroll_in_low_window() {  // 8-39
            var low = host.height
            host.height = 420
            var page = createTemporaryObject(settingsC, host)
            var tabs = findChild(page, "sectionTabs")
            tryVerify(function () { return tabs.contentHeight > tabs.height && tabs.height > 0 })
            page.show(page.sections.length - 1)
            var last = findChild(page, "section_exit")
            verify(last.mapToItem(tabs, 0, last.height).y <= tabs.height + 1)
            compare(last.Accessible.name, last.label)
            page.show(0)
            compare(tabs.contentY, 0)
            host.height = low
        }

        function test_player_section() {
            AppState.setPlayer({name: "ala", pin: false, others: 0})
            var page = open("player")
            compare(page.rows.map(function (r) { return r.key }), ["changePlayer", "setPin", "connection", "reconnect"])
            AppState.setPlayer({name: "ala", pin: true, others: 1})
            compare(page.rows.map(function (r) { return r.key }), ["changePlayer", "clearPin", "removePlayer", "connection", "reconnect"])
            // 6d-4: usunięcie PIN-u pyta o obecny, a okno znika dopiero, gdy rdzeń go przyjmie.
            page.clearingPin = true
            var ask = findChild(page, "clearPinLoader").item
            compare(findChild(ask, "pinMessage").text, "")
            findChild(ask, "pinField").text = "1234"
            ask.send()
            AppState.setPlayers([], "Zły PIN.")
            compare(findChild(ask, "pinMessage").text, "Zły PIN.")
            verify(page.clearingPin)
            AppState.setPlayer({name: "ala", pin: false, others: 1})
            verify(!page.clearingPin)
            AppState.setPlayer({name: "ala", pin: true, others: 1})
            verify(page.playerBusy === "")
            AppState.setJobProgress("Instalacja", 1, 2, "B", false)
            verify(page.playerBusy.indexOf("Instalacja") >= 0)  // trwa zadanie: gracza nie zmienia się w trakcie
            AppState.setJobFinished(true, "")
            AppState.setPlayer({})
        }

        // 6d-3: poprzednie ustawienia emulatora z listy, sama klawiatura.
        function test_emulator_settings() {
            var page = open("advanced")
            keyClick(Qt.Key_Right)
            keyClick(Qt.Key_Down)  // pod „Emulatory platform”
            keyClick(Qt.Key_Return)
            var menu = findChild(page, "emuLoader").item
            verify(menu)
            compare(menu.items[0].label, "Wczytywanie…")
            AppState.emuSettings = {items: []}
            compare(menu.items[0].label, "Nie ma jeszcze poprzednich wersji.")
            AppState.emuSettings = {items: [{family: "pcsx2", label: "PCSX2", id: "7", at: 1798200000000, device: "Laptop"}]}
            compare(menu.items[0].group, "PCSX2")
            compare(menu.items[0].value, "Laptop")
            keyClick(Qt.Key_Return)
            verify(!page.choosingEmu)
            tryVerify(function () { var c = findChild(page, "dialogCancel"); return c && c.activeFocus })  // 8-35
            keyClick(Qt.Key_Return)
            compare(page.restoringEmu, null)
            AppState.emuSettings = {}
            keyClick(Qt.Key_Down)
            compare(page.option.key, "xenia.full_version")
            compare(page.option.value, "Wyłączona")
            keyClick(Qt.Key_Right)
            compare(AppState.settings.xeniaFull, "1")
            keyClick(Qt.Key_Left)
        }

        function test_platform_emulators() {
            AppState.systemEmulators = {items: [
                {id: "ps2", label: "PlayStation 2", choice: "retroarch|pcsx2|nightly", options: [
                    {key: "pcsx2||stable", label: "PCSX2", standard: true}, {key: "retroarch|pcsx2|nightly", label: "RetroArch: LRPS2", standard: false}]},
                {id: "snes", label: "Super Nintendo", choice: "", options: [{key: "snes9x||stable", label: "Snes9x", standard: true}]}]}
            var page = open("advanced")
            keyClick(Qt.Key_Right)
            keyClick(Qt.Key_Return)
            verify(page.choosingPlatforms)
            var m
            tryVerify(function () { m = findChild(page, "platformList"); return m !== null && m.activeFocus })
            compare(m.items.map(function (i) { return i.value }), ["RetroArch: LRPS2", "Automatycznie"])
            keyClick(Qt.Key_Down); keyClick(Qt.Key_Return)
            tryVerify(function () { m = findChild(page, "platformEmulators"); return m !== null && m.activeFocus })
            compare(m.items[0].value, "wybrany")
            keyClick(Qt.Key_Escape)
            tryVerify(function () { m = findChild(page, "platformList"); return m !== null && m.activeFocus })
            compare(m.current, 1)  // powrót na tę samą platformę
            keyClick(Qt.Key_Escape)
            verify(!page.choosingPlatforms)
            AppState.systemEmulators = {}
        }

        // 8-7: serie widoczne wszystkie, żadna albo wybrane; sama klawiatura, zapis przy wyjściu z listy.
        function test_hide_series() {
            Samples.showGroups(true)
            AppState.library.filter = "grp:series"
            compare(AppState.library.count, 3)
            var page = open("library")
            keyClick(Qt.Key_Right)
            while (page.option.key !== "series") keyClick(Qt.Key_Down)
            compare(page.option.value, "wszystkie")
            keyClick(Qt.Key_Return)
            var menu = findChild(page, "seriesPanel").parent
            var grid = findChild(menu, "seriesGrid")
            var search = findChild(menu, "seriesSearch")
            tryVerify(function () { return grid.activeFocus })
            compare(menu.found, ["Gra SNES", "Kraina", "Saga"])
            compare(findChild(menu, "seriesCount").text, "Widoczne: 3 z 3  ·  nowe serie będą widoczne")
            keyClick(Qt.Key_Plus)                  // następna litera
            compare(grid.currentIndex, 1)
            keyClick(Qt.Key_Minus)
            compare(grid.currentIndex, 0)
            keyClick(Qt.Key_Return)                // ukrywa jedną, zaznaczenie zostaje
            compare(menu.shownCount, 2)
            compare(grid.currentIndex, 0)

            keyClick(Qt.Key_Up)                    // szukanie; Enter wraca na listę
            verify(search.activeFocus)
            for (var c of "KRA") keyClick(c)
            compare(menu.found, ["Kraina"])
            keyClick(Qt.Key_Escape)                // czyści, nie zamyka
            compare(search.text, "")
            compare(menu.found.length, 3)
            search.text = "nie ma"
            compare(menu.found.length, 0)
            compare(findChild(menu, "seriesFound").text, "Nie ma takiej serii.")
            keyClick(Qt.Key_Down)
            verify(search.activeFocus)             // pusta lista nie zabiera klawiatury
            search.text = ""
            keyClick(Qt.Key_Return)
            verify(grid.activeFocus)
            if (Samples.shotDir() !== "") { wait(300); grabImage(host).save(Samples.shotDir() + "/ust_serie.png") }

            // Zapamiętanie, potem „ukryj wszystkie”: dwa pytania, na start zaznaczone „Anuluj”.
            var ask = findChild(menu, "seriesAsk")
            findChild(menu, "seriesSave").activated()
            verify(ask.item === null)              // nie ma czego zastąpić, więc bez pytania
            findChild(menu, "seriesNone").activated()
            wait(0)
            keyClick(Qt.Key_Return)                // Enter od razu = Anuluj
            compare(menu.asking, "")
            compare(menu.shownCount, 2)
            findChild(menu, "seriesNone").activated()
            wait(0)
            keyClick(Qt.Key_Left)
            keyClick(Qt.Key_Return)
            verify(menu.again)
            compare(menu.shownCount, 2)            // po pierwszym pytaniu nic się nie zmieniło
            if (Samples.shotDir() !== "") { wait(300); grabImage(host).save(Samples.shotDir() + "/ust_serie_pytanie.png") }
            keyClick(Qt.Key_Left)
            keyClick(Qt.Key_Return)
            compare(menu.asking, "")
            compare(menu.shownCount, 0)
            verify(grid.activeFocus)
            keyClick(Qt.Key_Escape)
            verify(page.activeFocus)
            compare(AppState.settings.hiddenSeries, "*")
            compare(page.option.value, "żadna")
            compare(AppState.sources.rowOf("grp:series"), -1)
            compare(AppState.library.filter, "grp:series")  // menu stoi w miejscu (8-93)
            compare(AppState.library.count, 0)

            // Po ponownym otwarciu: „pokaż wszystkie” nie zastępuje zapamiętanej listy, cofnięcie ją przywraca.
            keyClick(Qt.Key_Return)
            menu = findChild(page, "seriesPanel").parent
            menu.press("all"); menu.confirm()
            compare(menu.shownCount, 0)
            menu.confirm()
            compare(menu.shownCount, 3)
            verify(findChild(menu, "seriesUndo").visible)
            menu.press("before"); menu.confirm()
            compare(menu.pack(), '["Gra SNES"]')
            menu.press("all"); menu.confirm(); menu.confirm()
            menu.press("saved"); menu.confirm()
            compare(menu.pack(), '["Gra SNES"]')
            keyClick(Qt.Key_Escape)
            compare(AppState.settings.hiddenSeries, '["Gra SNES"]')
            compare(page.option.value, "ukryte: 1")
            compare(AppState.library.count, 2)

            // Odkrycie jednej przy ukrytych wszystkich: reszta dalej ukryta.
            AppState.setSetting("library.hidden_series", "*")
            keyClick(Qt.Key_Return)
            tryVerify(function () { return findChild(page, "seriesGrid").activeFocus })
            keyClick(Qt.Key_Return)
            keyClick(Qt.Key_Escape)
            compare(AppState.settings.hiddenSeries, '*["Gra SNES"]')  // nowe serie dalej ukryte
            compare(page.option.value, "widoczne: 1")
            compare(AppState.library.count, 1)
        }

        // 8-95: te same przyciski padem w telewizorze; długa lista ma kilka kolumn i mieści się w oknie.
        function test_series_picker_tv() {
            AppState.tv = true
            var menu = createTemporaryObject(pickerC, host)
            var many = []
            for (var i = 0; i < 2000; ++i) many.push("Seria " + (i + 1))
            menu.names = many
            var grid = findChild(menu, "seriesGrid")
            verify(grid.columns >= 2)
            menu.toGrid()
            keyClick(Qt.Key_PageDown)
            verify(grid.currentIndex > grid.columns)
            keyClick(Qt.Key_F2)                    // X: szukanie
            verify(findChild(menu, "seriesSearch").activeFocus)
            keyClick(Qt.Key_Up)
            var buttons = ["seriesClose", "seriesSave", "seriesAll", "seriesNone"].map(function (n) { return findChild(menu, n) })
            verify(buttons[0].activeFocus)
            keyClick(Qt.Key_Right)
            verify(buttons[1].activeFocus)
            var panel = findChild(menu, "seriesPanel")
            buttons.forEach(function (b) { verify(b.mapToItem(panel, b.width, 0).x <= panel.width) })
            verify(grid.height > panel.height * 0.45)
            if (Samples.shotDir() !== "") { menu.toGrid(); wait(300); grabImage(host).save(Samples.shotDir() + "/ust_serie_tv.png") }
        }

        function test_change_values_with_keys_and_close() {
            var page = open("look")
            verify(!page.inRows)
            keyClick(Qt.Key_Right)                // z działu do opcji
            verify(page.inRows)
            compare(page.option.key, "profile")
            keyClick(Qt.Key_Right)                // widok → TV dopiero po zgodzie (8-37)
            verify(page.askingTv)
            compare(AppState.settings.profile, "desktop")
            findChild(page, "tvLoader").item.canceled()
            verify(!page.askingTv && !AppState.tv)
            tryVerify(function () { return page.activeFocus })
            keyClick(Qt.Key_Right)
            findChild(page, "tvLoader").item.confirmed({})
            tryVerify(function () { return page.activeFocus })
            compare(AppState.settings.profile, "tv")
            verify(AppState.tv)
            keyClick(Qt.Key_Down)
            keyClick(Qt.Key_Right)                // bez rdzenia brak wartości = „Małe”
            compare(AppState.settings.logoSize, "medium")
            keyClick(Qt.Key_Down)
            compare(page.option.key, "look.animations")
            keyClick(Qt.Key_Right)
            compare(AppState.settings.animations, "0")
            verify(!AppState.motion.on)
            keyClick(Qt.Key_Left)
            verify(AppState.motion.on)
            keyClick(Qt.Key_Down)
            compare(page.option.key, "look.series_desktop")
            keyClick(Qt.Key_Down)
            keyClick(Qt.Key_Right)                // 8-12: osobny wybór dla TV
            compare(AppState.settings.seriesTv, "logo")
            verify(AppState.settings.seriesDesktop !== "logo")
            keyClick(Qt.Key_Left)
            compare(AppState.settings.seriesTv, "picture")
            keyClick(Qt.Key_Down)                 // 8-67
            compare(AppState.settings.scrollSpeed || "normal", "normal")
            keyClick(Qt.Key_Right)
            verify((AppState.settings.scrollSpeed || "") !== "")
            keyClick(Qt.Key_Down)                 // koniec listy: bez wyjścia poza nią
            compare(page.option.key, "look.scroll_speed")

            keyClick(Qt.Key_PageDown)             // RB: następny dział, fokus zostaje w opcjach
            verify(page.inRows)
            compare(page.sections[page.section].key, "pads")
            keyClick(Qt.Key_PageDown)
            compare(page.option.key, "library.show")
            keyClick(Qt.Key_Return)               // 8-37: A pokazuje wszystkie wartości
            compare(findChild(page, "valuesLoader").item.items.length, 5)
            compare(AppState.settings.show, "all")
            keyClick(Qt.Key_Down); keyClick(Qt.Key_Return)
            tryVerify(function () { return page.activeFocus && page.picking === null })
            compare(AppState.settings.show, "installed")
            keyClick(Qt.Key_Down)                 // 8-87: kolejka, dawniej w filtrach
            compare(page.option.key, "queue")
            keyClick(Qt.Key_Return)
            tryVerify(function () { var q = findChild(page, "queueMenu"); return q !== null && q.activeFocus })
            keyClick(Qt.Key_Escape)
            tryVerify(function () { return page.activeFocus && findChild(page, "queueMenu") === null })
            keyClick(Qt.Key_Down)
            compare(page.option.key, "systems")
            keyClick(Qt.Key_Left)                 // wiersz bez wartości: lewo wraca do działów
            verify(!page.inRows)

            for (var i = 0; page.sections[page.section].key !== "updates" && i < page.sections.length; ++i) keyClick(Qt.Key_PageDown)
            keyClick(Qt.Key_Return)
            compare(page.option.key, "programVersion")
            keyClick(Qt.Key_Down)
            compare(page.option.key, "updates.check_interval")
            keyClick(Qt.Key_Right)
            compare(AppState.settings.interval, "weekly")
            keyClick(Qt.Key_Left)
            compare(AppState.settings.interval, "daily")
            keyClick(Qt.Key_Down)
            keyClick(Qt.Key_Return); keyClick(Qt.Key_Down); keyClick(Qt.Key_Return)
            compare(AppState.settings.policy, "auto")
            tryVerify(function () { return page.activeFocus })

            spy.target = page; spy.signalName = "closed"; spy.clear()
            keyClick(Qt.Key_Escape)               // najpierw do działów, potem wyjście
            compare(spy.count, 0)
            keyClick(Qt.Key_Escape)
            compare(spy.count, 1)
        }

        function test_hidden_kinds_dialog() {
            var page = open("library")
            keyClick(Qt.Key_Right); keyClick(Qt.Key_Down); while (page.option.key !== "kinds") keyClick(Qt.Key_Down)
            compare(page.option.key, "kinds")
            keyClick(Qt.Key_Return)
            tryVerify(function () { return findChild(page, "kindsDialog") !== null })
            var dialog = findChild(page, "kindsDialog")
            compare(dialog.sections[0].items.length, 12)
            dialog.confirmed({kinds: ["demo", "pirate", "mature", "casino"]})
            compare(AppState.settings.hide, "demo,pirate,mature,casino")
            tryVerify(function () { return page.activeFocus })
            compare(page.option.value, "4 z 12")
        }

        function test_languages_dialog_and_regions() {
            var page = open("library")
            keyClick(Qt.Key_Right)
            while (page.option.key !== "languages") keyClick(Qt.Key_Down)
            compare(page.option.key, "languages")
            keyClick(Qt.Key_Return)
            tryVerify(function () { return findChild(page, "languagesDialog") !== null })
            if (Samples.shotDir() !== "") { wait(300); grabImage(page).save(Samples.shotDir() + "/ust_jezyki.png") }
            findChild(page, "languagesDialog").confirmed({main: ["de"], known: ["en", "de", "pl"]})
            compare(page.option.value, "Deutsch, English, polski")
            compare(AppState.settings.languages, "de,en,pl")  // główny pierwszy, bez powtórzenia
            tryVerify(function () { return page.activeFocus })
            keyClick(Qt.Key_Down); keyClick(Qt.Key_Right)
            compare(AppState.settings.regions, "Europe,World,USA,Japan")
        }

        function test_achievements_login_and_logout() {
            AppState.setAchievements({user: "", found: [{family: "pcsx2", label: "PCSX2", user: "Gracz"}]})
            AppState.tv = true
            host.width = 1920; host.height = 1080
            var page = open("achievements")
            compare(page.rows.map(function (r) { return r.key }), ["raLogin", "raUse"])
            keyClick(Qt.Key_Return)
            keyClick(Qt.Key_Return)
            tryVerify(function () { return findChild(page, "raUser") && findChild(page, "raUser").activeFocus })
            var form = findChild(page, "raLoader").item
            for (var c of "gracz") keyClick(c)
            // 8-87: Tab idzie po polach i przyciskach okna, w kółko, i nie wychodzi na ekran pod spodem.
            for (var step of ["raPassword", "raLogin", "", "raBack", "raUser", "raPassword"]) {
                keyClick(Qt.Key_Tab)
                verify(form.activeFocus)
                if (step !== "") verify(findChild(form, step).activeFocus, step)
            }
            keyClick(Qt.Key_Backtab)
            verify(findChild(form, "raUser").activeFocus)
            keyClick(Qt.Key_Down)
            verify(findChild(form, "raPassword").activeFocus)
            for (c of "haslo") keyClick(c)
            keyClick(Qt.Key_Return)  // 7-34: w TV A otwiera klawiaturę, „Gotowe” wysyła
            var win = page.Window.contentItem
            tryVerify(function () { var k = findChild(win, "screenKeyboard"); return k && k.activeFocus })
            compare(findChild(win, "keyboardText").text, "●●●●●|")
            keyClick(Qt.Key_F10)
            tryVerify(function () { return AppState.achievements.checking === true })
            compare(AppState.achievements.checking, true)
            compare(findChild(form, "raPassword").text, "")  // hasło nie zostaje w oknie
            AppState.setAchievements({user: "", found: [], message: "Zła nazwa gracza albo hasło.", failed: true})
            compare(findChild(form, "raMessage").text, "Zła nazwa gracza albo hasło.")
            if (Samples.shotDir() !== "") { wait(300); grabImage(host).save(Samples.shotDir() + "/osiagniecia_logowanie.png") }
            AppState.setAchievements({user: "Gracz", found: []})
            tryVerify(function () { return !page.loggingIn && page.activeFocus })
            compare(page.rows.map(function (r) { return r.key }), ["raAccount", "achievements.hardcore", "raLogout"])
            compare(page.rows[1].value, "Wyłączony")
            if (Samples.shotDir() !== "") { wait(300); grabImage(host).save(Samples.shotDir() + "/osiagniecia.png") }
            AppState.setAchievements({})
            host.height = 720
        }

        function test_hints_follow_pad_kind() {
            compare(Input.padName("LB RB"), "LB RB")
            AppState.padKind = "ps"
            compare(Input.padName("LB RB"), "L1 R1")
            compare(Input.padName("↕"), "↕")
            if (Samples.shotDir() !== "") {
                AppState.tv = true
                host.width = 1920; host.height = 1080
                var bar = createTemporaryQmlObject('import EmuStart; HintsBar { x: 80; y: 800; textSize: 30; hints: ["A", "B", "X", "Y", "LT RT", "START"].map(function (b) { return {button: b, label: b} }) }', host)
                wait(300)
                grabImage(host).save(Samples.shotDir() + "/podpowiedzi_ps.png")
                host.width = 1280; host.height = 720
            }
            AppState.padKind = "nintendo"
            compare(Input.padName("A"), "B")
            compare(Input.padName("START"), "+")
            AppState.padKind = "xbox"
        }

        function test_pads_order() {
            AppState.setPads([])
            AppState.setSetting("pads.order", "")
            var page = open("pads")
            keyClick(Qt.Key_Right)
            compare(page.option.key, "noPads")
            function names() { return AppState.pads.map(function (p) { return p.name + p.player }).join(" ") }
            AppState.setPads([{id: "a", name: "A"}, {id: "b", name: "B"}])
            compare(names(), "A1 B2")
            keyClick(Qt.Key_Down)
            keyClick(Qt.Key_Return)               // B na początek, zaznaczenie idzie za nim
            compare(names(), "B1 A2")
            compare(page.option.label, "B")
            compare(page.option.value, "Gracz 1")
            AppState.setPads([{id: "c", name: "C"}, {id: "a", name: "A"}])  // B odłączony, C pierwszy raz
            compare(names(), "B0 A1 C2")
            AppState.setPads([{id: "c", name: "C"}, {id: "a", name: "A"}, {id: "b", name: "B"}])
            compare(names(), "B1 A2 C3")
            keyClick(Qt.Key_Right)
            compare(names(), "A1 B2 C3")
            compare(page.option.label, "B")
            compare(JSON.parse(AppState.settings.pads).map(function (p) { return p.id }).join(""), "abc")
            if (Samples.shotDir() !== "") {
                AppState.setPads([{id: "a", name: "A"}, {id: "b", name: "B"}])
                AppState.tv = true
                host.width = 1920; host.height = 1080
                wait(500)
                grabImage(host).save(Samples.shotDir() + "/ustawienia_pady.png")
                host.width = 1280; host.height = 720
            }
            AppState.setPads([])
            AppState.setSetting("pads.order", "")
        }

        function test_program_version_row() {
            var page = open("updates")
            compare(page.rows[0].key, "programVersion")
            compare(page.rows[0].value, AppState.programVersion)
            AppState.setNewVersion("0.1.999", 80000000)
            compare(page.rows[0].value, "0.1.999")
            spy.target = page; spy.signalName = "programRequested"; spy.clear()
            keyClick(Qt.Key_Return)
            keyClick(Qt.Key_Return)
            compare(spy.count, 1)
            AppState.setNewVersion("", 0)
        }

        // 8-37: foldery gier z pełną ścieżką i miejscem; błąd widać w tym samym dziale.
        function test_game_folders() {
            AppState.folders = {message: "Tego folderu nie da się użyć: brak dysku", failed: true,
                                "dir.games": {path: "D:\\Gry", custom: true, free: 12.3e9}, "dir.roms": {path: "C:\\EmuStart\\roms", custom: false, free: -1}}
            var page = open("places")
            keyClick(Qt.Key_Right)
            compare(page.option.value, "D:\\Gry")
            verify(page.option.help.indexOf("12,3 GB") > 0 && page.option.help.indexOf("brak dysku") > 0)
            keyClick(Qt.Key_Return)
            var menu = findChild(page, "folderLoader").item
            compare(menu.items.map(function (i) { return i.key }), ["choose", "show", "default"])
            menu.chosen("default")
            compare(AppState.settings["dir.games"], "games")
            tryVerify(function () { return page.activeFocus })
            keyClick(Qt.Key_Down)
            verify(page.option.help.indexOf("GB") < 0)  // nieznane miejsce nie udaje zera
            keyClick(Qt.Key_Return)
            compare(findChild(page, "folderLoader").item.items.length, 2)
            keyClick(Qt.Key_Escape)
            AppState.folders = {}
        }

        // A2-3: foldery na telefonie; wybór zostaje w pamięci urządzenia.
        Component { id: setupMaker; FolderSetup { width: 1280; height: 591; size: 22 } }
        function test_device_folders() {
            var root = "/storage/emulated/0"
            var tree = {"": {path: "", parent: "", folders: [root, "/storage/AB12"]}}
            tree[root] = {path: root, parent: "", folders: [root + "/Emu", root + "/RetroArch"]}
            tree[root + "/Emu"] = {path: root + "/Emu", parent: root, folders: []}
            var read = function (p) { var r = tree[p] || tree[""]; r.roots = [root, "/storage/AB12"]; return r }
            AppState.folders = {asked: false, "dir.roms": {path: root + "/EmuStartNew/roms", custom: false, free: -1},
                                "dir.retroarch": {path: root + "/RetroArch", custom: false, free: -1}, "dir.ps2": {path: "", custom: false, free: -1}}
            var setup = createTemporaryObject(setupMaker, host, {read: read})
            setup.forceActiveFocus()
            var menu = findChild(setup, "folderSetupMenu")
            compare(menu.items.map(function (i) { return i.value }), ["EmuStartNew/roms", "RetroArch", "nie znaleziono", undefined])
            if (Samples.shotDir() !== "") { wait(300); grabImage(host).save(Samples.shotDir() + "/foldery_telefon.png") }
            keyClick(Qt.Key_Down)
            keyClick(Qt.Key_Down)
            keyClick(Qt.Key_Return)
            var browser = findChild(setup, "folderBrowserLoader").item
            verify(browser)
            compare(browser.items.map(function (i) { return i.label }), ["Pamięć urządzenia", "Karta pamięci"])
            keyClick(Qt.Key_Return)
            compare(browser.items.map(function (i) { return i.label }), ["Użyj tego folderu", "Folder wyżej", "Emu", "RetroArch"])
            if (Samples.shotDir() !== "") { wait(300); grabImage(host).save(Samples.shotDir() + "/foldery_wybor.png") }
            browser.chosen(root + "/Emu")
            compare(browser.note, "Pamięć urządzenia/Emu")
            browser.chosen("^")
            compare(browser.note, "Pamięć urządzenia")
            browser.chosen(root + "/Emu")
            keyClick(Qt.Key_Return)
            compare(AppState.settings["dir.ps2"], root + "/Emu")
            tryVerify(function () { return menu.activeFocus })
            spy.target = setup; spy.signalName = "confirmed"; spy.clear()
            menu.chosen("go")
            compare(spy.count, 1)
            AppState.folders = {}
        }

        // Mysz nad wierszem zmienia tylko opis, Enter nadal działa na zaznaczony wiersz.
        function test_hover_describes_only() {
            var page = open("look")
            keyClick(Qt.Key_Right)
            // Wiersze listy powstają przy rysowaniu, a wolniejszy komputer rysuje dopiero po chwili.
            tryVerify(function () {
                var row = findChild(page, "row_look.animations")
                if (row) mouseMove(row, 20, 10)
                return page.described && page.described.key === "look.animations"
            })
            compare(page.option.key, "profile")
            mouseMove(page, 5, 5)
            tryVerify(function () { return page.described.key === "profile" })
        }

        function test_problem_history() {
            AppState.setJobFinished(false, "Za mało miejsca na dysku D:.")
            compare(AppState.problems[0].text, "Za mało miejsca na dysku D:.")
            verify(AppState.problemsText().indexOf("Za mało miejsca") > 0)
            var page = open("help")
            compare(page.rows[0].key, "copyProblems")
            compare(page.rows[1].label, "Za mało miejsca na dysku D:.")
            Samples.clearMessage()
        }

        function test_exit_is_last_section() {
            var page = open("exit")
            keyClick(Qt.Key_Down)
            compare(page.section, page.sections.length - 1)
            spy.target = page; spy.signalName = "exitRequested"; spy.clear()
            keyClick(Qt.Key_Return)
            compare(spy.count, 1)
        }

        function test_shots() {
            if (Samples.shotDir() === "") skip("bez ES_QML_SHOTS")
            AppState.tv = true
            host.width = 1920; host.height = 1080
            var page = open("library")
            keyClick(Qt.Key_Right)
            wait(700)
            grabImage(host).save(Samples.shotDir() + "/ustawienia.png")
            AppState.tv = false
            host.width = 1280; host.height = 720
            wait(300)
            grabImage(host).save(Samples.shotDir() + "/ustawienia_pulpit.png")
            host.width = 700; host.height = 500
            wait(300)
            grabImage(host).save(Samples.shotDir() + "/ustawienia_waskie.png")
            host.height = 720
        }

        function test_reconnect_opens_enroll_screen_and_back_keeps_server() {
            var page = open("player")
            keyClick(Qt.Key_Return)
            while (page.option.key !== "reconnect") keyClick(Qt.Key_Down)
            spy.target = page; spy.signalName = "closed"; spy.clear()
            keyClick(Qt.Key_Return)
            compare(spy.count, 1)
            compare(AppState.phase, "enroll")
            verify(AppState.enrollOptional)
            page.destroy()
            var enroll = createTemporaryObject(enrollC, host)
            tryVerify(function () { return enroll.linkField.activeFocus })
            for (var i = 0; i < 5; ++i) keyClick(Qt.Key_Down)
            var back = findChild(enroll, "enrollBack")
            verify(back.visible && back.activeFocus)
            keyClick(Qt.Key_Return)
            compare(AppState.phase, "loading")
            verify(!AppState.enrollOptional)
            AppState.setPhase("ready")
        }

        // 7-4: ekran źródeł grafik obsługiwany samą klawiaturą; klucz znika z pola po wysłaniu.
        function test_art_sources_key_entry() {
            AppState.setArtSources([{id: "steamgriddb", label: "SteamGridDB", about: "Okładki",
                                     keyPage: "https://example.test/klucz", ready: false, message: "", failed: false}])
            var page = open("advanced")
            keyClick(Qt.Key_Right)
            while (page.option.key !== "art") keyClick(Qt.Key_Down)
            keyClick(Qt.Key_Return)
            verify(page.editingArt)
            tryVerify(function () { var k = findChild(page, "artKey0"); return k && k.activeFocus })
            var key = findChild(page, "artKey0")
            keyClick(Qt.Key_A); keyClick(Qt.Key_B)
            compare(key.text, "ab")
            keyClick(Qt.Key_Return)
            verify(findChild(page, "artSave0").activeFocus)
            verify(!findChild(page, "artDrop0").visible)
            keyClick(Qt.Key_Return)
            compare(key.text, "ab")  // 8-37: znika dopiero po przyjęciu przez serwis
            compare(findChild(page, "artSave0").text, "SPRAWDZAM…")
            AppState.setArtSources([{id: "steamgriddb", label: "SteamGridDB", about: "Okładki",
                                     keyPage: "https://example.test/klucz", ready: true, message: "Działa", failed: false}])
            verify(findChild(page, "artDrop0").visible)
            compare(findChild(page, "artMessage0").text, "Działa")
            compare(key.text, "")
            keyClick(Qt.Key_Escape)
            verify(!page.editingArt)
            tryVerify(function () { return page.activeFocus })
            AppState.setArtSources([])
        }

        function test_device_approval_overlay_traps_focus_and_decides() {
            AppState.setPendingDevices([{id: 7, login: "ola", deviceName: "Laptop"},
                                        {id: 8, login: "jan", deviceName: "TV"}])
            var overlay = createTemporaryObject(approvalC, host)
            tryVerify(function () { return overlay.visible && findChild(overlay, "deny").activeFocus })
            keyClick(Qt.Key_Return)               // wciśnięte, zanim okno się pojawiło: nic nie rozstrzyga
            compare(AppState.pendingDevices.length, 2)
            keyClick(Qt.Key_Left)                 // strzałka z biblioteki też nie zostawia ZEZWÓL
            tryVerify(function () { return !overlay.settling && findChild(overlay, "deny").activeFocus })
            verify(findChild(overlay, "requestText").text.indexOf("Laptop") >= 0)
            keyClick(Qt.Key_Down)                 // nie wychodzi z nakładki
            verify(findChild(overlay, "deny").activeFocus)
            keyClick(Qt.Key_Left)
            verify(findChild(overlay, "allow").activeFocus)
            AppState.setPendingDevices([{id: 7, login: "ola", deviceName: "Laptop"},
                                        {id: 8, login: "jan", deviceName: "TV"}])  // odświeżenie listy
            verify(findChild(overlay, "allow").activeFocus && !overlay.settling)
            keyClick(Qt.Key_Right)
            verify(findChild(overlay, "deny").activeFocus)
            keyClick(Qt.Key_Return)               // ODRZUĆ pierwsze → drugie zgłoszenie
            compare(AppState.pendingDevices.length, 1)
            verify(findChild(overlay, "requestText").text.indexOf("TV") >= 0)
            verify(findChild(overlay, "deny").activeFocus && overlay.settling)  // następne znów od ODRZUĆ
            Input.keyboards = 1
            verify(!overlay.visible)              // nie zasłania pisania
            Input.keyboards = 0
            verify(overlay.visible)
            tryVerify(function () { return !overlay.settling })
            keyClick(Qt.Key_Left); keyClick(Qt.Key_Return)
            compare(AppState.pendingDevices.length, 0)
            verify(!overlay.visible)
        }
    }
}
