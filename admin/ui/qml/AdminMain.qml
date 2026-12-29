import QtQuick
import QtQuick.Dialogs
import EmuStart

// Okno es-admin (decyzja 2026-12-02): panel boczny z sekcjami, tabela sekcji z akcjami, pasek stanu z postępem
// zadań na żywo. Tylko pulpit: mysz i klawiatura (Tab między panelem a tabelą, strzałki w obrębie).
Window {
    id: root

    width: 1280
    height: 760
    visible: true
    title: "EmuStart — panel serwera"
    color: Theme.background

    property int section: 0
    // Otwarta sekcja odświeża się sama (AdminState.showSection), bez przycisku „Odśwież”.
    onSectionChanged: AdminState.showSection(sections[section].key)
    Component.onCompleted: AdminState.showSection(sections[section].key)
    readonly property var sections: [
        {key: "requests", label: "Zgłoszenia"}, {key: "users", label: "Konta"}, {key: "codes", label: "Kody"},
        {key: "web", label: "Strona"},
        {key: "devices", label: "Urządzenia"}, {key: "jobs", label: "Zadania"}, {key: "settings", label: "Ustawienia"},
        {key: "roots", label: "Biblioteka"}, {key: "gog", label: "GOG"}, {key: "goggames", label: "Gry GOG"},
        {key: "gogextras", label: "Extras GOG"}, {key: "updates", label: "Aktualizacje"},
        {key: "platforms", label: "Platformy"},
        {key: "emulators", label: "Emulatory"}, {key: "bios", label: "BIOS-y"}, {key: "igdb", label: "Serie z IGDB"},
        {key: "backup", label: "Kopie"}]
    property var confirmRoot: -1  // USUŃ korzeń: drugie naciśnięcie potwierdza
    property string confirmGame: ""  // USUŃ Z MAGAZYNU grę GOG: drugie naciśnięcie potwierdza
    property real confirmEmulator: 0  // cofnięcie emulatora: drugie naciśnięcie potwierdza
    property string platformId: ""  // platforma, której domyślny emulator się wybiera
    property bool showAllJobs: false
    property bool confirmCancelQueue: false
    property bool confirmServerRestart: false
    property bool confirmUpdate: false

    function count(key) {
        if (key === "gog" || key === "igdb") return 0
        if (key === "updates") return AdminState.goggames.length
        return rowsFor(key).length
    }

    // Wyszukiwanie gier po tytule: bez wielkości liter i polskich znaków; każde słowo w dowolnym miejscu tytułu.
    property string gameQuery: ""
    function fold(t) {
        return t.toLowerCase().replace(/ł/g, "l").normalize("NFD").replace(/[\u0300-\u036f]/g, "")
    }
    // Extras GOG (5c-12): szybki filtr „tylko czekające na decyzję”, domyślnie włączony, gdy coś czeka.
    property bool onlyPending: true
    readonly property var pendingExtras: AdminState.gogextras.filter(function (x) { return x.pending })
    readonly property real pendingBytes: pendingExtras.reduce(function (s, x) { return s + Number(x.bytes) }, 0)
    function rowsFor(key) {
        if (key === "gog" || key === "updates") return []
        if (key === "igdb") return AdminState.jobs.filter(function (j) { return j.kind === "description_resolve" })
        if (key === "jobs") {
            if (showAllJobs) return AdminState.jobs
            return AdminState.jobs.filter(function (j) {
                return j.state !== "cancelled" && j.state !== "completed"
            })
        }
        if (key === "gogextras") return onlyPending && pendingExtras.length > 0 ? pendingExtras : AdminState.gogextras
        if (key !== "goggames" || gameQuery.trim() === "") return AdminState[key]
        var words = fold(gameQuery).split(/\s+/).filter(function (w) { return w.length > 0 })
        return AdminState.goggames.filter(function (g) {
            var t = fold(String(g.title))
            return words.every(function (w) { return t.indexOf(w) >= 0 })
        })
    }
    function page(i) {
        var k = root.sections[i].key
        return k === "gog" ? gogPage : k === "updates" ? updatesPage : pages.itemAt(i)
    }

    Rectangle {
        id: side
        width: 240
        anchors.top: parent.top
        anchors.bottom: work.top
        color: Theme.surface

        Text {
            id: logo
            x: 20; y: 18
            text: "ES ADMIN"
            color: Theme.primary
            font.family: Theme.displayFont
            font.pixelSize: 26
        }

        Item {  // na każdej stronie: czeka nowa wersja serwera
            id: updateNote
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: AdminState.update.available ? 60 : 0
            visible: height > 0
            ActionButton {
                objectName: "updateNote"
                anchors.centerIn: parent
                text: "NOWA WERSJA " + (AdminState.update.available || "")
                primary: true
                size: 13
                onActivated: root.section = root.sections.findIndex(s => s.key === "settings")
            }
        }

        ListView {
            id: nav
            objectName: "nav"
            clip: true  // przewinięte pozycje nie wchodzą pod logo
            anchors.top: logo.bottom
            anchors.topMargin: 20
            anchors.bottom: updateNote.top
            width: parent.width
            model: root.sections
            currentIndex: root.section
            focus: true
            activeFocusOnTab: true
            boundsBehavior: Flickable.StopAtBounds
            highlightFollowsCurrentItem: false
            onCurrentIndexChanged: navWheel.follow()
            SmoothWheel { id: navWheel; target: nav }
            delegate: Rectangle {
                required property var modelData
                required property int index
                width: ListView.view.width
                height: 44
                color: index === root.section ? Theme.surfaceRaised : "transparent"
                border.color: index === root.section && nav.activeFocus ? Theme.focusRing : "transparent"
                border.width: 2
                Text {
                    textFormat: Text.PlainText
                    anchors.verticalCenter: parent.verticalCenter
                    x: 20
                    text: modelData.label
                    color: Theme.text
                    font.family: Theme.bodyFont
                    font.pixelSize: 17
                }
                Rectangle {
                    // licznik oczekujących zgłoszeń: liczba, nie sam kolor (brand-guidelines §2)
                    visible: modelData.key === "requests" && AdminState.requests.length > 0
                    objectName: "requestsBadge"
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.right: parent.right
                    anchors.rightMargin: 16
                    width: badge.implicitWidth + 16
                    height: 24
                    radius: 12
                    color: Theme.primary
                    Text {
                        textFormat: Text.PlainText
                        id: badge
                        anchors.centerIn: parent
                        text: AdminState.requests.length
                        color: Theme.primaryInk
                        font.family: Theme.bodyFont
                        font.bold: true
                        font.pixelSize: 14
                    }
                }
                MouseArea { anchors.fill: parent; onClicked: { root.section = index; nav.forceActiveFocus() } }
            }
            Keys.onPressed: (event) => {
                switch (Input.action(event)) {
                case "up": root.section = Math.max(0, root.section - 1); break
                case "down": root.section = Math.min(root.sections.length - 1, root.section + 1); break
                case "right": case "accept": root.page(root.section).forceActiveFocus(); break
                default: return
                }
                event.accepted = true
            }
        }
    }

    Item {
        id: content
        anchors.left: side.right
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: work.top
        anchors.margins: 24

        Text {
            textFormat: Text.PlainText
            id: heading
            text: root.sections[root.section].label.toUpperCase()
                  + (root.sections[root.section].key === "goggames" && root.gameQuery.trim() !== ""
                     ? "  (" + root.rowsFor("goggames").length + " z " + root.count("goggames") + ")"
                     : root.count(root.sections[root.section].key) > 0 ? "  (" + root.count(root.sections[root.section].key) + ")" : "")
            color: Theme.text
            font.family: Theme.displayFont
            font.pixelSize: 24
        }

        ButtonRow {
            id: jobsBar
            objectName: "jobsBar"
            visible: root.sections[root.section].key === "jobs"
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: heading.bottom
            anchors.topMargin: 12
            height: visible ? implicitHeight : 0
            spacing: 8

            ActionButton {
                objectName: "jobsToggleHistory"
                text: root.showAllJobs ? "TYLKO AKTYWNE" : "POKAŻ ANULOWANE / ZAKOŃCZONE"
                size: 13
                onActivated: root.showAllJobs = !root.showAllJobs
            }
            ActionButton {
                objectName: "jobsPurgeFinished"
                text: "WYCZYŚĆ ZAKOŃCZONE I ANULOWANE"
                size: 13
                onActivated: { root.confirmCancelQueue = false; AdminState.purgeJobs(false) }
            }
            ActionButton {
                objectName: "jobsCancelQueue"
                text: root.confirmCancelQueue ? "POTWIERDŹ ANULOWANIE KOLEJKI" : "ANULUJ KOLEJKĘ"
                size: 13
                onActivated: {
                    if (root.confirmCancelQueue) { AdminState.purgeJobs(true); root.confirmCancelQueue = false }
                    else root.confirmCancelQueue = true
                }
            }
            ActionButton {
                id: tools
                objectName: "jobsRunGc"
                text: "URUCHOM GC"; primary: false; size: 13
                onActivated: AdminState.startGc()
            }
        }

        Column {
            id: emulatorsBar
            visible: root.sections[root.section].key === "emulators"
            anchors.top: heading.bottom
            anchors.topMargin: 16
            width: parent.width
            height: visible ? implicitHeight : 0
            spacing: 10
            ActionButton {
                objectName: "emulatorsCheck"
                text: "SPRAWDŹ TERAZ"; size: 13
                onActivated: AdminState.checkEmulators()
            }
            // Pełny opis zaznaczonej pozycji: w tabeli zasłaniają go przyciski, a to on mówi, na co się zgadzasz.
            Text {
                objectName: "emulatorNote"
                readonly property var table: emulatorsBar.visible ? pages.itemAt(root.section) : null
                readonly property var row: table && table.currentRow >= 0 ? table.rows[table.currentRow] : undefined
                width: parent.width
                wrapMode: Text.Wrap
                text: row ? row.title + " " + row.version + " — " + row.note : ""
                color: Theme.text; font.family: Theme.bodyFont; font.pixelSize: 15
                textFormat: Text.PlainText
            }
        }

        // Platformy (8-31): wybór domyślnego emulatora dla wiersza, na którym naciśnięto EMULATOR.
        Column {
            id: platformsBar
            objectName: "platformsBar"
            readonly property var row: AdminState.platforms.find(function (p) { return p.id === root.platformId })
            visible: root.sections[root.section].key === "platforms"
            anchors.top: heading.bottom
            anchors.topMargin: 16
            width: parent.width
            height: visible ? implicitHeight : 0
            spacing: 10
            Text {
                objectName: "platformNote"
                width: parent.width
                wrapMode: Text.Wrap
                text: platformsBar.row ? platformsBar.row.title + ": wybierz domyślny emulator. Gracz z własnym wyborem zostaje przy swoim."
                                       : "Domyślny emulator platformy i skan samych jej ROM-ów. Emulator, którego serwer jeszcze nie ma, pobierze się sam."
                color: Theme.text; font.family: Theme.bodyFont; font.pixelSize: 15
                textFormat: Text.PlainText
            }
            Flow {
                visible: platformsBar.row !== undefined
                width: parent.width
                spacing: 8
                Repeater {
                    model: platformsBar.row ? [{key: "", label: "Kolejność z katalogu"}].concat(platformsBar.row.options) : []
                    ActionButton {
                        required property var modelData
                        objectName: "platformOption"
                        text: modelData.label; size: 13
                        primary: modelData.key === platformsBar.row.choice
                        onActivated: { AdminState.setPlatformEmulator(root.platformId, modelData.key); root.platformId = "" }
                    }
                }
            }
        }

        // Folder BIOS-ów na dysku serwera (6b-9b); ścieżkę sprawdza serwer.
        FolderDialog {
            id: biosPicker
            title: "Wybierz folder z BIOS-ami"
            onAccepted: AdminState.setBiosFolder(
                decodeURIComponent(selectedFolder.toString().replace(/^file:\/{2,3}/, "")).replace(/\//g, "\\"))
        }
        Column {
            id: biosBar
            objectName: "biosBar"
            visible: root.sections[root.section].key === "bios"
            anchors.top: heading.bottom
            anchors.topMargin: 16
            width: parent.width
            height: visible ? implicitHeight : 0
            spacing: 10
            Text {
                objectName: "biosFolderText"
                width: parent.width
                wrapMode: Text.Wrap
                text: AdminState.biosFolder.length > 0
                      ? "Folder: " + AdminState.biosFolder
                      : "Wybierz folder z BIOS-ami, np. „bios” z RetroBata albo Batocery. Pliki trafią same na wszystkie urządzenia."
                color: Theme.text; font.family: Theme.bodyFont; font.pixelSize: 15
                textFormat: Text.PlainText
            }
            ButtonRow {
                width: parent.width
                spacing: 8
                ActionButton {
                    objectName: "biosPick"
                    text: "WYBIERZ FOLDER…"; size: 13
                    primary: AdminState.biosFolder.length === 0
                    onActivated: biosPicker.open()
                }
                ActionButton {
                    objectName: "biosRefresh"
                    visible: AdminState.biosFolder.length > 0
                    text: "SPRAWDŹ PONOWNIE"; size: 13
                    onActivated: AdminState.refreshBios()
                }
            }
        }

        NewUserForm {
            id: newUser
            width: parent.width
            visible: root.sections[root.section].key === "users"
            anchors.top: heading.bottom
            anchors.topMargin: 16
        }

        BackupPanel {
            id: backupPanel
            width: parent.width
            visible: root.sections[root.section].key === "backup"
            anchors.top: heading.bottom
            anchors.topMargin: 16
        }

        WebPanel {
            id: webPanel
            width: parent.width
            visible: root.sections[root.section].key === "web"
            anchors.top: heading.bottom
            anchors.topMargin: 16
        }

        NewRootForm {
            id: newRoot
            width: parent.width
            visible: root.sections[root.section].key === "roots"
            anchors.top: heading.bottom
            anchors.topMargin: 16
        }

        Column {  // nowy kod: tekst do zaznaczenia i przycisk kopiowania linku (link wkleja się w kliencie)
            id: newCode
            objectName: "newCode"
            visible: root.sections[root.section].key === "codes" && AdminState.newCode.link !== undefined
            anchors.top: heading.bottom
            anchors.topMargin: 16
            width: parent.width
            spacing: 8
            TextEdit {
                objectName: "newCodeText"
                width: parent.width
                readOnly: true
                selectByMouse: true
                wrapMode: TextEdit.WrapAnywhere
                text: newCode.visible ? "Nowy kod: " + AdminState.newCode.code + " (ważny do "
                                        + AdminState.newCode.expires + ")\nLink do klienta: " + AdminState.newCode.link : ""
                color: Theme.text
                selectionColor: Theme.primary
                selectedTextColor: Theme.primaryInk
                font.family: Theme.bodyFont
                font.pixelSize: 15
                textFormat: TextEdit.PlainText
            }
            Text {
                objectName: "newCodeLocalOnly"
                visible: AdminState.listen.localOnly === true
                width: parent.width
                wrapMode: Text.WordWrap
                textFormat: Text.PlainText
                color: Theme.text
                font.family: Theme.bodyFont; font.pixelSize: 15
                text: "Serwer działa tylko na tym komputerze, więc inne urządzenie się nie połączy. Zmień adres w Ustawieniach i utwórz nowy kod."
            }
            TextEdit {  // niewidoczny nośnik schowka: QML nie ma innego dostępu do schowka
                id: linkClip
                visible: false
                text: newCode.visible ? AdminState.newCode.link : ""
            }
            ActionButton {
                id: copyLink
                objectName: "copyLink"
                property bool copied: false
                text: copied ? "SKOPIOWANO" : "KOPIUJ LINK"; size: 13
                onActivated: { linkClip.selectAll(); linkClip.copy(); copied = true }
                Connections { target: AdminState; function onNewCodeChanged() { copyLink.copied = false } }
            }
        }

        Column {  // Sterowanie serwerem i Autoryzacja Google OAuth (DPAPI)
            id: googleSecrets
            visible: root.sections[root.section].key === "settings"
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: heading.bottom
            anchors.topMargin: 16
            spacing: 10
            height: visible ? implicitHeight : 0

            Text {
                objectName: "serverVersion"
                readonly property var u: AdminState.update
                visible: !!u.version
                width: parent.width
                wrapMode: Text.WordWrap
                textFormat: Text.PlainText
                color: u.available || u.failed ? Theme.text : Theme.textMuted
                font.family: Theme.bodyFont; font.pixelSize: 15
                text: "Wersja serwera: " + (u.version || "") + "."
                      + (u.failed ? " Wersja " + u.failed + " nie uruchomiła się, więc wróciła poprzednia. Zamknij inne okna panelu oraz inne programy EmuStart z tego folderu i spróbuj ponownie." : "")
                      + (u.available ? " Nowa wersja " + u.available + " jest gotowa do zainstalowania." : "")
                      + (root.confirmUpdate ? " Serwer dokończy bieżący krok pracy, zamknie się i sam uruchomi ponownie. W tym czasie gry nie da się pobrać." : "")
            }
            ButtonRow {
                visible: !!AdminState.update.version
                spacing: 12
                ActionButton {
                    objectName: "serverUpdateBtn"
                    visible: !!AdminState.update.available
                    text: root.confirmUpdate ? "POTWIERDŹ INSTALACJĘ" : "ZAINSTALUJ " + (AdminState.update.available || "")
                    primary: true
                    size: 13
                    onActivated: {
                        if (root.confirmUpdate) AdminState.installServerUpdate()
                        root.confirmUpdate = !root.confirmUpdate
                    }
                }
                ActionButton {
                    objectName: "serverUpdateCheck"
                    text: "SPRAWDŹ NOWĄ WERSJĘ"
                    size: 13
                    onActivated: AdminState.checkServerUpdate()
                }
            }

            ListenPanel { id: listenPanel; width: parent.width }

            ButtonRow {
                spacing: 12
                ActionButton {
                    objectName: "listenEdit"
                    visible: !!AdminState.listen.address
                    text: listenPanel.open ? "ANULUJ ZMIANĘ ADRESU" : "ZMIEŃ ADRES SERWERA"
                    size: 13
                    onActivated: listenPanel.open = !listenPanel.open
                }
                ActionButton {
                    objectName: "serverReloadBtn"
                    text: "PRZEŁADUJ KONFIGURACJĘ"
                    primary: true
                    size: 13
                    onActivated: {
                        root.confirmServerRestart = false
                        AdminState.reloadServer()
                    }
                }
                ActionButton {
                    objectName: "serverRestartBtn"
                    text: root.confirmServerRestart ? "POTWIERDŹ RESTART" : "RESTART SERWERA"
                    size: 13
                    onActivated: {
                        if (root.confirmServerRestart) {
                            root.confirmServerRestart = false
                            AdminState.restartServer()
                        } else {
                            root.confirmServerRestart = true
                        }
                    }
                }
            }

            Text {
                text: "AUTORYZACJA GOOGLE (DPAPI) — Client ID: "
                      + (AdminState.secrets["google_client_id"] ? "skonfigurowano" : "brak")
                      + " · Client Secret: "
                      + (AdminState.secrets["google_client_secret"] ? "skonfigurowano" : "brak")
                color: Theme.textMuted
                font.family: Theme.bodyFont
                font.pixelSize: 14
                textFormat: Text.PlainText
            }
            FileDialog {
                id: googleJsonPicker
                title: "Plik JSON z Google Cloud (po zapisaniu zostanie trwale usunięty)"
                nameFilters: ["Plik JSON (*.json)"]
                onAccepted: AdminState.importGoogleJson(selectedFile)
            }
            ActionButton {
                objectName: "importGoogleJson"
                text: "WCZYTAJ PLIK JSON I GO USUŃ…"
                size: 14
                primary: true
                onActivated: googleJsonPicker.open()
            }
            FormField {
                id: googleIdField
                objectName: "googleIdField"
                width: Math.min(parent.width, 460)
                size: 14
                label: "Google Client ID"
                activeFocusOnTab: true
                Keys.onDownPressed: googleSecretField.forceActiveFocus()
                Keys.onEscapePressed: nav.forceActiveFocus()
            }
            ButtonRow {
                spacing: 10
                ActionButton {
                    objectName: "saveGoogleId"
                    text: "ZAPISZ ID"
                    size: 14
                    primary: true
                    onActivated: {
                        AdminState.saveSecret("google_client_id", googleIdField.text)
                        googleIdField.text = ""
                    }
                }
                ActionButton {
                    objectName: "deleteGoogleId"
                    text: "USUŃ ID"
                    size: 14
                    onActivated: AdminState.deleteSecret("google_client_id")
                }
            }
            FormField {
                id: googleSecretField
                objectName: "googleSecretField"
                width: Math.min(parent.width, 460)
                size: 14
                label: "Google Client Secret"
                password: true
                activeFocusOnTab: true
                Keys.onUpPressed: googleIdField.forceActiveFocus()
                Keys.onDownPressed: pages.itemAt(root.section).forceActiveFocus()
                Keys.onEscapePressed: nav.forceActiveFocus()
            }
            ButtonRow {
                spacing: 10
                ActionButton {
                    objectName: "saveGoogleSecret"
                    text: "ZAPISZ SEKRET"
                    size: 14
                    primary: true
                    onActivated: {
                        AdminState.saveSecret("google_client_secret", googleSecretField.text)
                        googleSecretField.text = ""
                    }
                }
                ActionButton {
                    objectName: "deleteGoogleSecret"
                    text: "USUŃ SEKRET"
                    size: 14
                    onActivated: AdminState.deleteSecret("google_client_secret")
                }
            }
        }

        ActionButton {  // Extras GOG: liczba i rozmiar czekających + przełącznik filtra
            id: extrasFilter
            objectName: "extrasFilter"
            visible: root.sections[root.section].key === "gogextras"
            anchors.top: heading.bottom
            anchors.topMargin: 16
            height: visible ? implicitHeight : 0
            size: 14
            primary: root.onlyPending && root.pendingExtras.length > 0
            text: root.pendingExtras.length === 0
                  ? "Nic nie czeka na decyzję"
                  : "Czeka na decyzję: " + root.pendingExtras.length + ", " + AdminState.sizeText(root.pendingBytes)
                    + (root.onlyPending ? "  —  POKAŻ WSZYSTKIE" : "  —  TYLKO CZEKAJĄCE")
            onActivated: { root.onlyPending = !root.onlyPending; var t = pages.itemAt(root.section); if (t) t.currentRow = 0 }
        }

        Rectangle {  // wyszukiwanie w liście gier GOG (ok. 900 pozycji)
            id: gameSearch
            visible: root.sections[root.section].key === "goggames"
            anchors.top: heading.bottom
            anchors.topMargin: 16
            width: Math.min(parent.width, 420); height: visible ? 40 : 0; radius: 6; color: Theme.surface
            border.color: search.activeFocus ? Theme.focusRing : Theme.surfaceRaised; border.width: 2
            TextInput {
                id: search
                objectName: "gameSearch"
                anchors.fill: parent; anchors.margins: 10
                verticalAlignment: TextInput.AlignVCenter
                clip: true
                color: Theme.text; font.family: Theme.bodyFont; font.pixelSize: 15
                activeFocusOnTab: true
                onTextChanged: { root.gameQuery = text; var t = pages.itemAt(root.section); if (t) t.resetScroll() }
                Keys.onDownPressed: pages.itemAt(root.section).forceActiveFocus()
                Keys.onReturnPressed: pages.itemAt(root.section).forceActiveFocus()
                Keys.onEscapePressed: text = ""
                Text { visible: parent.text.length === 0; text: "Szukaj tytułu…"; color: Theme.textMuted; font: parent.font }
            }
        }

        IgdbPanel {
            id: igdbPanel
            objectName: "igdbPanel"
            visible: root.sections[root.section].key === "igdb"
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: heading.bottom
            anchors.topMargin: 16
            height: visible ? implicitHeight : 0
            onDown: pages.itemAt(root.section).forceActiveFocus()
            Keys.onEscapePressed: nav.forceActiveFocus()
        }

        GogPage {
            id: gogPage
            objectName: "gogPage"
            visible: root.sections[root.section].key === "gog"
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: heading.bottom
            anchors.topMargin: 20
            anchors.bottom: parent.bottom
            onLeave: nav.forceActiveFocus()
        }

        UpdatesPage {
            id: updatesPage
            objectName: "updatesPage"
            visible: root.sections[root.section].key === "updates"
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: heading.bottom
            anchors.topMargin: 16
            anchors.bottom: parent.bottom
            onLeave: nav.forceActiveFocus()
        }

        Repeater {
            id: pages
            model: root.sections
            DataTable {
                required property var modelData
                required property int index
                objectName: (modelData.key === "gog" || modelData.key === "updates") ? "" : "table_" + modelData.key
                visible: index === root.section && modelData.key !== "gog" && modelData.key !== "updates"
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: (modelData.key === "users" ? newUser : modelData.key === "codes" ? newCode
                              : modelData.key === "web" ? webPanel : modelData.key === "roots" ? newRoot : modelData.key === "goggames" ? gameSearch
                              : modelData.key === "gogextras" ? extrasFilter
                              : modelData.key === "platforms" ? platformsBar
                              : modelData.key === "emulators" ? emulatorsBar
                              : modelData.key === "bios" ? biosBar
                              : modelData.key === "igdb" ? igdbPanel
                              : modelData.key === "backup" ? backupPanel
                              : modelData.key === "jobs" ? jobsBar
                              : modelData.key === "settings" ? googleSecrets : heading).bottom
                anchors.topMargin: 20
                anchors.bottom: parent.bottom
                rows: (index === root.section && modelData.key !== "gog" && modelData.key !== "updates")
                      ? root.rowsFor(modelData.key) : []
                columns: ({
                    requests: [{key: "login", label: "Konto", width: 180}, {key: "deviceName", label: "Urządzenie", width: 220},
                               {key: "expires", label: "Wygasa", width: 160}],
                    users: [{key: "login", label: "Login", width: 200}, {key: "role", label: "Rola", width: 90},
                            {key: "devices", label: "Urządzeń", width: 90}, {key: "disabledText", label: "Stan", width: 120}],
                    codes: [{key: "id", label: "Kod nr", width: 80}, {key: "userId", label: "Konto nr", width: 90},
                            {key: "expires", label: "Wygasa", width: 160}, {key: "usedText", label: "Stan", width: 120}],
                    backup: [{key: "when", label: "Kiedy", width: 170}, {key: "size", label: "Rozmiar", width: 110},
                             {key: "place", label: "Gdzie", width: 220}, {key: "file", label: "Plik", width: 360}],
                    web: [{key: "email", label: "Adres Google", width: 280}, {key: "login", label: "Konto", width: 180},
                          {key: "stateText", label: "Stan", width: 320}],
                    devices: [{key: "login", label: "Konto", width: 150}, {key: "name", label: "Urządzenie", width: 200},
                              {key: "state", label: "Stan", width: 100}, {key: "lastSeen", label: "Ostatnio", width: 160}],
                    igdb: [{key: "stateText", label: "Stan", width: 130},
                           {key: "progressText", label: "Sprawdzone gry", width: 240, bar: "fraction"}, {key: "note", label: "Uwagi", width: 520}],
                    jobs: [{key: "what", label: "Zadanie", width: 380}, {key: "stateText", label: "Stan", width: 130},
                           {key: "progressText", label: "Postęp", width: 240, bar: "fraction"}, {key: "note", label: "Uwagi", width: 420}],
                    settings: [{key: "key", label: "Ustawienie", width: 260}, {key: "text", label: "Opis", width: 430},
                               {key: "value", label: "Wartość", width: 90}, {key: "unit", label: "Jednostka", width: 110},
                               {key: "range", label: "Zakres", width: 110}],
                    roots: [{key: "kindText", label: "Rodzaj", width: 90}, {key: "path", label: "Ścieżka", width: 330},
                            {key: "files", label: "Plików", width: 80}, {key: "games", label: "Gier", width: 70},
                            {key: "systemsText", label: "Systemy", width: 420}, {key: "stateText", label: "Stan", width: 200}],
                    goggames: [{key: "title", label: "Tytuł", width: 320}, {key: "productId", label: "Id GOG", width: 120},
                               {key: "build", label: "Build", width: 170}, {key: "size", label: "Rozmiar", width: 90, sortBy: "sizeRaw"},
                               {key: "stateText", label: "Stan", width: 260}],
                    gogextras: [{key: "game", label: "Gra", width: 260}, {key: "name", label: "Extras", width: 380},
                                {key: "size", label: "Rozmiar", width: 90, sortBy: "bytes"},
                                {key: "stateText", label: "Stan", width: 220}],
                    platforms: [{key: "title", label: "Platforma", width: 320}, {key: "emulatorText", label: "Emulator", width: 300},
                                {key: "sourceText", label: "Skąd", width: 130}],
                    emulators: [{key: "title", label: "Nazwa", width: 210}, {key: "kind", label: "Rodzaj", width: 90},
                                {key: "version", label: "Wersja", width: 170},
                                {key: "size", label: "Rozmiar", width: 90, sortBy: "sizeRaw"},
                                {key: "stateText", label: "Stan", width: 330}],
                    bios: [{key: "file", label: "Plik", width: 260}, {key: "stateText", label: "Stan", width: 270},
                           {key: "requiredText", label: "Wymagany", width: 100},
                           {key: "size", label: "Rozmiar", width: 90, sortBy: "sizeRaw"},
                           {key: "usedBy", label: "Używają", width: 460}]
                })[modelData.key] || []  // sekcja bez tabeli: puste kolumny, nie undefined
                actions: function (row) { return root.actionsFor(modelData.key, row) }
                actionsOnCurrentRow: modelData.key === "goggames" || modelData.key === "gogextras"
                                     || modelData.key === "emulators"
                emptyText: modelData.key === "requests" ? "Brak zgłoszeń. Nowe pojawią się tu same."
                           : modelData.key === "gogextras" ? "Brak extras. Pojawią się po pobraniu gier GOG (z wybranym folderem extras)."
                           : modelData.key === "goggames" ? (root.gameQuery.trim() !== "" ? "Brak gier o takim tytule."
                                                             : "Brak gier GOG. Zaloguj konto i użyj SPRAWDŹ AKTUALIZACJE w sekcji Aktualizacje.")
                           : modelData.key === "platforms" ? "Brak platform. Pojawią się po znalezieniu pierwszych ROM-ów."
                           : modelData.key === "emulators" ? "Brak emulatorów. Pojawią się, gdy w bibliotece będą gry na konsole."
                           : modelData.key === "bios" ? "Lista pojawi się, gdy serwer pobierze RetroArcha."
                           : "Brak pozycji."
                Keys.onPressed: (event) => {
                    if (Input.action(event) === "back" || (event.key === Qt.Key_Left && currentAction === 0)) {
                        nav.forceActiveFocus()
                        event.accepted = true
                    } else if (modelData.key === "goggames" && Input.action(event) === "up" && currentRow === 0) {
                        search.forceActiveFocus()
                        event.accepted = true
                    } else if (modelData.key === "gogextras" && event.key === Qt.Key_F) {
                        root.onlyPending = !root.onlyPending  // F: przełącz filtr „tylko czekające”
                        currentRow = 0
                        event.accepted = true
                    }
                }
            }
        }
    }

    function actionsFor(key, row) {
        switch (key) {
        case "requests": return [{label: "ZEZWÓL", primary: true, run: function () { AdminState.decide(row.id, true) }},
                                 {label: "ODRZUĆ", primary: false, run: function () { AdminState.decide(row.id, false) }}]
        case "users": return [{label: "KOD", primary: true, run: function () { AdminState.createCode(row.id); root.section = 2 }},
                              {label: row.disabled ? "WŁĄCZ" : "WYŁĄCZ", primary: false,
                               run: function () { AdminState.setDisabled(row.id, !row.disabled) }}]
        case "codes": return row.used ? [] : [{label: "UNIEWAŻNIJ", primary: false, run: function () { AdminState.revokeCode(row.id) }}]
        case "web": return [{label: row.invite ? "COFNIJ" : "ODŁĄCZ", primary: false,
                             run: function () { AdminState.removeWeb(row.id, row.invite) }}]
        case "devices": return row.state === "active"
                        ? [{label: "UNIEWAŻNIJ", primary: false, run: function () { AdminState.revokeDevice(row.id) }}] : []
        case "igdb":
        case "jobs":
            var a = []
            if (row.waiting)
                a.push({label: "URUCHOM TERAZ", primary: true, run: function () { AdminState.jobAction(row.id, "start") }})
            if (row.state === "queued" || row.state === "running" || row.state === "retry_wait")
                a.push({label: "PAUZA", primary: false, run: function () { AdminState.jobAction(row.id, "pause") }})
            if (row.state === "paused")
                a.push({label: "WZNÓW", primary: true, run: function () { AdminState.jobAction(row.id, "resume") }})
            if (row.state === "failed")
                a.push({label: "PONÓW", primary: true, run: function () { AdminState.jobAction(row.id, "retry") }})
            if (row.state !== "completed" && row.state !== "failed" && row.state !== "cancelled")
                a.push({label: "ANULUJ", primary: false, run: function () { AdminState.jobAction(row.id, "cancel") }})
            return a
        case "roots":
            var r = row.kind === "roms" ? [{label: "SKANUJ", primary: true, run: function () { AdminState.scanRoot(row.id) }}] : []
            r.push({label: root.confirmRoot === row.id ? "POTWIERDŹ USUNIĘCIE" : "USUŃ", primary: false,
                    run: function () {
                        if (root.confirmRoot === row.id) { AdminState.deleteRoot(row.id); root.confirmRoot = -1 }
                        else root.confirmRoot = row.id
                    }})
            return r
        case "goggames":
            var g = []
            var busy = row.state === "queued" || row.state === "ingesting"
            if (!busy && (!row.downloaded || row.state === "update_available" || row.state === "failed"))
                g.push({label: row.state === "update_available" ? "AKTUALIZUJ" : "POBIERZ", primary: true,
                        run: function () { AdminState.gogGameAction(row.productId, "download") }})
            if (row.downloaded && !busy) {
                g.push({label: "NAPRAW", primary: false, run: function () { AdminState.gogGameAction(row.productId, "repair") }})
                g.push({label: root.confirmGame === row.productId ? "POTWIERDŹ USUNIĘCIE" : "USUŃ Z MAGAZYNU", primary: false,
                        run: function () {
                            if (root.confirmGame === row.productId) { AdminState.gogGameAction(row.productId, "delete"); root.confirmGame = "" }
                            else root.confirmGame = row.productId
                        }})
            }
            return g
        case "gogextras":
            var x = []
            if (row.decision !== "include" && row.decision !== "include_admin")
                x.push({label: "POBIERZ", primary: true, run: function () { AdminState.gogExtraDecision(row.productId, row.extraId, true) }})
            if (row.decision !== "exclude_admin")
                x.push({label: "POMIŃ", primary: false, run: function () { AdminState.gogExtraDecision(row.productId, row.extraId, false) }})
            return x
        case "platforms":
            return [{label: "SKANUJ ROM-Y", primary: true, run: function () { AdminState.scanPlatform(row.id) }},
                    {label: "EMULATOR", primary: false, run: function () { root.platformId = root.platformId === row.id ? "" : row.id }}]
        case "emulators":
            var e = []
            if (row.pendingId > 0) {
                e.push({label: "ZATWIERDŹ", primary: true, run: function () { AdminState.approveEmulator(row.id, row.pendingId, row.pendingSha) }})
                e.push({label: "ODRZUĆ", primary: false, run: function () { AdminState.emulatorAction(row.id, row.pendingId, "reject") }})
            }
            if (row.manualCore)
                e.push({label: row.onTop ? "ZATWIERDŹ" : "AKTUALIZUJ", primary: true, run: function () { AdminState.updateCore(row.id) }})
            if (row.releaseId > 0 && row.previous)
                e.push({label: root.confirmEmulator === row.releaseId ? "POTWIERDŹ COFNIĘCIE" : "COFNIJ DO " + row.previous, primary: false,
                        run: function () {
                            if (root.confirmEmulator === row.releaseId) { AdminState.emulatorAction(row.id, row.releaseId, "revoke"); root.confirmEmulator = 0 }
                            else root.confirmEmulator = row.releaseId
                        }})
            return e
        case "settings": return [{label: "−", primary: false,
                                  run: function () { if (row.value > row.min) AdminState.setSetting(row.key, row.value - 1) }},
                                 {label: "+", primary: true,
                                  run: function () { if (row.value < row.max) AdminState.setSetting(row.key, row.value + 1) }}]
        }
        return []
    }

    // Pasek pracy (wymaganie 2026-12-10): co robi serwer, postęp i kiedy skończy; widoczny w każdej sekcji,
    // aktualizowany sam co sekundę.
    Rectangle {
        id: work
        objectName: "workBar"
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: status.top
        readonly property bool hasCurrent: AdminState.current.title !== undefined
        visible: AdminState.activity.length > 0 || hasCurrent
        height: visible ? Math.max(lines.implicitHeight + 16, hasCurrent ? 112 : 0) : 0
        color: Theme.surfaceRaised
        Rectangle {  // migający wskaźnik: widać, że praca trwa
            objectName: "workDot"
            x: 20
            anchors.verticalCenter: parent.verticalCenter
            width: 12; height: 12; radius: 2
            color: Theme.primary
            // Bez płynnego przejścia: animacja odświeża całe okno z częstotliwością ekranu, a na komputerze bez
            // karty graficznej rysuje to procesor (7-24: 159% rdzenia).
            property bool dim: false
            opacity: dim && work.hasCurrent ? 0.3 : 1
            Timer {
                interval: 600
                repeat: true
                running: work.visible && work.hasCurrent
                onTriggered: parent.dim = !parent.dim
            }
        }
        // Lewa połowa: kolejka (reszta aktywnych zadań); całość, gdy nic nie trwa.
        Column {
            id: lines
            x: 44
            anchors.verticalCenter: parent.verticalCenter
            width: (work.hasCurrent ? parent.width / 2 : parent.width) - 64
            spacing: 2
            Repeater {
                model: AdminState.activity
                Column {
                    width: lines.width
                    spacing: 3
                    Text {
                        objectName: "activityText"
                        width: parent.width
                        elide: Text.ElideRight
                        text: modelData.text
                        color: Theme.text
                        font.family: Theme.bodyFont
                        font.pixelSize: 15
                        textFormat: Text.PlainText
                    }
                    Rectangle {  // pasek postępu, gdy znany
                        objectName: "activityBar"
                        visible: modelData.fraction >= 0
                        width: Math.min(parent.width, 520); height: 6; radius: 3
                        color: Theme.surface
                        Rectangle {
                            height: parent.height; radius: 3
                            width: parent.width * Math.min(1, Math.max(0, modelData.fraction))
                            color: Theme.primary
                        }
                    }
                }
            }
        }
    }

    // Prawa połowa belki (5c-27): bieżące zadanie — logo gry (do czasu wczytania i bez grafik: tytuł), nazwa,
    // faza i ilość, duży pasek, prędkość i czas do końca. Od środka okna do prawej krawędzi, cała wysokość belki.
    Rectangle {
        id: currentJob
        objectName: "currentJob"
        visible: work.visible && work.hasCurrent
        x: parent.width / 2
        width: parent.width / 2
        anchors.top: work.top
        anchors.bottom: work.bottom
        color: Theme.surface
        Item {
            id: logoBox
            x: 16
            width: 200
            anchors.top: parent.top; anchors.bottom: parent.bottom
            anchors.margins: 12
            Image {
                id: gameLogo
                objectName: "currentLogo"
                anchors.fill: parent
                source: AdminState.currentLogo
                fillMode: Image.PreserveAspectFit
                asynchronous: true
                visible: gameLogo.status === Image.Ready  // nie `status`: to id paska stanu okna (wygrywa z właściwością)
            }
            Text {
                objectName: "currentLogoTitle"
                anchors.fill: parent
                visible: !gameLogo.visible
                text: AdminState.current.gameTitle || ""
                color: Theme.text
                font.family: Theme.displayFont
                font.pixelSize: 18
                wrapMode: Text.Wrap
                elide: Text.ElideRight
                maximumLineCount: 3
                verticalAlignment: Text.AlignVCenter
                horizontalAlignment: Text.AlignHCenter
                textFormat: Text.PlainText
            }
        }
        Column {
            anchors.left: logoBox.right; anchors.leftMargin: 20
            anchors.right: parent.right; anchors.rightMargin: 24
            anchors.verticalCenter: parent.verticalCenter
            spacing: 6
            Text {
                objectName: "currentTitle"
                width: parent.width
                elide: Text.ElideRight
                text: AdminState.current.title || ""
                color: Theme.text
                font.family: Theme.bodyFont
                font.pixelSize: 17
                font.bold: true
                textFormat: Text.PlainText
            }
            Text {
                objectName: "currentAmount"
                width: parent.width
                elide: Text.ElideRight
                text: AdminState.current.amount || AdminState.current.detail || ""
                color: Theme.text
                font.family: Theme.bodyFont
                font.pixelSize: 15
                textFormat: Text.PlainText
            }
            Rectangle {
                objectName: "currentBar"
                visible: AdminState.current.fraction !== undefined && AdminState.current.fraction >= 0
                width: parent.width; height: 14; radius: 7
                color: Theme.surfaceRaised
                Rectangle {
                    height: parent.height; radius: 7
                    width: parent.width * Math.min(1, Math.max(0, AdminState.current.fraction || 0))
                    color: Theme.primary
                }
            }
            Text {
                objectName: "currentSpeed"
                width: parent.width
                elide: Text.ElideRight
                text: [AdminState.current.speed, AdminState.current.eta].filter(function (s) { return !!s }).join(" · ")
                color: Theme.textMuted
                font.family: Theme.bodyFont
                font.pixelSize: 14
                textFormat: Text.PlainText
            }
        }
    }

    Rectangle {
        id: status
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 44
        color: Theme.surface
        Text {
            objectName: "statusText"
            anchors.verticalCenter: parent.verticalCenter
            x: 20
            width: parent.width - 40
            elide: Text.ElideRight
            text: (AdminState.connection === "ready" ? "Serwer: połączono" : AdminState.connection === "offline"
                   ? "Serwer: brak połączenia" : "Serwer: łączę…")
                  + (AdminState.busyText.length > 0 ? "  ·  " + AdminState.busyText + ".".repeat(root.dots) : "")
                  + (AdminState.message.length > 0 ? "  ·  " + AdminState.message : "")
            color: AdminState.message.length > 0 ? Theme.text : Theme.textMuted
            font.family: Theme.bodyFont
            font.pixelSize: 15
            textFormat: Text.PlainText
        }
    }
    // Kropki co 400 ms przy trwającym wywołaniu: widać, że okno pracuje, a nie wisi.
    property int dots: 1
    Timer {
        interval: 400
        repeat: true
        running: AdminState.busyText.length > 0
        onTriggered: root.dots = root.dots % 3 + 1
    }
}
