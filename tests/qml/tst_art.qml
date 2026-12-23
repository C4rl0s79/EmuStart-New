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
        function cleanup() { AppState.tv = false }
        function picker(title) {
            var p = createTemporaryObject(pickerC, host, {game: {gameId: "gog:1", title: title, year: 1990}})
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
            tryVerify(function () { return findChild(page, "art").activeFocus })
            keyClick(Qt.Key_Return)
            tryVerify(function () { var k = findChild(page, "kind_cover"); return k && k.activeFocus })
            keyClick(Qt.Key_Escape)
            tryVerify(function () { return findChild(page, "art").activeFocus })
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

            grid.currentIndex = 3
            keyClick(Qt.Key_Return)
            var preview = findChild(p, "artPreview")
            tryVerify(function () { return preview.visible && AppState.art.preview.toString() !== "" })
            compare(p.previewRow, 3)
            keyClick(Qt.Key_Right)
            compare(p.previewRow, 4)
            keyClick(Qt.Key_PageDown)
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
            keyClick(Qt.Key_Escape)
            tryVerify(function () { return grid.activeFocus })
        }

        function test_animation_plays_in_preview() {
            var p = picker("Gra")
            tryCompare(AppState.art, "count", 50)
            findChild(p, "motion").forceActiveFocus()
            keyClick(Qt.Key_Return)
            verify(AppState.art.animated)
            tryCompare(AppState.art, "count", 50)
            p.openPreview(0)
            var full = findChild(p, "artFull")
            tryVerify(function () { return full.status === AnimatedImage.Ready && full.frameCount === 2 })
            var first = full.currentFrame
            tryVerify(function () { return full.currentFrame !== first }, 2000)
            AppState.art.show("cover", false)
        }

        function test_uncertain_match_loads_best_and_lets_correct() {
            var p = picker("Nieznana")
            tryVerify(function () { return AppState.art.games.length === 2 })
            tryCompare(AppState.art, "count", 50)  // grafiki najbliższego tytułu bez pytania
            compare(AppState.art.picked, AppState.art.games[0].id)
            verify(findChild(p, "artGuess").visible)
            shot("najblizszy")
            tryVerify(function () { return findChild(p, "artGame1") !== null })
            findChild(p, "artGame1").forceActiveFocus()
            keyClick(Qt.Key_Return)
            tryCompare(AppState.art, "count", 50)
            compare(AppState.art.refAt(0), "2/0.png")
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
            findChild(s, "artSave0").activated()
            compare(findChild(s, "artSecret0").text, "")
            compare(findChild(s, "artKey0").text, "")
            AppState.setArtSources([])
        }

        function test_tv_layout_fits() {
            AppState.tv = true
            var p = picker("Gra")
            tryCompare(AppState.art, "count", 50)
            wait(300)
            shot("tv")
            var grid = findChild(p, "artGrid")
            verify(grid.height > 200, "siatka ma " + grid.height)
        }
    }
}
