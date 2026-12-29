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
    // Osiem działów w menu (8-92). Dział z kilkoma stronami ma zakładki; `sections` to strony po kolei.
    readonly property var groups: [
        {label: "Gracze i urządzenia", pages: ["users", "requests", "devices", "codes", "web"]},
        {label: "Foldery z grami", pages: ["roots"]},
        {label: "GOG", pages: ["gog", "updates", "gogextras"]},
        {label: "Emulatory", pages: ["platforms", "emulators", "bios"]},
        {label: "Serie i daty gier", pages: ["igdb"]},
        {label: "Co robi serwer", pages: ["jobs", "unused"]},
        {label: "Kopie zapasowe", pages: ["backup"]},
        {label: "Ustawienia", pages: ["settings", "google", "intervals"]}]
    readonly property int group: groups.findIndex(function (g) { return g.pages.indexOf(sections[section].key) >= 0 })
    function openGroup(i) { open(groups[i].pages[0]) }
    // `about`: jedno zdanie pod nagłówkiem, do czego służy strona (8-88). `form`: strona bez tabeli.
    readonly property var sections: [
        {key: "users", label: "Konta",
         about: "Każdy gracz ma swoje konto. Tu dodasz gracza i utworzysz kod, którym połączy swój komputer."},
        {key: "requests", label: "Prośby o dostęp",
         about: "Urządzenia, które chcą połączyć się z serwerem. Zezwól tylko tym, które znasz."},
        {key: "devices", label: "Urządzenia",
         about: "Komputery połączone z serwerem. Tu odbierzesz dostęp zgubionemu albo nieużywanemu."},
        {key: "codes", label: "Kody dostępu",
         about: "Jednorazowe kody do połączenia nowego komputera z kontem gracza."},
        {key: "web", label: "Zaproszenia Google",
         about: "Zaproś gracza, który ma się logować kontem Google zamiast kodem."},
        {key: "roots", label: "Foldery z grami",
         about: "Foldery na dysku serwera, w których leżą gry. Usunięcie folderu z listy nie kasuje plików."},
        {key: "gog", label: "Konto", form: true,
         about: "Konto GOG, z którego serwer pobiera gry, oraz to, co ma pobierać sam."},
        {key: "updates", label: "Gry i aktualizacje", form: true,
         about: "Wszystkie gry z konta GOG. Tu pobierzesz grę albo jej nową wersję, naprawisz pliki lub usuniesz grę z serwera."},
        {key: "gogextras", label: "Dodatki",
         about: "Ścieżki dźwiękowe, instrukcje i inne pliki dołączone do gier. Zdecyduj, które pobrać."},
        {key: "platforms", label: "Domyślne dla platform",
         about: "Emulator, którym domyślnie uruchamiają się gry danej platformy. Gracz może wybrać inny u siebie."},
        {key: "emulators", label: "Wersje",
         about: "Emulatory, które serwer pobrał dla graczy. Tu zatwierdzisz nową wersję albo wrócisz do poprzedniej."},
        {key: "bios", label: "Pliki BIOS",
         about: "Pliki systemowe konsol, bez których część gier się nie uruchomi."},
        {key: "igdb", label: "Serie i daty gier",
         about: "Serwer pyta serwis IGDB, do jakiej serii należy gra i kiedy wyszła."},
        {key: "jobs", label: "Zadania",
         about: "Zadania, które trwają, czekają albo się nie udały. Możesz je wstrzymać, uruchomić od razu albo anulować."},
        {key: "unused", label: "Nieużywane pliki",
         about: "Stare wersje oraz gry usunięte z serwera, które nadal zajmują jego dysk. Foldery z grami i gry na liście zostają."},
        {key: "backup", label: "Kopie zapasowe",
         about: "Kopie bazy serwera: konta, ustawienia i lista gier. Pliki gier nie są kopiowane."},
        {key: "settings", label: "Serwer", form: true,
         about: "Wersja i adres serwera oraz jego ponowne uruchomienie."},
        {key: "google", label: "Logowanie Google", form: true,
         about: "Dane z Google Cloud, dzięki którym gracze mogą logować się kontem Google."},
        {key: "intervals", label: "Jak często sprawdzać",
         about: "Jak często serwer sam szuka nowości i sprawdza pliki oraz ile rzeczy robi naraz."}]
    function open(key) { section = sections.findIndex(function (s) { return s.key === key }) }
    property string platformId: ""  // platforma, której domyślny emulator się wybiera
    property bool showAllJobs: false

    function count(key) {
        if (key === "igdb") return 0
        if (key === "updates") return AdminState.goggames.length
        return rowsFor(key).length
    }

    // Pytanie przed czynnością, której nie da się cofnąć albo która coś przerywa: {title, note, button, run, safe}.
    // `safe` = niczego nie usuwa, więc przycisk potwierdzenia jest zwykły.
    property var question: null
    property Item askedFrom: null
    function ask(q) { askedFrom = activeFocusItem; question = q }
    function answer(yes) {
        var q = question
        question = null
        // Odświeżona tabela mogła w tym czasie usunąć przycisk, z którego padło pytanie.
        if (askedFrom) askedFrom.forceActiveFocus()
        else nav.forceActiveFocus()
        if (yes) q.run()
    }
    // Extras GOG (5c-12): szybki filtr „tylko czekające na decyzję”, domyślnie włączony, gdy coś czeka.
    property bool onlyPending: true
    readonly property var pendingExtras: AdminState.gogextras.filter(function (x) { return x.pending })
    readonly property real pendingBytes: pendingExtras.reduce(function (s, x) { return s + Number(x.bytes) }, 0)
    function rowsFor(key) {
        if (sections.find(function (x) { return x.key === key }).form) return []
        if (key === "igdb") return AdminState.jobs.filter(function (j) { return j.kind === "description_resolve" })
        if (key === "jobs") {
            if (showAllJobs) return AdminState.jobs
            return AdminState.jobs.filter(function (j) {
                return j.state !== "cancelled" && j.state !== "completed"
            })
        }
        if (key === "gogextras") return onlyPending && pendingExtras.length > 0 ? pendingExtras : AdminState.gogextras
        if (key === "intervals")  // pobieranie z GOG ma jedno miejsce: GOG → Konto
            return AdminState.settings.filter(function (x) { return x.key !== "gog.auto_download" })
        return AdminState[key]
    }
    function page(i) {
        var k = root.sections[i].key
        return k === "gog" ? gogPage : k === "updates" ? updatesPage : k === "settings" ? serverReload
               : k === "google" ? googleImport : pages.itemAt(i)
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
            text: "EmuStart"
            color: Theme.accentPixel
            font.family: Theme.displayFont
            font.pixelSize: 24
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
                onActivated: root.open("settings")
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
            model: root.groups
            currentIndex: root.group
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
                color: index === root.group ? Theme.secondary : "transparent"
                border.color: index === root.group && nav.activeFocus ? Theme.focusRing : "transparent"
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
                    visible: modelData.pages.indexOf("requests") >= 0 && AdminState.requests.length > 0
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
                MouseArea { anchors.fill: parent; onClicked: { root.openGroup(index); nav.forceActiveFocus() } }
            }
            Keys.onPressed: (event) => {
                switch (Input.action(event)) {
                case "up": if (root.group > 0) root.openGroup(root.group - 1); break
                case "down": if (root.group < root.groups.length - 1) root.openGroup(root.group + 1); break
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
            text: root.groups[root.group].label.toUpperCase()
                  + (tabs.visible || root.count(root.sections[root.section].key) === 0
                     ? "" : "  (" + root.count(root.sections[root.section].key) + ")")
            color: Theme.text
            font.family: Theme.displayFont
            font.pixelSize: 24
        }

        ButtonRow {  // zakładki działu: strzałki w bok przełączają, w dół wchodzi na stronę
            id: tabs
            objectName: "tabs"
            readonly property var keys: root.groups[root.group].pages
            visible: keys.length > 1
            anchors.top: heading.bottom
            anchors.topMargin: 12
            height: visible ? implicitHeight : 0
            spacing: 8
            Repeater {
                model: tabs.keys
                ActionButton {
                    required property string modelData
                    required property int index
                    readonly property bool current: root.sections[root.section].key === modelData
                    readonly property int items: current || modelData === "requests" ? root.count(modelData) : 0
                    objectName: "tab_" + modelData
                    text: root.sections.find(function (x) { return x.key === modelData }).label
                          + (items > 0 ? " (" + items + ")" : "")
                    size: 14
                    primary: current
                    quiet: !current
                    Accessible.role: Accessible.PageTab
                    onActivated: root.open(modelData)
                    Keys.onLeftPressed: if (index > 0) tabs.go(index - 1); else nav.forceActiveFocus()
                    Keys.onRightPressed: if (index < tabs.keys.length - 1) tabs.go(index + 1)
                    Keys.onDownPressed: root.page(root.section).forceActiveFocus()
                    Keys.onEscapePressed: nav.forceActiveFocus()
                }
            }
            function go(i) { root.open(keys[i]); children[i].forceActiveFocus() }
        }

        Text {
            id: about
            objectName: "about"
            anchors.top: tabs.bottom
            anchors.topMargin: tabs.visible ? 12 : 6
            width: parent.width
            wrapMode: Text.WordWrap
            text: root.sections[root.section].about
            color: Theme.textMuted
            font.family: Theme.bodyFont
            font.pixelSize: 15
            textFormat: Text.PlainText
        }

        ButtonRow {
            id: jobsBar
            objectName: "jobsBar"
            visible: root.sections[root.section].key === "jobs"
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: about.bottom
            anchors.topMargin: 12
            height: visible ? implicitHeight : 0
            spacing: 8

            ActionButton {
                objectName: "jobsToggleHistory"
                text: root.showAllJobs ? "UKRYJ ZAKOŃCZONE" : "POKAŻ TEŻ ZAKOŃCZONE"
                size: 13
                primary: false
                onActivated: root.showAllJobs = !root.showAllJobs
            }
            ActionButton {
                objectName: "jobsPurgeFinished"
                text: "WYCZYŚĆ LISTĘ ZAKOŃCZONYCH"
                size: 13
                primary: false
                onActivated: AdminState.purgeJobs(false)
            }
            ActionButton {
                objectName: "jobsCancelQueue"
                text: "ANULUJ CZEKAJĄCE"
                size: 13
                danger: true
                onActivated: root.ask({title: "Anulować czekające zadania?", button: "ANULUJ ZADANIA",
                    note: "Zadania, które czekają albo są wstrzymane, znikną z kolejki. Trwające dokończy się, a pobrane pliki zostają.",
                    run: function () { AdminState.purgeJobs(true) }})
            }
        }

        Column {
            id: unusedBar
            objectName: "unusedBar"
            visible: root.sections[root.section].key === "unused"
            anchors.top: about.bottom
            anchors.topMargin: 12
            width: parent.width
            height: visible ? implicitHeight : 0
            spacing: 10
            Text {
                objectName: "unusedText"
                width: parent.width
                wrapMode: Text.Wrap
                text: (AdminState.unusedInfo.count > 0
                       ? "Do usunięcia: " + AdminState.unusedInfo.count + ", razem najwyżej " + AdminState.unusedInfo.size + ". "
                       : "Teraz nie ma nic do usunięcia. ")
                      + (AdminState.unusedInfo.held === true
                         ? "Serwer czeka na Twoją zgodę. Po niej będzie usuwać takie pliki sam, raz na dobę."
                         : "Serwer usuwa takie pliki sam, raz na dobę.")
                color: Theme.text; font.family: Theme.bodyFont; font.pixelSize: 15
                textFormat: Text.PlainText
            }
            ActionButton {
                objectName: "unusedDelete"
                visible: AdminState.unusedInfo.count > 0 || AdminState.unusedInfo.held === true
                text: "USUŃ NIEUŻYWANE PLIKI"; danger: true; size: 13
                onActivated: root.ask({title: "Usunąć nieużywane pliki?", button: "USUŃ PLIKI",
                    note: "Serwer skasuje ze swojego dysku wszystko z tej listy oraz resztki przerwanych pobrań, a później będzie to robić sam raz na dobę. Tego nie da się cofnąć. Gry na liście i foldery z grami zostają.",
                    run: function () { AdminState.deleteUnused() }})
            }
        }

        Column {
            id: emulatorsBar
            visible: root.sections[root.section].key === "emulators"
            anchors.top: about.bottom
            anchors.topMargin: 16
            width: parent.width
            height: visible ? implicitHeight : 0
            spacing: 10
            ActionButton {
                objectName: "emulatorsCheck"
                text: "SPRAWDŹ NOWE WERSJE"; size: 13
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
            anchors.top: about.bottom
            anchors.topMargin: 16
            width: parent.width
            height: visible ? implicitHeight : 0
            spacing: 10
            Text {
                objectName: "platformNote"
                width: parent.width
                wrapMode: Text.Wrap
                text: platformsBar.row ? platformsBar.row.title + ": wybierz domyślny emulator."
                                       : "Emulator, którego serwer jeszcze nie ma, pobierze się sam."
                color: Theme.text; font.family: Theme.bodyFont; font.pixelSize: 15
                textFormat: Text.PlainText
            }
            Flow {
                visible: platformsBar.row !== undefined
                width: parent.width
                spacing: 8
                Repeater {
                    model: platformsBar.row ? [{key: "", label: "Domyślnie"}].concat(platformsBar.row.options) : []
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
            title: "Wybierz folder z plikami BIOS"
            onAccepted: AdminState.setBiosFolder(
                decodeURIComponent(selectedFolder.toString().replace(/^file:\/{2,3}/, "")).replace(/\//g, "\\"))
        }
        Column {
            id: biosBar
            objectName: "biosBar"
            visible: root.sections[root.section].key === "bios"
            anchors.top: about.bottom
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
                      : "Wybierz folder z plikami BIOS, np. „bios” z RetroBata albo Batocery. Pliki trafią same na wszystkie urządzenia."
                color: Theme.text; font.family: Theme.bodyFont; font.pixelSize: 15
                textFormat: Text.PlainText
            }
            ButtonRow {
                width: parent.width
                spacing: 8
                ActionButton {
                    objectName: "biosPick"
                    text: "WYBIERZ FOLDER Z BIOS…"; size: 13
                    primary: AdminState.biosFolder.length === 0
                    onActivated: biosPicker.open()
                }
                ActionButton {
                    objectName: "biosRefresh"
                    visible: AdminState.biosFolder.length > 0
                    text: "SPRAWDŹ PLIKI PONOWNIE"; size: 13
                    onActivated: AdminState.refreshBios()
                }
            }
        }

        NewUserForm {
            id: newUser
            width: parent.width
            visible: root.sections[root.section].key === "users"
            anchors.top: about.bottom
            anchors.topMargin: 16
        }

        BackupPanel {
            id: backupPanel
            width: parent.width
            visible: root.sections[root.section].key === "backup"
            anchors.top: about.bottom
            anchors.topMargin: 16
        }

        WebPanel {
            id: webPanel
            width: parent.width
            visible: root.sections[root.section].key === "web"
            anchors.top: about.bottom
            anchors.topMargin: 16
        }

        NewRootForm {
            id: newRoot
            width: parent.width
            visible: root.sections[root.section].key === "roots"
            anchors.top: about.bottom
            anchors.topMargin: 16
        }

        Column {  // nowy kod: tekst do zaznaczenia i przycisk kopiowania linku (link wkleja się w kliencie)
            id: newCode
            objectName: "newCode"
            visible: root.sections[root.section].key === "codes" && AdminState.newCode.link !== undefined
            anchors.top: about.bottom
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
                text: "Serwer działa tylko na tym komputerze, więc inne urządzenie się nie połączy. Zmień adres w dziale „Ustawienia” i utwórz nowy kod."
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

        Column {  // Ustawienia → Serwer
            Keys.onEscapePressed: nav.forceActiveFocus()
            visible: root.sections[root.section].key === "settings"
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: about.bottom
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
            }
            ButtonRow {
                visible: !!AdminState.update.version
                spacing: 12
                ActionButton {
                    objectName: "serverUpdateBtn"
                    visible: !!AdminState.update.available
                    text: "ZAINSTALUJ " + (AdminState.update.available || "")
                    primary: true
                    size: 13
                    onActivated: root.ask({title: "Zainstalować wersję " + AdminState.update.available + "?", button: "ZAINSTALUJ", safe: true,
                        note: "Serwer dokończy bieżący krok pracy, zamknie się i sam uruchomi ponownie. W tym czasie gry nie da się pobrać.",
                        run: function () { AdminState.installServerUpdate() }})
                }
                ActionButton {
                    objectName: "serverUpdateCheck"
                    text: "SPRAWDŹ NOWĄ WERSJĘ SERWERA"
                    size: 13
                    primary: false
                    onActivated: AdminState.checkServerUpdate()
                }
            }
            Column {  // przebieg sprawdzania i pobierania (8-96)
                id: programCheck
                objectName: "programCheck"
                readonly property var job: AdminState.jobs.find(function (j) {
                    return j.kind === "client_release_check" && !j.waiting
                           && ["queued", "running", "paused", "retry_wait"].indexOf(j.state) >= 0 }) || null
                readonly property bool busy: job !== null
                property var lastId
                property string checked: ""
                onJobChanged: if (job) lastId = job.id
                onBusyChanged: {
                    var done = !busy && AdminState.jobs.some(function (j) { return j.id === lastId && j.state === "completed" })
                    checked = done ? "Sprawdzono o " + new Date().toLocaleTimeString(Qt.locale("pl_PL"), "HH:mm") + "." : ""
                }
                visible: !!AdminState.update.version && (busy || checked !== "")
                width: parent.width
                spacing: 6
                Text {
                    objectName: "programCheckText"
                    width: parent.width
                    wrapMode: Text.WordWrap
                    textFormat: Text.PlainText
                    color: Theme.text
                    font.family: Theme.bodyFont; font.pixelSize: 15
                    text: {
                        var j = programCheck.job
                        if (!j) return programCheck.checked + (AdminState.update.available ? "" : " Nie ma nowszej wersji serwera do zainstalowania.")
                        if (j.state === "queued") return "Sprawdzanie nowych wersji czeka na swoją kolej."
                        if (j.state === "paused") return "Sprawdzanie nowych wersji jest wstrzymane."
                        if (j.state === "retry_wait") return "Nie udało się sprawdzić nowych wersji. " + (j.note ? j.note + ". " : "") + "Serwer spróbuje ponownie."
                        var t = j.total > 0 ? j.progressText : j.phaseText || "szukam nowej wersji"
                        return t.charAt(0).toUpperCase() + t.slice(1) + (j.total > 0 ? "" : "…")
                    }
                }
                Rectangle {
                    objectName: "programCheckBar"
                    visible: programCheck.busy && programCheck.job.fraction >= 0
                    width: Math.min(parent.width, 480); height: 14; radius: 7
                    color: Theme.background; border.color: Theme.surfaceRaised
                    Rectangle {
                        height: parent.height; radius: 7
                        width: programCheck.busy ? parent.width * Math.min(1, Math.max(0, programCheck.job.fraction)) : 0
                        color: Theme.progress
                    }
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
                    primary: false
                    onActivated: listenPanel.open = !listenPanel.open
                }
                ActionButton {
                    id: serverReload
                    objectName: "serverReloadBtn"
                    text: "WCZYTAJ USTAWIENIA Z PLIKU"
                    primary: false
                    size: 13
                    onActivated: AdminState.reloadServer()
                }
                ActionButton {
                    objectName: "serverRestartBtn"
                    text: "URUCHOM SERWER PONOWNIE"
                    size: 13
                    danger: true
                    onActivated: root.ask({title: "Uruchomić serwer ponownie?", button: "URUCHOM PONOWNIE",
                        note: "Trwające pobierania zostaną przerwane, a gracze na chwilę stracą połączenie. Dane zostają.",
                        run: function () { AdminState.restartServer() }})
                }
            }

        }

        Column {  // Ustawienia → Logowanie Google (DPAPI)
            visible: root.sections[root.section].key === "google"
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: about.bottom
            anchors.topMargin: 16
            spacing: 10
            Keys.onEscapePressed: nav.forceActiveFocus()

            Text {
                text: "Dane są zaszyfrowane na serwerze. Client ID: "
                      + (AdminState.secrets["google_client_id"] ? "zapisany" : "brak")
                      + ". Client Secret: "
                      + (AdminState.secrets["google_client_secret"] ? "zapisany" : "brak")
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
                id: googleImport
                objectName: "importGoogleJson"
                text: "WCZYTAJ DANE GOOGLE Z PLIKU…"
                size: 14
                onActivated: googleJsonPicker.open()
            }
            FormField {
                id: googleIdField
                objectName: "googleIdField"
                width: Math.min(parent.width, 460)
                size: 14
                label: "Client ID"
                Keys.onDownPressed: googleSecretField.forceActiveFocus()
                Keys.onEscapePressed: nav.forceActiveFocus()
            }
            ButtonRow {
                spacing: 10
                ActionButton {
                    objectName: "saveGoogleId"
                    text: "ZAPISZ CLIENT ID"
                    size: 14
                    primary: false
                    onActivated: {
                        AdminState.saveSecret("google_client_id", googleIdField.text)
                        googleIdField.text = ""
                    }
                }
                ActionButton {
                    objectName: "deleteGoogleId"
                    text: "USUŃ CLIENT ID"
                    size: 14
                    danger: true
                    onActivated: root.ask({title: "Usunąć Client ID?", button: "USUŃ",
                        note: "Nikt nie zaloguje się kontem Google, dopóki nie zapiszesz nowych danych. Konta graczy i ich gry zostają.",
                        run: function () { AdminState.deleteSecret("google_client_id") }})
                }
            }
            FormField {
                id: googleSecretField
                objectName: "googleSecretField"
                width: Math.min(parent.width, 460)
                size: 14
                label: "Client Secret"
                password: true
                Keys.onUpPressed: googleIdField.forceActiveFocus()
                Keys.onEscapePressed: nav.forceActiveFocus()
            }
            ButtonRow {
                spacing: 10
                ActionButton {
                    objectName: "saveGoogleSecret"
                    text: "ZAPISZ CLIENT SECRET"
                    size: 14
                    primary: false
                    onActivated: {
                        AdminState.saveSecret("google_client_secret", googleSecretField.text)
                        googleSecretField.text = ""
                    }
                }
                ActionButton {
                    objectName: "deleteGoogleSecret"
                    text: "USUŃ CLIENT SECRET"
                    size: 14
                    danger: true
                    onActivated: root.ask({title: "Usunąć Client Secret?", button: "USUŃ",
                        note: "Nikt nie zaloguje się kontem Google, dopóki nie zapiszesz nowych danych. Konta graczy i ich gry zostają.",
                        run: function () { AdminState.deleteSecret("google_client_secret") }})
                }
            }
        }

        ActionButton {  // Extras GOG: liczba i rozmiar czekających + przełącznik filtra
            id: extrasFilter
            objectName: "extrasFilter"
            visible: root.sections[root.section].key === "gogextras"
            anchors.top: about.bottom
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

        IgdbPanel {
            id: igdbPanel
            objectName: "igdbPanel"
            visible: root.sections[root.section].key === "igdb"
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: about.bottom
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
            anchors.top: about.bottom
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
            anchors.top: about.bottom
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
                objectName: modelData.form ? "" : "table_" + modelData.key
                visible: index === root.section && !modelData.form
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: (modelData.key === "users" ? newUser : modelData.key === "codes" ? newCode
                              : modelData.key === "web" ? webPanel : modelData.key === "roots" ? newRoot
                              : modelData.key === "gogextras" ? extrasFilter
                              : modelData.key === "platforms" ? platformsBar
                              : modelData.key === "emulators" ? emulatorsBar
                              : modelData.key === "bios" ? biosBar
                              : modelData.key === "igdb" ? igdbPanel
                              : modelData.key === "backup" ? backupPanel
                              : modelData.key === "unused" ? unusedBar
                              : modelData.key === "jobs" ? jobsBar : about).bottom
                anchors.topMargin: 20
                anchors.bottom: parent.bottom
                rows: index === root.section && !modelData.form
                      ? root.rowsFor(modelData.key) : []
                columns: ({
                    requests: [{key: "login", label: "Konto", width: 180}, {key: "deviceName", label: "Urządzenie", width: 220},
                               {key: "expires", label: "Działa do", width: 160}],
                    users: [{key: "login", label: "Login", width: 200}, {key: "role", label: "Rola", width: 90},
                            {key: "devices", label: "Urządzenia", width: 140}, {key: "disabledText", label: "Stan", width: 120}],
                    codes: [{key: "login", label: "Konto", width: 200},
                            {key: "expires", label: "Działa do", width: 160}, {key: "usedText", label: "Stan", width: 120}],
                    backup: [{key: "when", label: "Kiedy", width: 170}, {key: "size", label: "Rozmiar", width: 110},
                             {key: "place", label: "Gdzie", width: 220}, {key: "file", label: "Plik", width: 360}],
                    unused: [{key: "title", label: "Nazwa", width: 340}, {key: "kindText", label: "Rodzaj", width: 150},
                             {key: "version", label: "Wersja", width: 200},
                             {key: "size", label: "Rozmiar", width: 100, sortBy: "sizeRaw"},
                             {key: "why", label: "Dlaczego", width: 180}],
                    web: [{key: "email", label: "Adres Google", width: 280}, {key: "login", label: "Konto", width: 180},
                          {key: "stateText", label: "Stan", width: 320}],
                    devices: [{key: "login", label: "Konto", width: 150}, {key: "name", label: "Urządzenie", width: 200},
                              {key: "stateText", label: "Stan", width: 160}, {key: "lastSeen", label: "Ostatnio", width: 170}],
                    igdb: [{key: "stateText", label: "Stan", width: 130},
                           {key: "progressText", label: "Sprawdzone gry", width: 240, bar: "fraction"}, {key: "note", label: "Uwagi", width: 520}],
                    jobs: [{key: "what", label: "Zadanie", width: 380}, {key: "stateText", label: "Stan", width: 130},
                           {key: "progressText", label: "Postęp", width: 240, bar: "fraction"}, {key: "note", label: "Uwagi", width: 420}],
                    intervals: [{key: "text", label: "Ustawienie", width: 520}, {key: "valueText", label: "Teraz", width: 130},
                               {key: "range", label: "Zakres", width: 110}],
                    roots: [{key: "kindText", label: "Rodzaj", width: 140}, {key: "path", label: "Folder", width: 330},
                            {key: "files", label: "Pliki", width: 100}, {key: "games", label: "Gry", width: 70},
                            {key: "systemsText", label: "Platformy", width: 420}, {key: "stateText", label: "Stan", width: 200}],
                    gogextras: [{key: "game", label: "Gra", width: 260}, {key: "name", label: "Dodatek", width: 380},
                                {key: "size", label: "Rozmiar", width: 90, sortBy: "bytes"},
                                {key: "stateText", label: "Stan", width: 220}],
                    platforms: [{key: "title", label: "Platforma", width: 320}, {key: "emulatorText", label: "Emulator", width: 300},
                                {key: "sourceText", label: "Kto wybrał", width: 130}],
                    emulators: [{key: "title", label: "Nazwa", width: 210}, {key: "kind", label: "Rodzaj", width: 90},
                                {key: "version", label: "Wersja", width: 170},
                                {key: "size", label: "Rozmiar", width: 90, sortBy: "sizeRaw"},
                                {key: "stateText", label: "Stan", width: 330}],
                    bios: [{key: "file", label: "Plik", width: 260}, {key: "stateText", label: "Stan", width: 270},
                           {key: "requiredText", label: "Wymagany", width: 100},
                           {key: "size", label: "Rozmiar", width: 90, sortBy: "sizeRaw"},
                           {key: "usedBy", label: "Dla emulatorów", width: 460}]
                })[modelData.key] || []  // sekcja bez tabeli: puste kolumny, nie undefined
                actions: function (row) { return root.actionsFor(modelData.key, row) }
                actionsOnCurrentRow: modelData.key === "gogextras"
                                     || modelData.key === "emulators"
                emptyText: modelData.key === "requests" ? "Brak próśb. Nowe pojawią się tu same."
                           : modelData.key === "gogextras" ? "Brak dodatków. Pojawią się po pobraniu gier GOG, gdy w zakładce „Konto” jest wybrany folder na dodatki."
                           : modelData.key === "platforms" ? "Brak platform. Pojawią się po znalezieniu pierwszych gier."
                           : modelData.key === "emulators" ? "Brak emulatorów. Pojawią się, gdy w bibliotece będą gry na konsole."
                           : modelData.key === "unused" ? "Nie ma nieużywanych plików."
                           : modelData.key === "bios" ? "Lista pojawi się, gdy serwer pobierze emulator RetroArch."
                           : "Brak pozycji."
                Keys.onPressed: (event) => {
                    if (Input.action(event) === "back" || (event.key === Qt.Key_Left && currentAction === 0)) {
                        nav.forceActiveFocus()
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
                                 {label: "ODRZUĆ", danger: true, run: function () { AdminState.decide(row.id, false) }}]
        case "users": return [{label: "UTWÓRZ KOD LOGOWANIA", primary: true, run: function () { AdminState.createCode(row.id); root.open("codes") }},
                              row.disabled ? {label: "WŁĄCZ KONTO", run: function () { AdminState.setDisabled(row.id, false) }}
                              : {label: "WYŁĄCZ KONTO", danger: true, run: function () {
                                  root.ask({title: "Wyłączyć konto " + row.login + "?", button: "WYŁĄCZ KONTO",
                                      note: "Wszystkie urządzenia gracza stracą dostęp i trzeba je będzie połączyć od nowa. Zapisy i ustawienia zostają, a konto można włączyć.",
                                      run: function () { AdminState.setDisabled(row.id, true) }})
                              }}]
        case "codes": return row.used ? [] : [{label: "UNIEWAŻNIJ KOD", danger: true, run: function () { AdminState.revokeCode(row.id) }}]
        case "web": return [{label: row.invite ? "COFNIJ ZAPROSZENIE" : "ODŁĄCZ OD GOOGLE", danger: true, run: function () {
                             root.ask({title: row.invite ? "Cofnąć zaproszenie?" : "Odłączyć konto " + row.login + " od Google?",
                                 button: row.invite ? "COFNIJ ZAPROSZENIE" : "ODŁĄCZ",
                                 note: row.invite ? "Link wysłany na " + row.email + " przestanie działać."
                                                  : "Gracz nie zaloguje się już przez Google. Jego konto i zapisy zostają.",
                                 run: function () { AdminState.removeWeb(row.id, row.invite) }})
                         }}]
        case "devices": return row.state === "active"
                        ? [{label: "ODBIERZ DOSTĘP", danger: true, run: function () {
                            root.ask({title: "Odebrać dostęp urządzeniu " + row.name + "?", button: "ODBIERZ DOSTĘP",
                                note: "Urządzenie od razu straci połączenie i trzeba je będzie połączyć od nowa. Konto " + row.login + " i jego zapisy zostają.",
                                run: function () { AdminState.revokeDevice(row.id) }})
                        }}] : []
        case "igdb":
        case "jobs":
            var a = []
            if (row.waiting)
                a.push({label: "URUCHOM TERAZ", primary: true, run: function () { AdminState.jobAction(row.id, "start") }})
            if (row.state === "queued" || row.state === "running" || row.state === "retry_wait")
                a.push({label: "WSTRZYMAJ", primary: false, run: function () { AdminState.jobAction(row.id, "pause") }})
            if (row.state === "paused")
                a.push({label: "WZNÓW", primary: true, run: function () { AdminState.jobAction(row.id, "resume") }})
            if (row.state === "failed")
                a.push({label: "PONÓW", primary: true, run: function () { AdminState.jobAction(row.id, "retry") }})
            if (row.state !== "completed" && row.state !== "failed" && row.state !== "cancelled")
                a.push({label: "ANULUJ ZADANIE", danger: true, run: function () {
                    root.ask({title: "Anulować zadanie?", button: "ANULUJ ZADANIE",
                        note: (row.what || "Zadanie") + " zostanie przerwane. To, co serwer już zapisał, zostaje.",
                        run: function () { AdminState.jobAction(row.id, "cancel") }})
                }})
            return a
        case "roots":
            var r = row.kind === "roms" ? [{label: "SZUKAJ NOWYCH GIER", primary: true, run: function () { AdminState.scanRoot(row.id) }}] : []
            if (row.missing > 0 || (row.files === 0 && row.games > 0))
                r.push({label: "USUŃ Z LISTY BRAKUJĄCE GRY", danger: true, run: function () {
                    root.ask({title: "Usunąć z listy gry bez plików?", button: "USUŃ BRAKUJĄCE",
                        note: row.path + "\nBrakujące pliki: " + row.missing + ". Jeśli dysk jest tylko odłączony, najpierw go podłącz i wybierz „Szukaj nowych gier”. Gry bez plików znikną graczom z biblioteki razem z wyborem wersji.",
                        run: function () { AdminState.forgetMissing(row.id) }})
                }})
            r.push({label: "USUŃ Z LISTY", danger: true, run: function () {
                root.ask({title: "Usunąć folder z listy?", button: "USUŃ Z LISTY",
                    note: row.path + "\nZ listy można usunąć tylko folder, w którym serwer nie znalazł żadnych gier. Folder z grami zostanie na liście i nic z niego nie zniknie.",
                    run: function () { AdminState.deleteRoot(row.id) }})
            }})
            return r
        case "gogextras":
            var x = []
            if (row.decision !== "include" && row.decision !== "include_admin")
                x.push({label: "POBIERZ", primary: true, run: function () { AdminState.gogExtraDecision(row.productId, row.extraId, true) }})
            if (row.decision !== "exclude_admin")
                x.push({label: "POMIŃ", primary: false, run: function () { AdminState.gogExtraDecision(row.productId, row.extraId, false) }})
            return x
        case "platforms":
            return [{label: "SZUKAJ NOWYCH GIER", primary: true, run: function () { AdminState.scanPlatform(row.id) }},
                    {label: "WYBIERZ EMULATOR", primary: false, run: function () { root.platformId = root.platformId === row.id ? "" : row.id }}]
        case "emulators":
            var e = []
            if (row.pendingId > 0) {
                e.push({label: "ZATWIERDŹ NOWĄ WERSJĘ", primary: true, run: function () { AdminState.approveEmulator(row.id, row.pendingId, row.pendingSha) }})
                e.push({label: "ODRZUĆ NOWĄ WERSJĘ", danger: true, run: function () { AdminState.emulatorAction(row.id, row.pendingId, "reject") }})
            }
            if (row.manualCore)
                e.push({label: row.onTop ? "ZATWIERDŹ NOWĄ WERSJĘ" : "AKTUALIZUJ", primary: true, run: function () { AdminState.updateCore(row.id) }})
            if (row.releaseId > 0 && row.previous)
                e.push({label: "COFNIJ DO " + row.previous, danger: true, run: function () {
                    root.ask({title: "Cofnąć " + row.title + " do wersji " + row.previous + "?", button: "COFNIJ WERSJĘ",
                        note: "Gracze dostaną wersję " + row.previous + " zamiast " + row.version + ". Zapisy zostają, ale zapis z nowszej wersji może się w starszej nie wczytać.",
                        run: function () { AdminState.emulatorAction(row.id, row.releaseId, "revoke") }})
                }})
            return e
        case "intervals": return [{label: "−",
                                  run: function () { if (row.value > row.min) AdminState.setSetting(row.key, row.value - 1) }},
                                 {label: "+",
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
            color: Theme.accentPixel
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
                            color: Theme.progress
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
                color: Theme.background; border.color: Theme.surfaceRaised
                Rectangle {
                    height: parent.height; radius: 7
                    width: parent.width * Math.min(1, Math.max(0, AdminState.current.fraction || 0))
                    color: Theme.progress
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

    Item {  // okno potwierdzenia nad całym panelem; kliknięcia obok nie trafiają w przyciski pod spodem
        anchors.fill: parent
        visible: root.question !== null
        MouseArea { anchors.fill: parent; hoverEnabled: true; onWheel: (e) => e.accepted = true }
        Loader {
            id: askLoader
            anchors.fill: parent
            active: root.question !== null
            onLoaded: item.focusStart()
            sourceComponent: OptionsDialog {
                objectName: "ask"
                title: root.question ? root.question.title : ""
                note: root.question ? root.question.note : ""
                confirmText: root.question ? root.question.button : ""
                danger: root.question !== null && root.question.safe !== true
                careful: true
                allowEmpty: true
                showTotal: false
                size: 16
                onConfirmed: root.answer(true)
                onCanceled: root.answer(false)
            }
        }
    }
}
