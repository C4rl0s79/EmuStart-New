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
    readonly property var activeChecks: AdminState.jobs.filter(function (j) {
        return j.kind === "gog_check" && (j.state === "running" || j.state === "queued" || j.state === "retry_wait")
    })
    readonly property var runningCheck: activeChecks.length > 0 ? activeChecks[0] : null
    readonly property int errorGames: AdminState.goggames.filter(function (g) { return g.state === "failed" }).length
    readonly property var planRows: AdminState.goggames.map(function (g) {
        var st = String(g.state || "")
        var planText = st === "ingested" ? "aktualna"
                       : st === "update_available" ? "plan aktualizacji gotowy"
                       : st === "ingesting" ? "aktualizacja w toku"
                       : st === "queued" ? "w kolejce"
                       : st === "failed" ? ("błąd" + (g.errorText ? ": " + g.errorText : ""))
                       : st === "excluded" ? "pominięta"
                       : "nowa archiwizacja"
        var canDownload = st === "update_available" || st === "failed" || st === "none" || st === ""
        var dlText = st === "ingested" ? "0 B"
                     : (st === "update_available" || st === "none" || st === "" || st === "failed")
                       ? String(g.size || "—") : "—"
        var reusedText = st === "ingested" ? String(g.size || "—") : "—"
        return {
            productId: String(g.productId || ""),
            title: String(g.title || "(bez tytułu)"),
            state: st,
            planState: planText,
            build: String(g.build || "—"),
            toDownload: dlText,
            reused: reusedText,
            size: String(g.size || "—"),
            downloaded: g.downloaded === true,
            canDownload: canDownload
        }
    })
    readonly property var filteredRows: planRows.filter(function (r) {
        if (filter === "update") return r.state === "update_available"
        if (filter === "download") return r.canDownload && r.state !== "update_available" && r.state !== "failed"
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
                  ? "Sprawdzanie w toku (" + page.activeChecks.length + " w kolejce): " + (page.runningCheck.what || "")
                  : ""
            color: Theme.primary
            font.family: Theme.bodyFont
            font.pixelSize: 14
            elide: Text.ElideRight
            width: parent.width
            textFormat: Text.PlainText
        }

        ButtonRow {
            id: filtersRow
            spacing: 8
            ActionButton {
                objectName: "updatesFilterAll"
                text: "WSZYSTKIE (" + page.planRows.length + ")"
                size: 13
                primary: page.filter === "all"
                onActivated: { page.filter = "all"; planTable.currentRow = 0 }
            }
            ActionButton {
                objectName: "updatesFilterUpdate"
                text: "TYLKO Z AKTUALIZACJĄ"
                size: 13
                primary: page.filter === "update"
                onActivated: { page.filter = "update"; planTable.currentRow = 0 }
            }
            ActionButton {
                objectName: "updatesFilterDownload"
                text: "NOWE DO POBRANIA"
                size: 13
                primary: page.filter === "download"
                onActivated: { page.filter = "download"; planTable.currentRow = 0 }
            }
            ActionButton {
                objectName: "updatesFilterFailed"
                text: "TYLKO BŁĘDY"
                size: 13
                primary: page.filter === "failed"
                onActivated: { page.filter = "failed"; planTable.currentRow = 0 }
            }
            ActionButton {
                objectName: "updatesFilterUptodate"
                text: "AKTUALNE"
                size: 13
                primary: page.filter === "uptodate"
                onActivated: { page.filter = "uptodate"; planTable.currentRow = 0 }
            }
        }
    }

    DataTable {
        id: planTable
        objectName: "table_updates"
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: topBar.bottom
        anchors.topMargin: 12
        anchors.bottom: footerBar.top
        anchors.bottomMargin: 12
        rows: page.filteredRows
        columns: [
            {key: "title", label: "Gra", width: 280},
            {key: "planState", label: "Stan", width: 220},
            {key: "build", label: "Build", width: 140},
            {key: "toDownload", label: "Do pobrania", width: 110},
            {key: "reused", label: "Ponownie użyte", width: 125},
            {key: "size", label: "Rozmiar", width: 100}
        ]
        actionsOnCurrentRow: true
        emptyText: "Brak pozycji w tym widoku. Użyj SPRAWDŹ WSZYSTKIE GRY, aby zbudować plan aktualizacji."
        actions: function (row) {
            var a = [{label: "SPRAWDŹ", primary: false,
                      run: function () { AdminState.gogGameAction(row.productId, "check") }}]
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
            text: "Sprawdzanie nie pobiera plików gier i nie uruchamia pobierania. Ręczne sprawdzenie przesuwa kolejne okresowe sprawdzenie o ustawiony interwał."
            color: Theme.textMuted
            font.family: Theme.bodyFont
            font.pixelSize: 13
            wrapMode: Text.WordWrap
            width: parent.width
            textFormat: Text.PlainText
        }

        ButtonRow {
            spacing: 10
            ActionButton {
                objectName: "updatesRunPlan"
                text: "WYKONAJ PLAN (" + page.actionableRows.length + ")"
                size: 13
                primary: page.actionableRows.length > 0
                onActivated: {
                    for (var i = 0; i < page.actionableRows.length; ++i) {
                        AdminState.gogGameAction(page.actionableRows[i].productId, "download")
                    }
                }
            }
            ActionButton {
                objectName: "updatesCheckAll"
                text: "SPRAWDŹ WSZYSTKIE GRY"
                size: 13
                onActivated: AdminState.gogSync("gog_check")
            }
            ActionButton {
                objectName: "updatesCancelChecks"
                text: "PRZERWIJ SPRAWDZANIE"
                size: 13
                visible: page.activeChecks.length > 0
                onActivated: AdminState.cancelGogChecks()
            }
        }
    }
}
