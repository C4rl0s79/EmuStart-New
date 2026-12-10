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
        AdminState.setSection("requests", [{id: 7, login: "ola", deviceName: "Laptop", expires: "2026-12-02 12:00"},
                                           {id: 8, login: "jan", deviceName: "TV", expires: "2026-12-02 12:05"}])
        AdminState.setSection("users", [{id: 1, login: "alice", role: "user", devices: 1, disabled: false,
                                         disabledText: "aktywne"}])
        AdminState.setSection("jobs", [{id: 3, kind: "gc", state: "running", done: 10, total: 40, progress: "10 z 40"}])
        var c = Qt.createComponent("EsAdmin", "AdminMain")
        compare(c.status, Component.Ready, c.errorString())
        win = c.createObject(null)
        win.requestActivate()
        tryVerify(function () { return win.active })
    }
    function cleanup() {
        if (win) win.destroy()
        win = null
    }

    function test_badge_keyboard_and_actions() {
        var badge = findChild(win.contentItem, "requestsBadge")
        verify(badge.visible)
        verify(findChild(win.contentItem, "statusText").text.indexOf("gc: 10 z 40") >= 0)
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
        keyClick(Qt.Key_Down)   // Konta
        compare(win.section, 1)
        keyClick(Qt.Key_Right)
        keyClick(Qt.Key_Right)  // WYŁĄCZ
        keyClick(Qt.Key_Return)
        compare(AdminState.lastAction, "setDisabled:1:1")

        keyClick(Qt.Key_Escape)
        keyClick(Qt.Key_Down); keyClick(Qt.Key_Down); keyClick(Qt.Key_Down)  // Zadania
        compare(win.section, 4)
        keyClick(Qt.Key_Right)
        keyClick(Qt.Key_Return)  // PAUZA
        compare(AdminState.lastAction, "jobAction:3:pause")
    }

    function test_library_roots() {
        AdminState.setSection("roots", [{id: 5, kind: "roms", kindText: "ROM-y", path: "D:\\ROMS", files: 0,
                                         stateText: "—"}])
        var nav = findChild(win.contentItem, "nav")
        tryVerify(function () { return nav.activeFocus })
        for (var i = 0; i < 6; ++i) keyClick(Qt.Key_Down)
        compare(win.section, 6)
        keyClick(Qt.Key_Right) // tabela korzeni, USUŃ
        verify(findChild(win.contentItem, "table_roots").activeFocus)
        keyClick(Qt.Key_Return) // pierwsze naciśnięcie tylko prosi o potwierdzenie
        verify(AdminState.lastAction.indexOf("deleteRoot") < 0)
        keyClick(Qt.Key_Return)
        compare(AdminState.lastAction, "deleteRoot:5")

        findChild(win.contentItem, "rootPath").text = "E:\\GOG\\_depots"
        mouseClick(findChild(win.contentItem, "rootKind_gog")) // wybór GOG
        mouseClick(findChild(win.contentItem, "addRoot"))
        compare(AdminState.lastAction, "addRoot:gog:E:\\GOG\\_depots")
    }

    function test_adopt_root() {
        AdminState.setSection("roots", [{id: 7, kind: "gog", kindText: "GOG", path: "E:\\GOG\\_depots", files: 0,
                                         stateText: "do przejęcia", canAdopt: true}])
        var nav = findChild(win.contentItem, "nav")
        tryVerify(function () { return nav.activeFocus })
        for (var i = 0; i < 6; ++i) keyClick(Qt.Key_Down)
        keyClick(Qt.Key_Right) // tabela korzeni, PRZEJMIJ (pierwsza akcja)
        verify(findChild(win.contentItem, "table_roots").activeFocus)
        keyClick(Qt.Key_Return) // pierwsze naciśnięcie tylko prosi o potwierdzenie
        verify(AdminState.lastAction.indexOf("adoptRoot") < 0)
        keyClick(Qt.Key_Return)
        compare(AdminState.lastAction, "adoptRoot:7")
    }

    function test_gog_section() {
        AdminState.setSection("gog", [{state: "auth_required", stateText: "wymaga logowania", userId: "48151623",
                                       owned: 954, ingested: 0, refreshed: "2026-12-08 14:02", nextCheck: "—",
                                       error: "refresh token rejected",
                                       store: "sprawdzone 3 z 5, naprawy: 2, nieużywane pliki: 1 (0.0 GB)"}])
        var nav = findChild(win.contentItem, "nav")
        tryVerify(function () { return nav.activeFocus })
        for (var i = 0; i < 7; ++i) keyClick(Qt.Key_Down)
        compare(win.section, 7)
        compare(findChild(win.contentItem, "gog_Konto").text, "WYMAGA LOGOWANIA (id 48151623)")
        compare(findChild(win.contentItem, "gog_Produkty").text, "954 posiadane / 0 pobrane")
        compare(findChild(win.contentItem, "gog_Magazyn").text, "sprawdzone 3 z 5, naprawy: 2, nieużywane pliki: 1 (0.0 GB)")

        keyClick(Qt.Key_Right)  // do sekcji GOG
        var page = findChild(win.contentItem, "gogPage")
        verify(page.activeFocus)
        keyClick(Qt.Key_Right)  // SYNCHRONIZUJ LISTĘ
        keyClick(Qt.Key_Return)
        compare(AdminState.lastAction, "gogSync:gog_library_refresh")
        keyClick(Qt.Key_Right)  // SPRAWDŹ BUILDY
        keyClick(Qt.Key_Return)
        compare(AdminState.lastAction, "gogSync:gog_check")
        keyClick(Qt.Key_Right)  // SPRAWDŹ MAGAZYN
        keyClick(Qt.Key_Return)
        compare(AdminState.lastAction, "gogVerify")
        keyClick(Qt.Key_Right)  // ODŁĄCZ: pierwsze naciśnięcie tylko prosi o potwierdzenie
        keyClick(Qt.Key_Return)
        compare(AdminState.lastAction, "gogVerify")
        keyClick(Qt.Key_Return)
        compare(AdminState.lastAction, "gogDisconnect")

        keyClick(Qt.Key_Left); keyClick(Qt.Key_Left); keyClick(Qt.Key_Left); keyClick(Qt.Key_Left)  // ZALOGUJ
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
}
