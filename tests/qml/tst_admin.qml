import QtQuick
import QtTest
import EmuStart
import EsAdmin

// Okno es-admin bez serwera: sekcje z danymi testowymi, przejście klawiaturą, licznik zgłoszeń, akcje wywołują
// AdminState (bez serwera zapisywane w `lastAction`).
TestCase {
    name: "Admin"
    when: windowShown

    property var win: null

    function init() {
        failOnWarning(/undefined/)  // 2026-12-15: brak kolumn sekcji dawał TypeError w DataTable
        AdminState.setSection("requests", [{id: 7, login: "ola", deviceName: "Laptop", expires: "2026-12-02 12:00"},
                                           {id: 8, login: "jan", deviceName: "TV", expires: "2026-12-02 12:05"}])
        AdminState.setSection("users", [{id: 1, login: "alice", role: "user", devices: 1, disabled: false,
                                         disabledText: "aktywne"}])
        AdminState.setSection("jobs", [{id: 3, kind: "gc", state: "running", done: 10, total: 40, phase: "delete",
                                        progress: "10 z 40"}])
        var c = Qt.createComponent("EsAdmin", "AdminMain")
        compare(c.status, Component.Ready, c.errorString())
        win = c.createObject(null)
        win.open("requests")
        win.requestActivate()
        tryVerify(function () { return win.active })
    }
    function cleanup() {
        if (win) win.destroy()
        win = null
    }

    // Okno potwierdzenia (8-88): na starcie zaznaczone ANULUJ, więc drugie naciśnięcie niczego nie usuwa.
    function confirmAsk(before) {
        compare(AdminState.lastAction, before)
        var dialog = findChild(win.contentItem, "ask")
        verify(dialog !== null)
        verify(findChild(dialog, "dialogNote").text.length > 20)
        tryVerify(function () { return findChild(dialog, "dialogCancel").activeFocus })
        keyClick(Qt.Key_Left)
        keyClick(Qt.Key_Return)
        verify(win.question === null)
    }

    Component { id: gone; Item { focus: true } }

    // 8-94: odświeżona tabela usuwa przycisk, z którego padło pytanie; klawiatura wraca wtedy do menu.
    function test_answer_after_asking_item_is_gone() {
        var from = gone.createObject(win.contentItem)
        from.forceActiveFocus()
        win.ask({title: "Pytanie?", button: "TAK", note: "", run: function () {}})
        from.destroy()
        wait(0)
        win.answer(false)
        verify(win.question === null)
        verify(win.activeFocusItem !== null && win.activeFocusItem !== win.contentItem)
    }

    function test_confirmation_is_safe() {
        AdminState.setSection("devices", [{id: 3, login: "ola", name: "Laptop", state: "active", stateText: "ma dostęp", lastSeen: ""}])
        win.open("devices")
        var table = findChild(win.contentItem, "table_devices")
        table.forceActiveFocus()
        var before = AdminState.lastAction
        keyClick(Qt.Key_Return); keyClick(Qt.Key_Return)  // podwójne naciśnięcie: pytanie i ANULUJ
        compare(AdminState.lastAction, before)
        verify(win.question === null)
        tryVerify(function () { return table.activeFocus })
        keyClick(Qt.Key_Return)
        var dialog = findChild(win.contentItem, "ask")
        verify(findChild(dialog, "dialogTitle").text.indexOf("Laptop") > 0)
        verify(findChild(dialog, "dialogConfirm").danger)
        mouseClick(findChild(win.contentItem, "nav"), 20, 20)  // panel pod oknem nie dostaje kliknięć
        compare(win.sections[win.section].key, "devices")
        confirmAsk(before)
        compare(AdminState.lastAction, "revokeDevice:3")
        AdminState.setSection("devices", [])
    }

    // Każdy dział ma zdanie, do czego służy, a kolumny mieszczą się w domyślnym oknie.
    function test_sections_are_described() {
        for (var i = 0; i < win.sections.length; ++i) {
            win.section = i
            compare(findChild(win.contentItem, "about").text, win.sections[i].about)
            verify(win.sections[i].about.length > 30)
            var table = findChild(win.contentItem, "table_" + win.sections[i].key)
            if (table && table.visible) {
                var sum = table.columns.reduce(function (n, c) { return n + c.width * table.fit + 16 }, 0)
                verify(sum <= table.width, win.sections[i].key + ": " + sum + " > " + table.width)
            }
            if (Samples.shotDir() !== "") grabImage(win.contentItem).save(Samples.shotDir() + "/dzial_" + win.sections[i].key + ".png")
        }
        win.section = 0
    }

    // 8-92: osiem działów, każda strona w dokładnie jednym; zakładki myszą i strzałkami.
    function test_groups_and_tabs() {
        compare(win.groups.length, 8)
        var pages = win.groups.reduce(function (a, g) { return a.concat(g.pages) }, [])
        compare(pages.slice().sort(), win.sections.map(function (s) { return s.key }).sort())
        var badge = findChild(win.contentItem, "requestsBadge")
        verify(badge.visible)
        win.open("roots")
        verify(!findChild(win.contentItem, "tabs").visible)  // jedna strona: bez zakładek
        win.open("users")
        tryVerify(function () { return findChild(win.contentItem, "tab_requests") !== null })
        verify(findChild(win.contentItem, "tab_requests").text.indexOf("(2)") > 0)
        waitForRendering(win.contentItem)  // zakładki ułożone
        mouseClick(findChild(win.contentItem, "tab_devices"))
        compare(win.sections[win.section].key, "devices")
        findChild(win.contentItem, "tab_devices").forceActiveFocus()
        keyClick(Qt.Key_Left)
        compare(win.sections[win.section].key, "requests")
        verify(findChild(win.contentItem, "tab_requests").activeFocus)
        keyClick(Qt.Key_Down)
        verify(findChild(win.contentItem, "table_requests").activeFocus)
        for (var i = 0; i < win.sections.length; ++i) {  // na każdą stronę da się wejść klawiaturą
            win.section = i
            win.page(i).forceActiveFocus()
            verify(win.page(i).activeFocus, win.sections[i].key)
        }
        win.section = 0
    }

    function test_settings_rows() {
        AdminState.setSection("settings", [
            {key: "emu.check_interval", text: "Jak często szukać nowych wersji emulatorów", value: 24, valueText: "24 godziny", min: 1, max: 168, range: "1–168"},
            {key: "gog.auto_download", text: "x", value: 1, valueText: "1 tryb", min: 0, max: 2, range: "0–2"}])
        win.open("intervals")
        compare(findChild(win.contentItem, "table_intervals").rows.length, 1)  // GOG ma jedno miejsce: „Konto GOG”
        AdminState.setSection("settings", [])
        win.section = 0
    }

    // Każda otwarta sekcja odświeża się sama (urządzenia, kody, konta…); przycisku „Odśwież” nie ma.
    function test_shown_section_refreshes_itself() {
        compare(AdminState.lastAction, "show:requests")
        var nav = findChild(win.contentItem, "nav")
        tryVerify(function () { return nav.activeFocus })
        keyClick(Qt.Key_Down)
        compare(AdminState.lastAction, "show:" + win.sections[win.section].key)
        verify(win.sections[win.section].key !== "requests")
        function noRefresh(item) {
            if (item.text !== undefined && String(item.text).indexOf("Odśwież") === 0) return false
            for (var i = 0; i < item.children.length; ++i) if (!noRefresh(item.children[i])) return false
            return true
        }
        verify(noRefresh(win.contentItem))
    }

    function test_badge_keyboard_and_actions() {
        var badge = findChild(win.contentItem, "requestsBadge")
        verify(badge.visible)
        var bar = findChild(win.contentItem, "workBar")
        verify(bar.visible)
        compare(AdminState.current.title, "Usuwanie nieużywanych plików")  // trwające: prawa połowa belki
        compare(AdminState.current.amount, "usuwanie: 10 z 40")
        var nav = findChild(win.contentItem, "nav")
        tryVerify(function () { return nav.activeFocus })

        keyClick(Qt.Key_Right)  // do tabeli zgłoszeń
        var table = findChild(win.contentItem, "table_requests")
        verify(table.activeFocus)
        keyClick(Qt.Key_Down)   // drugie zgłoszenie
        keyClick(Qt.Key_Right)  // ODRZUĆ
        keyClick(Qt.Key_Return)
        compare(AdminState.lastAction, "decide:8:0")

        keyClick(Qt.Key_Escape)
        verify(nav.activeFocus)
        win.open("users")
        keyClick(Qt.Key_Right)
        keyClick(Qt.Key_Right)  // WYŁĄCZ
        var before = AdminState.lastAction
        keyClick(Qt.Key_Return)
        confirmAsk(before)
        compare(AdminState.lastAction, "setDisabled:1:1")

        keyClick(Qt.Key_Escape)
        for (var i = 0; i < 5; ++i) keyClick(Qt.Key_Down)
        compare(win.sections[win.section].key, "jobs")
        keyClick(Qt.Key_Right)
        keyClick(Qt.Key_Return)  // PAUZA
        compare(AdminState.lastAction, "jobAction:3:pause")
    }

    function test_library_roots() {
        AdminState.setSection("roots", [{id: 5, kind: "roms", kindText: "ROM-y", path: "D:\\ROMS", files: 0,
                                         stateText: "—"}])
        var nav = findChild(win.contentItem, "nav")
        tryVerify(function () { return nav.activeFocus })
        keyClick(Qt.Key_Down)
        compare(win.sections[win.section].key, "roots")
        keyClick(Qt.Key_Right) // tabela korzeni, SKANUJ (8-49)
        verify(findChild(win.contentItem, "table_roots").activeFocus)
        keyClick(Qt.Key_Return)
        compare(AdminState.lastAction, "scanRoot:5")
        keyClick(Qt.Key_Right) // USUŃ
        keyClick(Qt.Key_Return)
        confirmAsk("scanRoot:5")
        compare(AdminState.lastAction, "deleteRoot:5")

        // 8-98: brakujące gry znikają z listy tylko po potwierdzeniu.
        var root = findChild(win.contentItem, "table_roots")
        verify(!win.actionsFor("roots", {id: 5, kind: "roms", path: "D:\\ROMS", missing: 0})
                   .some(function (a) { return a.label === "USUŃ Z LISTY BRAKUJĄCE GRY" }))
        var forget = win.actionsFor("roots", {id: 5, kind: "roms", path: "D:\\ROMS", missing: 3})
                        .filter(function (a) { return a.label === "USUŃ Z LISTY BRAKUJĄCE GRY" })
        compare(forget.length, 1)
        forget[0].run()
        confirmAsk("deleteRoot:5")
        compare(AdminState.lastAction, "forgetMissing:5")
        root.forceActiveFocus()

        findChild(win.contentItem, "rootPath").text = "E:\\GOG\\_depots"
        mouseClick(findChild(win.contentItem, "rootKind_gog")) // wybór GOG
        mouseClick(findChild(win.contentItem, "addRoot"))
        compare(AdminState.lastAction, "addRoot:gog:E:\\GOG\\_depots")
        var rootPath = findChild(win.contentItem, "rootPath")
        AdminState.setSection("roots", AdminState.roots)  // błąd serwera: lista bez zmian → ścieżka zostaje
        compare(rootPath.text, "E:\\GOG\\_depots")
        var grown = AdminState.roots.slice()
        grown.push({id: 8, kind: "gog", kindText: "GOG", path: "E:\\GOG\\_depots", files: 0, stateText: "—"})
        AdminState.setSection("roots", grown)  // dodany → pole czyste
        compare(rootPath.text, "")
    }

    // Wąskie okno: przyciski GOG schodzą do następnych linii, żaden nie wychodzi za stronę (zrzut 2026-12-15).
    function test_gog_buttons_wrap_in_narrow_window() {
        AdminState.setSection("gog", [{state: "ok", stateText: "połączone", userId: "1", owned: 1, ingested: 0,
                                       refreshed: "—", nextCheck: "—", error: "", store: "—", extras: "—",
                                       autoDownload: 1}])
        win.width = 640
        var nav = findChild(win.contentItem, "nav")
        tryVerify(function () { return nav.activeFocus })
        for (var i = 0; i < 2; ++i) keyClick(Qt.Key_Down)
        compare(win.sections[win.section].key, "gog")
        var first = findChild(win.contentItem, "gogAction_0")
        var row = first.parent
        var lines = {}
        for (var k = 0; k < 8; ++k) {
            var b = findChild(win.contentItem, "gogAction_" + k)
            if (!b || !b.visible) continue
            verify(b.x >= 0 && b.x + b.width <= row.width, "przycisk " + k + " poza stroną")
            lines[b.y] = true
        }
        verify(Object.keys(lines).length > 1, "przyciski powinny zawinąć się do drugiej linii")
    }

    function test_gog_section() {
        AdminState.setSection("gog", [{state: "auth_required", stateText: "wymaga logowania", userId: "48151623",
                                       owned: 954, ingested: 0, refreshed: "2026-12-08 14:02", nextCheck: "—",
                                       error: "refresh token rejected",
                                       store: "sprawdzone 3 z 5, naprawy: 2, nieużywane pliki: 1 (0.0 GB)",
                                       extras: "nie wybrano, więc dodatki nie są pobierane", autoDownload: 1}])
        var nav = findChild(win.contentItem, "nav")
        tryVerify(function () { return nav.activeFocus })
        for (var i = 0; i < 2; ++i) keyClick(Qt.Key_Down)
        compare(win.sections[win.section].key, "gog")
        compare(findChild(win.contentItem, "gog_Konto").text, "WYMAGA LOGOWANIA (id 48151623)")
        compare(findChild(win.contentItem, "gog_Gry").text, "954 na koncie, 0 na serwerze")
        compare(findChild(win.contentItem, "gog_Pliki gier").text, "sprawdzone 3 z 5, naprawy: 2, nieużywane pliki: 1 (0.0 GB)")
        compare(findChild(win.contentItem, "gog_Folder na dodatki").text, "nie wybrano, więc dodatki nie są pobierane")
        compare(findChild(win.contentItem, "gogAction_1").children[0].text, "WYBIERZ FOLDER NA DODATKI…")
        compare(findChild(win.contentItem, "gog_Serwer sam pobiera").text, AdminState.autoDownloadText(1))
        // Trzy opcje, zaznaczona jedna; ponowne włączenie nie zmienia „nowych wersji” na „wszystkie gry”.
        compare([3, 4, 5].map(function (n) { return findChild(win.contentItem, "gogAction_" + n).primary }), [false, true, false])

        keyClick(Qt.Key_Right)  // do sekcji GOG
        var page = findChild(win.contentItem, "gogPage")
        verify(page.activeFocus)
        keyClick(Qt.Key_Right)  // WYBIERZ FOLDER NA DODATKI… (okno wyboru folderu — bez Enter w teście)
        keyClick(Qt.Key_Right)  // ODŁĄCZ KONTO GOG
        var before = AdminState.lastAction
        keyClick(Qt.Key_Return)
        confirmAsk(before)
        compare(AdminState.lastAction, "gogDisconnect")
        tryVerify(function () { return page.activeFocus })
        for (var mode = 0; mode < 3; ++mode) {
            keyClick(Qt.Key_Right)
            keyClick(Qt.Key_Return)
            compare(AdminState.lastAction, "setAutoDownload:" + mode)
        }

        for (var k = 0; k < 5; ++k) keyClick(Qt.Key_Left)  // ZALOGUJ
        keyClick(Qt.Key_Return)
        compare(AdminState.lastAction, "gogLoginStart")
        keyClick(Qt.Key_Down)   // pole adresu
        var url = findChild(win.contentItem, "gogUrl")
        verify(url.visible && url.activeFocus)
        keyClick(Qt.Key_H); keyClick(Qt.Key_T)
        keyClick(Qt.Key_Return)
        compare(AdminState.lastAction, "gogLoginFinish")  // bez wklejonego adresu
        compare(url.text, "")

        keyClick(Qt.Key_Escape)  // z pola do przycisków
        verify(page.activeFocus && !url.activeFocus)
        keyClick(Qt.Key_Escape)  // do menu
        verify(nav.activeFocus)
    }

    // Pasek pracy (2026-12-10): widoczny w każdej sekcji, zadania w kolejce i postęp z fazą; znika po końcu.
    function test_work_bar() {
        var bar = findChild(win.contentItem, "workBar")
        win.open("gog")  // inna strona niż Zadania
        AdminState.setSection("jobs", [
            {id: 5, kind: "gog_verify", state: "running", done: 120, total: 256, phase: "scan", progress: "120 z 256"},
            {id: 6, kind: "gog_ingest", state: "queued", done: 0, total: 0, target: "1207658924", progress: "—"}])
        tryVerify(function () { return bar.visible })
        compare(AdminState.current.title, "Sprawdzanie pobranych plików GOG")  // trwające: prawa połowa
        var dot = findChild(bar, "workDot")
        tryCompare(dot, "opacity", 0.3)  // miga
        verify(AdminState.current.detail.indexOf("katalogi: 120 z 256, szacuję czas") === 0, AdminState.current.detail)
        compare(AdminState.activity.length, 1)  // kolejka: lewa połowa
        verify(AdminState.activity[0].text.indexOf("Pobieranie gry GOG 1207658924 — w kolejce") === 0)
        verify(findChild(bar, "activityText") !== null)
        tryVerify(function () { return bar.height > 100 })
        AdminState.setSection("jobs", [{id: 6, kind: "gog_ingest", state: "queued", done: 0, total: 0, target: "1207658924", progress: "—"}])
        tryVerify(function () { return AdminState.current.title === undefined })
        dot.dim = true  // 7-24: samo czekanie w kolejce nie odświeża okna
        wait(700)
        verify(dot.dim && dot.opacity === 1)
        AdminState.setSection("jobs", [
            {id: 5, kind: "gog_verify", state: "completed", done: 256, total: 256, phase: "scan", progress: "256 z 256"},
            {id: 6, kind: "gog_ingest", state: "completed", done: 0, total: 0, target: "1207658924", progress: "—"}])
        tryVerify(function () { return !bar.visible })
    }

    // Zadania po ludzku (5e-13): tytuł gry zamiast numeru, stan po polsku, przyczyna błędu bez hashy.
    function test_jobs_human_text() {
        AdminState.setSection("goggames", [{title: "Kingdom Come: Deliverance", productId: "1719198803", build: "—",
                                            size: "—", state: "ingesting", stateText: "pobieranie"}])
        AdminState.setSection("jobs", [
            {id: 29, kind: "gog_ingest", state: "retry_wait", done: 0, total: 0, phase: "start", target: "1719198803",
             error: "GOG niedostępny: chunk ae4b95379ed8f65a00e99f852efde3d3", progress: "—"},
            {id: 27, kind: "gog_ingest", state: "failed", done: 0, total: 0, target: "1423049311",
             error: "niepoprawny adres meta buildu", progress: "—"},
            {id: 31, kind: "gog_ingest", state: "running", done: 1e9, total: 10e9, phase: "chunks",
             target: "1719198803", error: "", progress: ""}])
        var jobs = AdminState.jobs
        compare(jobs[0].what, "Pobieranie gry GOG: Kingdom Come: Deliverance")
        compare(jobs[0].stateText, "ponowi próbę")
        compare(jobs[0].note, "GOG nie odpowiada albo odmówił pobrania pliku")
        compare(jobs[1].what, "Pobieranie gry GOG 1423049311")  // gry nie ma na liście: numer
        compare(jobs[1].stateText, "nie udało się")
        compare(jobs[1].note, "GOG podał nieznany adres opisu wersji gry")
        compare(jobs[2].progressText, "dane: 1,0 GB z 10,0 GB")  // pobieranie GOG w bajtach (5e-14)
        compare(jobs[2].fraction, 0.1)
        compare(jobs[0].fraction, -1)  // bez znanego postępu: bez paska
        compare(jobs[2].note, "")
        compare(AdminState.activity[0].text,
                "Pobieranie gry GOG: Kingdom Come: Deliverance — GOG nie odpowiada albo odmówił pobrania pliku; ponowię za chwilę")
        compare(AdminState.jobNoteText("coś nowego 0123456789abcdef0123 dla 1719198803"), "coś nowego dla")
        compare(AdminState.jobNoteText("manifest jednostki: ścieżka: znak sterujący albo tekst spoza NFC: Data/A\\xCC\\x81.txt"),
                "GOG podał nazwę pliku w niedozwolonej postaci: Data/A\\xCC\\x81.txt")
        compare(AdminState.gogGameText("failed", "niepoprawny adres meta buildu"),
                "błąd: GOG podał nieznany adres opisu wersji gry")
        compare(AdminState.current.amount, "dane: 1,0 GB z 10,0 GB")  // trwające pobieranie: prawa połowa
        compare(AdminState.current.fraction, 0.1)
        AdminState.setSection("jobs", [
            {id: 32, kind: "emu_ingest", state: "running", done: 6, total: 64, phase: "", target: "", error: "", progress: ""}])
        compare(AdminState.current.title, "Przygotowanie emulatorów")
        compare(AdminState.current.amount, "6 z 64")  // pozycje, nie bajty
        var table = findChild(win.contentItem, "table_jobs")
        verify(table !== null)
        compare(table.columns[0].label, "Zadanie")
        compare(table.columns[2].bar, "fraction")
        compare(table.columns[3].label, "Uwagi")
        AdminState.setSection("jobs", [])
        AdminState.setSection("goggames", [])
    }

    function test_gog_games_section() {
        verify(AdminState.autoDownloadText(0).startsWith("nic"))
        verify(AdminState.autoDownloadText(1).startsWith("nowe wersje gier"))
        verify(AdminState.autoDownloadText(2).startsWith("wszystkie gry"))
        compare(AdminState.gogGameText("ingested", ""), "pobrana")
        compare(AdminState.gogGameText("ingesting", ""), "pobieranie")
        compare(AdminState.gogGameText("queued", ""), "w kolejce do pobrania")
        compare(AdminState.gogGameText("update_available", ""), "jest nowa wersja")
        compare(AdminState.gogGameText("failed", "brak buildu Windows"), "błąd: brak buildu Windows")
        compare(AdminState.gogGameText("not_ingested", ""), "niepobrana")
        compare(AdminState.gogGameText("excluded", ""), "usunięta z serwera")
        compare(AdminState.sizeText(-1), "—")
        compare(AdminState.sizeText(0), "0 B")
        compare(AdminState.sizeText(5e6), "5 MB")
        compare(AdminState.sizeText(100), "1 MB")
        compare(AdminState.sizeText(3e9), "3.0 GB")
        AdminState.setSection("goggames", [{title: "Wiedźmin", productId: "1207664663", build: "111", size: "3.0 GB",
                                            state: "ingested", stateText: "pobrana"}])
        var table = findChild(win.contentItem, "table_updates")
        verify(table !== null)
        // Hidden tables intentionally do not receive data.
        verify(!table.visible)
        compare(table.rows.length, 0)
        win.open("updates")
        tryVerify(function () { return table.visible })
        tryCompare(table.list, "count", 1)
        compare(table.rows.length, 1)
        compare(table.rows[0].productId, "1207664663")
        compare(table.columns.length, 7)
        compare(table.columns[0].label, "Gra")
        AdminState.setSection("goggames", [])
    }

    // 5d-7: klik w nagłówek sortuje rosnąco → malejąco → kolejność serwera; rozmiar po bajtach, nie po tekście.
    function test_table_sort_by_header() {
        AdminState.setSection("goggames", [
            {title: "beta", productId: "1", build: "—", size: "900 MB", sizeRaw: 900e6, state: "ingested", stateText: "x"},
            {title: "Alfa", productId: "2", build: "—", size: "1.5 GB", sizeRaw: 1.5e9, state: "ingested", stateText: "x"},
            {title: "gamma", productId: "3", build: "—", size: "20 MB", sizeRaw: 20e6, state: "ingested", stateText: "x"}])
        win.open("updates")
        var table = findChild(win.contentItem, "table_updates")
        tryVerify(function () { return table.visible })
        tryCompare(table.list, "count", 3)
        var ids = function () { return table.shown.map(function (r) { return r.productId }).join(",") }
        compare(ids(), "1,2,3")
        var head = findChild(table, "sort_title")
        verify(head !== null)
        mouseClick(head)
        compare(ids(), "2,1,3")
        mouseClick(head)
        compare(ids(), "3,1,2")
        mouseClick(head)
        compare(ids(), "1,2,3")
        mouseClick(findChild(table, "sort_size"))
        compare(ids(), "3,1,2")  // 20 MB < 900 MB < 1.5 GB
        table.currentRow = 0
        compare(table.shown[table.currentRow].productId, "3")
        table.toggleSort("size")
        table.toggleSort("size")
        AdminState.setSection("goggames", [])
    }

    function test_table_keeps_row_after_refresh() {
        var many = []
        for (var i = 0; i < 60; ++i)
            many.push({title: "G" + i, productId: String(i), build: "—", size: "—", state: "not_ingested",
                       stateText: "nie pobrana", downloaded: false})
        AdminState.setSection("goggames", many)
        win.open("updates")
        var table = findChild(win.contentItem, "table_updates")
        tryVerify(function () { return table.visible })
        tryCompare(table.list, "count", 60)
        table.currentRow = 40
        compare(table.rows[table.currentRow].productId, "40")
        AdminState.setSection("goggames", many.slice())  // odświeżenie: ta sama gra wybrana
        compare(table.currentRow, 40)
        compare(table.rows[table.currentRow].productId, "40")
        AdminState.setSection("goggames", [])
    }

    // 5c-27: odświeżenie co 2 s nie przewija listy do zaznaczonego wiersza (zgłoszenie 2026-12-15).
    function test_table_refresh_keeps_scroll() {
        var many = []
        for (var i = 0; i < 80; ++i)
            many.push({title: "G" + i, productId: String(i), build: "—", size: "—", state: "not_ingested",
                       stateText: "nie pobrana", downloaded: false})
        AdminState.setSection("goggames", many)
        win.open("updates")
        var table = findChild(win.contentItem, "table_updates")
        table.currentRow = 0
        tryVerify(function () { return table.list.contentHeight > table.list.height })
        table.list.contentY = table.list.originY + 600  // użytkownik przewinął w dół, zaznaczenie zostało na górze
        var y = table.list.contentY
        AdminState.setSection("goggames", many.slice())
        wait(50)
        compare(table.list.contentY, y)
        compare(table.currentRow, 0)
        AdminState.setSection("goggames", [])
    }

    // 5c-27: zaznaczenie trzyma się pozycji (klucza), nie numeru wiersza — nowe zadanie na górze nie przesuwa go.
    function test_table_selection_follows_key() {
        AdminState.setSection("jobs", [
            {id: 7, kind: "gog_ingest", state: "running", done: 0, total: 0, target: "1"},
            {id: 6, kind: "gog_ingest", state: "queued", done: 0, total: 0, target: "2"}])
        win.open("jobs")
        var table = findChild(win.contentItem, "table_jobs")
        table.currentRow = 1
        compare(table.rows[table.currentRow].id, 6)
        AdminState.setSection("jobs", [
            {id: 8, kind: "gog_ingest", state: "queued", done: 0, total: 0, target: "3"},
            {id: 7, kind: "gog_ingest", state: "running", done: 0, total: 0, target: "1"},
            {id: 6, kind: "gog_ingest", state: "queued", done: 0, total: 0, target: "2"}])
        compare(table.rows[table.currentRow].id, 6)
        AdminState.setSection("jobs", [])
    }

    // 5c-27: trwające pobieranie zawsze po prawej, kolejka po lewej — nowe zadania go nie wypychają.
    function test_current_download_half() {
        AdminState.setSection("goggames", [{title: "Control", productId: "2049187585", build: "—", size: "—",
                                            state: "ingesting", stateText: "pobieranie"}])
        var jobs = []
        for (var i = 0; i < 6; ++i)
            jobs.push({id: 20 + i, kind: "gog_ingest", state: "queued", done: 0, total: 0, target: String(100 + i)})
        jobs.push({id: 10, kind: "gog_ingest", state: "running", done: 17900000000, total: 26500000000,
                   phase: "chunks", target: "2049187585"})
        AdminState.setSection("jobs", jobs)
        var cur = findChild(win.contentItem, "currentJob")
        tryVerify(function () { return cur.visible })
        compare(AdminState.current.title, "Pobieranie gry GOG: Control")
        compare(findChild(cur, "currentLogoTitle").text, "Control")  // logo jeszcze nie wczytane: tytuł
        verify(findChild(cur, "currentLogoTitle").visible)
        // Wczytany obraz jest widoczny zamiast tytułu (2026-12-15: logo nigdy się nie pokazywało).
        var img = findChild(cur, "currentLogo")
        img.source = "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mP8z8BQDwAEhQGAhKmMIQAAAABJRU5ErkJggg=="
        tryVerify(function () { return img.visible })
        verify(!findChild(cur, "currentLogoTitle").visible)
        verify(findChild(cur, "currentAmount").text.indexOf("dane: ") === 0)
        verify(findChild(cur, "currentBar").visible)
        verify(Math.abs(cur.x - win.contentItem.width / 2) < 1)
        verify(Math.abs(cur.width - win.contentItem.width / 2) < 1)
        compare(AdminState.activity.length, 4)  // trzy z kolejki + „i 3 innych”, bez bieżącego
        verify(AdminState.activity.every(function (l) { return l.text.indexOf("Control") < 0 }))
        compare(AdminState.activity[3].text, "i 3 innych")
        AdminState.setSection("jobs", [])
        tryVerify(function () { return !cur.visible })
        AdminState.setSection("goggames", [])
    }

    function test_game_search_and_scrollbar() {
        var many = []
        for (var i = 0; i < 60; ++i)
            many.push({title: "Gra " + i, productId: String(i), build: "—", size: "—", state: "not_ingested",
                       stateText: "nie pobrana", downloaded: false})
        many.push({title: "Wiedźmin 3: Dziki Gon", productId: "w3", build: "—", size: "—", state: "not_ingested",
                   stateText: "nie pobrana", downloaded: false})
        AdminState.setSection("goggames", many)
        win.open("updates")
        var table = findChild(win.contentItem, "table_updates")
        var bar = findChild(table, "scrollBar")
        verify(bar !== null)
        tryCompare(bar, "visible", true)  // 61 wierszy nie mieści się w oknie
        var search = findChild(win.contentItem, "gameSearch")
        verify(search !== null)
        search.text = "WIEDZMIN dziki"  // bez wielkości liter i polskich znaków, słowa w dowolnym miejscu
        compare(table.rows.length, 1)
        compare(table.rows[0].productId, "w3")
        search.text = "gra 5"
        compare(table.rows.length, 15)  // słowa osobno: "5" w "Gra 5", "Gra 15"…"Gra 45", "Gra 50"…"Gra 59"
        search.text = "nie ma takiej"
        compare(table.rows.length, 0)
        search.text = ""
        compare(table.rows.length, 61)
        AdminState.setSection("goggames", [])
        win.section = 0
    }

    // 5c-12: extras GOG - szybki filtr "tylko czekajace", liczba i rozmiar czekajacych, POBIERZ / POMIN.
    function test_gog_extras_pending_filter() {
        AdminState.setSection("gogextras", [
            {productId: "1495134320", extraId: "1", game: "Wiedźmin 3", name: "Witcher 3 GOTY Classic Part2",
             bytes: 4e9, size: "4.0 GB", decision: "pending", pending: true, stateText: "czeka na decyzję"},
            {productId: "1423049311", extraId: "2", game: "Cyberpunk 2077", name: "Cyberpunk 2077 Legacy 1.63",
             bytes: 2e9, size: "2.0 GB", decision: "pending", pending: true, stateText: "czeka na decyzję"},
            {productId: "1423049311", extraId: "3", game: "Cyberpunk 2077", name: "Soundtrack (MP3)",
             bytes: 300e6, size: "300 MB", decision: "include", pending: false, stateText: "pobierane"}])
        win.open("gogextras")
        var table = findChild(win.contentItem, "table_gogextras")
        verify(table !== null)
        compare(table.rows.length, 2)  // domyślnie tylko czekające
        var label = findChild(win.contentItem, "extrasFilter")
        verify(label.text.indexOf("Czeka na decyzję: 2, 6.0 GB") === 0)
        mouseClick(findChild(win.contentItem, "extrasFilter"))
        compare(table.rows.length, 3)  // wszystkie
        table.forceActiveFocus()
        keyClick(Qt.Key_F)  // klawisz F: z powrotem tylko czekające
        compare(table.rows.length, 2)
        var actions = win.actionsFor("gogextras", table.rows[1])
        compare(actions.map(function (x) { return x.label }), ["POBIERZ", "POMIŃ"])
        actions[0].run()
        compare(AdminState.lastAction, "gogExtraDecision:1423049311:2:1")
        actions[1].run()
        compare(AdminState.lastAction, "gogExtraDecision:1423049311:2:0")
        compare(win.actionsFor("gogextras", {decision: "include"}).map(function (x) { return x.label }), ["POMIŃ"])
        compare(win.actionsFor("gogextras", {decision: "exclude_admin"}).map(function (x) { return x.label }), ["POBIERZ"])
        AdminState.setSection("gogextras", [])
        compare(label.text, "Nic nie czeka na decyzję")
        win.section = 0
    }

    function test_gog_game_actions() {
        AdminState.setSection("goggames", [{title: "Wiedźmin", productId: "1207664663", build: "111", size: "3.0 GB",
                                            state: "ingested", stateText: "pobrana", downloaded: true},
                                           {title: "Inna", productId: "42", build: "—", size: "—",
                                            state: "not_ingested", stateText: "nie pobrana", downloaded: false}])
        var nav = findChild(win.contentItem, "nav")
        tryVerify(function () { return nav.activeFocus })
        win.open("updates")
        keyClick(Qt.Key_Right)  // tabela gier: NAPRAW (pobrana gra nie ma POBIERZ)
        verify(findChild(win.contentItem, "table_updates").activeFocus)
        keyClick(Qt.Key_Return)
        compare(AdminState.lastAction, "gogGameAction:1207664663:repair")
        keyClick(Qt.Key_Right)  // USUŃ Z SERWERA
        keyClick(Qt.Key_Return)
        confirmAsk("gogGameAction:1207664663:repair")
        compare(AdminState.lastAction, "gogGameAction:1207664663:delete")
        if (Samples.shotDir() !== "") grabImage(win.contentItem).save(Samples.shotDir() + "/panel_gry_gog.png")
        keyClick(Qt.Key_Down)  // gra niepobrana: POBIERZ jako pierwsza akcja
        keyClick(Qt.Key_Return)
        compare(AdminState.lastAction, "gogGameAction:42:download")
        AdminState.setSection("goggames", [])
    }

    function test_platforms_section() {
        AdminState.setSection("platforms", [
            {id: "ps2", title: "PlayStation 2", emulatorText: "PCSX2", sourceText: "z katalogu", choice: "",
             options: [{key: "pcsx2||stable", label: "PCSX2"}, {key: "retroarch|pcsx2|nightly", label: "RetroArch: LRPS2"}]},
            {id: "xbox360", title: "Xbox 360", emulatorText: "Xenia", sourceText: "z katalogu", choice: "",
             options: [{key: "xenia||stable", label: "Xenia"}]}])
        win.open("platforms")
        var table = findChild(win.contentItem, "table_platforms")
        compare(table.rows.length, 2)
        var a = win.actionsFor("platforms", table.rows[1])
        compare(a.map(function (x) { return x.label }), ["SZUKAJ NOWYCH GIER", "WYBIERZ EMULATOR"])
        a[0].run()
        compare(AdminState.lastAction, "scanPlatform:xbox360")
        win.actionsFor("platforms", table.rows[0])[1].run()
        verify(findChild(win.contentItem, "platformNote").text.indexOf("PlayStation 2") === 0)
        var buttons = findChild(win.contentItem, "platformsBar").children[1].children
                      .filter(function (b) { return b.objectName === "platformOption" })
        compare(buttons.map(function (b) { return b.text }), ["Domyślnie", "PCSX2", "RetroArch: LRPS2"])
        buttons[2].activated()
        compare(AdminState.lastAction, "setPlatformEmulator:ps2:retroarch|pcsx2|nightly")
        compare(win.platformId, "")
        AdminState.setSection("platforms", [])
    }

    function test_emulators_section() {
        AdminState.setSection("emulators", [
            {id: "duckstation", title: "DuckStation", kind: "emulator", version: "v1", size: "60 MB", sizeRaw: 1, source: "x",
             releaseId: 5, previous: "v0", pendingId: 7, pendingSha: "ab", manualCore: false, stateText: "czeka", note: "UWAGA: zapisy"},
            {id: "fbneo", title: "FBNeo", kind: "rdzeń", version: "2026", size: "9 MB", sizeRaw: 1, source: "x",
             releaseId: 0, pendingId: 0, pendingSha: "", manualCore: true, stateText: "gotowy", note: "na żądanie"}])
        win.open("emulators")
        var table = findChild(win.contentItem, "table_emulators")
        compare(table.rows.length, 2)
        compare(findChild(win.contentItem, "emulatorNote").text, "DuckStation v1 — UWAGA: zapisy")
        table.currentRow = 1
        compare(findChild(win.contentItem, "emulatorNote").text, "FBNeo 2026 — na żądanie")
        table.currentRow = 0
        mouseClick(findChild(win.contentItem, "emulatorsCheck"))
        compare(AdminState.lastAction, "checkEmulators")
        var a = win.actionsFor("emulators", table.rows[0])
        compare(a.map(function (x) { return x.label }), ["ZATWIERDŹ NOWĄ WERSJĘ", "ODRZUĆ NOWĄ WERSJĘ", "COFNIJ DO v0"])
        a[0].run()
        compare(AdminState.lastAction, "approveEmulator:duckstation:7:ab")
        a[1].run()
        compare(AdminState.lastAction, "emulatorAction:duckstation:7:reject")
        a[2].run()
        confirmAsk("emulatorAction:duckstation:7:reject")
        compare(AdminState.lastAction, "emulatorAction:duckstation:5:revoke")
        // 8-45: bez poprzedniej wersji nie ma czego cofać
        compare(win.actionsFor("emulators", {id: "ares", releaseId: 5, previous: "", pendingId: 0}).length, 0)
        var c = win.actionsFor("emulators", table.rows[1])
        compare(c.map(function (x) { return x.label }), ["AKTUALIZUJ"])
        c[0].run()
        compare(AdminState.lastAction, "updateCore:fbneo")
        // 7-21: czekające na zgodę zawsze na górze, także po sortowaniu; ten sam id emulatora i rdzenia to dwa wiersze
        AdminState.setSection("emulators", [
            {id: "ares", title: "ares", kind: "emulator", version: "1", releaseId: 0, pendingId: 0, manualCore: false, onTop: false},
            {id: "mgba", title: "mGBA", kind: "rdzeń", version: "2", releaseId: 0, pendingId: 0, manualCore: false, onTop: false},
            {id: "fbneo", title: "FBNeo", kind: "rdzeń", version: "3", releaseId: 0, pendingId: 0, manualCore: true, onTop: true},
            {id: "mgba", title: "mGBA", kind: "emulator", version: "4", releaseId: 0, pendingId: 9, manualCore: false, onTop: true}])
        var order = function () { return table.shown.map(function (r) { return r.version }) }
        compare(order(), ["3", "4", "1", "2"])
        table.toggleSort("version")
        compare(order(), ["3", "4", "1", "2"])
        table.toggleSort("version")
        compare(order(), ["4", "3", "2", "1"])
        table.toggleSort("version")
        verify(table.keyOf(table.shown[1]) !== table.keyOf(table.shown[3]))
        compare(win.actionsFor("emulators", table.shown[0]).map(function (x) { return x.label }), ["ZATWIERDŹ NOWĄ WERSJĘ"])
        compare(AdminState.emulatorText("", "", "", false), "jeszcze niepobrany")
        compare(AdminState.emulatorText("v1", "", "", false), "gotowy")
        verify(AdminState.emulatorText("v1", "v2", "savestate_incompatible", false).indexOf("UWAGA") > 0)
        compare(AdminState.sectionsFor("emu_ingest"), ["emulators", "platforms", "bios"])
        AdminState.setSection("emulators", [])
        win.section = 0
    }

    function test_bios_section() {
        win.open("bios")
        verify(findChild(win.contentItem, "biosFolderText").text.indexOf("Wybierz folder") === 0)
        compare(findChild(win.contentItem, "biosRefresh").visible, false)
        AdminState.setSection("biosfolder", ["D:\\bios"])
        AdminState.setSection("bios", [{id: "scph5501.bin", file: "scph5501.bin", requiredText: "", usedBy: "DuckStation",
                                        size: "512 KB", sizeRaw: 1, stateText: "jest, suma zgodna"}])
        compare(findChild(win.contentItem, "biosFolderText").text, "Folder: D:\\bios")
        compare(findChild(win.contentItem, "table_bios").rows.length, 1)
        mouseClick(findChild(win.contentItem, "biosRefresh"))
        compare(AdminState.lastAction, "refreshBios")
        AdminState.setSection("bios", [])
        AdminState.setSection("biosfolder", [""])
        win.section = 0
    }

    function test_backup_section() {
        win.open("backup")
        verify(findChild(win.contentItem, "backupStatus").text.indexOf("Nie ma jeszcze kopii") === 0)
        verify(findChild(win.contentItem, "backupFolder").text.indexOf("tylko na dysku serwera") > 0)
        verify(findChild(win.contentItem, "backupContent").text.indexOf("dopiero po wybraniu folderu") > 0)
        AdminState.setSection("backupinfo", [{folder: "D:\\kopie", running: false, error: ""}])
        verify(findChild(win.contentItem, "backupContent").text.indexOf("biblioteka i zapisy gier") > 0)
        AdminState.setSection("backup", [{id: "a", when: "2026-12-23 12:00", size: "1 MB", place: "w wybranym folderze", file: "a"}])
        compare(findChild(win.contentItem, "backupStatus").text.indexOf("Ostatnia kopia: 2026-12-23 12:00"), 0)
        compare(findChild(win.contentItem, "table_backup").rows.length, 1)
        mouseClick(findChild(win.contentItem, "backupRun"))
        compare(AdminState.lastAction, "runBackup")
        AdminState.setSection("backupinfo", [{folder: "D:\\kopie", running: false, error: "folder niedostępny"}])
        compare(findChild(win.contentItem, "backupStatus").text, "UWAGA: folder niedostępny")
        AdminState.setSection("backupinfo", [{folder: "D:\\kopie", running: true, error: ""}])
        compare(findChild(win.contentItem, "backupRun").visible, false)
        AdminState.setSection("backup", [])
        AdminState.setSection("backupinfo", [{}])
        win.section = 0
    }

    function test_unused_files() {
        win.open("unused")
        AdminState.setSection("unusedinfo", [{held: true, count: 1, size: "2 GB"}])
        AdminState.setSection("unused", [{title: "Gra", kindText: "dodatki GOG", version: "1.0", size: "2 GB", sizeRaw: 2e9, why: "jest nowsza wersja"}])
        compare(findChild(win.contentItem, "table_unused").rows.length, 1)
        verify(findChild(win.contentItem, "unusedText").text.indexOf("Do usunięcia: 1, razem najwyżej 2 GB. Serwer czeka") === 0)
        waitForRendering(win.contentItem)
        mouseClick(findChild(win.contentItem, "unusedDelete"))
        verify(win.question !== null)  // najpierw pytanie
        win.answer(false)
        verify(AdminState.lastAction !== "deleteUnused")
        win.ask({title: "x", note: "x", button: "x", run: function () { AdminState.deleteUnused() }})
        win.answer(true)
        compare(AdminState.lastAction, "deleteUnused")
        AdminState.setSection("unused", [])
        AdminState.setSection("unusedinfo", [{held: false, count: 0, size: "0 B"}])
        verify(!findChild(win.contentItem, "unusedDelete").visible)
        win.section = 0
    }

    function test_igdb_section() {
        AdminState.setSection("secrets", [{name: "igdb_client_id", set: false}, {name: "igdb_client_secret", set: false}])
        AdminState.setSection("jobs", [
            {id: 5, kind: "description_resolve", target: "igdb", state: "running", done: 40, total: 100, next: 0, phase: "", error: ""},
            {id: 4, kind: "gc", target: "", state: "completed", done: 1, total: 1, next: 0, phase: "", error: ""}])
        win.open("igdb")
        var id = findChild(win.contentItem, "igdbId"), secret = findChild(win.contentItem, "igdbSecret")
        var save = findChild(win.contentItem, "igdbSave"), check = findChild(win.contentItem, "igdbCheck")
        verify(!check.visible)
        id.text = "syntetyczny"
        save.activated()  // połowa klucza: nic nie wysyła i nie czyści pola
        verify(AdminState.lastAction !== "saveIgdbKey")
        compare(id.text, "syntetyczny")
        secret.text = "sekret-testowy"
        save.activated()
        compare(AdminState.lastAction, "saveIgdbKey")
        compare(id.text + secret.text, "")
        AdminState.setSection("secrets", [{name: "igdb_client_id", set: true}, {name: "igdb_client_secret", set: true}])
        verify(check.visible)
        check.activated()
        compare(AdminState.lastAction, "checkIgdb")
        var table = findChild(win.contentItem, "table_igdb")
        compare(table.rows.length, 1)  // tylko to zadanie
        compare(table.rows[0].what, "Dane gier z IGDB")
        compare(table.rows[0].progressText, "40 z 100")
        if (Samples.shotDir() !== "") grabImage(win.contentItem).save(Samples.shotDir() + "/panel_igdb.png")
        var del = findChild(win.contentItem, "igdbDelete")
        del.activated()
        confirmAsk("checkIgdb")
        compare(AdminState.lastAction, "deleteIgdbKey")
        AdminState.setSection("secrets", [])
        AdminState.setSection("jobs", [])
        win.section = 0
    }

    function test_listen_address() {
        win.open("settings")
        AdminState.setSection("listen", [{address: "127.0.0.1", port: 8443, localOnly: true, addresses: ["127.0.0.1", "192.168.1.10"]}])
        verify(findChild(win.contentItem, "listenNow").text.indexOf("tylko na tym komputerze") > 0)
        var save = findChild(win.contentItem, "listenSave")
        verify(!findChild(win.contentItem, "listenPort").visible)  // zwinięte
        if (Samples.shotDir() !== "") grabImage(win.contentItem).save(Samples.shotDir() + "/panel_adres_zwiniety.png")
        findChild(win.contentItem, "listenEdit").activated()
        verify(!save.visible)  // nic się nie zmieniło
        findChild(win.contentItem, "listen_192.168.1.10").activated()
        verify(save.visible)
        save.activated()
        verify(AdminState.lastAction.indexOf("saveListen") < 0)  // najpierw ostrzeżenie
        verify(findChild(findChild(win.contentItem, "ask"), "dialogNote").text.indexOf("znają stary adres") > 0)
        win.answer(false)
        findChild(win.contentItem, "listenPort").text = "99999"
        verify(!save.visible)
        findChild(win.contentItem, "listenPort").text = "9443"
        // 8-99: odświeżenie bez zmian nie kasuje wpisywanego adresu.
        AdminState.setSection("listen", [{address: "127.0.0.1", port: 8443, localOnly: true, addresses: ["127.0.0.1", "192.168.1.10"]}])
        compare(findChild(win.contentItem, "listenPort").text, "9443")
        save.activated()
        if (Samples.shotDir() !== "") grabImage(win.contentItem).save(Samples.shotDir() + "/panel_adres.png")
        confirmAsk(AdminState.lastAction)
        compare(AdminState.lastAction, "saveListen:192.168.1.10:9443")
        AdminState.setSection("listen", [{address: "192.168.1.10", port: 9443, localOnly: false, addresses: ["127.0.0.1", "192.168.1.10"]}])
        verify(!save.visible)
        AdminState.setSection("listen", [{}])
        win.section = 0
    }

    function test_server_update() {
        AdminState.setSection("update", [{version: "0.1.9", available: "", failed: ""}])
        var note = findChild(win.contentItem, "updateNote")
        verify(!note.visible)
        AdminState.setSection("update", [{version: "0.1.9", available: "0.1.10", failed: "0.1.10"}])
        tryVerify(function () { return note.visible })
        note.activated()  // z każdej strony prowadzi do ustawień
        compare(win.sections[win.section].key, "settings")
        var text = findChild(win.contentItem, "serverVersion")
        verify(text.text.indexOf("0.1.10 nie uruchomiła się") > 0)
        var install = findChild(win.contentItem, "serverUpdateBtn")
        install.activated()
        if (Samples.shotDir() !== "") grabImage(win.contentItem).save(Samples.shotDir() + "/panel_aktualizacja.png")
        verify(!findChild(findChild(win.contentItem, "ask"), "dialogConfirm").danger)
        confirmAsk("show:settings")
        compare(AdminState.lastAction, "installServerUpdate")
        findChild(win.contentItem, "serverUpdateCheck").activated()
        compare(AdminState.lastAction, "checkServerUpdate")

        // 8-96: przebieg pod przyciskiem
        AdminState.setSection("update", [{version: "0.1.9", available: "", failed: ""}])
        var check = findChild(win.contentItem, "programCheck")
        var line = findChild(win.contentItem, "programCheckText")
        var bar = findChild(win.contentItem, "programCheckBar")
        function job(state, phase, done, total) {
            AdminState.setSection("jobs", [{id: 7, kind: "client_release_check", state: state, done: done, total: total,
                                            phase: phase, target: "", next: 0, error: ""}])
        }
        verify(!check.visible)
        job("running", "check", 0, 0)
        tryVerify(function () { return check.visible })
        compare(line.text, "Szukam nowej wersji…")
        verify(!bar.visible)
        job("running", "serwer 0.1.10", 34000000, 68000000)
        compare(line.text, "Znaleziono nową wersję 0.1.10, pobieram serwer: 34 MB z 68 MB")
        verify(bar.visible)
        if (Samples.shotDir() !== "") grabImage(win.contentItem).save(Samples.shotDir() + "/panel_pobieranie_wersji.png")
        job("running", "klient 0.1.10", 5000000, 50000000)
        verify(line.text.indexOf("pobieram klienta: 5,0 MB z 50 MB") > 0)
        job("completed", "", 0, 0)
        verify(line.text.indexOf("Sprawdzono o ") === 0)
        verify(!bar.visible)
        AdminState.setSection("jobs", [])
        AdminState.setSection("update", [{}])
        win.section = 0
    }

    function test_web_section() {
        win.open("web")
        AdminState.setSection("web", [
            {id: 4, invite: true, email: "jan@example.com", login: "nowe konto", stateText: "zaproszenie"},
            {id: 9, invite: false, email: "ola@example.com", login: "ola", stateText: "połączone z Google"}])
        verify(findChild(win.contentItem, "webStatus").text.indexOf("tunnel_host") > 0)  // strona wyłączona
        verify(!findChild(win.contentItem, "inviteLink").visible)
        var email = findChild(win.contentItem, "inviteEmail")
        email.forceActiveFocus()
        keyClick(Qt.Key_Return)  // pusty adres: nic się nie dzieje
        verify(AdminState.lastAction.indexOf("createInvite") < 0)
        email.text = "jan@example.com"
        findChild(win.contentItem, "inviteLogin").text = "ola"
        keyClick(Qt.Key_Return)
        compare(AdminState.lastAction, "createInvite:jan@example.com:ola")
        var table = findChild(win.contentItem, "table_web")
        table.forceActiveFocus()
        keyClick(Qt.Key_Down)
        keyClick(Qt.Key_Return)  // ODŁĄCZ OD GOOGLE
        confirmAsk("createInvite:jan@example.com:ola")
        compare(AdminState.lastAction, "removeWeb:9:0")
    }

    function test_gog_sync_text() {
        compare(AdminState.gogSyncText(true, -1, 409, "serwer odpowiedział 409"), "Najpierw zaloguj konto GOG (ZALOGUJ)")
        compare(AdminState.gogSyncText(false, -1, 409, ""), "Najpierw zaloguj konto GOG (ZALOGUJ)")
        compare(AdminState.gogSyncText(true, -1, 500, "błąd serwera"), "błąd serwera")
        compare(AdminState.gogSyncText(true, 0, 0, ""), "Brak gier GOG do sprawdzenia — najpierw SPRAWDŹ NOWE WERSJE")
        compare(AdminState.gogSyncText(true, 586, 0, ""), "Sprawdzam gry GOG: 586")
        compare(AdminState.gogSyncText(false, 1, 0, ""), "Pobieram listę gier GOG")
    }

    function test_eta_and_sections() {
        compare(AdminState.etaText(0, 10, 100, 5000), "szacuję czas…")
        compare(AdminState.etaText(0, 50, 100, 600000), "zostało ok. 10 min")
        compare(AdminState.etaText(0, 1, 100, 60000), "zostało ok. 1 godz. 39 min")
        compare(AdminState.etaText(0, 0, 0, 125000), "trwa ok. 2 min, czas nieznany")
        compare(AdminState.etaText(0, 0, 0, 3000), "")
        compare(AdminState.sectionsFor("gog_verify"), ["gog", "goggames", "gogextras"])
        compare(AdminState.sectionsFor("media_fetch"), ["roots", "platforms"])
        compare(AdminState.sectionsFor("gc"), [])
    }

    function test_scheduled_job_text() {
        var later = Date.now() + 5 * 3600 * 1000
        AdminState.setSection("jobs", [{id: 1, kind: "gog_verify", state: "queued", done: 0, total: 0, phase: "",
                                        target: "", next: later},
                                       {id: 2, kind: "gc", state: "queued", done: 0, total: 0, phase: "",
                                        target: "", next: Date.now()}])
        compare(AdminState.activity.length, 2)
        verify(AdminState.activity[0].text.indexOf("Sprawdzanie pobranych plików GOG — zaplanowane: ") === 0)
        verify(AdminState.activity[1].text.indexOf("— w kolejce, ruszy za chwilę") > 0)
        // 7-24: termin także w tabeli Zadania
        compare(AdminState.jobs[0].stateText, "zaplanowane")
        compare(AdminState.jobs[0].progressText, "ruszy " + AdminState.jobStartText(later))
        // 8-83: czekające na swoją godzinę można uruchomić od razu, a czas liczy się dopiero od uruchomienia
        verify(AdminState.jobs[0].waiting && !AdminState.jobs[1].waiting)
        compare(win.actionsFor("jobs", AdminState.jobs[0])[0].label, "URUCHOM TERAZ")
        compare(win.actionsFor("jobs", AdminState.jobs[1])[0].label, "WSTRZYMAJ")
        win.actionsFor("jobs", AdminState.jobs[0])[0].run()
        compare(AdminState.lastAction, "jobAction:1:start")
        verify(AdminState.jobStartText(Date.now() + 3 * 86400 * 1000).length > 8)
        compare(AdminState.jobStartText(Date.now()), "")
        AdminState.setSection("jobs", [{id: 1, kind: "gog_verify", state: "running", done: 1, total: 9, phase: "scan", target: "", next: 0},
                                       {id: 2, kind: "gc", state: "queued", done: 0, total: 0, phase: "", target: "", next: Date.now()}])
        verify(AdminState.activity[0].text.indexOf("— w kolejce, ruszy po trwającym zadaniu") > 0)
        AdminState.setSection("jobs", [])
    }

    // 8-50: skan ROM-ów bez wewnętrznych numerów w nazwie.
    function test_rom_scan_names() {
        var names = {"variant:77": "Szukanie gier w folderach jednej gry", "system:snes": "Szukanie gier w folderach snes",
                     "5": "Szukanie gier w folderach", "checksums": "Szukanie gier w folderach", "": "Szukanie gier w folderach"}
        for (var target in names) {
            AdminState.setSection("jobs", [{id: 1, kind: "rom_index", state: "running", done: 5, total: 10,
                                            phase: "scan", target: target, next: 0}])
            compare(AdminState.jobs[0].what, names[target])
            compare(AdminState.current.fraction, 0.5)
        }
        AdminState.setSection("jobs", [])
    }

    function test_jobs_filter_purge_and_updates_tab() {
        AdminState.setSection("jobs", [
            {id: 10, kind: "gog_ingest", state: "queued", done: 0, total: 0, phase: ""},
            {id: 11, kind: "gc", state: "cancelled", done: 0, total: 0, phase: ""},
            {id: 12, kind: "gc", state: "completed", done: 1, total: 1, phase: ""}
        ])
        AdminState.setSection("goggames", [
            {title: "Witcher", productId: "100", build: "1", size: "1 GB", state: "ingested", downloaded: true,
             errorText: "", stateText: "pobrana"},
            {title: "Cyber", productId: "200", build: "2", size: "2 GB", state: "update_available", downloaded: true,
             errorText: "", stateText: "nowy build do pobrania"}
        ])
        var nav = findChild(win.contentItem, "nav")
        tryVerify(function () { return nav.activeFocus })
        for (var i = 0; i < 5; ++i) keyClick(Qt.Key_Down)
        compare(win.sections[win.section].key, "jobs")
        var jobsTable = findChild(win.contentItem, "table_jobs")
        compare(jobsTable.rows.length, 1)  // domyślnie tylko aktywne (bez cancelled/completed)

        mouseClick(findChild(win.contentItem, "jobsToggleHistory"))
        compare(jobsTable.rows.length, 3)

        mouseClick(findChild(win.contentItem, "jobsPurgeFinished"))
        compare(AdminState.lastAction, "purgeJobs:0")

        mouseClick(findChild(win.contentItem, "jobsCancelQueue"))
        confirmAsk("purgeJobs:0")
        compare(AdminState.lastAction, "purgeJobs:1")

        win.open("updates")
        var updatesTable = findChild(win.contentItem, "table_updates")
        compare(updatesTable.rows.length, 2)
        mouseClick(findChild(win.contentItem, "updatesFilterUpdate"))
        compare(updatesTable.rows.length, 1)
        var before = AdminState.lastAction
        mouseClick(findChild(win.contentItem, "updatesDownloadAll"))
        confirmAsk(before)
        compare(AdminState.lastAction, "gogGameAction:200:download")
        // 8-49: gra z kompletem danych (0 B do pobrania) też czeka na wykonanie planu.
        AdminState.setSection("goggames", [
            {title: "Nowa", productId: "300", build: "3", size: "1 GB", state: "not_ingested", downloaded: false,
             downloadRaw: 0, downloadBytes: "0 B", errorText: "", stateText: "nie pobrana"}])
        mouseClick(findChild(win.contentItem, "updatesFilterDownload"))
        compare(updatesTable.rows.length, 1)
        mouseClick(findChild(win.contentItem, "updatesDownloadAll"))
        confirmAsk("gogGameAction:200:download")
        compare(AdminState.lastAction, "gogGameAction:300:download")
        mouseClick(findChild(win.contentItem, "updatesCheckAll"))
        compare(AdminState.lastAction, "gogSync:gog_library_refresh")

        AdminState.setSection("jobs", [])
        AdminState.setSection("goggames", [])
    }
}
