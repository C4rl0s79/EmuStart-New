import QtQuick

// Strona gry (8-13): logo, główna akcja zależna od stanu pakietu (GRAJ, ZAINSTALUJ, gra z dysku, WZNÓW, w trakcie zadania
// ANULUJ), pod nią wszystkie czynności i opis, z prawej ramka ze szczegółami. X = ulubione, B wraca. Wybór (języki, DLC,
// extras) i to, co usunąć, w osobnych oknach (`OptionsDialog`).
FocusScope {
    id: page

    property var game: null  // wiersz biblioteki (gameId, title, system, year)
    property var view: ({})  // AppState.game: package, state, description; pusty = jeszcze się ładuje
    property bool jobActive: false
    signal closed()
    signal install(var languages, bool withExtras, var extrasSkipped, var dlcs)  // dlcs: undefined = wszystkie
    signal adopt()
    signal installExtras(var skipped)
    signal chooseExtras(var skipped)
    signal chooseDlcs(var dlcs)
    signal chooseTask(string key)
    signal chooseVersion(string key)
    signal chooseEmulator(string key)
    signal repair()
    signal update()
    signal play()
    signal retry()
    signal remove(bool removeGame, var extrasRemove)
    signal cancel()
    signal chooseArt(string kind, bool animated, string ref)
    property bool artOpen: false
    property string grouping: ""  // collections / series
    property bool describing: false  // poprawianie dopasowania opisu (8-70)
    property bool regrouping: false  // rozłączanie i łączenie wydań (8-75)
    property bool savesOpen: false
    property string picking: ""  // version / emulator

    readonly property real u: AppState.tv ? Theme.tvScale(width, height) : 1
    readonly property real bodySize: AppState.tv ? Theme.tvText * u : 18
    readonly property bool touch: AppState.touch
    readonly property bool side: touch && width > height  // okładka i główna akcja po lewej
    readonly property bool loaded: view !== undefined && view.gameId !== undefined
    readonly property string pkgState: loaded ? view.state : ""
    readonly property bool hasPackage: loaded && view.package.length > 0
    // Extras: "" = brak, "available" = na serwerze, "installed" = na dysku.
    readonly property string extras: loaded && view.extras ? view.extras : ""
    readonly property var extrasFiles: loaded && view.extrasFiles ? view.extrasFiles : []
    readonly property var languages: loaded && view.languages ? view.languages : []
    readonly property var dlcs: loaded && view.dlcs ? view.dlcs : []  // [{id, title, bytes, selected}]
    readonly property var launchTasks: loaded && view.launchTasks ? view.launchTasks : []  // [{key, label}]
    readonly property string selectedTask: loaded && view.selectedTask ? view.selectedTask : ""
    readonly property var versions: loaded && view.versions ? view.versions : []  // wersje ROM-u [{key, label}]
    // Otwarte okno: "" = brak, "install", "adopt", "dlc", "extras", "remove", "variant".
    property string dialogKind: ""
    // Pytanie „oryginał czy tłumaczenie” (7-15): wybór zapisuje wersję na koncie, a po odświeżeniu gry rusza to, co gracz
    // nacisnął. `awaited` = wersja, na którą czeka start.
    property bool askTranslation: false
    property string awaited: ""
    // Odświeżenie danych nie zamyka okien; zamyka je inna gra albo inny stan jej plików.
    property string openFor: ""
    onViewChanged: {
        var now = loaded ? view.gameId + "|" + view.state + "|" + (view.found || "") : ""
        var other = now !== openFor
        openFor = now
        if (other) { dialogKind = ""; picking = ""; askTranslation = false; describing = false; regrouping = false }
        var start = awaited !== "" && loaded && view.versionChoice === awaited
        if (other || start) awaited = ""
        if (start) Qt.callLater(page.runMain)
    }
    onPickingChanged: awaited = ""
    function startMain() {
        if (view.translation) askTranslation = true
        else runMain()
    }
    function runMain() {
        if (mainAction === "install") openDialog("install")
        else if (mainAction === "adopt") openDialog("adopt")
        else if (mainAction === "resume") install([], false, [], undefined)
        else if (mainAction === "play") play()
        else if (mainAction === "retry") retry()
    }

    function extraLabel(f) { return f.name }
    function extrasItems(onlyOnDisk) {
        return extrasFiles.filter(function (f) { return !onlyOnDisk || f.selected })
                          .map(function (f) { return {key: f.path, label: f.name, bytes: f.bytes} })
    }
    // Wybór domyślny: zaznaczone jak w zapisie (na dysku) albo, przed pobraniem, wszystkie (stare wersje gry
    // pomija już serwer).
    function extrasDefault() {
        return extrasFiles.filter(function (f) { return f.selected }).map(function (f) { return f.path })
    }
    function dlcSection() {
        return {id: "dlc", title: "Dodatki do gry, DLC (" + dlcs.length + ")",
                items: dlcs.map(function (d) { return {key: d.id, label: d.title, bytes: d.bytes} })}
    }
    function dlcDefault() {
        return dlcs.filter(function (d) { return d.selected }).map(function (d) { return d.id })
    }
    // Funkcje, nie właściwości: okno otwiera się, zanim zależne właściwości się przeliczą.
    function dialogSections() {
        if (dialogKind === "install") {
            var s = []
            if (languages.length > 1)
                s.push({id: "lang", atLeastOne: true, single: view.singleLanguage === true,
                        title: view.singleLanguage === true
                               ? "Język gry — można wybrać tylko jeden (pliki języków tej gry się wykluczają)"
                               : "Języki gry — zainstalują się wszystkie zaznaczone; GŁÓWNY trafia do ustawień gry",
                        items: languages.map(function (l) {
                            return {key: l, label: Qt.locale(l).nativeLanguageName.toUpperCase()} })})
            if (dlcs.length > 0)
                s.push(dlcSection())
            if (extras === "available" && extrasFiles.length > 0)
                s.push({id: "extras", title: "Materiały dodatkowe (podręczniki, muzyka, grafiki)", items: extrasItems(false)})
            return s
        }
        if (dialogKind === "dlc")
            return [dlcSection()]
        if (dialogKind === "variant")
            return [{id: "variant", single: true, atLeastOne: true, title: "Jak uruchamiać grę",
                     items: launchTasks.map(function (t) { return {key: t.key, label: t.label} })}]
        if (dialogKind === "extras")
            return [{id: "extras", title: "Pliki do wyboru", items: extrasItems(false)}]
        if (dialogKind === "remove") {
            var r = []
            if (pkgState !== "none")
                r.push({id: "game", title: "Gra", items: [{key: "game", label: "GRA"}]})
            if (extras === "installed" && extrasFiles.length > 0)
                r.push({id: "extras", title: "Materiały dodatkowe na dysku", items: extrasItems(true)})
            return r
        }
        return []
    }
    function dialogDefaults() {
        var d = {}
        if (dialogKind === "install") {
            d.lang = languages.length > 0 ? [languages[0]] : []
            d.dlc = dlcDefault()
            d.extras = extrasDefault()
        } else if (dialogKind === "dlc") {
            d.dlc = dlcDefault()
        } else if (dialogKind === "variant") {
            d.variant = selectedTask.length > 0 ? [selectedTask]
                        : launchTasks.length > 0 ? [launchTasks[0].key] : []
        } else if (dialogKind === "extras") {
            d.extras = extrasDefault()
        } else if (dialogKind === "remove") {
            d.game = pkgState !== "none" ? ["game"] : []
            d.extras = extras === "installed" ? extrasDefault() : []
        }
        return d
    }
    // Zgoda Windows (UAC) dotyczy tylko gier GOG; gracz wie o niej, zanim okno się pojawi.
    readonly property string askNote: hasPackage && view.package.indexOf("gog:") === 0
                                      ? "Windows może zapytać o zgodę: potrzebują jej biblioteki i ustawienia gry." : ""
    function skippedOf(chosenExtras) {
        return extrasFiles.filter(function (f) { return chosenExtras.indexOf(f.path) < 0 })
                          .map(function (f) { return f.path })
    }
    // Rozmiar liczy rdzeń z planu pakietu; tu tylko słowa.
    function costText(c) {
        if (!c || c.disk === undefined) return ""
        function gb(b) { return b < 1e9 ? Math.max(1, Math.round(b / 1e6)) + " MB" : (b / 1e9).toLocaleString(Qt.locale("pl_PL"), "f", 1) + " GB" }
        return "Pobieranie: ok. " + gb(c.download) + " · na dysku: ok. " + gb(c.disk)
               + (c.free < 0 ? "" : c.free < c.disk
                  ? "\n" + (c.drive ? "Na dysku " + c.drive : "Na urządzeniu") + " brakuje " + gb(c.disk - c.free) + (c.drive ? ". Zwolnij miejsce albo wybierz inny folder w Ustawieniach, w dziale „Miejsce na gry”." : ". Zwolnij miejsce.")
                  : " · wolne " + (c.drive ? "na " + c.drive + " " : "") + gb(c.free))
    }
    function openDialog(kind) {
        dialogKind = kind
        // Gra bez wyboru (jeden język, bez extras): instalacja od razu, bez pustego okna.
        if (kind === "install" && dialogSections().length === 0) {
            dialogKind = ""
            install([], false, [], undefined)
        }
    }
    function confirmDialog(chosen) {
        var kind = dialogKind
        dialogKind = ""
        var ex = chosen.extras || []
        if (kind === "install")
            install(chosen.lang || [], ex.length > 0, ex.length > 0 ? skippedOf(ex) : [],
                    dlcs.length > 0 ? (chosen.dlc || []) : undefined)
        else if (kind === "adopt")
            adopt()
        else if (kind === "dlc")
            chooseDlcs(chosen.dlc || [])
        else if (kind === "variant" && (chosen.variant || []).length > 0)
            chooseTask(chosen.variant[0])
        else if (kind === "extras" && extras === "installed")
            chooseExtras(skippedOf(ex))
        else if (kind === "extras")
            installExtras(skippedOf(ex))
        else
            remove((chosen.game || []).length > 0, ex)
    }

    readonly property string mainAction: jobActive ? "cancel"
                                         : !loaded && view && view.failed ? "retry"
                                         : !hasPackage ? ""
                                         : pkgState === "installed" ? "play"
                                         : pkgState === "installing" ? "resume"
                                         : view.found ? "adopt"  // pliki gry są na dysku (6b-18)
                                         : "install"
    // Główny rząd; powrót jako przycisk tylko tam, gdzie nie ma pada z B.
    readonly property var actions: (mainAction !== "" ? [mainAction] : []).concat(AppState.tv ? [] : ["close"])
    readonly property var options: {
        var out = []
        function add(key, label) { out.push({key: key, label: label}) }
        var idle = !jobActive && hasPackage
        var installed = pkgState === "installed"
        if (idle && installed && view.hasUpdate === true)
            add("update", "Zaktualizuj")
        add("collections", "Kolekcje")
        add("series", "Seria")
        add("art", "Grafiki")
        if (AppState.admin && page.game && page.game.gameId.indexOf("emu:") === 0) {
            add("description", "Popraw opis")
            add("releases", "Popraw wydania")
        }
        if (!jobActive && versions.length > 1)
            add("version", "Wydanie gry")
        if (idle && installed && launchTasks.length > 1)
            add("variant", "Sposób uruchomienia")
        if (!jobActive && view.emulated === true) {
            add("saves", "Zapisy")
            add("emulator", "Emulator")
        }
        if (idle && installed && dlcs.length > 0)
            add("dlc", "Dodatki (DLC) " + dlcDefault().length + "/" + dlcs.length)
        if (idle && pkgState !== "installing" && extrasFiles.length > 0 && extras !== "")
            add("extras", "Materiały dodatkowe")
        if (idle && pkgState !== "installing" && extras === "installed")
            add("extras_open", "Folder materiałów")
        if (idle && installed && view.package.indexOf("gog:") === 0)
            add("repair", view.unfinished === true ? "Dokończ przygotowanie" : "Sprawdź i napraw")
        if (idle && installed && view.savesFolder === true)
            add("saves_folder", "Folder zapisów")
        if (idle && installed && view.package.indexOf("steam:") !== 0)  // to robi sam Steam
            add("uninstall", "Odinstaluj")
        else if (idle && pkgState === "installing")
            add("uninstall", "Usuń pobrane pliki")
        else if (idle && pkgState === "none" && !view.found && extras === "installed")
            add("remove_extras", "Usuń materiały dodatkowe")
        return out
    }
    readonly property var icons: ({collections: "collections", series: "series", art: "art", saves: "saves", saves_folder: "saves", emulator: "emulator",
                                   version: "version", uninstall: "uninstall", remove_extras: "uninstall", update: "update"})
    function runOption(key) {
        if (key === "repair") repair()
        else if (key === "update") update()
        else if (key === "saves_folder") AppState.chooseFolder("gogsaves." + view.package.substring(4))
        else if (key === "extras_open") Qt.openUrlExternally(view.extrasUrl)
        else if (key === "art") artOpen = true
        else if (key === "saves") savesOpen = true
        else if (key === "description") describing = true
        else if (key === "releases") regrouping = true
        else if (key === "collections" || key === "series") grouping = key
        else if (key === "version" || key === "emulator") picking = key
        else openDialog(key === "uninstall" || key === "remove_extras" ? "remove" : key)
    }

    // Ulubione to zwykła kolekcja konta o tej nazwie.
    readonly property string favorites: "Ulubione"
    property bool favorite: false
    function refreshFavorite() {
        favorite = game !== null && AppState.library.collectionChoices(game.gameId).some(function (c) {
            return c.on && c.key.toLowerCase() === favorites.toLowerCase() })
    }
    function toggleFavorite() {
        if (!game) return
        favorite = !favorite  // od razu: drugie naciśnięcie liczy się od tego wyboru
        AppState.setCollection(game.gameId, favorites, favorite)
    }
    onGameChanged: refreshFavorite()
    Connections { target: AppState; function onGroupsChanged() { page.refreshFavorite() } }

    function buttonFor(name) {
        return {cancel: cancelButton, retry: retryButton, adopt: adoptButton, play: playButton, resume: resumeButton, install: installButton,
                close: closeButton, favorite: favoriteButton}[name]
    }
    function buttons() {
        var out = actions.map(buttonFor).concat([favoriteButton])
        for (var i = 0; i < optionButtons.count; ++i)
            if (optionButtons.itemAt(i)) out.push(optionButtons.itemAt(i))
        return out
    }
    // Fokus wraca na przycisk, który otworzył okno; gdy go już nie ma, na główną akcję.
    property string focusKey: ""
    // Funkcja, nie właściwość: `onDialogKindChanged` czytałoby jeszcze starą wartość.
    function covered() { return dialogKind !== "" || artOpen || savesOpen || picking !== "" || grouping !== "" || askTranslation || describing || regrouping }
    function restoreFocus() {
        if (covered())
            return
        var all = buttons()
        var last = all.find(function (b) { return b.visible && b.objectName === focusKey })
        ;(last || all[0]).forceActiveFocus()
    }
    onActionsChanged: { focusKey = ""; restoreFocus() }
    onOptionsChanged: Qt.callLater(restoreFocus)  // przyciski powstają od nowa
    onDialogKindChanged: restoreFocus()
    Component.onCompleted: restoreFocus()

    Keys.onPressed: (event) => {
        var a = Input.action(event)
        var items = buttons()
        var from = Input.focused(items)
        // Na pulpicie strzałki przewijają też opis: przewinięty najpierw wraca na początek, dopiero potem „w górę”
        // zmienia linię przycisków. W TV wybierają tylko przyciski, a opis ma prawą gałkę (8-67).
        var scrolls = !AppState.tv && descFlick.scrollable
        var next = from && (a === "down" || (a === "up" && (!scrolls || descFlick.contentY <= 0))) ? Input.vertical(items, from, a === "down") : null
        if (a === "back") {
            page.closed()
        } else if (next) {
            next.forceActiveFocus()
        } else if (a === "options") {
            toggleFavorite()
        } else if ((a === "up" || a === "down") && scrolls) {
            descFlick.scrollBy((a === "down" ? 1 : -1) * Math.round(page.bodySize * 1.25 * 5))  // 5 linii; całe piksele (contentY się zaokrągla)
        } else if ((a === "left" || a === "right") && from) {
            items[Math.max(0, Math.min(items.length - 1, items.indexOf(from) + (a === "right" ? 1 : -1)))].forceActiveFocus()
        } else {
            return
        }
        event.accepted = true
    }

    Connections {
        target: AppState
        property real rest: 0  // `contentY` ma całe piksele, a powolny ruch to ułamki
        function onScrolled(amount) {
            if (page.covered() || !descFlick.scrollable) return
            var lines = ({slow: 10, fast: 40})[AppState.settings.scrollSpeed] || 20  // na sekundę przy pełnym wychyleniu
            rest += amount * lines * page.bodySize * 1.25
            var step = Math.trunc(rest)
            rest -= step
            descFlick.scrollBy(step)
        }
    }

    Backdrop {
        objectName: "backdrop"
        anchors.fill: parent
        picture: page.game && page.game.hero ? page.game.hero : ""
        gameId: page.game ? page.game.gameId : ""
        title: page.game ? page.game.title : ""
        year: page.game && page.game.year ? page.game.year : 0
    }

    Item {
        anchors.fill: parent
        id: body
        anchors.margins: page.touch ? 12 : AppState.tv ? parent.height * 0.05 : 40
        anchors.leftMargin: page.touch ? 20 : anchors.margins
        anchors.rightMargin: page.touch ? 20 : anchors.margins
        anchors.topMargin: page.touch ? 12 : 24 * page.u  // treść zaraz przy górnej krawędzi

        TouchBar.IconButton { visible: page.touch; button: "B"; icon: "back"; label: "Wstecz" }
        Column {
            id: sidePanel
            visible: page.touch
            x: page.side ? 64 : (body.width - width) / 2
            width: page.side ? Math.min((body.height - 80) * 0.75, body.width * 0.3) : page.touch ? Math.min(body.height * 0.22, body.width - 136) : 0
            spacing: 12
            CoverTile {
                objectName: "detailsCover"
                visible: page.touch
                width: parent.width
                height: width / 0.75
                title: page.game ? page.game.title : ""
                system: page.game ? page.game.system : ""
                cover: page.game && page.game.cover ? page.game.cover : ""
                gameId: page.game ? page.game.gameId : ""
                textSize: 18
            }
        }

        // Przyciemnione tło pod tekstem: szczegóły i opis czytelne na każdym obrazie.
        component Panel: Rectangle {
            radius: 12 * page.u
            color: Qt.rgba(Theme.surface.r, Theme.surface.g, Theme.surface.b, 0.88)
            border.color: Theme.surfaceRaised
        }

        // Ramka ze szczegółami: tylko pola, które są znane.
        Panel {
            id: factsPanel
            objectName: "facts"
            visible: !page.touch && factsColumn.rows.length > 0
            anchors.right: parent.right
            anchors.top: parent.top
            width: Math.min(400 * page.u, parent.width * 0.32)
            height: Math.min(factsColumn.height + 2 * factsColumn.y, infoColumn.height)
            clip: true
            Column {
                id: factsColumn
                x: 22 * page.u
                y: 18 * page.u
                width: parent.width - 2 * x
                spacing: 10 * page.u
                readonly property var rows: {
                    var out = []
                    function add(k, v) { if (v) out.push({k: k, v: v}) }
                    if (page.game) add("System", page.game.system)
                    if (!page.loaded)
                        return out
                    var v = page.view
                    add("Wydanie", v.version)
                    if (page.launchTasks.length > 1)
                        add("Sposób uruchomienia", (page.launchTasks.find(function (t) { return t.key === page.selectedTask }) || page.launchTasks[0]).label)
                    add("Emulator", v.emulator)
                    add("Zapisy", v.savesPlace === "synced" ? (AppState.phase !== "offline" ? "Synchronizowane z serwerem" : "Na tym komputerze; wyślę je po połączeniu z serwerem")
                                  : v.savesPlace === "registry" ? "Tylko na tym komputerze: gra trzyma je w rejestrze Windows"
                                  : v.savesPlace === "unknown" ? "Tylko na tym komputerze: program nie zna ich miejsca. Możesz je wskazać przyciskiem „Folder zapisów”." : "")
                    add("Gatunki", v.genres ? v.genres.join(", ") : "")
                    var d = v.releaseDate ? Date.fromLocaleString(Qt.locale("C"), v.releaseDate, "yyyy-MM-dd") : null
                    add("Data wydania", !d ? "" : isNaN(d.getTime()) ? v.releaseDate : d.toLocaleDateString(Qt.locale("pl_PL"), "d MMMM yyyy"))
                    add("Studio", v.developer)
                    add("Wydawca", v.publisher)
                    return out
                }
                Repeater {
                    model: factsColumn.rows
                    Column {
                        id: fact
                        required property var modelData
                        readonly property string text: modelData.k + ": " + modelData.v
                        objectName: "fact_" + modelData.k
                        width: factsColumn.width
                        Text {
                            text: fact.modelData.k
                            color: Theme.textMuted
                            font.family: Theme.bodyFont
                            font.pixelSize: page.bodySize * 0.85
                            textFormat: Text.PlainText
                        }
                        Text {
                            width: parent.width
                            text: fact.modelData.v
                            color: Theme.text
                            font.family: Theme.bodyFont
                            font.pixelSize: page.bodySize
                            wrapMode: Text.Wrap  // nazwa pliku bywa jednym długim słowem
                            textFormat: Text.PlainText
                        }
                    }
                }
            }
        }

        Column {
            id: infoColumn
            anchors.left: page.side ? sidePanel.right : parent.left
            anchors.leftMargin: page.side ? 20 : 0
            anchors.right: factsPanel.visible ? factsPanel.left : parent.right
            anchors.rightMargin: factsPanel.visible ? 40 * page.u : 0
            anchors.top: parent.top
            anchors.topMargin: page.touch && !page.side ? sidePanel.height + 12 : 0
            anchors.bottom: parent.bottom
            anchors.bottomMargin: page.touch ? 52 : AppState.tv ? 70 * page.u : 40  // podpowiedzi na dole
            spacing: page.touch ? 10 : 16 * page.u
            Image {
                id: logo
                objectName: "detailsLogo"
                width: Math.min(parent.width, 620 * page.u)
                height: status === Image.Ready ? Math.min(150 * page.u, width * implicitHeight / implicitWidth) : 150 * page.u
                source: page.game && page.game.logo ? page.game.logo : ""
                visible: !page.touch && source.toString() !== "" && status !== Image.Error
                fillMode: Image.PreserveAspectFit
                horizontalAlignment: Image.AlignLeft
                verticalAlignment: Image.AlignTop
                asynchronous: true
                sourceSize.height: Math.ceil(150 * page.u)
            }
            Text {
                objectName: "detailsTitle"
                visible: !logo.visible
                width: parent.width
                text: page.game ? page.game.title.toUpperCase() : ""
                color: Theme.text
                font.family: Theme.displayFont
                font.pixelSize: AppState.tv ? 30 * page.u : 32
                wrapMode: Text.WordWrap
                textFormat: Text.PlainText
            }
            Text {
                text: !page.game ? "" : page.game.system + (page.game.year ? "  ·  " + page.game.year : "")
                      + (page.pkgState === "installed" ? "  ·  zainstalowana" : page.pkgState === "installing" && !page.jobActive ? "  ·  instalacja przerwana" : "")
                color: Theme.accentPixel
                font.family: Theme.bodyFont
                font.pixelSize: page.bodySize
                textFormat: Text.PlainText
            }
            ButtonRow {
                objectName: "actions"
                parent: page.side ? sidePanel : infoColumn
                visible: page.actions.length > 0
                spacing: page.bodySize * 0.7
                component Main: ActionButton {
                    size: page.side && text.length > 10 ? page.bodySize : page.bodySize * 1.4
                    width: page.side ? sidePanel.width : page.touch && page.actions.length === 1 ? infoColumn.width : implicitWidth
                    height: page.touch ? 68 : implicitHeight
                    visible: page.actions.indexOf(objectName) >= 0
                    onActiveFocusChanged: if (activeFocus) page.focusKey = objectName
                }
                Main { id: installButton; objectName: "install"; text: "ZAINSTALUJ"; onActivated: page.startMain() }
                Main { id: adoptButton; objectName: "adopt"; text: page.touch ? "UŻYJ GRY Z DYSKU" : "WYKORZYSTAJ GRĘ Z DYSKU"; onActivated: page.startMain() }
                Main { id: retryButton; objectName: "retry"; text: "SPRÓBUJ PONOWNIE"; onActivated: page.startMain() }
                Main { id: resumeButton; objectName: "resume"; text: "WZNÓW INSTALACJĘ"; onActivated: page.startMain() }
                Main { id: playButton; objectName: "play"; text: "GRAJ"; onActivated: page.startMain() }
                Main { id: cancelButton; objectName: "cancel"; text: "ANULUJ"; primary: false; quiet: true; onActivated: page.cancel() }
                Main { id: closeButton; objectName: "close"; text: "Wróć do biblioteki"; primary: false; quiet: true; onActivated: page.closed() }
            }
            ButtonRow {
                objectName: "options"
                spacing: page.touch ? 8 : page.bodySize * 0.5
                component Option: ActionButton {
                    size: page.bodySize * (page.touch ? 0.88 : 1.05)
                    primary: false
                    quiet: true
                    onActiveFocusChanged: if (activeFocus) page.focusKey = objectName
                }
                Option {
                    id: favoriteButton
                    objectName: "favorite"
                    text: page.touch ? "Ulubiona" : page.favorite ? "★" : "☆"
                    icon: page.touch ? "favorite" : ""
                    iconFilled: page.favorite
                    Accessible.role: Accessible.Button
                    Accessible.name: page.favorite ? "Usuń z ulubionych" : "Dodaj do ulubionych"
                    onActivated: page.toggleFavorite()
                }
                Repeater {
                    id: optionButtons
                    model: page.options
                    Option {
                        required property var modelData
                        objectName: "option_" + modelData.key
                        text: modelData.label
                        icon: page.touch ? page.icons[modelData.key] || "more" : ""
                        onActivated: page.runOption(modelData.key)
                    }
                }
            }
            Text {
                objectName: "status"
                width: parent.width
                wrapMode: Text.WordWrap
                visible: text.length > 0
                text: !page.loaded ? (page.view && page.view.failed ? "Nie udało się wczytać gry. " + page.view.failed : "Wczytuję szczegóły…")
                      : page.view.problem ? page.view.problem
                      : !page.hasPackage ? "Ta gra nie ma jeszcze pakietu do instalacji na tym komputerze."
                      : page.actions.indexOf("adopt") >= 0
                        ? (page.view.found === "same" ? "Gra jest już na dysku, w tej samej wersji co na serwerze. Program sprawdzi jej pliki."
                           : page.view.found === "other" ? "Gra jest już na dysku, ale w innej wersji niż na serwerze. Program pobierze tylko różnice."
                           : "Gra jest już na dysku. Program sprawdzi jej pliki i pobierze brakujące.")
                          + " Pliki zmienione ręcznie (np. mody) wrócą do oryginału."
                      : page.view.unfinished === true && !page.jobActive
                        ? "Gra wymaga dokończenia przygotowania: Windows zapyta o zgodę na instalację jej bibliotek i ustawień."
                      : page.mainAction === "install" ? page.costText(page.view.cost)
                      : ""
                color: Theme.textMuted
                font.family: Theme.bodyFont
                font.pixelSize: page.bodySize
                textFormat: Text.PlainText
            }
            JobBar {
                width: parent.width
                // W TV także zadania w tle: pulpit pokazuje je na dole biblioteki.
                visible: page.jobActive || (AppState.tv && AppState.jobActive) || AppState.jobMessage.length > 0
                size: page.bodySize
            }
            // Cały opis w wolnym miejscu; dłuższy przewija się strzałkami / padem góra-dół i kółkiem myszy.
            Panel {
                id: descPanel
                objectName: "descriptionPanel"
                readonly property real pad: 18 * page.u
                visible: descText.text !== ""
                width: parent.width
                height: Math.max(0, Math.min(descText.height + 2 * pad, infoColumn.height - y))
                Flickable {
                    id: descFlick
                    objectName: "descriptionArea"
                    anchors.fill: parent
                    anchors.margins: descPanel.pad
                    contentHeight: descText.height
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    SmoothWheel { id: descWheel; target: descFlick }
                    readonly property bool scrollable: contentHeight > height + 1
                    function scrollBy(dy) {
                        descWheel.stop()
                        contentY = Math.max(0, Math.min(contentHeight - height, contentY + dy))
                    }
                    Text {
                        id: descText
                        objectName: "description"
                        width: descFlick.width - (page.touch || descFlick.scrollable ? page.bodySize : 0)
                        text: page.loaded ? page.view.description : ""
                        color: Theme.text
                        font.family: Theme.bodyFont
                        font.pixelSize: page.bodySize
                        lineHeight: 1.25
                        wrapMode: Text.WordWrap
                        textFormat: Text.PlainText
                    }
                    Rectangle {  // pasek przewijania: widać, że opis ma ciąg dalszy
                        visible: descFlick.scrollable
                        x: descFlick.width - width
                        y: descFlick.contentY + descFlick.height * descFlick.visibleArea.yPosition
                        width: page.bodySize * 0.35
                        height: descFlick.height * descFlick.visibleArea.heightRatio
                        radius: width / 2
                        color: Theme.textMuted
                    }
                }
            }
        }

        // Dotyk: szczegóły gry w jednym przesuwanym rzędzie.
        ListView {
            objectName: "factChips"
            visible: page.touch && !AppState.padActive
            anchors.left: infoColumn.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: 42
            orientation: ListView.Horizontal
            spacing: 8
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            model: page.touch ? factsColumn.rows.filter(function (f) { return f.k !== "System" }) : []
            delegate: Rectangle {
                id: chip
                required property var modelData
                readonly property bool opens: modelData.k === "Wydanie" && page.options.some(function (o) { return o.key === "version" })
                objectName: "chip_" + modelData.k
                width: chipText.width + 28
                height: 42
                radius: 21
                color: Theme.surfaceRaised
                Row {
                    id: chipText
                    x: 14
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 8
                    Text { text: chip.modelData.k; color: Theme.textMuted; font.family: Theme.bodyFont; font.pixelSize: 15; textFormat: Text.PlainText }
                    Text { text: chip.modelData.v + (chip.opens ? "  ›" : ""); color: Theme.text; font.family: Theme.bodyFont; font.pixelSize: 15; textFormat: Text.PlainText }
                }
                MouseArea { anchors.fill: parent; enabled: chip.opens; onClicked: page.runOption("version") }
            }
        }

        HintsBar {
            visible: AppState.tv && (!page.touch || AppState.padActive)
            anchors.bottom: parent.bottom
            textSize: page.bodySize
            hints: descFlick.scrollable
                   ? [{button: "A", label: "Wybierz"}, {button: "X", label: page.favorite ? "Usuń z ulubionych" : "Do ulubionych"}, Input.queueHint, {button: "PRAWA GAŁKA", label: "Przewiń opis"}, {button: "B", label: "Wróć"}]
                   : [{button: "A", label: "Wybierz"}, {button: "X", label: page.favorite ? "Usuń z ulubionych" : "Do ulubionych"}, Input.queueHint, {button: "B", label: "Wróć"}]
        }

        Text {
            visible: !AppState.tv
            anchors.bottom: parent.bottom
            text: descFlick.scrollable ? "↑↓ — przewiń opis    F2 — ulubione    Esc — wróć do biblioteki" : "F2 — ulubione    Esc — wróć do biblioteki"
            color: Theme.textMuted
            textFormat: Text.PlainText
            font.family: Theme.bodyFont
            font.pixelSize: 15
        }
    }

    Loader {
        anchors.fill: parent
        active: page.savesOpen
        focus: active
        sourceComponent: SavesMenu {
            gameId: page.game ? page.game.gameId : ""
            size: page.bodySize
            onClosed: page.savesOpen = false
        }
        onLoaded: item.forceActiveFocus()
        onActiveChanged: if (!active) page.restoreFocus()
    }

    // Kolekcje: naciśnięcie dodaje albo usuwa grę, lista zostaje otwarta. Seria: jedno naciśnięcie wybiera i zamyka.
    Loader {
        anchors.fill: parent
        active: page.grouping !== ""
        focus: active
        sourceComponent: MoreMenu {
            id: groupMenu
            readonly property bool collections: page.grouping === "collections"
            readonly property string gameId: page.game ? page.game.gameId : ""
            objectName: "groupMenu"
            title: collections ? "KOLEKCJE" : "SERIA"
            size: page.bodySize
            placeholder: collections ? "Nowa kolekcja" : "Inna seria"
            // 8-54: miejsce w serii; te polecenia nie zamykają listy.
            function moves() {
                var spot = AppState.library.seriesPlace(gameId)
                if (!spot.count) return []
                var out = [{key: "move:-1", label: "Wcześniej w serii", value: spot.place + " z " + spot.count},
                           {key: "move:1", label: "Później w serii", value: ""}]
                if (spot.manual) out.push({key: "move:0", label: "Przywróć kolejność według dat", value: ""})
                return out
            }
            function refresh() {
                var row = current
                var lib = AppState.library
                if (collections) {
                    items = lib.collectionChoices(gameId).map(function (c) { return {key: c.key, label: c.label, value: c.on ? "✓" : ""} })
                } else {
                    var mode = lib.seriesMode(gameId)
                    items = [{key: "auto", label: "Automatycznie", value: mode === "auto" ? "✓" : ""},
                             {key: "none", label: "Bez serii", value: mode === "none" ? "✓" : ""}]
                        .concat(moves())
                        .concat(lib.seriesChoices(gameId).map(function (c) { return {key: "own:" + c.key, label: c.label, value: c.on ? "✓" : ""} }))
                }
                current = Math.max(0, Math.min(row, items.length - 1))
            }
            onChosen: (key) => {
                if (collections) {
                    AppState.setCollection(gameId, key, items[current].value === "")
                    return
                }
                if (key.indexOf("move:") === 0) {
                    AppState.moveInSeries(gameId, Number(key.substring(5)))
                    return
                }
                page.grouping = ""
                if (key.indexOf("own:") === 0) AppState.setSeries(gameId, "own", key.substring(4))
                else AppState.setSeries(gameId, key)
            }
            onTyped: (text) => {
                if (collections) {
                    AppState.setCollection(gameId, text, true)
                } else {
                    page.grouping = ""
                    AppState.setSeries(gameId, "own", text)
                }
            }
            onClosed: page.grouping = ""
            Component.onCompleted: { refresh(); if (items.length === 0) toField() }
            Connections { target: AppState; function onGroupsChanged() { groupMenu.refresh() } function onSettingsChanged() { groupMenu.refresh() } }
        }
        onLoaded: if (!item.activeFocus) item.forceActiveFocus()
        onActiveChanged: if (!active) page.restoreFocus()
    }

    // 8-70: administrator wskazuje właściwą grę w bazie opisów; działa u wszystkich graczy.
    Loader {
        anchors.fill: parent
        active: page.describing
        sourceComponent: MoreMenu {
            id: describeMenu
            readonly property string gameId: page.game ? page.game.gameId : ""
            property var found: null
            property string asked: ""
            objectName: "describeMenu"
            title: "POPRAW OPIS"
            size: page.bodySize
            placeholder: "Wpisz nazwę gry"
            note: found === null ? "Szukam…"
                  : found.error ? found.error
                  : "Serwer szuka opisu pod nazwą: " + found.title + ". Wybierz właściwą grę. Zmiana działa u wszystkich graczy, a nowy opis pojawi się po kilku minutach."
                    + (found.items.length === 0 ? " Nie ma takiej gry na liście, wpisz inną nazwę." : "")
            function search(text) { asked = text; found = null; items = []; AppState.findDescription(gameId, text) }
            onChosen: (key) => {
                page.describing = false
                if (key === "auto") AppState.setDescription(gameId, "", 0)
                else if (key === "typed") AppState.setDescription(gameId, asked, 0)
                else {
                    var one = found.items[Number(key)]
                    AppState.setDescription(gameId, one.title, one.id)
                }
            }
            onTyped: (text) => search(text)
            onClosed: page.describing = false
            Component.onCompleted: search("")
            Connections {
                target: AppState
                function onDescriptionFound(id, result) {
                    if (id !== describeMenu.gameId || result.query !== describeMenu.asked) return
                    describeMenu.found = result
                    if (result.error) return
                    describeMenu.items = result.items.map(function (c, i) { return {key: String(i), label: c.title, value: c.year > 0 ? String(c.year) : ""} })
                        .concat(describeMenu.asked !== "" ? [{key: "typed", label: "Szukaj pod nazwą: " + describeMenu.asked, value: ""}] : [])
                        .concat(result.manual ? [{key: "auto", label: "Dopasuj automatycznie", value: ""}] : [])
                    describeMenu.current = 0
                    if (describeMenu.items.length > 0) describeMenu.toList()
                    else describeMenu.toField()
                }
            }
        }
        onLoaded: if (!item.activeFocus) item.forceActiveFocus()
        onActiveChanged: if (!active) page.restoreFocus()
    }

    // 8-75: administrator rozłącza wydania i łączy je z inną grą; działa u wszystkich graczy.
    Loader {
        anchors.fill: parent
        active: page.regrouping
        sourceComponent: MoreMenu {
            id: releaseMenu
            readonly property string gameId: page.game ? page.game.gameId : ""
            property var found: null
            property var release: null  // wybrane wydanie; null = lista wydań
            property string asked: ""
            objectName: "releaseMenu"
            title: "POPRAW WYDANIA"
            size: page.bodySize
            placeholder: release ? "Połącz z grą: wpisz jej nazwę" : ""
            note: found === null ? "Szukam…"
                  : found.releases.length === 0 ? "Tej gry nie ma już na liście."
                  : !release ? "Wybierz wydanie, które jest w złym miejscu."
                  : asked === "" ? release.title + ". Zmiana działa u wszystkich graczy. Pliki i zapisy zostają."
                  : found.items.length > 0 ? release.title + ". Wybierz grę, do której należy."
                  : "Nie ma takiej gry na tej platformie, wpisz inną nazwę."
            function search(text) { asked = text; found = null; items = []; AppState.findReleases(gameId, text) }
            function show() {
                if (!release) {
                    items = found.releases.map(function (r) { return {key: r.id, label: r.title, value: ""} })
                } else if (asked !== "") {
                    items = found.items.map(function (g) { return {key: "to:" + g.id, label: g.title, value: ""} })
                } else {
                    items = (found.releases.length > 1 ? [{key: "alone", label: "Pokaż jako osobną grę", value: ""}] : [])
                        .concat([{key: "auto", label: "Łącz automatycznie", value: ""}])
                }
                current = 0
                if (items.length > 0) toList()
                else toField()
            }
            onChosen: (key) => {
                if (!release) {
                    release = found.releases.filter(function (r) { return r.id === key })[0]
                    show()
                    return
                }
                var moved = release.id
                page.regrouping = false
                if (key.indexOf("to:") === 0) AppState.setRelease(moved, "join", key.substring(3))
                else AppState.setRelease(moved, key)
                if (key.indexOf("to:") === 0 && moved === gameId) page.closed()  // tej gry nie ma już na liście
            }
            onTyped: (text) => search(text)
            onClosed: page.regrouping = false
            Component.onCompleted: search("")
            Connections {
                target: AppState
                function onReleasesFound(id, result) {
                    if (id !== releaseMenu.gameId || result.query !== releaseMenu.asked) return
                    releaseMenu.found = result
                    if (result.releases.length === 1) releaseMenu.release = result.releases[0]
                    releaseMenu.show()
                }
            }
        }
        onLoaded: if (!item.activeFocus) item.forceActiveFocus()
        onActiveChanged: if (!active) page.restoreFocus()
    }

    // Wersja ROM-u i emulator: jedno naciśnięcie wybiera i zamyka. Pierwsza pozycja = wybór serwera.
    Loader {
        anchors.fill: parent
        active: page.picking !== ""
        focus: active
        sourceComponent: MoreMenu {
            readonly property bool version: page.picking === "version"
            readonly property bool chosenHere: page.view.emulatorSource === "game"
            readonly property string mark: version ? "wybrana" : "wybrany"
            readonly property string choice: version ? page.view.versionChoice || "" : chosenHere ? page.view.emulatorKey || "" : ""
            objectName: "versionMenu"
            title: version ? "WYDANIE GRY" : "EMULATOR TEJ GRY"
            note: version ? "" : "Serwer pobierze wybrany rdzeń. Stany zapisu mogą nie pasować do innego rdzenia."
            size: page.bodySize
            items: [{key: "", label: "Automatycznie", value: choice === "" ? mark : ""}].concat((version ? page.versions : page.view.emulators || []).map(function (v) {
                return {key: v.key, label: v.label, value: v.key === choice ? mark : ""} }))
                .concat(!version && page.view.emulatorKey ? [{key: "open", label: "Otwórz emulator bez gry", value: "zmiana ustawień"}] : [])
            onChosen: (key) => {
                var kind = page.picking
                page.picking = ""
                if (key === "open") { AppState.openEmulator(page.view.emulatorKey); return }
                if (kind === "version") page.chooseVersion(key)
                else page.chooseEmulator(key)
            }
            onClosed: page.picking = ""
            Component.onCompleted: current = Math.max(0, items.findIndex(function (i) { return i.key === choice }))
        }
        onLoaded: item.forceActiveFocus()
        onActiveChanged: if (!active) page.restoreFocus()
    }

    Loader {
        anchors.fill: parent
        active: page.askTranslation
        focus: active
        sourceComponent: MoreMenu {
            readonly property var offer: page.view.translation || {translated: {key: "", lang: ""}, original: {key: "", lang: ""}}
            objectName: "translationMenu"
            title: "W JAKIM JĘZYKU GRAĆ?"
            size: page.bodySize
            items: [{key: offer.translated.key, label: "Tłumaczenie fanowskie: " + AppState.languageName(offer.translated.lang), value: ""},
                    {key: offer.original.key, label: "Oryginał: " + AppState.languageName(offer.original.lang), value: ""}]
            onChosen: (key) => {
                page.askTranslation = false
                page.awaited = key
                page.chooseVersion(key)
            }
            onClosed: page.askTranslation = false
        }
        onLoaded: item.forceActiveFocus()
        onActiveChanged: if (!active) page.restoreFocus()
    }

    // Okno wyboru nad ekranem gry; zamknięcie oddaje fokus rzędowi akcji.
    Loader {
        anchors.fill: parent
        active: page.dialogKind !== ""
        sourceComponent: OptionsDialog {
            objectName: "optionsDialog"
            focus: true
            size: page.bodySize
            title: page.dialogKind === "adopt" ? "Wykorzystaj grę z dysku: " + (page.game ? page.game.title : "")
                   : page.dialogKind === "install" ? "Instalacja: " + (page.game ? page.game.title : "")
                   : page.dialogKind === "dlc" ? "Dodatki do gry: " + (page.game ? page.game.title : "")
                   : page.dialogKind === "extras" ? "Materiały dodatkowe: " + (page.game ? page.game.title : "")
                   : page.dialogKind === "variant" ? "Sposób uruchomienia: " + (page.game ? page.game.title : "")
                   : page.pkgState === "none" ? "Usunięcie materiałów dodatkowych: " + (page.game ? page.game.title : "")
                   : page.pkgState === "installing" ? "Usunięcie pobranych plików: " + (page.game ? page.game.title : "")
                   : "Odinstalowanie: " + (page.game ? page.game.title : "")
            // Instalacja bez DLC i extras albo usunięcie wszystkich DLC to też wybór.
            allowEmpty: page.dialogKind === "install" || page.dialogKind === "dlc" || page.dialogKind === "adopt"
            careful: page.dialogKind === "remove" || page.dialogKind === "adopt"
            confirmText: page.dialogKind === "install" ? "ZAINSTALUJ"
                         : page.dialogKind === "adopt" ? "SPRAWDŹ I UŻYJ"
                         : page.dialogKind === "dlc" ? "ZAPISZ WYBÓR"
                         : page.dialogKind === "extras" ? (page.extras === "installed" ? "ZAPISZ WYBÓR" : "POBIERZ")
                         : page.dialogKind === "variant" ? "WYBIERZ"
                         : page.pkgState !== "installed" ? "USUŃ ZAZNACZONE"
                         : "ODINSTALUJ ZAZNACZONE"
            note: page.dialogKind === "adopt"
                    ? "Folder: " + (page.view.foundDir || "") + ". Program sprawdzi pliki w tym folderze i pobierze z serwera brakujące albo inne. "
                      + "Pliki zmienione ręcznie (np. mody) wrócą do oryginału. " + page.askNote
                  : page.dialogKind === "install" ? (installNote !== "" ? installNote + "\n" : "") + page.askNote
                  : page.dialogKind === "remove" && page.pkgState === "installing"
                    ? "Następna instalacja zacznie pobieranie od początku. Pliki, które były w folderze wcześniej, zostają."
                  : page.dialogKind === "remove" ? "Odznaczone pliki zostają na dysku. " + (page.pkgState !== "none" ? page.askNote : "")
                  : page.dialogKind === "dlc" ? "Odznaczone DLC zostaną usunięte z dysku."
                  : page.dialogKind === "extras" && page.extras === "installed"
                    ? "Odznaczone pliki zostaną usunięte z dysku." : ""
            readonly property string installNote: page.dialogKind !== "install" ? ""
                : page.costText(AppState.installCost.package === page.view.package ? AppState.installCost : page.view.cost)
            showTotal: installNote === ""
            onChosenChanged: if (page.dialogKind === "install" && sections.length > 0)
                AppState.measureInstall(page.view.package, chosen.lang || [], page.dlcs.length > 0 ? chosen.dlc || [] : undefined,
                                        page.extrasFiles.reduce(function (sum, f) { return sum + ((chosen.extras || []).indexOf(f.path) >= 0 ? f.bytes : 0) }, 0))
            onConfirmed: (chosen) => page.confirmDialog(chosen)
            onCanceled: page.dialogKind = ""
        }
        onLoaded: {
            item.sections = page.dialogSections()  // raz: odświeżenie gry nie zmienia otwartego okna
            item.chosen = page.dialogDefaults()
            Qt.callLater(function () { if (item) item.focusStart() })  // po ustaleniu widoczności przycisków
        }
    }

    Loader {
        anchors.fill: parent
        active: page.artOpen
        sourceComponent: ArtPicker {
            objectName: "artPicker"
            focus: true
            game: page.game
            onClosed: page.artOpen = false
            onChosen: (kind, animated, ref) => page.chooseArt(kind, animated, ref)
        }
        onActiveChanged: if (!active) page.restoreFocus()
    }
}
