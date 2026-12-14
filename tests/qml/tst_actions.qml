import QtQuick
import QtTest
import EmuStart

// Akcje szczegółów gry według stanu pakietu i formularz rejestracji — sama klawiatura (jak pad).
Item {
    id: host
    width: 1280
    height: 720

    Component { id: detailsC; GameDetails { anchors.fill: parent } }
    Component { id: enrollC; EnrollScreen { anchors.fill: parent } }

    SignalSpy { id: spy }

    TestCase {
        name: "Actions"
        when: windowShown

        function details(view, job) {
            var page = createTemporaryObject(detailsC, host,
                {game: {gameId: 5, title: "Gra", system: "GOG", year: 1999}, view: view, jobActive: job})
            verify(page !== null)
            return page
        }
        function visibleActions(page) {
            var names = []
            for (const n of ["install", "resume", "play", "repair", "uninstall", "cancel"]) {
                if (findChild(page, n).visible) names.push(n)
            }
            return names
        }

        function test_buttons_follow_package_state() {
            var loading = details({}, false)
            compare(visibleActions(loading), [])
            compare(findChild(loading, "status").text, "Wczytuję szczegóły…")

            var none = details({gameId: 5, package: "gog:7", state: "none", description: "Opis"}, false)
            compare(visibleActions(none), ["install"])
            tryVerify(function () { return findChild(none, "install").activeFocus })
            compare(findChild(none, "description").text, "Opis")

            var noPkg = details({gameId: 5, package: "", state: "none", description: ""}, false)
            compare(visibleActions(noPkg), [])
            verify(findChild(noPkg, "status").text.indexOf("nie ma jeszcze pakietu") >= 0)

            var busy = details({gameId: 5, package: "gog:7", state: "installing", description: ""}, true)
            compare(visibleActions(busy), ["cancel"])
            var paused = details({gameId: 5, package: "gog:7", state: "installing", description: ""}, false)
            compare(visibleActions(paused), ["resume"])

            // Widoczny powrót do biblioteki w każdym stanie; Enter na nim zamyka szczegóły.
            for (const p of [loading, none, noPkg, busy, paused])
                verify(findChild(p, "close").visible)
            findChild(loading, "close").forceActiveFocus()
            spy.target = loading; spy.signalName = "closed"; spy.clear()
            keyClick(Qt.Key_Return)
            compare(spy.count, 1)
        }

        function test_installed_game_play_and_uninstall_with_keys() {
            var page = details({gameId: 5, package: "gog:7", state: "installed", description: ""}, false)
            compare(visibleActions(page), ["play", "repair", "uninstall"])
            tryVerify(function () { return findChild(page, "play").activeFocus })
            spy.target = page; spy.signalName = "play"; spy.clear()
            keyClick(Qt.Key_Return)
            compare(spy.count, 1)
            keyClick(Qt.Key_Right)
            verify(findChild(page, "repair").activeFocus)
            spy.signalName = "repair"; spy.clear()
            keyClick(Qt.Key_Return)
            compare(spy.count, 1)
            keyClick(Qt.Key_Right)
            verify(findChild(page, "uninstall").activeFocus)
            spy.signalName = "uninstall"; spy.clear()
            keyClick(Qt.Key_Return)
            compare(spy.count, 1)
            spy.signalName = "closed"; spy.clear()
            keyClick(Qt.Key_Escape)
            compare(spy.count, 1)
        }

        function test_languages_chosen_with_keys_before_install() {
            var page = details({gameId: 5, package: "gog:7", state: "none", description: "",
                                languages: ["en", "de", "pl"]}, false)
            tryVerify(function () { return findChild(page, "install").activeFocus })
            verify(findChild(page, "languages").visible)
            compare(page.chosen, ["en"])
            keyClick(Qt.Key_Up)
            verify(findChild(page, "lang_en").activeFocus)
            keyClick(Qt.Key_Return)          // ostatniego języka nie da się odznaczyć
            compare(page.chosen, ["en"])
            keyClick(Qt.Key_Right)
            keyClick(Qt.Key_Right)
            verify(findChild(page, "lang_pl").activeFocus)
            keyClick(Qt.Key_Return)
            compare(page.chosen, ["en", "pl"])
            keyClick(Qt.Key_Left)
            keyClick(Qt.Key_Left)
            keyClick(Qt.Key_Return)          // odznacz angielski: polski zostaje głównym
            compare(page.chosen, ["pl"])
            verify(findChild(page, "lang_pl").text.indexOf("✓") === 0)
            keyClick(Qt.Key_Down)
            verify(findChild(page, "install").activeFocus)
            spy.target = page; spy.signalName = "install"; spy.clear()
            keyClick(Qt.Key_Return)
            compare(spy.count, 1)
            compare(spy.signalArguments[0][0], ["pl"])

            var single = details({gameId: 5, package: "gog:7", state: "none", description: "", languages: []}, false)
            verify(!findChild(single, "languages").visible)
        }

        function test_extras_toggle_get_and_uninstall_question() {
            var none = details({gameId: 5, package: "gog:7", state: "none", description: "", extras: "available",
                                extrasMb: 12}, false)
            tryVerify(function () { return findChild(none, "install").activeFocus })
            verify(findChild(none, "extras_toggle").visible)
            verify(findChild(none, "extras_get").visible)
            keyClick(Qt.Key_Right)
            verify(findChild(none, "extras_toggle").activeFocus)
            keyClick(Qt.Key_Return)
            verify(findChild(none, "extras_toggle").text.indexOf("✓") === 0)
            keyClick(Qt.Key_Left)
            spy.target = none; spy.signalName = "install"; spy.clear()
            keyClick(Qt.Key_Return)
            compare(spy.count, 1)
            compare(spy.signalArguments[0][1], true)

            // Extras na dysku: ODINSTALUJ pyta; NIE ODINSTALOWUJ wraca, ZOSTAW EXTRAS wysyła keepExtras.
            var page = details({gameId: 5, package: "gog:7", state: "installed", description: "",
                                extras: "installed", extrasUrl: "file:///x"}, false)
            verify(findChild(page, "extras_open").visible)
            spy.target = page; spy.signalName = "uninstall"; spy.clear()
            findChild(page, "uninstall").forceActiveFocus()
            keyClick(Qt.Key_Return)
            compare(spy.count, 0)
            tryVerify(function () { return findChild(page, "keep_extras").activeFocus })
            verify(findChild(page, "status").text.indexOf("Extras") >= 0)
            keyClick(Qt.Key_Right); keyClick(Qt.Key_Right)
            keyClick(Qt.Key_Return)  // NIE ODINSTALOWUJ
            compare(spy.count, 0)
            verify(findChild(page, "play").visible)
            findChild(page, "uninstall").forceActiveFocus()
            keyClick(Qt.Key_Return)
            tryVerify(function () { return findChild(page, "keep_extras").activeFocus })
            keyClick(Qt.Key_Return)
            compare(spy.count, 1)
            compare(spy.signalArguments[0][0], true)

            // Bez extras na dysku: ODINSTALUJ od razu, extras usuwać nie trzeba.
            var plain = details({gameId: 5, package: "gog:7", state: "installed", description: ""}, false)
            spy.target = plain; spy.clear()
            findChild(plain, "uninstall").forceActiveFocus()
            keyClick(Qt.Key_Return)
            compare(spy.count, 1)
            compare(spy.signalArguments[0][0], false)
        }

        function test_extras_file_choice_and_remove_with_keys() {
            var files = [{path: "extras/manual.pdf", name: "manual.pdf", bytes: 2000000, selected: true},
                         {path: "extras/old_game.zip", name: "old_game.zip", bytes: 300000000, selected: true}]
            // POBIERZ EXTRAS: lista plików, odznaczona stara wersja gry nie jest pobierana.
            var none = details({gameId: 5, package: "gog:7", state: "none", description: "", extras: "available",
                                extrasMb: 302, extrasFiles: files}, false)
            findChild(none, "extras_get").forceActiveFocus()
            keyClick(Qt.Key_Return)
            tryVerify(function () { return findChild(none, "extras_confirm").activeFocus })
            verify(findChild(none, "extrasFiles").visible)
            verify(!findChild(none, "install").visible)
            keyClick(Qt.Key_Up)
            verify(findChild(none, "extra_manual.pdf").activeFocus)
            keyClick(Qt.Key_Right)
            verify(findChild(none, "extra_old_game.zip").activeFocus)
            keyClick(Qt.Key_Return)  // odznacz
            verify(findChild(none, "extra_old_game.zip").text.indexOf("✓") < 0)
            verify(findChild(none, "extras_confirm").text.indexOf("2,0 MB") >= 0
                   || findChild(none, "extras_confirm").text.indexOf("2.0 MB") >= 0)
            keyClick(Qt.Key_Down)
            verify(findChild(none, "extras_confirm").activeFocus)
            spy.target = none; spy.signalName = "installExtras"; spy.clear()
            keyClick(Qt.Key_Return)
            compare(spy.count, 1)
            compare(spy.signalArguments[0][0], ["extras/old_game.zip"])

            // „Z EXTRAS”: lista, GOTOWE, potem ZAINSTALUJ przekazuje pominięte pliki.
            var inst = details({gameId: 5, package: "gog:7", state: "none", description: "", extras: "available",
                                extrasMb: 302, extrasFiles: files}, false)
            findChild(inst, "extras_toggle").forceActiveFocus()
            keyClick(Qt.Key_Return)
            tryVerify(function () { return findChild(inst, "extras_confirm").activeFocus })
            keyClick(Qt.Key_Up)
            keyClick(Qt.Key_Return)  // odznacz manual.pdf
            keyClick(Qt.Key_Down)
            keyClick(Qt.Key_Return)  // GOTOWE
            tryVerify(function () { return findChild(inst, "install").activeFocus })
            verify(findChild(inst, "extras_toggle").text.indexOf("✓") === 0)
            spy.target = inst; spy.signalName = "install"; spy.clear()
            keyClick(Qt.Key_Return)
            compare(spy.count, 1)
            compare(spy.signalArguments[0][1], true)
            compare(spy.signalArguments[0][2], ["extras/manual.pdf"])

            // Same extras na dysku (gra niezainstalowana): WYBIERZ i USUŃ EXTRAS z potwierdzeniem.
            var only = details({gameId: 5, package: "gog:7", state: "none", description: "", extras: "installed",
                                extrasUrl: "file:///x",
                                extrasFiles: [files[0], {path: files[1].path, name: files[1].name,
                                                         bytes: files[1].bytes, selected: false}]}, false)
            verify(findChild(only, "extras_choose").visible)
            verify(findChild(only, "extras_remove").visible)
            findChild(only, "extras_choose").forceActiveFocus()
            keyClick(Qt.Key_Return)
            tryVerify(function () { return findChild(only, "extras_confirm").activeFocus })
            verify(findChild(only, "extra_old_game.zip").text.indexOf("✓") < 0)  // stan z dysku
            keyClick(Qt.Key_Escape)  // B zamyka listę, nie stronę
            tryVerify(function () { return findChild(only, "install").activeFocus })
            findChild(only, "extras_remove").forceActiveFocus()
            spy.target = only; spy.signalName = "removeExtras"; spy.clear()
            keyClick(Qt.Key_Return)
            compare(spy.count, 0)
            tryVerify(function () { return findChild(only, "remove_extras_yes").activeFocus })
            verify(findChild(only, "status").text.indexOf("Usunąć extras") === 0)
            keyClick(Qt.Key_Return)
            compare(spy.count, 1)
        }

        function test_enroll_form_with_keyboard_only() {
            var page = createTemporaryObject(enrollC, host)
            tryVerify(function () { return page.linkField.activeFocus })
            keyClick(Qt.Key_E)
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
            compare(spy.signalArguments[0][0], "e")
            compare(spy.signalArguments[0][1], "a")
            compare(spy.signalArguments[0][2], "x")
            keyClick(Qt.Key_Up)
            verify(!page.connectButton.activeFocus)
        }
    }
}
