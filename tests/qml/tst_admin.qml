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
}
