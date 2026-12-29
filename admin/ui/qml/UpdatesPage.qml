import QtQuick
import EmuStart

// Gry z konta GOG i ich nowe wersje, w układzie z GogGui: wyraźnie oddziela sprawdzanie wersji
// od uruchamiania pobierania/aktualizacji, z przesunięciem okresowego harmonogramu przy ręcznym sprawdzeniu.
FocusScope {
    id: page

    signal leave()

    // Filtry: all | update | download | failed | uptodate
    property string filter: "all"

    // Wyszukiwanie po tytule: bez wielkości liter i polskich znaków; każde słowo w dowolnym miejscu tytułu.
    property string query: ""
    function fold(t) {
        return t.toLowerCase().replace(/ł/g, "l").normalize("NFD").replace(/[\u0300-\u036f]/g, "")
    }

    readonly property var gog: AdminState.gog
    readonly property int autoDownload: page.gog.autoDownload === undefined ? 2 : Number(page.gog.autoDownload)
    readonly property var activeChecks: visible ? AdminState.jobs.filter(function (j) {
        return (j.kind === "gog_library_refresh" || j.kind === "gog_check")
               && (j.state === "running" || j.state === "queued" || j.state === "retry_wait")
    }) : []
    readonly property var runningCheck: {
        for (var i = 0; i < activeChecks.length; ++i) {
            if (activeChecks[i].state === "running") return activeChecks[i]
        }
        return activeChecks.length > 0 ? activeChecks[0] : null
    }
    readonly property int errorGames: visible ? AdminState.goggames.filter(function (g) { return g.state === "failed" }).length : 0
    readonly property var planRows: visible ? AdminState.goggames.map(function (g) {
        var st = String(g.state || "")
        // Komplet danych w magazynie też wymaga wykonania planu: dopiero ono udostępnia grę klientom (8-49).
        var allOnDisk = g.downloadRaw === 0 && (st === "update_available" || st === "not_ingested")
        var planText = st === "ingested" ? "aktualna"
                       : allOnDisk ? "pliki już są, do udostępnienia"
                       : st === "update_available" ? "jest nowa wersja"
                       : st === "ingesting" ? "aktualizacja w toku"
                       : st === "queued" ? "w kolejce"
                       : st === "failed" ? String(g.stateText || "błąd")
                       : st === "excluded" ? "usunięta z serwera"
                       : "jeszcze niepobrana"
        var canDownload = st === "update_available" || st === "failed" || st === "not_ingested"
        var dlText = g.downloadBytes && g.downloadBytes !== "—" ? String(g.downloadBytes)
                     : st === "ingested" ? "0 B"
                     : canDownload ? String(g.size || "—") : "—"
        var reusedText = g.reusedBytes && g.reusedBytes !== "—" ? String(g.reusedBytes)
                         : st === "ingested" ? String(g.size || "—") : "—"
        return {
            productId: String(g.productId || ""),
            title: String(g.title || "(bez tytułu)"),
            state: st,
            planState: planText,
            build: String(g.build || "—"),
            toDownload: dlText,
            reused: reusedText,
            size: String(g.size || "—"),
            // Liczby do sortowania kolumn rozmiarów (tekst „1.2 GB” sortowałby się alfabetycznie).
            toDownloadRaw: st === "ingested" ? 0 : canDownload ? Number(g.downloadRaw >= 0 ? g.downloadRaw : g.sizeRaw) : -1,
            reusedRaw: Number(g.reusedRaw >= 0 ? g.reusedRaw : (st === "ingested" ? g.sizeRaw : -1)),
            sizeRaw: Number(g.sizeRaw),
            downloaded: g.downloaded === true,
            canDownload: canDownload
        }
    }) : []
    readonly property var words: fold(query).split(/\s+/).filter(function (w) { return w.length > 0 })
    readonly property var filteredRows: planRows.filter(function (r) {
        var t = words.length > 0 ? fold(r.title) : ""
        if (!words.every(function (w) { return t.indexOf(w) >= 0 })) return false
        if (filter === "update") return r.state === "update_available"
        if (filter === "download") return r.state === "not_ingested"
        if (filter === "failed") return r.state === "failed"
        if (filter === "uptodate") return r.state === "ingested"
        return true
    })
    readonly property var actionableRows: filteredRows.filter(function (r) { return r.canDownload })
    readonly property real actionableBytes: actionableRows.reduce(function (s, r) { return s + Math.max(0, r.toDownloadRaw) }, 0)

    Column {
        id: topBar
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        spacing: 10

        Text {
            objectName: "updatesHeading"
            text: "Gry: " + page.planRows.length
                  + "  ·  Do pobrania: " + page.actionableRows.length
                  + "  ·  Błędy: " + page.errorGames
                  + "  ·  Następne sprawdzenie: " + (page.gog.nextCheck ? page.gog.nextCheck : "—")
            color: Theme.textMuted
            font.family: Theme.bodyFont
            font.pixelSize: 14
            elide: Text.ElideRight
            width: parent.width
            textFormat: Text.PlainText
        }

        Text {
            visible: page.activeChecks.length > 0
            text: page.runningCheck
                  ? "Sprawdzanie w toku (" + page.activeChecks.length + " w kolejce): "
                    + (page.runningCheck.what || "")
                    + (page.runningCheck.progressText && page.runningCheck.progressText !== "—"
                       ? "  ·  " + page.runningCheck.progressText : "")
                  : ""
            color: Theme.accentPixel
            font.family: Theme.bodyFont
            font.pixelSize: 14
            elide: Text.ElideRight
            width: parent.width
            textFormat: Text.PlainText
        }

        Rectangle {
            visible: page.activeChecks.length > 0
            width: parent.width
            height: 6
            radius: 3
            color: Theme.surface
            Rectangle {
                height: parent.height
                radius: 3
                color: Theme.progress
                width: {
                    if (!page.runningCheck) return 0
                    var f = Number(page.runningCheck.fraction)
                    if (f > 0 && f <= 1) return parent.width * f
                    var total = page.planRows.length
                    if (total > 0 && page.activeChecks.length <= total)
                        return parent.width * Math.max(0.02, (total - page.activeChecks.length) / total)
                    return parent.width * 0.05
                }
            }
        }

        Rectangle {
            width: Math.min(parent.width, 420); height: 40; radius: 6; color: Theme.surface
            border.color: search.activeFocus ? Theme.focusRing : Theme.surfaceRaised; border.width: 2
            TextInput {
                id: search
                objectName: "gameSearch"
                anchors.fill: parent; anchors.margins: 10
                verticalAlignment: TextInput.AlignVCenter
                clip: true
                color: Theme.text; font.family: Theme.bodyFont; font.pixelSize: 15
                activeFocusOnTab: true
                Accessible.name: "Szukaj tytułu"
                onTextChanged: { page.query = text; planTable.resetScroll() }
                Keys.onDownPressed: planTable.forceActiveFocus()
                Keys.onReturnPressed: planTable.forceActiveFocus()
                Keys.onEscapePressed: if (text !== "") text = ""; else page.leave()
                Text { visible: parent.text.length === 0; text: "Szukaj tytułu…"; color: Theme.textMuted; font: parent.font }
            }
        }

        ButtonRow {
            id: filtersRow
            spacing: 8
            ActionButton {
                objectName: "updatesFilterAll"
                text: "WSZYSTKIE (" + page.planRows.length + ")"
                size: 13
                primary: page.filter === "all"
                onActivated: { page.filter = "all"; planTable.resetScroll() }
            }
            ActionButton {
                objectName: "updatesFilterUpdate"
                text: "NOWE WERSJE"
                size: 13
                primary: page.filter === "update"
                onActivated: { page.filter = "update"; planTable.resetScroll() }
            }
            ActionButton {
                objectName: "updatesFilterDownload"
                text: "JESZCZE NIEPOBRANE"
                size: 13
                primary: page.filter === "download"
                onActivated: { page.filter = "download"; planTable.resetScroll() }
            }
            ActionButton {
                objectName: "updatesFilterFailed"
                text: "BŁĘDY"
                size: 13
                primary: page.filter === "failed"
                onActivated: { page.filter = "failed"; planTable.resetScroll() }
            }
            ActionButton {
                objectName: "updatesFilterUptodate"
                text: "AKTUALNE"
                size: 13
                primary: page.filter === "uptodate"
                onActivated: { page.filter = "uptodate"; planTable.resetScroll() }
            }
        }
    }

    DataTable {
        id: planTable
        objectName: "table_updates"
        focus: true
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: topBar.bottom
        anchors.topMargin: 12
        anchors.bottom: footerBar.top
        anchors.bottomMargin: 12
        rows: page.filteredRows
        columns: [
            {key: "title", label: "Gra", width: 180},
            {key: "planState", label: "Stan", width: 158},
            {key: "build", label: "Wersja", width: 100},
            {key: "toDownload", label: "Do pobrania", width: 126, sortBy: "toDownloadRaw"},
            {key: "reused", label: "Na dysku", width: 94, sortBy: "reusedRaw"},
            {key: "size", label: "Rozmiar", width: 84, sortBy: "sizeRaw"},
            {key: "productId", label: "Numer", width: 90}
        ]
        actionsOnCurrentRow: true
        emptyText: page.query.trim() !== "" ? "Brak gier o takim tytule."
                   : page.planRows.length === 0 ? "Brak gier GOG. Zaloguj konto w zakładce „Konto” i użyj SPRAWDŹ NOWE WERSJE."
                   : "Brak gier w tym widoku."
        actions: function (row) {
            var a = []
            var busy = row.state === "queued" || row.state === "ingesting"
            if (!busy && (row.canDownload || !row.downloaded))
                a.push({label: row.state === "update_available" ? "POBIERZ NOWĄ WERSJĘ" : "POBIERZ GRĘ", primary: true,
                        run: function () { AdminState.gogGameAction(row.productId, "download") }})
            if (row.downloaded && !busy) {
                a.push({label: "SPRAWDŹ I NAPRAW PLIKI", primary: false, run: function () { AdminState.gogGameAction(row.productId, "repair") }})
                a.push({label: "USUŃ Z SERWERA", danger: true, run: function () {
                    Window.window.ask({title: "Usunąć z serwera grę " + row.title + "?", button: "USUŃ Z SERWERA",
                        note: "Gracze nie pobiorą tej gry, a serwer nie pobierze jej sam. Zostaje na koncie GOG i można ją pobrać ponownie.",
                        run: function () { AdminState.gogGameAction(row.productId, "delete") }})
                }})
            }
            return a
        }
        Keys.onPressed: (event) => {
            if (Input.action(event) === "back" || (event.key === Qt.Key_Left && currentAction === 0)) {
                page.leave()
                event.accepted = true
            } else if (Input.action(event) === "up" && currentRow === 0) {
                search.forceActiveFocus()
                event.accepted = true
            }
        }
    }

    Column {
        id: footerBar
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        spacing: 8

        Text {
            objectName: "updatesAuto"
            text: "Sprawdzanie niczego nie pobiera. Serwer sam pobiera: " + AdminState.autoDownloadText(page.autoDownload)
                  + ". Zmienisz to w zakładce „Konto”."
            color: Theme.textMuted
            font.family: Theme.bodyFont
            font.pixelSize: 13
            wrapMode: Text.WordWrap
            width: parent.width
            textFormat: Text.PlainText
        }

        ButtonRow {
            spacing: 10
            // 5d-1, jak GogGui: synchronizacja liczy plan (buildy, manifesty, rozmiary), POBIERZ go wykonuje.
            ActionButton {
                objectName: "updatesCheckAll"
                text: "SPRAWDŹ NOWE WERSJE"
                size: 13
                primary: page.actionableRows.length === 0
                onActivated: AdminState.gogSync("gog_library_refresh")
            }
            ActionButton {
                objectName: "updatesDownloadAll"
                text: "POBIERZ WIDOCZNE GRY (" + page.actionableRows.length + ", " + AdminState.sizeText(page.actionableBytes) + ")"
                visible: page.actionableRows.length > 0
                size: 13
                onActivated: {
                    // Kolejka w kolejności widocznej w tabeli (sortowanie nagłówkiem).
                    var ids = planTable.shown.filter(function (r) { return r.canDownload })
                                             .map(function (r) { return r.productId })
                    if (ids.length === 0) return
                    Window.window.ask({title: "Pobrać gry: " + ids.length + "?", button: "POBIERZ", safe: true,
                        note: "Do pobrania: " + AdminState.sizeText(page.actionableBytes) + ". Gry trafią na dysk serwera, a postęp zobaczysz na dole okna.",
                        run: function () { AdminState.gogDownloadBatch(ids) }})
                }
            }
            ActionButton {
                objectName: "updatesCancelChecks"
                text: "PRZERWIJ SPRAWDZANIE"
                size: 13
                visible: page.activeChecks.length > 0
                danger: true
                onActivated: AdminState.cancelGogChecks()
            }
        }
    }
}
