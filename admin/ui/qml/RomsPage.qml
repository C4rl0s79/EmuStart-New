import QtQuick
import QtQuick.Dialogs
import EmuStart
import EsAdmin

// Zakładka „ROM-y” (6b-8a): podsumowanie systemów ROM, postęp `rom_index`, uruchamianie skanowania
// i przejście do zarządzania katalogami ROM-ów.
Item {
    id: root
    signal openLibraryRequested()
    signal exitLeft()

    property string query: ""

    readonly property var romRoots: AdminState.roots.filter(function (r) {
        return r.kind === "roms"
    })
    readonly property int totalFiles: AdminState.romSystems.reduce(function (s, x) {
        return s + Number(x.files || 0)
    }, 0)
    readonly property int totalVariants: AdminState.romSystems.reduce(function (s, x) {
        return s + Number(x.variants || 0)
    }, 0)
    readonly property real totalBytes: AdminState.romSystems.reduce(function (s, x) {
        return s + Number(x.bytes || 0)
    }, 0)

    readonly property var activeScan: {
        var list = AdminState.jobs
        for (var i = 0; i < list.length; ++i) {
            var j = list[i]
            if (j.kind === "rom_index" && (j.state === "running" || j.state === "queued"))
                return j
        }
        return null
    }
    readonly property bool scanning: activeScan !== null

    function fold(t) {
        return String(t).toLowerCase().replace(/ł/g, "l").normalize("NFD").replace(/[\u0300-\u036f]/g, "")
    }

    readonly property var filteredSystems: {
        var q = fold(query.trim())
        if (q === "") return AdminState.romSystems
        var words = q.split(/\s+/).filter(function (w) { return w.length > 0 })
        return AdminState.romSystems.filter(function (s) {
            var hay = fold(s.systemName + " " + s.systemId + " " + s.rootPath)
            return words.every(function (w) { return hay.indexOf(w) >= 0 })
        })
    }

    function forceFocus() {
        table.forceActiveFocus()
    }

    Column {
        id: topBar
        width: parent.width
        spacing: 10

        Text {
            width: parent.width
            text: "KATALOGI ROM: " + root.romRoots.length
                  + "  ·  Systemy: " + AdminState.romSystems.length
                  + "  ·  Plików: " + root.totalFiles
                  + (root.totalVariants > 0 ? "  ·  Wariantów: " + root.totalVariants : "")
                  + "  ·  Rozmiar: " + AdminState.sizeText(root.totalBytes)
            color: Theme.textMuted
            font.family: Theme.bodyFont
            font.pixelSize: 13
            elide: Text.ElideRight
            textFormat: Text.PlainText
        }

        Column {
            width: parent.width
            spacing: 4
            visible: root.scanning

            Text {
                width: parent.width
                text: {
                    var j = root.activeScan
                    if (!j) return ""
                    var p = j.progressText ? " — " + j.progressText : ""
                    return "Skanowanie ROM-ów w toku" + p
                }
                color: Theme.primary
                font.family: Theme.bodyFont
                font.pixelSize: 13
                elide: Text.ElideRight
                textFormat: Text.PlainText
            }

            Rectangle {
                width: parent.width
                height: 6
                radius: 3
                color: Theme.surfaceRaised
                Rectangle {
                    height: parent.height
                    radius: 3
                    color: Theme.primary
                    width: {
                        var j = root.activeScan
                        if (!j || !j.total || j.total <= 0) return parent.width * 0.25
                        return parent.width * Math.min(1, Math.max(0.02, Number(j.done) / Number(j.total)))
                    }
                }
            }
        }

        ButtonRow {
            spacing: 12
            width: parent.width

            ActionButton {
                objectName: "scanAllRomsBtn"
                text: root.scanning ? "SKANOWANIE W TOKU…" : "SKANUJ WSZYSTKIE ROM-Y"
                primary: true
                enabled: root.romRoots.length > 0 && !root.scanning
                onActivated: AdminState.startJob("rom_index", "")
            }

            ActionButton {
                objectName: "loadDatBtn"
                text: "WCZYTAJ DAT…"
                onActivated: datDialog.open()
            }

            ActionButton {
                objectName: "manageRomRootsBtn"
                text: "KATALOGI ROM-ÓW (" + root.romRoots.length + ")"
                onActivated: root.openLibraryRequested()
            }

            Rectangle {
                width: Math.min(340, Math.max(180, parent.width - 460))
                height: 36
                radius: 6
                color: Theme.surfaceRaised
                border.width: searchInput.activeFocus ? 2 : 1
                border.color: searchInput.activeFocus ? Theme.primary : Theme.textMuted

                TextInput {
                    id: searchInput
                    objectName: "romSearchInput"
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    anchors.rightMargin: 10
                    verticalAlignment: Text.AlignVCenter
                    color: Theme.text
                    font.family: Theme.bodyFont
                    font.pixelSize: 14
                    clip: true
                    onTextChanged: root.query = text
                    Text {
                        anchors.fill: parent
                        verticalAlignment: Text.AlignVCenter
                        text: "Filtruj systemy ROM…"
                        color: Theme.textMuted
                        font: parent.font
                        visible: parent.text === ""
                    }
                }
            }
        }
    }

    DataTable {
        id: table
        objectName: "table_roms"
        anchors.top: topBar.bottom
        anchors.topMargin: 12
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        rows: root.filteredSystems
        columns: [
            {key: "systemName", label: "System", width: 220},
            {key: "rootPath", label: "Katalog źródłowy", width: 320},
            {key: "files", label: "Plików", width: 90},
            {key: "variants", label: "Wariantów", width: 95},
            {key: "size", label: "Rozmiar", width: 100}
        ]
        actions: function (row) {
            return [{
                label: "SKANUJ",
                primary: true,
                run: function () { AdminState.startJob("rom_index", String(row.rootId)) }
            }]
        }
        emptyText: root.romRoots.length === 0
                   ? "Brak katalogów ROM-ów. Kliknij „KATALOGI ROM-ÓW”, aby dodać folder z ROM-ami."
                   : (root.query.trim() !== ""
                      ? "Brak systemów pasujących do filtra."
                      : "Brak zindeksowanych plików ROM. Kliknij „SKANUJ WSZYSTKIE ROM-Y”.")
    }

    FolderDialog {
        id: datDialog
        title: "Wybierz folder z plikami DAT (No-Intro / Redump / MAME XML)"
        onAccepted: {
            var p = selectedFolder.toString().replace(/^file:\/\/\//, "").replace(/\//g, "\\")
            if (p.length > 0) AdminState.startJob("dat_load", p)
        }
    }
}
