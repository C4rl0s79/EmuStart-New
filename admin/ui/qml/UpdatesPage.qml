import QtQuick
import EmuStart

// Zakładka Aktualizacje w układzie PLAN AKTUALIZACJI ARCHIWUM (GogGui): wyraźnie oddziela sprawdzanie buildów
// od uruchamiania pobierania/aktualizacji, z przesunięciem okresowego harmonogramu przy ręcznym sprawdzeniu.
FocusScope {
    id: page

    signal leave()

    // Filtry: all | update | download | failed | uptodate
    property string filter: "all"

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
                       : allOnDisk ? "do udostępnienia (0 B)"
                       : st === "update_available" ? "plan aktualizacji gotowy"
                       : st === "ingesting" ? "aktualizacja w toku"
                       : st === "queued" ? "w kolejce"
                       : st === "failed" ? String(g.stateText || "błąd")
                       : st === "excluded" ? "pominięta"
                       : "nowa archiwizacja"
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
    readonly property var filteredRows: planRows.filter(function (r) {
        if (filter === "update") return r.state === "update_available"
        if (filter === "download") return r.state === "not_ingested"
        if (filter === "failed") return r.state === "failed"
        if (filter === "uptodate") return r.state === "ingested"
        return true
    })
    readonly property var actionableRows: filteredRows.filter(function (r) { return r.canDownload })

    Column {
        id: topBar
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        spacing: 10

        Text {
            objectName: "updatesHeading"
            text: "PLAN AKTUALIZACJI ARCHIWUM  ·  Sprawdzono: " + page.planRows.length
                  + "  ·  Do aktualizacji / pobrania: " + page.actionableRows.length
                  + "  ·  Błędy: " + page.errorGames
                  + "  ·  Następne okresowe sprawdzanie: " + (page.gog.nextCheck ? page.gog.nextCheck : "—")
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
                text: "TYLKO Z AKTUALIZACJĄ"
                size: 13
                primary: page.filter === "update"
                onActivated: { page.filter = "update"; planTable.resetScroll() }
            }
            ActionButton {
                objectName: "updatesFilterDownload"
                text: "NOWE DO POBRANIA"
                size: 13
                primary: page.filter === "download"
                onActivated: { page.filter = "download"; planTable.resetScroll() }
            }
            ActionButton {
                objectName: "updatesFilterFailed"
                text: "TYLKO BŁĘDY"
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
            {key: "title", label: "Gra", width: 260},
            {key: "planState", label: "Stan", width: 210},
            {key: "build", label: "Build", width: 160},
            {key: "toDownload", label: "Do pobrania", width: 130, sortBy: "toDownloadRaw"},
            {key: "reused", label: "Ponownie użyte", width: 165, sortBy: "reusedRaw"},
            {key: "size", label: "Rozmiar", width: 100, sortBy: "sizeRaw"}
        ]
        actionsOnCurrentRow: true
        emptyText: "Brak pozycji w tym widoku. Użyj SPRAWDŹ AKTUALIZACJE, aby zbudować plan aktualizacji."
        actions: function (row) {
            var a = []
            if (row.canDownload) {
                a.push({label: row.state === "update_available" ? "AKTUALIZUJ" : "POBIERZ", primary: true,
                        run: function () { AdminState.gogGameAction(row.productId, "download") }})
            }
            return a
        }
        Keys.onPressed: (event) => {
            if (Input.action(event) === "back" || (event.key === Qt.Key_Left && currentAction === 0)) {
                page.leave()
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
            text: page.autoDownload > 0
                  ? "Ręczne sprawdzanie nie uruchamia pobierania; okresowe sprawdzanie w tle ma włączone auto-pobieranie (tryb " + page.autoDownload + ")."
                  : "Sprawdzanie nie pobiera plików gier i nie uruchamia pobierania. Ręczne sprawdzenie przesuwa kolejne okresowe sprawdzenie o ustawiony interwał."
            color: page.autoDownload > 0 ? Theme.accentPixel : Theme.textMuted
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
                text: "SPRAWDŹ AKTUALIZACJE"
                size: 13
                onActivated: AdminState.gogSync("gog_library_refresh")
            }
            ActionButton {
                objectName: "updatesDownloadAll"
                text: "POBIERZ (" + page.actionableRows.length + ")"
                size: 13
                primary: page.actionableRows.length > 0
                onActivated: {
                    // Kolejka w kolejności widocznej w tabeli (sortowanie nagłówkiem).
                    var ids = planTable.shown.filter(function (r) { return r.canDownload })
                                             .map(function (r) { return r.productId })
                    if (ids.length > 0) AdminState.gogDownloadBatch(ids)
                }
            }
            ActionButton {
                objectName: "updatesCancelChecks"
                text: "PRZERWIJ SPRAWDZANIE"
                size: 13
                visible: page.activeChecks.length > 0
                onActivated: AdminState.cancelGogChecks()
            }
            ActionButton {
                objectName: "updatesDisableAutoDownload"
                // 5d-3: przełącznik (wcześniej znikał po kliknięciu); „wyłączone” zatrzymuje też gry „zawsze”.
                text: page.autoDownload > 0 ? "WYŁĄCZ AUTO-POBIERANIE" : "WŁĄCZ AUTO-POBIERANIE"
                size: 13
                onActivated: AdminState.setAutoDownload(page.autoDownload > 0 ? 0 : 2)
            }
        }
    }
}
