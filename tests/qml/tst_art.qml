import QtQuick
import QtTest
import EmuStart

// Przeglądarka grafik (7-6): sama klawiatura, dostawca zastąpiony w tst_main.cpp.
Item {
    id: host
    width: 1280
    height: 720

    Component { id: detailsC; GameDetails { anchors.fill: parent } }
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

        function test_uncertain_match_asks_and_search_reports_failure() {
            var p = picker("Nieznana")
            tryVerify(function () { return AppState.art.games.length === 2 })
            compare(AppState.art.count, 0)
            tryVerify(function () { return findChild(p, "artGame1") !== null })
            findChild(p, "artGame1").forceActiveFocus()
            keyClick(Qt.Key_Return)
            tryCompare(AppState.art, "count", 50)
            compare(AppState.art.refAt(0), "2/0.png")
            AppState.art.search("awaria")
            tryVerify(function () { return findChild(p, "artStatus").text.indexOf("nie odpowiada") >= 0 })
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
