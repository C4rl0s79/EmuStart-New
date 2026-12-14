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
