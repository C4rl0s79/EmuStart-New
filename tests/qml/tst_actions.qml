import QtQuick
import QtTest
import EmuStart

// Akcje szczegółów gry według stanu pakietu i formularz rejestracji — sama klawiatura (jak pad).
Item {
    id: host
    width: 1280
    height: 720
    // Zrzuty jak w programie: tło okna i systemowa czcionka (offscreen jej nie zna).
    Rectangle { anchors.fill: parent; color: Theme.background }
    FontLoader { source: Samples.shotDir() === "" ? "" : "file:///C:/Windows/Fonts/segoeui.ttf" }

    Component { id: detailsC; GameDetails { anchors.fill: parent } }
    Component { id: narrowC; GameDetails { width: 700; height: 600 } }
    Component { id: enrollC; EnrollScreen { anchors.fill: parent } }

    SignalSpy { id: spy }

    TestCase {
        name: "Actions"
        when: windowShown

        // 2026-12-15: zaznaczona pozycja sekcji bez `atLeastOne` (DLC, extras) dawała undefined dla bool.
        function init() { failOnWarning(/undefined/) }

        function details(view, job) {
            var page = createTemporaryObject(detailsC, host,
                {game: {gameId: "gog:5", title: "Gra", system: "GOG", year: 1999}, view: view, jobActive: job})
            verify(page !== null)
            return page
        }
        function visibleActions(page) {
            var names = []
            for (const n of ["install", "adopt", "resume", "play", "cancel", "retry"]) {
                if (findChild(page, n).visible) names.push(n)
            }
            return names.concat(page.options.map(function (i) { return i.key })
                                    .filter(function (k) { return ["repair", "uninstall", "remove_extras"].indexOf(k) >= 0 }))
        }
        function hasMore(page, key) { return page.options.some(function (i) { return i.key === key }) }
        // Czynność z rzędu przycisków, samymi klawiszami od pierwszego przycisku.
        function more(page, key) {
            page.buttons()[0].forceActiveFocus()
            var at = page.buttons().findIndex(function (b) { return b.objectName === "option_" + key })
            verify(at > 0)
            for (var i = 0; i < at; ++i) keyClick(Qt.Key_Right)
            verify(findChild(page, "option_" + key).activeFocus)
            keyClick(Qt.Key_Return)
        }

        function test_buttons_follow_package_state() {
            var loading = details({}, false)
            compare(visibleActions(loading), [])
            compare(findChild(loading, "status").text, "Wczytuję szczegóły…")

            // 8-22: grę ze Steama można tylko uruchomić.
            var steam = details({gameId: "steam:620", package: "steam:620", state: "installed", description: ""}, false)
            compare(visibleActions(steam), ["play"])

            var none = details({gameId: "gog:5", package: "gog:7", state: "none", description: "Opis"}, false)
            compare(visibleActions(none), ["install"])
            tryVerify(function () { return findChild(none, "install").activeFocus })
            compare(findChild(none, "description").text, "Opis")

            // 6b-18: pliki gry są na dysku bez wpisu.
            var found = details({gameId: "gog:5", package: "gog:7", state: "none", description: "", found: "same"}, false)
            compare(visibleActions(found), ["adopt"])
            verify(findChild(found, "status").text.indexOf("w tej samej wersji") >= 0)
            tryVerify(function () { return findChild(found, "adopt").activeFocus })
            // 8-35: najpierw pytanie z opisem skutków, zaznaczone ANULUJ.
            spy.target = found; spy.signalName = "adopt"; spy.clear()
            keyClick(Qt.Key_Return)
            tryVerify(function () { var c = findChild(found, "dialogCancel"); return c && c.activeFocus })
            verify(findChild(found, "dialogNote").text.indexOf("mody") > 0)
            keyClick(Qt.Key_Return)
            compare(spy.count, 0)
            tryVerify(function () { return findChild(found, "adopt").activeFocus })
            keyClick(Qt.Key_Return)
            tryVerify(function () { var c = findChild(found, "dialogCancel"); return c && c.activeFocus })
            keyClick(Qt.Key_Left); keyClick(Qt.Key_Return)
            compare(spy.count, 1)

            var noPkg = details({gameId: "gog:5", package: "", state: "none", description: ""}, false)
            compare(visibleActions(noPkg), [])
            verify(findChild(noPkg, "status").text.indexOf("nie ma jeszcze pakietu") >= 0)

            var busy = details({gameId: "gog:5", package: "gog:7", state: "installing", description: ""}, true)
            compare(visibleActions(busy), ["cancel"])
            var paused = details({gameId: "gog:5", package: "gog:7", state: "installing", description: ""}, false)
            compare(visibleActions(paused), ["resume", "uninstall"])
            compare(findChild(paused, "option_uninstall").text, "Usuń pobrane pliki")

            // Wąskie okno: wszystkie przyciski mieszczą się w szerokości (zawijanie), WRÓĆ też.
            var narrow = createTemporaryObject(narrowC, host, {
                game: {gameId: "gog:5", title: "Gra", system: "GOG", year: 1999}, jobActive: false,
                view: {gameId: "gog:5", package: "gog:7", state: "installed", description: "", extras: "installed",
                       extrasUrl: "file:///x", extrasFiles: [{path: "extras/a.zip", name: "a.zip", bytes: 1, selected: true}]}})
            var row = findChild(narrow, "actions")
            var back = findChild(narrow, "close")
            verify(back.visible)
            verify(back.x + back.width <= row.width)
            verify(row.mapToItem(narrow, 0, 0).x + row.width <= narrow.width)

            // Widoczny powrót do biblioteki w każdym stanie; Enter na nim zamyka szczegóły.
            for (const p of [loading, none, noPkg, busy, paused])
                verify(findChild(p, "close").visible)
            findChild(loading, "close").forceActiveFocus()
            spy.target = loading; spy.signalName = "closed"; spy.clear()
            keyClick(Qt.Key_Return)
            compare(spy.count, 1)
        }

        // 8-35: odpowiedź o poprzedniej grze nie trafia na stronę następnej; błąd ma „Spróbuj ponownie”.
        function test_only_the_asked_game_is_shown() {
            AppState.openGame("gog:1")
            AppState.openGame("gog:2")
            Samples.takeGame({asked: "gog:1", gameId: "gog:1"})
            compare(AppState.game.gameId, undefined)
            Samples.failGame("gog:1", "stary błąd")
            compare(AppState.game.failed, undefined)
            Samples.failGame("gog:2", "serwer nie odpowiada")
            compare(AppState.game.failed, "serwer nie odpowiada")

            var page = details(AppState.game, false)
            compare(visibleActions(page), ["retry"])
            verify(findChild(page, "status").text.indexOf("serwer nie odpowiada") > 0)
            spy.target = page; spy.signalName = "retry"; spy.clear()
            tryVerify(function () { return findChild(page, "retry").activeFocus })
            keyClick(Qt.Key_Return)
            compare(spy.count, 1)

            Samples.takeGame({asked: "gog:2", gameId: "gog:2"})
            compare(AppState.game.gameId, "gog:2")
            Samples.failGame("gog:2", "nieudane odświeżenie")
            compare(AppState.game.gameId, "gog:2")  // ostatnie dane zostają
            Samples.clearMessage()  // stan jest wspólny dla wszystkich testów
            AppState.openGame("")
        }

        // 8-35: odświeżenie danych w tle nie zamyka okna ani nie zmienia tego, co gracz w nim zaznaczył.
        function test_refresh_keeps_open_dialog() {
            var v = {gameId: "gog:5", package: "gog:7", state: "installed", description: "",
                     dlcs: [{id: "1", title: "A", bytes: 1, selected: true}, {id: "2", title: "B", bytes: 1, selected: true}]}
            var page = details(v, false)
            page.runOption("dlc")
            tryVerify(function () { var c = findChild(page, "dialogConfirm"); return c && c.activeFocus })
            findChild(page, "opt_dlc_2").forceActiveFocus()
            keyClick(Qt.Key_Return)
            page.view = JSON.parse(JSON.stringify(v))
            compare(page.dialogKind, "dlc")
            verify(findChild(page, "opt_dlc_2").activeFocus)
            compare(findChild(page, "optionsDialog").chosen.dlc, ["1"])
            v.state = "none"
            page.view = JSON.parse(JSON.stringify(v))
            compare(page.dialogKind, "")  // plików już nie ma: okno nie ma czego dotyczyć
        }

        function test_long_description_full_and_scrolls_with_keys() {
            // 5c-17: cały opis (bez ucinania po 10 liniach), góra/dół przewija, gdy się nie mieści.
            var lines = []
            for (var i = 0; i < 80; ++i) lines.push("Linia opisu numer " + i)
            var page = details({gameId: "gog:5", package: "gog:7", state: "none", description: lines.join("\n")}, false)
            tryVerify(function () { return findChild(page, "install").activeFocus })
            var desc = findChild(page, "description")
            compare(desc.text, lines.join("\n"))
            verify(!desc.truncated)
            var area = findChild(page, "descriptionArea")
            verify(area.scrollable)
            compare(area.contentY, 0)
            for (i = 0; i < 4 && area.contentY === 0; ++i) keyClick(Qt.Key_Down)  // najpierw niższe linie przycisków
            verify(area.contentY > 0)
            verify(Input.focused(page.buttons()) !== null)  // fokus zostaje na przyciskach
            keyClick(Qt.Key_Up)
            compare(area.contentY, 0)
        }

        // 8-67: w TV krzyżak tylko wybiera przyciski, a opis przewija prawa gałka.
        function test_right_stick_scrolls_description() {
            AppState.tv = true
            var lines = []
            for (var i = 0; i < 80; ++i) lines.push("Linia opisu numer " + i)
            var page = details({gameId: "gog:5", package: "gog:7", state: "none", description: lines.join("\n")}, false)
            tryVerify(function () { return findChild(page, "install").activeFocus })
            var area = findChild(page, "descriptionArea")
            tryVerify(function () { return area.scrollable })
            for (i = 0; i < 6; ++i) keyClick(Qt.Key_Down)
            compare(area.contentY, 0)
            AppState.setSetting("look.scroll_speed", "slow")
            for (i = 0; i < 100; ++i) AppState.scrolled(0.001)  // ułamki piksela się sumują
            var slow = area.contentY
            verify(slow > 0)
            AppState.scrolled(-1)
            compare(area.contentY, 0)
            AppState.setSetting("look.scroll_speed", "fast")
            for (i = 0; i < 100; ++i) AppState.scrolled(0.001)
            verify(area.contentY > 3 * slow)
            var before = area.contentY
            page.picking = "collections"
            AppState.scrolled(0.1)
            compare(area.contentY, before)  // otwarte okno zasłania opis
            page.picking = ""
            AppState.setSetting("look.scroll_speed", "normal")
            AppState.tv = false
        }

        function test_facts_panel() {
            // 5c-17: studio, wydawca, data (po polsku), gatunki; brakujące pola pominięte.
            var page = details({gameId: "gog:5", package: "gog:7", state: "none", description: "", developer: "Techland",
                                publisher: "Techland", releaseDate: "2016-02-09", genres: ["Action", "FPP"]}, false)
            compare(findChild(page, "fact_Studio").text, "Studio: Techland")
            compare(findChild(page, "fact_Wydawca").text, "Wydawca: Techland")
            compare(findChild(page, "fact_Data wydania").text, "Data wydania: 9 lutego 2016")
            compare(findChild(page, "fact_Gatunki").text, "Gatunki: Action, FPP")
            var bare = details({gameId: "gog:5", package: "gog:7", state: "none", description: "", publisher: "GOG"}, false)
            verify(findChild(bare, "fact_Studio") === null)
            compare(findChild(bare, "fact_Wydawca").text, "Wydawca: GOG")
        }

        function test_update_only_when_server_has_newer() {
            var data = {gameId: "gog:5", package: "gog:7", state: "installed", description: ""}
            verify(!hasMore(details(data, false), "update"))
            var page = details(Object.assign({hasUpdate: true}, data), false)
            spy.target = page; spy.signalName = "update"; spy.clear()
            more(page, "update")
            compare(spy.count, 1)
        }
        function test_installed_game_play_and_uninstall_with_keys() {
            var page = details({gameId: "gog:5", package: "gog:7", state: "installed", description: ""}, false)
            compare(visibleActions(page), ["play", "repair", "uninstall"])
            tryVerify(function () { return findChild(page, "play").activeFocus })
            spy.target = page; spy.signalName = "play"; spy.clear()
            keyClick(Qt.Key_Return)
            compare(spy.count, 1)
            keyClick(Qt.Key_Right)
            verify(findChild(page, "close").activeFocus)
            keyClick(Qt.Key_Right)
            verify(findChild(page, "favorite").activeFocus)
            spy.signalName = "repair"; spy.clear()
            more(page, "repair")
            compare(spy.count, 1)
            verify(findChild(page, "option_repair").activeFocus)
            // Nowe dane gry tworzą przyciski od nowa; fokus zostaje na tym samym.
            page.view = Object.assign({}, page.view, {description: "Nowy"})
            wait(0)
            tryVerify(function () { return findChild(page, "option_repair").activeFocus })
            // ODINSTALUJ otwiera okno (sama gra, zaznaczona); potwierdzenie wysyła remove(gra, bez extras).
            spy.signalName = "remove"; spy.clear()
            more(page, "uninstall")
            compare(spy.count, 0)
            // 8-35: na start zaznaczone jest ANULUJ, więc sam Enter niczego nie usuwa.
            tryVerify(function () { return findChild(page, "dialogCancel") !== null
                                           && findChild(page, "dialogCancel").activeFocus })
            verify(findChild(page, "opt_game_game").text.indexOf("✓") === 0)
            keyClick(Qt.Key_Left)
            keyClick(Qt.Key_Return)
            compare(spy.count, 1)
            compare(spy.signalArguments[0][0], true)
            compare(spy.signalArguments[0][1], [])
            tryVerify(function () { return findChild(page, "option_uninstall").activeFocus })
            spy.signalName = "closed"; spy.clear()
            keyClick(Qt.Key_Escape)
            compare(spy.count, 1)
        }

        function dialogOf(page) {
            tryVerify(function () { return findChild(page, "optionsDialog") !== null })
            return findChild(page, "optionsDialog")
        }

        function test_install_dialog_languages_and_extras_with_keys() {
            var files = [{path: "extras/manual.pdf", name: "manual.pdf", bytes: 2000000, selected: true},
                         {path: "extras/old_game.zip", name: "old_game.zip", bytes: 300000000, selected: true}]
            var page = details({gameId: "gog:5", package: "gog:7", state: "none", description: "", extras: "available",
                                languages: ["en", "de", "pl"], extrasFiles: files}, false)
            tryVerify(function () { return findChild(page, "install").activeFocus })
            verify(!findChild(page, "extras_toggle"))  // wybór nie na ekranie gry
            spy.target = page; spy.signalName = "install"; spy.clear()
            keyClick(Qt.Key_Return)
            compare(spy.count, 0)  // najpierw okno
            var d = dialogOf(page)
            tryVerify(function () { return findChild(d, "dialogConfirm").activeFocus })
            // Domyślnie: pierwszy język, wszystkie extras.
            compare(d.chosen.lang, ["en"])
            compare(d.chosen.extras, ["extras/manual.pdf", "extras/old_game.zip"])
            keyClick(Qt.Key_Up)                   // extras w kolumnie: ostatnia pozycja
            verify(findChild(d, "opt_extras_extras/old_game.zip").activeFocus)
            verify(findChild(d, "opt_extras_extras/old_game.zip").y
                   > findChild(d, "opt_extras_extras/manual.pdf").y)  // jedna pod drugą
            keyClick(Qt.Key_Return)               // odznacz starą wersję gry
            keyClick(Qt.Key_Up)
            verify(findChild(d, "opt_extras_extras/manual.pdf").activeFocus)
            keyClick(Qt.Key_Up)                   // rząd języków (obok siebie)
            verify(findChild(d, "opt_lang_en").activeFocus)
            compare(findChild(d, "opt_lang_de").y, findChild(d, "opt_lang_en").y)
            keyClick(Qt.Key_Return)               // ostatniego języka nie da się odznaczyć
            compare(d.chosen.lang, ["en"])
            keyClick(Qt.Key_Right); keyClick(Qt.Key_Right)
            keyClick(Qt.Key_Return)               // + polski
            verify(findChild(d, "opt_lang_en").text.indexOf("GŁÓWNY") > 0)   // kilka: pierwszy oznaczony
            verify(findChild(d, "opt_lang_pl").text.indexOf("GŁÓWNY") < 0)
            verify(d.sections[0].title.indexOf("zainstalują się wszystkie zaznaczone") >= 0)
            keyClick(Qt.Key_Left); keyClick(Qt.Key_Left)
            keyClick(Qt.Key_Return)               // - angielski: polski główny
            compare(d.chosen.lang, ["pl"])
            verify(findChild(d, "dialogNote").text.indexOf("2,0 MB") >= 0)
            keyClick(Qt.Key_Down); keyClick(Qt.Key_Down); keyClick(Qt.Key_Down)
            verify(findChild(d, "dialogConfirm").activeFocus)
            keyClick(Qt.Key_Return)
            compare(spy.count, 1)
            compare(spy.signalArguments[0][0], ["pl"])
            compare(spy.signalArguments[0][1], true)
            compare(spy.signalArguments[0][2], ["extras/old_game.zip"])
            tryVerify(function () { return findChild(page, "optionsDialog") === null })

            // B zamyka okno bez instalacji; gra bez wyboru instaluje się od razu.
            findChild(page, "install").forceActiveFocus()
            keyClick(Qt.Key_Return)
            dialogOf(page)
            spy.clear()
            keyClick(Qt.Key_Escape)
            tryVerify(function () { return findChild(page, "install").activeFocus })
            compare(spy.count, 0)
            var single = details({gameId: "gog:5", package: "gog:7", state: "none", description: "", languages: []}, false)
            spy.target = single; spy.clear()
            tryVerify(function () { return findChild(single, "install").activeFocus })
            keyClick(Qt.Key_Return)
            compare(spy.count, 1)
            verify(findChild(single, "optionsDialog") === null)
        }

        function test_chosen_dlcs_leave_the_screen_as_plain_text() {
            var chosen = {dlc: ["11", "12"].filter(function () { return true })}
            compare(Samples.chosenDlcs(chosen.dlc), "[11,12]")
            compare(Samples.chosenDlcs([]), "[]")               // żaden dodatek
            compare(Samples.chosenDlcs(undefined), "wszystkie")
            compare(Samples.chosenDlcs(null), "wszystkie")
        }

        function test_install_dialog_single_language() {
            // 5c-16: języki gry się wykluczają — wybór jednego, nagłówek mówi to wprost.
            var page = details({gameId: "gog:5", package: "gog:7", state: "none", description: "",
                                languages: ["en", "de", "pl"], singleLanguage: true}, false)
            tryVerify(function () { return findChild(page, "install").activeFocus })
            spy.target = page; spy.signalName = "install"; spy.clear()
            keyClick(Qt.Key_Return)
            var d = dialogOf(page)
            verify(d.sections[0].title.indexOf("można wybrać tylko jeden") >= 0)
            compare(d.chosen.lang, ["en"])
            findChild(d, "opt_lang_pl").forceActiveFocus()
            keyClick(Qt.Key_Return)
            compare(d.chosen.lang, ["pl"])        // polski zamiast angielskiego, nie obok
            keyClick(Qt.Key_Return)
            compare(d.chosen.lang, ["pl"])        // jedynego nie da się odznaczyć
            findChild(d, "dialogConfirm").forceActiveFocus()
            keyClick(Qt.Key_Return)
            compare(spy.count, 1)
            compare(spy.signalArguments[0][0], ["pl"])
        }

        function manyDlcs(n, selected) {
            var out = []
            for (var i = 0; i < n; ++i)
                out.push({id: String(100 + i), title: "Dodatek numer " + (i + 1), bytes: 1000000 * (i + 1),
                          selected: selected(i)})
            return out
        }

        function test_install_dialog_long_dlc_list_scrolls_with_keys() {
            var page = details({gameId: "gog:5", package: "gog:7", state: "none", description: "",
                                languages: ["en", "pl"], dlcs: manyDlcs(40, function () { return true })}, false)
            tryVerify(function () { return findChild(page, "install").activeFocus })
            spy.target = page; spy.signalName = "install"; spy.clear()
            keyClick(Qt.Key_Return)
            var d = dialogOf(page)
            tryVerify(function () { return findChild(d, "dialogConfirm").activeFocus })
            compare(d.chosen.dlc.length, 40)  // domyślnie wszystkie posiadane
            var list = findChild(d, "dialogList")
            verify(findChild(d, "dialogScrollBar").visible)
            verify(list.height < list.contentHeight)
            verify(findChild(d, "dialogConfirm").visible)  // przyciski nie uciekają za krawędź
            compare(list.contentY, 0)
            keyClick(Qt.Key_Up)  // ostatni rząd DLC: lista przewija się za fokusem
            var last = findChild(d, "opt_dlc_139")
            tryVerify(function () { return last.activeFocus })
            verify(list.contentY > 0)
            var p = last.mapToItem(list, 0, 0)
            verify(p.y >= 0 && p.y + last.height <= list.height)
            keyClick(Qt.Key_Return)  // odznacz ostatni
            compare(d.chosen.dlc.length, 39)
            // WSZYSTKIE/ŻADNE: nad listą, w nawigacji.
            var all = findChild(d, "all_dlc")
            compare(all.text, "WSZYSTKIE")
            all.forceActiveFocus()
            keyClick(Qt.Key_Return)
            compare(d.chosen.dlc.length, 40)
            compare(all.text, "ŻADNE")
            keyClick(Qt.Key_Return)
            compare(d.chosen.dlc, [])
            keyClick(Qt.Key_Down)
            verify(findChild(d, "opt_dlc_100").activeFocus)
            findChild(d, "dialogConfirm").forceActiveFocus()
            keyClick(Qt.Key_Return)  // instalacja bez DLC też jest wyborem
            compare(spy.count, 1)
            compare(spy.signalArguments[0][0], ["en"])
            compare(spy.signalArguments[0][3], [])
        }

        function test_installed_game_dlc_change_with_keys() {
            var page = details({gameId: "gog:5", package: "gog:7", state: "installed", description: "",
                                dlcs: manyDlcs(3, function (i) { return i !== 1 })}, false)
            verify(hasMore(page, "dlc"))
            spy.target = page; spy.signalName = "chooseDlcs"; spy.clear()
            more(page, "dlc")
            var d = dialogOf(page)
            verify(findChild(d, "dialogTitle").text.indexOf("Dodatki do gry: ") === 0)
            compare(d.chosen.dlc, ["100", "102"])  // jak na dysku
            verify(!findChild(d, "all_dlc").visible)  // krótka lista bez WSZYSTKIE/ŻADNE
            verify(!findChild(d, "dialogScrollBar").visible)
            verify(findChild(d, "dialogNote").text.indexOf("usunięte z dysku") >= 0)
            tryVerify(function () { return findChild(d, "dialogConfirm").activeFocus })
            keyClick(Qt.Key_Up)
            verify(findChild(d, "opt_dlc_102").activeFocus)  // lista w kolumnie: od ostatniej
            keyClick(Qt.Key_Up)
            keyClick(Qt.Key_Return)  // + drugi
            keyClick(Qt.Key_Down); keyClick(Qt.Key_Down)
            verify(findChild(d, "dialogConfirm").activeFocus)
            keyClick(Qt.Key_Return)
            compare(spy.count, 1)
            compare(spy.signalArguments[0][0], ["100", "101", "102"])
            // Gra bez DLC: bez przycisku.
            var plain = details({gameId: "gog:5", package: "gog:7", state: "installed", description: ""}, false)
            verify(!hasMore(plain, "dlc"))
        }

        function test_extras_and_remove_dialogs_with_keys() {
            var files = [{path: "extras/manual.pdf", name: "manual.pdf", bytes: 2000000, selected: true},
                         {path: "extras/old_game.zip", name: "old_game.zip", bytes: 300000000, selected: false}]
            // Gra zainstalowana, extras na dysku (jeden plik pominięty wcześniej).
            var page = details({gameId: "gog:5", package: "gog:7", state: "installed", description: "", extras: "installed",
                                extrasUrl: "file:///x", extrasFiles: files}, false)
            verify(hasMore(page, "extras"))
            verify(hasMore(page, "extras_open"))
            // EXTRAS…: stan z dysku, zmiana wyboru wysyła pominięte.
            more(page, "extras")
            var d = dialogOf(page)
            compare(d.chosen.extras, ["extras/manual.pdf"])
            verify(findChild(d, "dialogNote").text.indexOf("usunięte z dysku") >= 0)
            keyClick(Qt.Key_Up)                   // lista w kolumnie: ostatnia pozycja
            keyClick(Qt.Key_Return)               // + stara wersja
            keyClick(Qt.Key_Up)
            keyClick(Qt.Key_Return)               // - podręcznik
            keyClick(Qt.Key_Down); keyClick(Qt.Key_Down)
            spy.target = page; spy.signalName = "chooseExtras"; spy.clear()
            keyClick(Qt.Key_Return)
            compare(spy.count, 1)
            compare(spy.signalArguments[0][0], ["extras/manual.pdf"])

            // ODINSTALUJ: gra i extras na dysku zaznaczone; odznaczony podręcznik zostaje.
            tryVerify(function () { return findChild(page, "optionsDialog") === null })
            more(page, "uninstall")
            d = dialogOf(page)
            compare(d.chosen.game, ["game"])
            compare(d.chosen.extras, ["extras/manual.pdf"])
            verify(findChild(d, "opt_extras_extras/old_game.zip") === null)  // nie ma go na dysku
            keyClick(Qt.Key_Up)                   // extras
            keyClick(Qt.Key_Return)               // zostaw podręcznik
            keyClick(Qt.Key_Down)
            spy.signalName = "remove"; spy.clear()
            keyClick(Qt.Key_Return)
            compare(spy.count, 1)
            compare(spy.signalArguments[0][0], true)
            compare(spy.signalArguments[0][1], [])

            // 5c-17: same extras bez gry — USUŃ EXTRAS zamiast ODINSTALUJ, okno tylko z extras.
            var only = details({gameId: "gog:5", package: "gog:7", state: "none", description: "", extras: "installed",
                                extrasUrl: "file:///x", extrasFiles: files}, false)
            compare(visibleActions(only), ["install", "remove_extras"])
            more(only, "remove_extras")
            d = dialogOf(only)
            verify(d.title.indexOf("Usunięcie materiałów dodatkowych") === 0)
            compare(findChild(d, "dialogConfirm").text, "USUŃ ZAZNACZONE")
            verify(findChild(d, "opt_game_game") === null)
            spy.target = only; spy.clear(); tryVerify(function () { return findChild(d, "dialogCancel").activeFocus })
            keyClick(Qt.Key_Left)
            keyClick(Qt.Key_Return)
            compare(spy.count, 1)
            compare(spy.signalArguments[0][0], false)
            compare(spy.signalArguments[0][1], ["extras/manual.pdf"])
        }

        function test_enroll_form_with_keyboard_only() {
            var page = createTemporaryObject(enrollC, host)
            tryVerify(function () { return page.linkField.activeFocus })
            var link = "esn-enroll:?host=dom&port=8443&fp=" + "ab".repeat(32)
            page.linkField.text = "https://zla.strona"      // 8-38: zły link nie daje przycisku POŁĄCZ
            compare(page.kind, "bad")
            verify(!page.connectButton.visible)
            page.linkField.text = link + "&code=ABCD"       // link z kodem: bez loginu i hasła
            verify(page.connectButton.visible && !page.loginField.visible)
            page.linkField.text = link
            verify(page.loginField.visible && !page.connectButton.visible)
            keyClick(Qt.Key_Down); verify(page.pasteButton.activeFocus)
            keyClick(Qt.Key_Down)
            verify(page.loginField.activeFocus)
            keyClick(Qt.Key_A)
            keyClick(Qt.Key_Return)  // Enter w polu = następne pole
            verify(page.passwordField.activeFocus)
            keyClick(Qt.Key_X)
            keyClick(Qt.Key_Down); keyClick(Qt.Key_Down)
            verify(page.connectButton.activeFocus)
            spy.target = page; spy.signalName = "submitted"; spy.clear()
            keyClick(Qt.Key_Return)
            compare(spy.count, 1)
            compare(spy.signalArguments[0][0], link)
            compare(spy.signalArguments[0][1], "a")
            compare(spy.signalArguments[0][2], "x")
            keyClick(Qt.Key_Up)
            verify(!page.connectButton.activeFocus)
        }

        function test_enroll_by_scanned_code() {
            var page = createTemporaryObject(enrollC, host)
            tryVerify(function () { return page.linkField.activeFocus })
            verify(!page.scanButton.visible)  // komputer nie ma skanera
            page.destroy(); wait(0)
            page = createTemporaryObject(enrollC, host, {handheld: true})
            tryVerify(function () { return page.scanButton.activeFocus })  // nie pole: klawiatura zasłania ekran
            page.scanButton.forceActiveFocus()
            keyClick(Qt.Key_Down); verify(page.linkField.activeFocus)
            var note = findChild(page, "scanNote")
            AppState.codeScanned("", true)
            verify(note.visible && page.linkField.text === "")
            AppState.codeScanned("", false)  // rezygnacja niczego nie zmienia
            verify(!note.visible && page.linkField.text === "")
            spy.target = page; spy.signalName = "submitted"; spy.clear()
            AppState.codeScanned("https://zla.strona", false)
            compare(page.kind, "bad")
            verify(!page.connectButton.visible)
            var link = "esn-enroll:?host=dom&port=8443&fp=" + "ab".repeat(32) + "&code=ABCD"
            AppState.codeScanned(link, false)
            compare(page.linkField.text, link)
            verify(page.connectButton.activeFocus)
            compare(spy.count, 0)  // samo zeskanowanie nie łączy
            keyClick(Qt.Key_Return)
            compare(spy.count, 1)
            compare(spy.signalArguments[0][0], link)
        }

        function test_gog_saves_status() {
            var page = details({gameId: "gog:5", package: "gog:7", state: "installed", description: "", savesPlace: "unknown", savesFolder: true}, false)
            verify(findChild(page, "fact_Zapisy").text.indexOf("Tylko na tym komputerze") > 0)
            verify(findChild(page, "option_saves_folder") !== null)
            page.destroy(); wait(0)
            page = details({gameId: "gog:5", package: "gog:7", state: "installed", description: "", savesPlace: "synced", savesFolder: false}, false)
            verify(findChild(page, "fact_Zapisy") !== null)
            compare(findChild(page, "option_saves_folder"), null)
        }

        function test_install_cost_text() {
            var page = details({gameId: "gog:5", package: "gog:7", state: "none", description: "", cost: {download: 24.1e9, disk: 31e9, free: 40e9, drive: "D:"}}, false)
            compare(findChild(page, "status").text, "Pobieranie: ok. 24,1 GB · na dysku: ok. 31,0 GB · wolne na D: 40,0 GB")
            verify(page.costText({download: 1, disk: 31e9, free: 30e9, drive: "D:"}).indexOf("brakuje 1,0 GB") > 0)
            compare(page.costText(undefined), "")
        }

        function test_background_is_game_hero_or_hall() {
            var page = details({gameId: "gog:5", package: "gog:7", state: "installed", description: ""}, false)
            verify(findChild(page, "hall").visible)            // gra bez hero: nasza grafika
            page.game = {gameId: "gog:5", title: "Gra", system: "GOG", year: 1999, hero: "qrc:/emustart/hall-backdrop.jpg"}
            verify(!findChild(page, "hall").visible)
            compare(findChild(page, "backdropPicture").source.toString(), "qrc:/emustart/hall-backdrop.jpg")
            // 7-7j: cały obraz na szerokość ekranu, w swoich proporcjach.
            var hero = findChild(page, "backdropPicture")
            tryCompare(hero, "status", Image.Ready)
            compare(hero.width, page.width)
            verify(hero.paintedWidth <= hero.width + 1 && hero.paintedHeight <= hero.height + 1)
            fuzzyCompare(hero.paintedWidth / hero.paintedHeight, hero.implicitWidth / hero.implicitHeight, 0.02)
            page.game = {gameId: "gog:5", title: "Gra", system: "GOG", year: 1999, hero: "qrc:/brak.jpg"}
            ignoreWarning(/Cannot open/)
            tryVerify(function () { return findChild(page, "hall").visible })  // uszkodzona grafika
        }

        // 8-13: gwiazdka pokazuje, czy gra jest w kolekcji „Ulubione” (wielkość liter bez znaczenia).
        function test_favorite_star() {
            var page = details({gameId: "gog:5", package: "gog:7", state: "none", description: ""}, false)
            var star = findChild(page, "favorite")
            page.game = AppState.library.get(0)
            compare(star.text, "☆")
            Samples.showGroups(true, true)
            compare(star.text, "★")
            Samples.showGroups(true)
            compare(star.text, "☆")
            Samples.showGroups(false)
        }

        // U2: strona gry pod palec, w najgorszym razie: administrator, wszystkie czynności i długie teksty.
        function test_touch_page_data() {
            return [{tag: "telefon_poziom", w: 913, h: 420}, {tag: "telefon_pion", w: 420, h: 913},
                    {tag: "tablet_poziom", w: 1100, h: 720}, {tag: "tablet_pion", w: 720, h: 1100}]
        }
        function test_touch_page(row) {
            AppState.touch = true; AppState.tv = true
            host.width = row.w; host.height = row.h
            var v = {gameId: "emu:5", package: "rom:7", state: "installed", description: "Opis gry pobrany z serwera, w kilku zdaniach. ".repeat(20),
                     developer: "Studio o długiej nazwie", publisher: "Wydawca", releaseDate: "1995-02-09", genres: ["Akcja", "Przygodowa"], emulated: true,
                     emulator: "RetroArch", savesPlace: "synced", version: "(USA)", versionChoice: "7", hasUpdate: true,
                     versions: [{key: "7", label: "(USA)"}, {key: "8", label: "(Europe)"}]}
            for (const state of ["installed", "none"]) {
                v.state = state
                var page = details(v, false)
                page.game = {gameId: "emu:5", title: "Przykładowa gra z długim tytułem", system: "SNES", year: 1995}
                wait(50)
                if (Samples.shotDir() !== "") { wait(500); grabImage(host).save(Samples.shotDir() + "/" + row.tag + "_strona_" + state + ".png") }
                var all = page.buttons()
                verify(all.length >= 7)
                if (row.tag !== "telefon_pion" && Qt.fontFamilies().indexOf("Segoe UI") >= 0) {  // typowa gra: siedem czynności w jednym rzędzie; czcionka zastępcza jest szersza
                    var width = 6 * 8
                    for (const k of ["favorite", "option_collections", "option_series", "option_art", "option_saves", "option_emulator"]) width += findChild(page, k).width
                    if (state === "installed") verify(width + findChild(page, "option_uninstall").width <= findChild(page, "options").width, "czynności nie mieszczą się w rzędzie: " + width + " z " + findChild(page, "options").width)
                }
                for (const b of all.concat([findChild(page, "factChips")])) {
                    var p = b.mapToItem(host, 0, 0)
                    verify(p.x >= 0 && p.x + b.width <= row.w + 1 && p.y >= 0 && p.y + b.height <= row.h + 1, b.objectName + " poza ekranem")
                    verify(b.height >= 42, b.objectName + " za niski")
                }
                var tile = findChild(page, "detailsCover"), corner = tile.mapToItem(host, 0, 0)
                verify(tile.visible && corner.x >= 60 && corner.y >= 0, "okładka zasłania „Wstecz”")
                var desc = findChild(page, "descriptionPanel"), chips = findChild(page, "factChips")
                verify(desc.height >= 60, "brak miejsca na opis: " + desc.height)
                verify(desc.mapToItem(host, 0, desc.height).y <= chips.mapToItem(host, 0, 0).y, "opis zachodzi na szczegóły")
                mouseClick(findChild(page, "chip_Wydanie"))
                compare(page.picking, "version")
                page.destroy()
                wait(0)
            }
            AppState.touch = false; AppState.tv = false
            host.width = 1280; host.height = 720
        }

        function test_shots() {
            if (Samples.shotDir() === "") skip("bez ES_QML_SHOTS")
            AppState.tv = true
            host.width = 1920; host.height = 1080
            var lorem = "Opis gry pobrany z serwera. Opowiada o świecie, bohaterach i zasadach w kilku zdaniach. ".repeat(9)
            var v = {gameId: "gog:5", package: "gog:7", state: "installed", description: lorem + "\n\n" + lorem, developer: "Studio",
                     publisher: "Wydawca", releaseDate: "2016-02-09", genres: ["Akcja", "Przygodowa", "Pierwszoosobowa"],
                     extras: "installed", extrasUrl: "file:///x", dlcs: manyDlcs(3, function (i) { return i !== 1 }),
                     extrasFiles: [{path: "a", name: "a", bytes: 1, selected: true}],
                     launchTasks: [{key: "p", label: "DirectX 11"}, {key: "q", label: "DirectX 9"}], selectedTask: "p"}
            for (const hero of ["file:///" + Samples.shotDir() + "/hero.png", ""]) {
                var page = details(v, false)
                page.game = {gameId: "gog:5", title: "Przykładowa gra z długim tytułem", system: "GOG", year: 2016, hero: hero, logo: hero ? "data:image/svg+xml;utf8,<svg xmlns='http://www.w3.org/2000/svg' width='620' height='150'><text y='115' font-size='120' font-weight='bold' fill='gold'>LOGO GRY</text></svg>" : ""}
                wait(900)
                grabImage(host).save(Samples.shotDir() + (hero ? "/gra.png" : "/gra_bez_hero.png"))
                if (hero) {
                    page.openDialog("dlc")
                    wait(300)
                    grabImage(host).save(Samples.shotDir() + "/gra_dlc.png")
                }
                page.destroy()
                wait(50)
            }
            AppState.tv = false
            host.width = 1280; host.height = 720
            details(v, false)
            wait(500)
            grabImage(host).save(Samples.shotDir() + "/gra_pulpit.png")
        }

        function test_rom_version_picked_with_one_press() {
            var v = {gameId: "gog:5", package: "rom:7", state: "none", description: "", version: "(Europe)", versionChoice: "7",
                     versions: [{key: "7", label: "(Europe)"}, {key: "8", label: "(USA) (Rev 1)"}, {key: "9", label: "(Japan) (Demo)"}]}
            var page = details(v, false)
            compare(findChild(page, "fact_Wydanie").text, "Wydanie: (Europe)")
            more(page, "version")
            tryVerify(function () { var m = findChild(page, "versionMenu"); return m && m.activeFocus })
            var m = findChild(page, "versionMenu")
            compare(m.items.map(function (i) { return i.label }), ["Automatycznie", "(Europe)", "(USA) (Rev 1)", "(Japan) (Demo)"])
            compare(m.current, 1)  // zaznaczona wybrana
            if (Samples.shotDir() !== "") { wait(300); grabImage(host).save(Samples.shotDir() + "/gra_wersje.png") }
            spy.target = page; spy.signalName = "chooseVersion"; spy.clear()
            keyClick(Qt.Key_Down)
            keyClick(Qt.Key_Return)
            compare(spy.count, 1)
            compare(spy.signalArguments[0][0], "8")
            tryVerify(function () { return findChild(page, "versionMenu") === null })
            // Jedna wersja = nie ma czego wybierać.
            verify(!hasMore(details({gameId: "gog:5", package: "rom:7", state: "none", description: "", version: "(Europe)",
                                     versions: [v.versions[0]]}, false), "version"))
        }

        // 8-111: wydania różnią się końcówką długiej nazwy, więc cała musi być widoczna, razem z „wybrana”.
        function test_long_version_names_are_whole() {
            var base = "Bardzo dluga nazwa gry - Podtytul tej gry (Japan) [T-En by Tlumacz v1.0"
            var v = {gameId: "gog:5", package: "rom:7", state: "none", description: "", version: "(Japan)", versionChoice: "9",
                     versions: [{key: "7", label: "(Japan)"}, {key: "8", label: base + "a]"}, {key: "9", label: base + "b][Dodatek]"}]}
            for (var tv of [false, true]) {
                AppState.tv = tv
                host.width = tv ? 1920 : 900; host.height = tv ? 1080 : 600
                var page = details(v, false)
                more(page, "version")
                var m = null
                tryVerify(function () { m = findChild(page, "versionMenu"); return m && m.activeFocus })
                wait(300)
                var last = 0
                for (var key of ["", "7", "8", "9"]) {
                    var row = findChild(m, "row_" + key)
                    var name = findChild(row, "rowLabel"), value = findChild(row, "rowValue")
                    verify(!name.truncated && name.contentWidth <= name.width + 1 && name.height <= row.height, key)
                    verify(name.x + name.width <= value.x + 1, key)
                    compare(value.text, key === "9" ? "wybrana" : "")
                    verify(!value.truncated && (key !== "9" || value.width > 20), key)
                    var y = row.mapToItem(m, 0, 0).y
                    verify(y >= last, key)  // wyższe wiersze nie zachodzą na siebie
                    last = y + row.height
                }
                verify(findChild(m, "row_9").height > findChild(m, "row_7").height)
                if (Samples.shotDir() !== "") grabImage(host).save(Samples.shotDir() + "/dlugie_wersje_" + (tv ? "tv" : "pc") + ".png")
                keyClick(Qt.Key_Escape)
                tryVerify(function () { return findChild(page, "versionMenu") === null })
            }
            AppState.tv = false
            host.width = 1280; host.height = 720
        }

        // 8-70: tylko administrator, tylko gra z ROM-u; wybór z listy, inna nazwa i powrót do automatu.
        function test_admin_corrects_description() {
            var v = {gameId: "emu:snes:1", package: "rom:7", state: "none", description: "Zły opis"}
            verify(!hasMore(details(v, false), "description"))
            AppState.setAdmin(true)
            verify(!hasMore(details({gameId: "gog:5", package: "gog:5", state: "none", description: ""}, false), "description"))
            var page = details(v, false)
            page.game = {gameId: "emu:snes:1", title: "Gra", system: "SNES"}
            more(page, "description")
            var m = null
            tryVerify(function () { m = findChild(page, "describeMenu"); return m && m.activeFocus })
            compare(m.note, "Szukam…")
            AppState.descriptionFound("emu:snes:2", {query: "", title: "Inna", manual: false, items: []})
            compare(m.note, "Szukam…")  // odpowiedź dla innej gry
            AppState.descriptionFound("emu:snes:1", {query: "", title: "Gra", manual: false, items: [{id: 7, title: "Gra", year: 1991}, {id: 8, title: "Gra 2", year: 0}]})
            compare(m.items.map(function (i) { return i.label + "|" + i.value }), ["Gra|1991", "Gra 2|"])
            if (Samples.shotDir() !== "") { wait(300); grabImage(host).save(Samples.shotDir() + "/popraw_opis.png") }
            m.typed("Druga")
            compare(m.note, "Szukam…")
            compare(m.items.length, 0)
            AppState.descriptionFound("emu:snes:1", {query: "", title: "Gra", manual: false, items: []})
            compare(m.note, "Szukam…")  // spóźniona odpowiedź na poprzednią nazwę
            AppState.descriptionFound("emu:snes:1", {query: "Druga", title: "Gra", manual: true, items: []})
            compare(m.items.map(function (i) { return i.key }), ["typed", "auto"])
            verify(m.activeFocus)
            keyClick(Qt.Key_Return)
            tryVerify(function () { return findChild(page, "describeMenu") === null })
            AppState.setAdmin(false)
        }

        // 8-75: tylko administrator; wydanie z listy, osobna gra, automat albo połączenie z inną grą.
        function test_admin_corrects_releases() {
            var v = {gameId: "emu:snes:1", package: "rom:7", state: "none", description: ""}
            verify(!hasMore(details(v, false), "releases"))
            AppState.setAdmin(true)
            var page = details(v, false)
            page.game = {gameId: "emu:snes:1", title: "Gra", system: "SNES"}
            var both = [{id: "emu:snes:1", title: "Gra"}, {id: "emu:snes:2", title: "Obca gra"}]
            function open() {
                more(page, "releases")
                var m = null
                tryVerify(function () { m = findChild(page, "releaseMenu"); return m && m.activeFocus })
                compare(m.note, "Szukam…")
                return m
            }
            var m = open()
            AppState.releasesFound("emu:snes:1", {query: "", releases: [], items: []})
            compare(m.note, "Tej gry nie ma już na liście.")
            m.found = null
            AppState.releasesFound("emu:snes:9", {query: "", releases: both, items: []})
            compare(m.note, "Szukam…")  // odpowiedź dla innej gry
            AppState.releasesFound("emu:snes:1", {query: "", releases: both, items: []})
            compare(m.items.map(function (i) { return i.label }), ["Gra", "Obca gra"])
            compare(m.placeholder, "")
            keyClick(Qt.Key_Down)
            keyClick(Qt.Key_Return)
            compare(m.release.id, "emu:snes:2")
            compare(m.items.map(function (i) { return i.key }), ["alone", "auto"])
            if (Samples.shotDir() !== "") { wait(300); grabImage(host).save(Samples.shotDir() + "/popraw_wydania.png") }
            m.typed("Quest")
            AppState.releasesFound("emu:snes:1", {query: "Quest", releases: both, items: []})
            verify(m.note.indexOf("Nie ma takiej gry") === 0)
            m.typed("Druga")
            AppState.releasesFound("emu:snes:1", {query: "Druga", releases: both, items: [{id: "emu:snes:3", title: "Druga"}]})
            compare(m.items.map(function (i) { return i.key }), ["to:emu:snes:3"])
            var closed = 0
            page.closed.connect(function () { ++closed })
            keyClick(Qt.Key_Return)
            tryVerify(function () { return findChild(page, "releaseMenu") === null })
            compare(closed, 0)
            // Jedyne wydanie nie ma czego rozłączać; po połączeniu tej gry strona się zamyka.
            m = open()
            AppState.releasesFound("emu:snes:1", {query: "", releases: [both[0]], items: []})
            compare(m.items.map(function (i) { return i.key }), ["auto"])
            m.typed("Druga")
            AppState.releasesFound("emu:snes:1", {query: "Druga", releases: [both[0]], items: [{id: "emu:snes:3", title: "Druga"}]})
            keyClick(Qt.Key_Return)
            compare(closed, 1)
            AppState.setAdmin(false)
        }

        // 7-34: pole tekstowe w TV: A otwiera klawiaturę, B niczego nie zmienia, „Gotowe” zatwierdza jak Enter.
        function test_text_field_opens_screen_keyboard() {
            AppState.tv = true
            var page = details({gameId: "gog:5", package: "gog:7", state: "installed", description: ""}, false)
            more(page, "collections")
            tryVerify(function () { return findChild(page, "groupMenu") !== null })
            var menu = findChild(page, "groupMenu")
            menu.toField()
            var win = page.Window.contentItem
            keyClick(Qt.Key_Return)
            tryVerify(function () { var k = findChild(win, "screenKeyboard"); return k && k.activeFocus })
            keyClick(Qt.Key_Return); keyClick(Qt.Key_Escape)
            tryVerify(function () { return findChild(win, "screenKeyboard") === null })
            compare(findChild(menu, "moreField").text, "")
            keyClick(Qt.Key_Return)
            tryVerify(function () { return findChild(win, "screenKeyboard") !== null })
            spy.target = menu; spy.signalName = "typed"; spy.clear()
            findChild(win, "screenKeyboard").text = "Moje"
            keyClick(Qt.Key_F10)
            tryCompare(spy, "count", 1)
            compare(spy.signalArguments[0][0], "Moje")
            AppState.tv = false
        }

        // 6c-3: lista, slot, zapis i powrót o poziom; miniatura z lewej.
        function test_saves_screen_levels() {
            var page = details({gameId: "gog:5", package: "rom:7", state: "installed", description: "", emulated: true}, false)
            more(page, "saves")
            tryVerify(function () { var m = findChild(page, "savesMenu"); return m && m.activeFocus })
            var m = findChild(page, "savesMenu")
            compare(m.items.length, 1)  // wczytywanie
            var at = new Date(2026, 11, 24, 20, 15).getTime()
            AppState.saves = {gameId: "gog:5", message: "", slot: 2,
                slots: [{states: 5, at: at}, {states: 2, at: at}, {states: 0, at: 0}, {states: 0, at: 0}],
                states: [{name: "a.state3", number: 3, at: at, picture: "", free: [4, 5]}, {name: "a.state.auto", number: -1, at: at, picture: "", free: []}],
                trash: [{name: "x/a.state1", number: 1, at: at, picture: "", free: []}],
                versions: [{kind: "saves", id: "12", at: at, device: "Laptop"}, {kind: "states", id: "11", at: at, device: "Laptop"}]}
            compare(m.items.map(function (i) { return i.key }), ["slots", "state:a.state3", "state:a.state.auto", "trash", "versions"])
            compare(m.items[0].value.indexOf("2 zapisy"), 0)
            if (Samples.shotDir() !== "") { wait(300); grabImage(host).save(Samples.shotDir() + "/gra_zapisy.png") }
            keyClick(Qt.Key_Down); keyClick(Qt.Key_Return)
            compare(m.title, "ZAPIS 3")
            compare(m.items.map(function (i) { return i.key }), ["play", "number", "copy", "move", "remove"])
            keyClick(Qt.Key_Down); keyClick(Qt.Key_Return)
            compare(m.items.map(function (i) { return i.key }), ["4", "5"])
            keyClick(Qt.Key_Escape); compare(m.title, "ZAPIS 3")
            keyClick(Qt.Key_Down); keyClick(Qt.Key_Down); keyClick(Qt.Key_Down); keyClick(Qt.Key_Return)
            compare(m.items.map(function (i) { return i.key }), ["1", "3", "4"])  // bez slotu, w którym już jest
            keyClick(Qt.Key_Escape); keyClick(Qt.Key_Escape)
            compare(m.title, "ZAPISY"); compare(m.current, 1)
            keyClick(Qt.Key_Down); keyClick(Qt.Key_Return)  // automatyczny nie ma numeru
            compare(m.items.map(function (i) { return i.key }), ["play", "remove"])
            keyClick(Qt.Key_Escape)
            // 8-35: przywrócenie wersji pyta, zaznaczone ANULUJ.
            m.current = 4; keyClick(Qt.Key_Return)
            compare(m.title, "PRZYWRÓĆ WERSJĘ")
            keyClick(Qt.Key_Return)
            tryVerify(function () { var c = findChild(page, "dialogCancel"); return c && c.activeFocus })
            keyClick(Qt.Key_Return)
            tryVerify(function () { return m.activeFocus })
            compare(m.title, "PRZYWRÓĆ WERSJĘ")
            keyClick(Qt.Key_Escape); keyClick(Qt.Key_Escape)
            tryVerify(function () { return findChild(page, "savesMenu") === null && findChild(page, "option_saves").activeFocus })
            AppState.saves = ({})
        }

        function test_translation_asked_once_then_game_starts() {
            var v = {gameId: "gog:5", package: "rom:7", state: "installed", description: "", version: "(Japan)", versionChoice: "",
                     versions: [{key: "7", label: "(Japan)"}, {key: "8", label: "(Japan) [T-En]"}],
                     translation: {original: {key: "7", lang: "ja"}, translated: {key: "8", lang: "en"}}}
            var page = details(v, false)
            findChild(page, "play").forceActiveFocus()
            keyClick(Qt.Key_Return)
            tryVerify(function () { var m = findChild(page, "translationMenu"); return m && m.activeFocus })
            if (Samples.shotDir() !== "") { wait(300); grabImage(host).save(Samples.shotDir() + "/gra_tlumaczenie.png") }
            keyClick(Qt.Key_Escape)  // cofnięcie: nic się nie dzieje, przycisk znów ma fokus
            tryVerify(function () { return findChild(page, "play").activeFocus })
            keyClick(Qt.Key_Return)
            tryVerify(function () { var m = findChild(page, "translationMenu"); return m && m.activeFocus })
            spy.target = page; spy.signalName = "chooseVersion"; spy.clear()
            keyClick(Qt.Key_Return)
            compare(spy.count, 1)
            compare(spy.signalArguments[0][0], "8")
            // Tłumaczenia nie ma na dysku: po wyborze rusza instalacja, już bez pytania.
            spy.signalName = "install"; spy.clear()
            page.view = {gameId: "gog:5", package: "rom:8", state: "none", description: "", version: "(Japan) [T-En]", versionChoice: "8",
                         versions: v.versions}
            tryCompare(spy, "count", 1)
            page.view = Object.assign({}, page.view)  // kolejne odświeżenie niczego nie uruchamia
            wait(50)
            compare(spy.count, 1)
        }

        function test_emulator_picked_for_game_only() {
            var v = {gameId: "gog:5", package: "rom:7", state: "none", description: "", emulated: true, emulator: "PCSX2",
                     emulatorKey: "pcsx2||stable", emulatorSource: "system",
                     emulators: [{key: "pcsx2||stable", label: "PCSX2"}, {key: "retroarch|pcsx2|nightly", label: "LRPS2"}]}
            var cases = [{more: "emulator", current: 0}]
            for (var i = 0; i < cases.length; ++i) {
                var page = details(v, false)
                more(page, cases[i].more)
                tryVerify(function () { var m = findChild(page, "versionMenu"); return m && m.activeFocus })
                var m = findChild(page, "versionMenu")
                compare(m.items.map(function (x) { return x.label }), ["Automatycznie", "PCSX2", "LRPS2", "Otwórz emulator bez gry"])
                compare(m.current, cases[i].current)
                if (Samples.shotDir() !== "") { wait(300); grabImage(host).save(Samples.shotDir() + "/gra_emulator.png") }
                spy.target = page; spy.signalName = "chooseEmulator"; spy.clear()
                keyClick(Qt.Key_Down); keyClick(Qt.Key_Down)
                keyClick(Qt.Key_Return)
                compare(spy.count, 1)
                compare(spy.signalArguments[0][0], "retroarch|pcsx2|nightly")
                verify(!hasMore(page, "systemEmulator"))  // platforma ma własne opcje (8-31)
                tryVerify(function () { return findChild(page, "versionMenu") === null })
                // 8-72: otwarcie emulatora nie zmienia wyboru emulatora gry.
                spy.clear()
                more(page, "emulator")
                tryVerify(function () { m = findChild(page, "versionMenu"); return m && m.activeFocus })
                m.chosen("open")
                compare(spy.count, 0)
                tryVerify(function () { return findChild(page, "versionMenu") === null })
            }
            verify(!hasMore(details({gameId: "gog:5", package: "gog:7", state: "none", description: ""}, false), "emulator"))
        }

        function test_variant_dialog_title_and_confirm() {
            var page = details({gameId: "gog:5", package: "gog:7", state: "installed", description: "",
                                launchTasks: [{key: "play", label: "Gra"}, {key: "setup", label: "Konfiguracja"}],
                                selectedTask: "play"}, false)
            page.openDialog("variant")
            tryVerify(function () { return dialogOf(page) !== null })
            var d = dialogOf(page)
            compare(findChild(d, "dialogTitle").text, "Sposób uruchomienia: Gra")
            var confirm = findChild(d, "dialogConfirm")
            compare(confirm.text, "WYBIERZ")
            tryVerify(function () { return confirm.activeFocus })
            compare(d.chosen.variant, ["play"])
            spy.target = page; spy.signalName = "chooseTask"; spy.clear()
            // Up from confirm reaches the first chip, not the second. Select the
            // actual setup option and verify its keyboard activation before confirming.
            var setup = findChild(d, "opt_variant_setup")
            verify(setup !== null)
            setup.forceActiveFocus()
            tryVerify(function () { return setup.activeFocus })
            keyClick(Qt.Key_Return)
            compare(d.chosen.variant, ["setup"])
            confirm.forceActiveFocus()
            tryVerify(function () { return confirm.activeFocus })
            keyClick(Qt.Key_Return)
            compare(spy.count, 1)
            compare(spy.signalArguments[0][0], "setup")
        }
    }
}
