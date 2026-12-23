import QtQuick
import QtTest
import EmuStart

// Ustawienia i nakładka zatwierdzania urządzeń — sama klawiatura (jak pad). Bez rdzenia: AppState zapisuje
// ustawienia w pamięci.
Item {
    id: host
    width: 1280
    height: 720

    Component { id: settingsC; SettingsScreen { anchors.fill: parent } }
    Component { id: enrollC; EnrollScreen { anchors.fill: parent } }
    Component { id: approvalC; DeviceApproval { anchors.fill: parent } }
    SignalSpy { id: spy }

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
            AppState.tv = false
        }

        function test_change_values_with_keys_and_close() {
            var page = createTemporaryObject(settingsC, host)
            tryVerify(function () { return page.activeFocus })
            compare(page.current, 0)
            keyClick(Qt.Key_Down)                 // interwał
            keyClick(Qt.Key_Right)
            compare(AppState.settings.interval, "weekly")
            keyClick(Qt.Key_Left)
            compare(AppState.settings.interval, "daily")
            keyClick(Qt.Key_Down)                 // polityka
            keyClick(Qt.Key_Return)
            compare(AppState.settings.policy, "auto")
            keyClick(Qt.Key_Up); keyClick(Qt.Key_Up)
            keyClick(Qt.Key_Right)                // profil → TV
            compare(AppState.settings.profile, "tv")
            verify(AppState.tv)
            keyClick(Qt.Key_Down); keyClick(Qt.Key_Down); keyClick(Qt.Key_Down)
            compare(page.current, 3)              // pokazuj gry (6b-18)
            keyClick(Qt.Key_Right)
            compare(AppState.settings.show, "installed")
            keyClick(Qt.Key_Left)
            keyClick(Qt.Key_Down)
            compare(page.current, 4)              // logo gry (TV), 5c-21; w teście bez rdzenia brak wartości = „Małe”
            keyClick(Qt.Key_Right)
            compare(AppState.settings.logoSize, "medium")
            keyClick(Qt.Key_Right)
            compare(AppState.settings.logoSize, "large")
            // Przyciski zawinięte do drugiej linii: „w dół” idzie do przycisku poniżej, a nie do sąsiada obok.
            keyClick(Qt.Key_Down)
            compare(page.current, 5)
            host.width = 900
            var systems = findChild(page, "systems"), exit = findChild(page, "exit")
            tryVerify(function () { return exit.y > systems.y })
            keyClick(Qt.Key_Down)
            verify(page.current > 5)
            var below = findChild(page, ["systems", "artSources", "checkNow", "reconnect", "exit"][page.current - 5])
            compare(below.x, systems.x)
            verify(below.y > systems.y)
            keyClick(Qt.Key_Up)
            compare(page.current, 5)
            keyClick(Qt.Key_Up)
            compare(page.current, 4)
            for (var d = 0; d < 7; ++d) keyClick(Qt.Key_Down)
            for (d = 0; d < 7; ++d) keyClick(Qt.Key_Right)
            compare(page.current, 9)              // TV bez wyboru folderów; „Wyjdź” po „Połącz od nowa” = ostatnia pozycja, bez wyjścia poza listę
            spy.target = page; spy.signalName = "closed"; spy.clear()
            keyClick(Qt.Key_Escape)
            compare(spy.count, 1)
        }

        function test_reconnect_opens_enroll_screen_and_back_keeps_server() {
            var page = createTemporaryObject(settingsC, host)
            tryVerify(function () { return page.activeFocus })
            spy.target = page; spy.signalName = "closed"; spy.clear()
            for (var i = 0; i < page.options.length; ++i) keyClick(Qt.Key_Down)
            while (page.current < page.count - 2) keyClick(Qt.Key_Right)
            keyClick(Qt.Key_Return)
            compare(spy.count, 1)
            compare(AppState.phase, "enroll")
            verify(AppState.enrollOptional)
            page.destroy()
            var enroll = createTemporaryObject(enrollC, host)
            tryVerify(function () { return enroll.linkField.activeFocus })
            for (i = 0; i < 5; ++i) keyClick(Qt.Key_Down)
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
            var page = createTemporaryObject(settingsC, host)
            tryVerify(function () { return page.activeFocus })
            for (var i = 0; i < page.options.length; ++i) keyClick(Qt.Key_Down)
            keyClick(Qt.Key_Right)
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
            compare(key.text, "")
            compare(findChild(page, "artSave0").text, "SPRAWDZAM…")
            AppState.setArtSources([{id: "steamgriddb", label: "SteamGridDB", about: "Okładki",
                                     keyPage: "https://example.test/klucz", ready: true, message: "Działa", failed: false}])
            verify(findChild(page, "artDrop0").visible)
            compare(findChild(page, "artMessage0").text, "Działa")
            keyClick(Qt.Key_Escape)
            verify(!page.editingArt)
            tryVerify(function () { return page.activeFocus })
            AppState.setArtSources([])
        }

        function test_device_approval_overlay_traps_focus_and_decides() {
            AppState.setPendingDevices([{id: 7, login: "ola", deviceName: "Laptop"},
                                        {id: 8, login: "jan", deviceName: "TV"}])
            var overlay = createTemporaryObject(approvalC, host)
            tryVerify(function () { return overlay.visible && findChild(overlay, "allow").activeFocus })
            verify(findChild(overlay, "requestText").text.indexOf("Laptop") >= 0)
            keyClick(Qt.Key_Down)                 // nie wychodzi z nakładki
            verify(findChild(overlay, "allow").activeFocus)
            keyClick(Qt.Key_Right)
            verify(findChild(overlay, "deny").activeFocus)
            keyClick(Qt.Key_Return)               // ODRZUĆ pierwsze → drugie zgłoszenie
            compare(AppState.pendingDevices.length, 1)
            verify(findChild(overlay, "requestText").text.indexOf("TV") >= 0)
            keyClick(Qt.Key_Left); keyClick(Qt.Key_Return)
            compare(AppState.pendingDevices.length, 0)
            verify(!overlay.visible)
        }
    }
}
