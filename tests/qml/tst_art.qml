import QtQuick
import QtTest
import EmuStart

// Przeglądarka grafik (7-6): sama klawiatura, dostawca zastąpiony w tst_main.cpp.
Item {
    id: host
    width: 1280
    height: 720

    Component { id: detailsC; GameDetails { anchors.fill: parent } }
    Component { id: sourcesC; ArtSources { anchors.fill: parent } }
    Component { id: pickerC; ArtPicker { anchors.fill: parent } }
    SignalSpy { id: spy }

    TestCase {
        name: "Art"
        when: windowShown

        function init() { failOnWarning(/undefined|TypeError|ReferenceError/) }
        function cleanup() {
            AppState.setSetting("profile", "desktop")
            AppState.setSetting("look.art_size", "1")
        }
        function picker(title, id) {
            var p = createTemporaryObject(pickerC, host, {game: {gameId: id || "gog:1", title: title, year: 1990}})
            AppState.art.useSource("steamgriddb")
            AppState.art.show("cover", false)
            return p
        }
        function shot(name) {
            if (Samples.shotDir() !== "") grabImage(host).save(Samples.shotDir() + "/" + name + ".png")
        }

        function test_opens_from_game_page_and_returns_focus() {
            var page = createTemporaryObject(detailsC, host,
                {game: {gameId: "gog:1", title: "Gra", system: "GOG", year: 1999},
                 view: {gameId: "gog:1", title: "Gra", description: "", package: "", state: "none"}})
            tryVerify(function () { return findChild(page, "close").activeFocus })
            for (var i = 0; i < 4; ++i) keyClick(Qt.Key_Right)  // gwiazdka, kolekcje, seria, grafiki
            verify(findChild(page, "option_art").activeFocus)
            keyClick(Qt.Key_Return)
            tryVerify(function () { var g = findChild(page, "artGrid"); return g && g.activeFocus })
            keyClick(Qt.Key_Escape)
            tryVerify(function () { return findChild(page, "option_art").activeFocus })
            verify(!page.artOpen)
        }

        function test_pages_without_repeats_and_choice() {
            var p = picker("Gra")
            var grid = findChild(p, "artGrid")
            tryCompare(AppState.art, "count", 50)
            shot("siatka")
            keyClick(Qt.Key_Down)
            tryVerify(function () { return grid.activeFocus })
            for (var i = 0; i < 20 && AppState.art.count === 50; ++i) { keyClick(Qt.Key_Down); wait(20) }
            tryCompare(AppState.art, "count", 60)
            verify(!AppState.art.more)

            spy.target = p; spy.signalName = "chosen"; spy.clear()
            grid.currentIndex = 2
            keyClick(Qt.Key_Return)          // jedno naciśnięcie wybiera, bez pełnego ekranu
            compare(spy.count, 1)
            compare(spy.signalArguments[0][2], "1/2.png")
            compare(p.previewRow, -1)

            grid.currentIndex = 3
            keyClick(Qt.Key_F3)
            var preview = findChild(p, "artPreview")
            tryVerify(function () { return preview.visible && AppState.art.preview.toString() !== "" })
            compare(p.previewRow, 3)
            keyClick(Qt.Key_Right)
            compare(p.previewRow, 4)
            keyClick(Qt.Key_Plus)
            compare(preview.zoom, 1.5)
            keyClick(Qt.Key_Right)          // powiększona: przesuwa, nie zmienia grafiki
            compare(p.previewRow, 4)
            keyClick(Qt.Key_Escape)
            compare(preview.zoom, 1)
            shot("podglad")
            spy.target = p; spy.signalName = "chosen"; spy.clear()
            keyClick(Qt.Key_Return)
            compare(spy.count, 1)
            compare(spy.signalArguments[0][0], "cover")
            compare(spy.signalArguments[0][2], "1/4.png")
            // Wybór wraca do listy i nie zamyka okna: grafika jest oznaczona, LB/RB od razu daje następny rodzaj.
            tryVerify(function () { return grid.activeFocus && !preview.visible })
            compare(p.picked.cover, "1/4.png")
            verify(findChild(p, "artStatus").text.indexOf("Wybrano") === 0)
            p.picked = {"cover": "1/4.png", "cover+": "1/5.png"}
            p.pickRef("1/4.png")
            compare(p.picked["cover+"], undefined)  // nieruchoma zastępuje animację
            shot("wybrana")
            keyClick(Qt.Key_PageDown)
            compare(AppState.art.kind, "hero")
            compare(p.pickedNote, "")
        }

        // Logo jest zawsze nieruchome; filtr „animowane” wraca przy okładce i tle, a pad nie traci zaznaczenia.
        function test_logo_has_no_animations() {
            var p = picker("Gra")
            tryCompare(AppState.art, "count", 50)
            findChild(p, "motion").forceActiveFocus()
            keyClick(Qt.Key_Return)
            verify(AppState.art.animated)
            keyClick(Qt.Key_PageUp)
            compare(AppState.art.kind, "logo")
            verify(!AppState.art.animated)
            verify(!findChild(p, "motion").visible)
            verify(findChild(p, "artGrid").activeFocus)
            keyClick(Qt.Key_PageDown)
            compare(AppState.art.kind, "cover")
            verify(AppState.art.animated)
        }

        function test_animation_plays_in_preview() {
            var p = picker("Gra")
            tryCompare(AppState.art, "count", 50)
            findChild(p, "motion").forceActiveFocus()
            keyClick(Qt.Key_Return)
            verify(AppState.art.animated)
            tryCompare(AppState.art, "count", 50)
            // Na liście ruszają się wszystkie widoczne, choć fokus jest na filtrze; 0 ma nieruchomą miniaturę serwisu.
            verify(findChild(p, "motion").activeFocus)
            for (const name of ["tile0", "tile1"]) {
                tryVerify(function () { var t = findChild(p, name); return t && t.ready })
                var tile = findChild(p, name)
                var frame = tile.shownFrames
                tryVerify(function () { return tile.shownFrames > frame + 3 }, 2000)  // plik ma 2 klatki: także od początku
            }
            p.openPreview(0)
            var full = findChild(p, "artFull")
            tryVerify(function () { return full.ready })
            var first = full.shownFrames
            tryVerify(function () { return full.shownFrames > first }, 2000)
            // Powrót do rodzaju w tym samym oknie: lista i miniatury od razu, bez pytania serwisu.
            p.closePreview()
            AppState.art.show("hero", true)
            compare(AppState.art.count, 0)
            tryCompare(AppState.art, "count", 50)
            AppState.art.show("cover", true)
            compare(AppState.art.count, 50)
            tryVerify(function () { var t = findChild(p, "tile0"); return t && t.source.toString() !== "" }, 100)
            AppState.art.show("cover", false)
        }

        function test_uncertain_match_loads_best_and_lets_correct() {
            var p = picker("Nieznana", "gog:738")  // własna gra: inne testy zapamiętują tytuł dla gog:1
            tryVerify(function () { return AppState.art.games.length === 2 })
            tryCompare(AppState.art, "count", 50)  // grafiki najbliższego tytułu bez pytania
            compare(AppState.art.picked, AppState.art.games[0].id)
            shot("najblizszy")
            var term = findChild(p, "artTerm")
            var list = findChild(p, "artTitles")
            verify(!list.visible)  // bez podpowiedzi, dopóki nic nie wpisano
            term.forceActiveFocus()
            keyClick("n"); keyClick(" "); keyClick("e")
            compare(term.text, "n e")
            wait(400)  // szuka samo po przerwie w pisaniu
            tryVerify(function () { return list.visible && AppState.art.games.length === 2 })
            // 7-38: samo pisanie nie zmienia grafik; dopiero wskazany tytuł.
            compare(AppState.art.picked, "steamgriddb:1")
            compare(AppState.art.count, 50)
            shot("szukanie")
            keyClick(Qt.Key_Down)
            keyClick(Qt.Key_Down)
            keyClick(Qt.Key_Return)
            tryCompare(AppState.art, "count", 50)
            compare(AppState.art.refAt(0), "2/0.png")
            verify(!list.visible)
            verify(findChild(p, "artGrid").activeFocus)
            term.forceActiveFocus()  // powrót do pola: lista znowu jest
            verify(list.visible)
            keyClick(Qt.Key_Escape)
            verify(!list.visible)
            // Następne otwarcie pokazuje od razu wskazaną grę.
            p.destroy()
            wait(0)
            p = picker("Nieznana", "gog:738")
            tryCompare(AppState.art, "count", 50)
            compare(AppState.art.picked, "steamgriddb:2")
            verify(findChild(p, "artStatus").text.indexOf("Gra B") >= 0)
            AppState.art.search("awaria")
            tryVerify(function () { return findChild(p, "artStatus").text.indexOf("nie odpowiada") >= 0 })
        }

        function test_second_source() {
            var p = picker("Gra")
            tryCompare(AppState.art, "count", 50)
            tryVerify(function () { return findChild(p, "source_igdb") !== null })
            findChild(p, "source_igdb").forceActiveFocus()
            keyClick(Qt.Key_Return)
            tryCompare(AppState.art, "count", 1)
            compare(AppState.art.refAt(0), "t_1080p/9.jpg")
            verify(findChild(p, "source_igdb").primary)
            shot("dwa_serwisy")
            AppState.art.useSource("steamgriddb")
            tryCompare(AppState.art, "count", 50)
        }

        function test_sources_scroll_to_focused_field() {
            var list = []
            for (var i = 0; i < 5; ++i)
                list.push({id: "s" + i, label: "Serwis " + i, about: "Okładki", keyPage: "https://x", ready: false})
            AppState.setArtSources(list)
            var s = createTemporaryObject(sourcesC, host)
            tryVerify(function () { var k = findChild(s, "artKey0"); return k && k.activeFocus })
            for (var j = 0; j < 14; ++j) {
                keyClick(Qt.Key_Down)
                var item = Input.focused(s.focusables())
                var y = item.mapToItem(s, 0, 0).y
                verify(y >= 0 && y + item.height <= s.height, "krok " + j + ": pole na " + y)
            }
            verify(findChild(s, "artKey4").mapToItem(s, 0, 0).y < s.height)
            AppState.setArtSources([])
        }

        function test_grid_selection_stays_on_screen() {
            var p = picker("Gra")
            var grid = findChild(p, "artGrid")
            tryCompare(AppState.art, "count", 50)
            grid.forceActiveFocus()
            for (var i = 0; i < 12; ++i) {
                keyClick(Qt.Key_Down); wait(33)
                var item = grid.itemAtIndex(grid.currentIndex)
                verify(item && item.y + item.height > grid.contentY && item.y < grid.contentY + grid.height, "krok " + i)
            }
        }

        // 8-65: każdy stan kluczy na innych komputerach da się obsłużyć samym padem i nic nie ginie z ekranu.
        function test_vault_states_by_keys_data() {
            return [{tag: "off", first: "vaultStart"}, {tag: "missing", first: "vaultStart"},
                    {tag: "on", first: "vaultRenew"}, {tag: "waiting", first: "vaultLeave"},
                    {tag: "locked", first: "vaultCodeField"}, {tag: "suspicious", first: "vaultLeave"},
                    {tag: "conflict", first: "vaultMine0"}]
        }
        function test_vault_states_by_keys(data) {
            var list = [{id: "s0", label: "Serwis", about: "Okładki", keyPage: "https://x", ready: true}]
            AppState.setArtSources(list)
            AppState.setVault({state: data.tag, busy: false, code: "", message: "", failed: false,
                               conflicts: data.tag === "conflict" ? [{name: "art.s0", label: "Serwis"}, {name: "art.s1", label: "Inny"}] : []})
            var s = createTemporaryObject(sourcesC, host, {start: 1})
            tryVerify(function () { return findChild(s, data.first).activeFocus })
            compare(findChild(s, "artDrop0").text, ["on", "waiting", "conflict", "suspicious"].indexOf(data.tag) >= 0
                    ? "USUŃ NA WSZYSTKICH KOMPUTERACH" : "USUŃ KLUCZ")
            verify(findChild(s, "vaultState").text.length > 20)
            shot("klucze_" + data.tag)
            var seen = {}
            for (var i = 0; i < 20; ++i) {
                keyClick(Qt.Key_Right)
                var item = Input.focused(s.focusables())
                verify(item && item.visible, "krok " + i)
                seen[item.objectName] = true
            }
            verify(seen["artBack"])
            if (data.tag === "conflict") verify(seen["vaultTheirs1"])
            if (["on", "locked", "conflict", "suspicious"].indexOf(data.tag) >= 0) {
                findChild(s, "vaultRemove").activated()
                tryVerify(function () { return findChild(s, "vaultPassword").activeFocus })
                verify(findChild(s, "vaultPassword").password)
                verify(!findChild(s, "vaultRemove").visible)
                findChild(s, "vaultKeep").forceActiveFocus()
                keyClick(Qt.Key_Return)
                tryVerify(function () { return Input.focused(s.focusables()) !== null && !findChild(s, "vaultPassword").visible })
            }
            AppState.setVault({})
            AppState.setArtSources([])
        }

        function test_vault_code_shown_until_saved() {
            AppState.setVault({state: "off", busy: false, code: "", conflicts: []})
            var s = createTemporaryObject(sourcesC, host, {start: 0})
            tryVerify(function () { return findChild(s, "vaultStart").activeFocus })
            keyClick(Qt.Key_Return)
            AppState.setVault({state: "on", busy: false, code: "ABCD-EFGH-JKMN-PQRS-TVWX-YZ01-2345-6789", conflicts: []})
            tryVerify(function () { return findChild(s, "vaultCopy").activeFocus })  // przycisk WŁĄCZ zniknął
            compare(findChild(s, "vaultCode").text, "ABCD-EFGH-JKMN-PQRS-TVWX-YZ01-2345-6789")
            verify(!findChild(s, "vaultRenew").visible)
            shot("klucze_kod")
            AppState.setVault({state: "on", busy: false, code: "", conflicts: []})
            verify(findChild(s, "vaultRenew").visible)
            AppState.setVault({})
        }

        function test_two_part_key() {
            AppState.setArtSources([{id: "igdb", label: "IGDB", about: "Serie", keyPage: "https://x", ready: false,
                                     keyLabel: "Client ID", secretLabel: "Client Secret"}])
            var s = createTemporaryObject(sourcesC, host)
            tryVerify(function () { var k = findChild(s, "artKey0"); return k && k.activeFocus })
            findChild(s, "artKey0").text = "abc"
            keyClick(Qt.Key_Return)
            tryVerify(function () { return findChild(s, "artSecret0").activeFocus })
            verify(findChild(s, "artSecret0").password)
            findChild(s, "artSecret0").text = "def"
            shot("klucz_igdb")
            AppState.tv = true  // w TV nie ma kursora, więc adres da się otworzyć tylko przyciskiem
            verify(findChild(s, "artOpen0").visible)
            findChild(s, "artSave0").forceActiveFocus()
            keyClick(Qt.Key_Right)
            verify(findChild(s, "artOpen0").activeFocus)
            findChild(s, "artSave0").activated()
            compare(findChild(s, "artKey0").text, "abc")  // 8-37: po odmowie zostaje do poprawienia
            AppState.setArtSources([{id: "igdb", label: "IGDB", about: "Serie", keyPage: "https://x", ready: true, checking: false,
                                     failed: false, keyLabel: "Client ID", secretLabel: "Client Secret"}])
            compare(findChild(s, "artSecret0").text, "")
            compare(findChild(s, "artKey0").text, "")
            AppState.setArtSources([])
        }

        function test_tv_pad_only() {
            AppState.setSetting("profile", "tv")  // zapis wielkości miniatur wczytuje ustawienia od nowa
            var p = picker("Gra")
            var grid = findChild(p, "artGrid")
            tryCompare(AppState.art, "count", 50)
            tryVerify(function () { return grid.activeFocus })
            wait(300)
            shot("tv")
            verify(findChild(p, "motion").visible && !findChild(p, "restoreArt").visible && !findChild(p, "artClose").visible)
            verify(grid.height > host.height * 0.7, "siatka ma " + grid.height)

            keyClick(Qt.Key_PageDown)
            compare(AppState.art.kind, "hero")
            keyClick(Qt.Key_PageUp); keyClick(Qt.Key_PageUp)
            compare(AppState.art.kind, "logo")
            keyClick(Qt.Key_PageDown)
            compare(AppState.art.kind, "cover")
            tryCompare(AppState.art, "count", 50)
            keyClick(Qt.Key_Plus)
            compare(p.tile, 1.25)

            keyClick(Qt.Key_F2)  // X: opcje
            tryVerify(function () { return findChild(p, "source_all").activeFocus })
            verify(!findChild(p, "kind_cover").visible)
            shot("tv_opcje")
            keyClick(Qt.Key_Escape)
            verify(grid.activeFocus && !p.optionsOpen)

            keyClick(Qt.Key_Up)  // z pierwszego rzędu do szukania
            verify(findChild(p, "artTerm").activeFocus)
            keyClick(Qt.Key_Backspace)
            verify(findChild(p, "artTerm").activeFocus)
            keyClick(Qt.Key_Escape)
            verify(grid.activeFocus)
            spy.target = p; spy.signalName = "closed"; spy.clear()
            keyClick(Qt.Key_Escape)
            compare(spy.count, 1)
        }

        // 8-4: krótsza lista (tu jedno logo) nie może zostawić zaznaczenia poza końcem.
        function test_tv_selection_survives_shorter_list() {
            AppState.tv = true
            var p = picker("Gra")
            var grid = findChild(p, "artGrid")
            tryCompare(AppState.art, "count", 50)
            tryVerify(function () { return grid.activeFocus })
            grid.currentIndex = 30
            findChild(p, "artTerm").forceActiveFocus()
            keyClick(Qt.Key_PageUp)
            compare(AppState.art.kind, "logo")
            tryCompare(AppState.art, "count", 1)
            keyClick(Qt.Key_Down)
            verify(grid.activeFocus)
            compare(grid.currentIndex, 0)
            verify(grid.currentItem && grid.currentItem.current)
            shot("tv_krotsza_lista")
            spy.target = p; spy.signalName = "chosen"; spy.clear()
            keyClick(Qt.Key_Return)
            compare(spy.count, 1)
        }

        // 7-39: jedna lista ze wszystkich serwisów; wskazany tytuł obowiązuje w każdym z nich.
        // 8-81: prośba jednego serwisu o przerwę nie kończy szukania w drugim.
        function test_limited_source_does_not_stop_others() {
            var p = picker("Przerwa", "gog:781")
            AppState.art.useSource("all")
            tryCompare(AppState.art, "count", 1)
            compare(AppState.art.refAt(0), "t_1080p/7.jpg")
            verify(AppState.art.message.indexOf("nie przyjmuje klucza") < 0)  // 8-82: nie pyta drugi raz
            AppState.art.useSource("steamgriddb")
            // Wskazany przez gracza serwis jest pytany od nowa.
            tryVerify(function () { return AppState.art.message.indexOf("nie przyjmuje klucza") > 0 })
            compare(AppState.art.count, 0)
        }

        function test_all_sources_together() {
            var p = picker("Gra", "gog:739")  // wskazany tytuł zostaje w pamięci tej gry
            AppState.art.useSource("all")
            tryCompare(AppState.art, "count", 51)
            verify(findChild(p, "source_all").primary)
            function refs() {
                var out = []
                for (var i = 0; i < AppState.art.count; ++i) out.push(AppState.art.refAt(i))
                return out
            }
            verify(refs().indexOf("1/0.png") >= 0 && refs().indexOf("t_1080p/9.jpg") >= 0)
            AppState.art.show("logo", false)  // 7-43: serwis bez logo nie jest pytany
            tryCompare(AppState.art, "count", 1)
            compare(AppState.art.refAt(0), "1/0.png")
            AppState.art.useSource("igdb")
            compare(AppState.art.count, 0)
            verify(!AppState.art.busy && AppState.art.message.indexOf("nie ma grafik tego rodzaju") > 0)
            AppState.art.useSource("all")
            AppState.art.show("cover", false)
            tryCompare(AppState.art, "count", 51)
            AppState.art.search("inna")
            tryCompare(AppState.art.games, "length", 2)  // ten sam tytuł z dwóch serwisów raz
            AppState.art.choose(AppState.art.games[1].id)
            tryCompare(AppState.art, "count", 51)
            // Drugi serwis mógł jeszcze nie podać tytułów; wtedy szuka wskazanego sam („9”).
            verify(refs().indexOf("2/0.png") >= 0 && refs().some(function (r) { return r.indexOf("t_1080p/") === 0 }))
            compare(AppState.art.pickedTitle, "Gra B")
            shot("wszystkie")
            AppState.art.useSource("steamgriddb")
        }

        function test_current_pictures_follow_choice() {
            var p = picker("Gra")
            tryCompare(AppState.art, "count", 50)
            tryVerify(function () { return AppState.art.data(AppState.art.index(0, 0), 257).toString() !== "" })
            compare(findChild(p, "current_cover").source.toString(), "")
            p.choose(0)
            tryVerify(function () { return findChild(p, "current_cover").ready })
            shot("obecne")
            p.resize(1.25)
            compare(p.tile, 1.25)
        }

        function test_tv_enter_shows_titles() {
            AppState.tv = true
            var p = picker("Gra")
            tryCompare(AppState.art, "count", 50)
            var term = findChild(p, "artTerm")
            term.forceActiveFocus()
            term.text = "inna"
            AppState.sendEnter()  // „Gotowe” klawiatury ekranowej
            tryVerify(function () { return findChild(p, "artTitles").visible })
            compare(AppState.art.picked, "steamgriddb:1")
            keyClick(Qt.Key_Down)
            verify(findChild(p, "artTitlesList").activeFocus)
            shot("tv_tytuly")
            keyClick(Qt.Key_Down)
            keyClick(Qt.Key_Return)
            compare(AppState.art.picked, "steamgriddb:2")
        }

        function test_tv_not_found_leads_to_title_field() {
            AppState.tv = true
            var p = picker("Gra")
            tryCompare(AppState.art, "count", 50)
            AppState.art.search("awaria", true)
            tryCompare(AppState.art, "count", 0)
            keyClick(Qt.Key_Down)
            verify(findChild(p, "artTerm").activeFocus)
        }
    }
}
