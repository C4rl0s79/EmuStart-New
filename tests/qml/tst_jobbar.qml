import QtQuick
import QtTest
import EmuStart

// Pasek zadań: tekst postępu w bajtach i w sztukach, czas do końca, wynik po zadaniu.
Item {
    id: host
    width: 1280
    height: 720

    Component { id: barC; JobBar { width: 1200 } }

    TestCase {
        name: "JobBar"
        when: windowShown

        function cleanup() {
            AppState.setJobFinished(true, "")
        }

        function label(bar) {
            return findChild(bar, "jobLabel").text
        }

        function test_bytes() {
            var bar = createTemporaryObject(barC, host)
            AppState.setJobProgress("Instalacja", 1024 * 1024, 10 * 1024 * 1024, "bytes")
            compare(label(bar).indexOf("Instalacja: 1,0 z 10,0 MB"), 0)
        }

        function test_items() {
            var bar = createTemporaryObject(barC, host)
            AppState.setJobProgress("Pobieranie grafik", 25, 300, "items")
            compare(label(bar).indexOf("Pobieranie grafik: 25 z 300"), 0)
            verify(label(bar).indexOf("MB") < 0)
        }

        function test_eta_text() {
            var bar = createTemporaryObject(barC, host)
            compare(bar.etaText(-1), "")
            compare(bar.etaText(30), "  ·  zostało mniej niż minuta")
            compare(bar.etaText(600), "  ·  zostało ok. 10 min")
            compare(bar.etaText(3900), "  ·  zostało ok. 1 h 5 min")
        }

        function test_message_after_job() {
            var bar = createTemporaryObject(barC, host)
            AppState.setJobProgress("Instalacja", 0, 0, "bytes")
            compare(label(bar), "Instalacja…")
            var busy = findChild(bar, "jobBusy")
            verify(busy.visible)             // etap bez liczb też ma pasek
            verify(busy.x < 0)
            busy.step = 16
            compare(busy.x, busy.parent.width)
            AppState.setJobProgress("Instalacja", 1, 2, "bytes")
            verify(!busy.visible)
            AppState.setJobFinished(false, "brak miejsca")
            compare(label(bar), "Błąd: brak miejsca")
        }
    }

    Component { id: queueC; QueueMenu { anchors.fill: parent; size: 18 } }
    SignalSpy { id: dismissed; signalName: "dismissed" }

    TestCase {
        name: "QueueMenu"
        when: windowShown
        function cleanup() { AppState.setQueue([]); AppState.setJobFinished(true, "") }

        function test_list_and_actions() {
            AppState.setQueue([])
            var menu = createTemporaryObject(queueC, host)
            compare(menu.note, "Nic się teraz nie pobiera ani nie instaluje.")
            AppState.setQueue([
                {game: "gog:1", gameTitle: "Pierwsza", title: "Instalacja", state: "running", percent: -1, started: true},
                {game: "gog:2", gameTitle: "Druga", title: "Instalacja", state: "paused", percent: 40, started: true},
                {game: "gog:3", gameTitle: "", title: "Naprawa", state: "waiting", percent: -1, started: false}])
            AppState.setJobProgress("Instalacja", 25, 100, "bytes")
            compare(menu.items.map(function (i) { return i.label + ": " + i.value }),
                    ["Pierwsza: 25%", "Druga: wstrzymane, 40%", "Naprawa: czeka"])
            menu.current = 1
            keyClick(Qt.Key_Return)
            compare(menu.title, "DRUGA")
            compare(menu.items.map(function (i) { return i.key }), ["resume", "first", "up", "down", "cancel"])
            keyClick(Qt.Key_Escape)      // z czynności na listę, na tę samą grę
            compare(menu.game, "")
            compare(menu.current, 1)
            menu.chosen("gog:1")
            compare(menu.items.map(function (i) { return i.key }), ["pause", "down", "cancel"])
            AppState.setQueue([])        // zadanie skończyło się w tym czasie
            compare(menu.game, "")
            dismissed.target = menu
            dismissed.clear()
            keyClick(Qt.Key_Escape)
            compare(dismissed.count, 1)
        }
    }
}
