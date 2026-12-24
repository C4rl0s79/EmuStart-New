import QtQuick

// Szczegóły gry: tło, okładka, tytuł, opis z serwera i jedna główna akcja zależna od stanu pakietu (GRAJ, ZAINSTALUJ,
// PRZYŁĄCZ, WZNÓW, w trakcie zadania ANULUJ). Reszta czynności jest pod „WIĘCEJ…” (`MoreMenu`, na padzie też X), B
// wraca. Wybór (języki, DLC, extras) i to, co usunąć, w osobnych oknach (`OptionsDialog`).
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
    signal chooseEmulator(string key, bool system)
    signal repair()
    signal play()
    signal remove(bool removeGame, var extrasRemove)
    signal cancel()
    signal chooseArt(string kind, bool animated, string ref)
    property bool artOpen: false
    property bool moreOpen: false
    property string grouping: ""  // collections / series
    property bool savesOpen: false
    property string picking: ""  // version / emulator / systemEmulator

    readonly property real u: AppState.tv ? Theme.tvScale(width, height) : 1
    readonly property real bodySize: AppState.tv ? Theme.tvText * u : 18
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
    // Otwarte okno: "" = brak, "install", "dlc", "extras", "remove", "variant".
    property string dialogKind: ""
    // Pytanie „oryginał czy tłumaczenie” (7-15): wybór zapisuje wersję na koncie, a po odświeżeniu gry rusza to, co gracz
    // nacisnął. `awaited` = wersja, na którą czeka start.
    property bool askTranslation: false
    property string awaited: ""
    onViewChanged: {
        dialogKind = ""; moreOpen = false; picking = ""; askTranslation = false
        var start = awaited !== "" && loaded && view.versionChoice === awaited
        awaited = ""
        if (start) Qt.callLater(page.runMain)
    }
    onPickingChanged: awaited = ""
    function startMain() {
        if (view.translation) askTranslation = true
        else runMain()
    }
    function runMain() {
        if (mainAction === "install") openDialog("install")
        else if (mainAction === "adopt") adopt()
        else if (mainAction === "resume") install([], false, [], undefined)
        else if (mainAction === "play") play()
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
        return {id: "dlc", title: "DLC (" + dlcs.length + ")",
                items: dlcs.map(function (d) { return {key: d.id, label: d.title, bytes: d.bytes} })}
    }
    function dlcDefault() {
        return dlcs.filter(function (d) { return d.selected }).map(function (d) { return d.id })
    }
    readonly property var dialogSections: {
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
                s.push({id: "extras", title: "Extras (podręczniki, muzyka, grafiki)", items: extrasItems(false)})
            return s
        }
        if (dialogKind === "dlc")
            return [dlcSection()]
        if (dialogKind === "variant")
            return [{id: "variant", single: true, atLeastOne: true, title: "Wariant uruchomienia",
                     items: launchTasks.map(function (t) { return {key: t.key, label: t.label} })}]
        if (dialogKind === "extras")
            return [{id: "extras", title: "Pliki extras", items: extrasItems(false)}]
        if (dialogKind === "remove") {
            var r = []
            if (pkgState !== "none")
                r.push({id: "game", title: "Gra", items: [{key: "game", label: "GRA"}]})
            if (extras === "installed" && extrasFiles.length > 0)
                r.push({id: "extras", title: "Extras na dysku", items: extrasItems(true)})
            return r
        }
        return []
    }
    readonly property var dialogDefaults: {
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
    function skippedOf(chosenExtras) {
        return extrasFiles.filter(function (f) { return chosenExtras.indexOf(f.path) < 0 })
                          .map(function (f) { return f.path })
    }
    function openDialog(kind) {
        dialogKind = kind
        // Gra bez wyboru (jeden język, bez extras): instalacja od razu, bez pustego okna.
        if (kind === "install" && dialogSections.length === 0) {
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
                                         : !hasPackage ? ""
                                         : pkgState === "installed" ? "play"
                                         : pkgState === "installing" ? "resume"
                                         : view.found ? "adopt"  // pliki gry są na dysku (6b-18)
                                         : "install"
    // Przyciski na ekranie; powrót jako przycisk tylko tam, gdzie nie ma pada z B.
    readonly property var actions: (mainAction !== "" ? [mainAction] : []).concat(["more"], AppState.tv ? [] : ["close"])
    readonly property var moreItems: {
        var out = []
        function add(group, key, label, value, opens) { out.push({group: group, key: key, label: label, value: value || "", opens: opens === true}) }
        var idle = !jobActive && hasPackage
        var installed = pkgState === "installed"
        if (idle && installed && view.package.indexOf("gog:") === 0)
            add("Gra", "repair", "Sprawdź i napraw pliki")
        if (idle && installed && launchTasks.length > 1) {
            var task = launchTasks.find(function (t) { return t.key === selectedTask }) || launchTasks[0]
            add("Gra", "variant", "Wariant uruchomienia", task.label, true)
        }
        if (!jobActive && versions.length > 1)
            add("Gra", "version", "Wersja gry", view.version || "", true)
        if (!jobActive && view.emulated === true)
            add("Gra", "saves", "Zapisy", "", true)
        if (!jobActive && view.emulated === true) {
            add("Gra", "emulator", "Emulator tej gry", view.emulatorSource === "game" ? view.emulator || "" : "Automatycznie", true)
            add("Gra", "systemEmulator", "Emulator całego systemu", view.emulatorSource === "game" ? "" : view.emulator || "", true)
        }
        if (idle && installed && dlcs.length > 0)
            add("Gra", "dlc", "DLC", dlcDefault().length + " z " + dlcs.length, true)
        if (idle && pkgState !== "installing" && extrasFiles.length > 0 && extras !== "")
            add("Gra", "extras", "Extras", (extras === "installed" ? extrasDefault().length + " z " : "") + extrasFiles.length, true)
        if (idle && pkgState !== "installing" && extras === "installed")
            add("Gra", "extras_open", "Otwórz folder extras")
        add("Gra", "collections", "Kolekcje", "", true)
        add("Gra", "series", "Seria", "", true)
        add("Wygląd", "art", "Zmień grafiki", "", true)
        if (idle && installed)
            add("Dysk", "uninstall", "Odinstaluj", "", true)
        else if (idle && pkgState === "none" && !view.found && extras === "installed")
            add("Dysk", "remove_extras", "Usuń extras", "", true)
        return out
    }
    function runMore(key) {
        moreOpen = false
        if (key === "repair") repair()
        else if (key === "extras_open") Qt.openUrlExternally(view.extrasUrl)
        else if (key === "art") artOpen = true
        else if (key === "saves") savesOpen = true
        else if (key === "collections" || key === "series") grouping = key
        else if (key === "version" || key === "emulator" || key === "systemEmulator") picking = key
        else openDialog(key === "uninstall" || key === "remove_extras" ? "remove" : key)
    }

    function buttonFor(name) {
        return {cancel: cancelButton, adopt: adoptButton, play: playButton, resume: resumeButton, install: installButton,
                more: moreButton, close: closeButton}[name]
    }
    function focusFirst() {
        if (dialogKind === "" && !artOpen && !moreOpen && !savesOpen && picking === "" && grouping === "" && !askTranslation)
            buttonFor(actions[0]).forceActiveFocus()
    }
    onActionsChanged: focusFirst()
    onDialogKindChanged: focusFirst()
    Component.onCompleted: focusFirst()

    Keys.onPressed: (event) => {
        var a = Input.action(event)
        var items = actions.map(buttonFor)
        var from = Input.focused(items)
        // Przewinięty opis najpierw wraca na początek, dopiero potem „w górę” zmienia linię przycisków.
        var next = from && (a === "down" || (a === "up" && descFlick.contentY <= 0)) ? Input.vertical(items, from, a === "down") : null
        if (a === "back") {
            page.closed()
        } else if (next) {
            next.forceActiveFocus()
        } else if (a === "options") {
            moreOpen = true
        } else if ((a === "up" || a === "down") && descFlick.scrollable) {
            descFlick.scrollBy((a === "down" ? 1 : -1) * Math.round(page.bodySize * 1.25 * 5))  // 5 linii; całe piksele (contentY się zaokrągla)
        } else if (a === "left" || a === "right") {
            for (var i = 0; i < actions.length; ++i) {
                if (buttonFor(actions[i]).activeFocus) {
                    var j = Math.max(0, Math.min(actions.length - 1, i + (a === "right" ? 1 : -1)))
                    buttonFor(actions[j]).forceActiveFocus()
                    break
                }
            }
        } else {
            return
        }
        event.accepted = true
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
        anchors.margins: AppState.tv ? parent.height * 0.05 : 40

        CoverTile {
            id: cover
            objectName: "detailsCover"
            atTop: true
            width: height * 2 / 3  // typowa okładka wypełnia ramkę; inne przylegają do góry
            height: parent.height * 0.62
            title: page.game ? page.game.title : ""
            system: page.game ? page.game.system : ""
            cover: page.game && page.game.cover ? page.game.cover : ""
            gameId: page.game ? page.game.gameId : ""
            textSize: AppState.tv ? 22 * page.u : 20
        }

        // Szczegóły pod okładką: tylko pola, które serwer zna.
        Column {
            id: factsColumn
            objectName: "facts"
            y: cover.shownHeight + 24 * page.u
            width: cover.width
            spacing: 10 * page.u
            readonly property var rows: {
                if (!page.loaded)
                    return []
                var v = page.view
                var out = []
                if (v.version && page.versions.length > 1) out.push({k: "Wersja", v: v.version})
                if (v.developer) out.push({k: "Studio", v: v.developer})
                if (v.publisher) out.push({k: "Wydawca", v: v.publisher})
                if (v.releaseDate) {
                    var d = Date.fromLocaleString(Qt.locale("C"), v.releaseDate, "yyyy-MM-dd")
                    out.push({k: "Data wydania",
                              v: isNaN(d.getTime()) ? v.releaseDate : d.toLocaleDateString(Qt.locale("pl_PL"), "d MMMM yyyy")})
                }
                if (v.genres && v.genres.length > 0) out.push({k: "Gatunki", v: v.genres.join(", ")})
                return out
            }
            Repeater {
                model: factsColumn.rows
                Item {
                    id: fact
                    required property var modelData
                    readonly property string text: modelData.k + ": " + modelData.v
                    objectName: "fact_" + modelData.k
                    width: factsColumn.width
                    height: factValue.implicitHeight
                    Text {
                        text: fact.modelData.k
                        color: Theme.textMuted
                        font: factValue.font
                        textFormat: Text.PlainText
                    }
                    Text {
                        id: factValue
                        x: page.bodySize * 6.2
                        width: parent.width - x
                        text: fact.modelData.v
                        color: Theme.text
                        font.family: Theme.bodyFont
                        font.pixelSize: page.bodySize * 0.88
                        wrapMode: Text.WordWrap
                        textFormat: Text.PlainText
                    }
                }
            }
        }

        Column {
            id: infoColumn
            anchors.left: cover.right
            anchors.leftMargin: AppState.tv ? 44 * page.u : 32
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.bottomMargin: AppState.tv ? 70 * page.u : 40  // podpowiedzi na dole
            spacing: 18 * page.u
            Text {
                objectName: "detailsTitle"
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
                spacing: page.bodySize * 0.7
                ActionButton { id: installButton; objectName: "install"; text: "ZAINSTALUJ"; size: page.bodySize * 1.25
                               visible: page.actions.indexOf("install") >= 0; onActivated: page.startMain() }
                ActionButton { id: adoptButton; objectName: "adopt"; text: "PRZYŁĄCZ"; size: page.bodySize * 1.25
                               visible: page.actions.indexOf("adopt") >= 0; onActivated: page.startMain() }
                ActionButton { id: resumeButton; objectName: "resume"; text: "WZNÓW INSTALACJĘ"; size: page.bodySize * 1.25
                               visible: page.actions.indexOf("resume") >= 0; onActivated: page.startMain() }
                ActionButton { id: playButton; objectName: "play"; text: "GRAJ"; size: page.bodySize * 1.25
                               visible: page.actions.indexOf("play") >= 0; onActivated: page.startMain() }
                ActionButton { id: cancelButton; objectName: "cancel"; text: "ANULUJ"; size: page.bodySize * 1.25; primary: false; quiet: true
                               visible: page.actions.indexOf("cancel") >= 0; onActivated: page.cancel() }
                ActionButton { id: moreButton; objectName: "more"; text: "Więcej…"; size: page.bodySize * 1.25; primary: false; quiet: true
                               visible: page.actions.indexOf("more") >= 0; onActivated: page.moreOpen = true }
                ActionButton { id: closeButton; objectName: "close"; text: "Wróć do biblioteki"; size: page.bodySize * 1.25; primary: false; quiet: true
                               visible: page.actions.indexOf("close") >= 0; onActivated: page.closed() }
            }
            Text {
                objectName: "status"
                width: parent.width
                wrapMode: Text.WordWrap
                visible: text.length > 0
                text: !page.loaded ? "Wczytuję szczegóły…"
                      : page.view.problem ? page.view.problem
                      : !page.hasPackage ? "Ta gra nie ma jeszcze pakietu do instalacji na tym komputerze."
                      : page.actions.indexOf("adopt") >= 0
                        ? (page.view.found === "same" ? "Gra jest już na dysku, w tej samej wersji co na serwerze. PRZYŁĄCZ sprawdzi jej pliki."
                           : page.view.found === "other" ? "Gra jest już na dysku, ale w innej wersji niż na serwerze. PRZYŁĄCZ pobierze tylko różnice."
                           : "Gra jest już na dysku. PRZYŁĄCZ sprawdzi jej pliki i pobierze brakujące.")
                          + " Pliki zmienione ręcznie (np. mody) wrócą do oryginału."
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
            Flickable {
                id: descFlick
                objectName: "descriptionArea"
                width: parent.width
                height: Math.max(0, infoColumn.height - y)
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
                    width: descFlick.width - (descFlick.scrollable ? page.bodySize : 0)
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

        HintsBar {
            visible: AppState.tv
            anchors.bottom: parent.bottom
            textSize: page.bodySize
            hints: descFlick.scrollable
                   ? [{button: "A", label: "Wybierz"}, {button: "X", label: "Więcej"}, {button: "↕", label: "Przewiń opis"}, {button: "B", label: "Wróć"}]
                   : [{button: "A", label: "Wybierz"}, {button: "X", label: "Więcej"}, {button: "B", label: "Wróć"}]
        }

        Text {
            visible: !AppState.tv
            anchors.bottom: parent.bottom
            text: descFlick.scrollable ? "↑↓ — przewiń opis    Esc — wróć do biblioteki" : "Esc — wróć do biblioteki"
            color: Theme.textMuted
            textFormat: Text.PlainText
            font.family: Theme.bodyFont
            font.pixelSize: 15
        }
    }

    Loader {
        anchors.fill: parent
        active: page.moreOpen
        focus: active
        sourceComponent: MoreMenu {
            objectName: "moreMenu"
            size: page.bodySize
            items: page.moreItems
            onChosen: (key) => page.runMore(key)
            onClosed: page.moreOpen = false
        }
        onLoaded: item.forceActiveFocus()
        onActiveChanged: if (!active) page.focusFirst()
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
        onActiveChanged: if (!active) page.focusFirst()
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
            function refresh() {
                var row = current
                var lib = AppState.library
                if (collections) {
                    items = lib.collectionChoices(gameId).map(function (c) { return {key: c.key, label: c.label, value: c.on ? "✓" : ""} })
                } else {
                    var mode = lib.seriesMode(gameId)
                    items = [{key: "auto", label: "Automatycznie", value: mode === "auto" ? "✓" : ""},
                             {key: "none", label: "Bez serii", value: mode === "none" ? "✓" : ""}]
                        .concat(lib.seriesChoices(gameId).map(function (c) { return {key: "own:" + c.key, label: c.label, value: c.on ? "✓" : ""} }))
                }
                current = Math.max(0, Math.min(row, items.length - 1))
            }
            onChosen: (key) => {
                if (collections) {
                    AppState.setCollection(gameId, key, items[current].value === "")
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
            Connections { target: AppState; function onGroupsChanged() { groupMenu.refresh() } }
        }
        onLoaded: if (!item.activeFocus) item.forceActiveFocus()
        onActiveChanged: if (!active) page.focusFirst()
    }

    // Wersja ROM-u i emulator: jedno naciśnięcie wybiera i zamyka. Pierwsza pozycja = wybór serwera.
    Loader {
        anchors.fill: parent
        active: page.picking !== ""
        focus: active
        sourceComponent: MoreMenu {
            readonly property bool version: page.picking === "version"
            readonly property bool chosenHere: page.view.emulatorSource === (page.picking === "emulator" ? "game" : "system")
            readonly property string mark: version ? "wybrana" : "wybrany"
            readonly property string choice: version ? page.view.versionChoice || "" : chosenHere ? page.view.emulatorKey || "" : ""
            objectName: "versionMenu"
            title: version ? "WERSJA GRY" : page.picking === "emulator" ? "EMULATOR TEJ GRY" : "EMULATOR SYSTEMU"
            size: page.bodySize
            items: [{key: "", label: "Automatycznie", value: choice === "" ? mark : ""}].concat((version ? page.versions : page.view.emulators || []).map(function (v) {
                return {key: v.key, label: v.label, value: v.key === choice ? mark : ""} }))
            onChosen: (key) => {
                var kind = page.picking
                page.picking = ""
                if (kind === "version") page.chooseVersion(key)
                else page.chooseEmulator(key, kind === "systemEmulator")
            }
            onClosed: page.picking = ""
            Component.onCompleted: current = Math.max(0, items.findIndex(function (i) { return i.key === choice }))
        }
        onLoaded: item.forceActiveFocus()
        onActiveChanged: if (!active) page.focusFirst()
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
        onActiveChanged: if (!active) page.focusFirst()
    }

    // Okno wyboru nad ekranem gry; zamknięcie oddaje fokus rzędowi akcji.
    Loader {
        anchors.fill: parent
        active: page.dialogKind !== ""
        sourceComponent: OptionsDialog {
            objectName: "optionsDialog"
            focus: true
            size: page.bodySize
            title: page.dialogKind === "install" ? "Instalacja: " + (page.game ? page.game.title : "")
                   : page.dialogKind === "dlc" ? "DLC: " + (page.game ? page.game.title : "")
                   : page.dialogKind === "extras" ? "Extras: " + (page.game ? page.game.title : "")
                   : page.dialogKind === "variant" ? "Wariant: " + (page.game ? page.game.title : "")
                   : page.pkgState === "none" ? "Usunięcie extras: " + (page.game ? page.game.title : "")
                   : "Odinstalowanie: " + (page.game ? page.game.title : "")
            sections: page.dialogSections
            chosen: page.dialogDefaults
            // Instalacja bez DLC i extras albo usunięcie wszystkich DLC to też wybór.
            allowEmpty: page.dialogKind === "install" || page.dialogKind === "dlc"
            confirmText: page.dialogKind === "install" ? "ZAINSTALUJ"
                         : page.dialogKind === "dlc" ? "ZAPISZ WYBÓR"
                         : page.dialogKind === "extras" ? (page.extras === "installed" ? "ZAPISZ WYBÓR" : "POBIERZ")
                         : page.dialogKind === "variant" ? "WYBIERZ"
                         : page.pkgState === "none" ? "USUŃ ZAZNACZONE"
                         : "ODINSTALUJ ZAZNACZONE"
            note: page.dialogKind === "remove" ? "Odznaczone extras zostają na dysku."
                  : page.dialogKind === "dlc" ? "Odznaczone DLC zostaną usunięte z dysku."
                  : page.dialogKind === "extras" && page.extras === "installed"
                    ? "Odznaczone pliki zostaną usunięte z dysku." : ""
            onConfirmed: (chosen) => page.confirmDialog(chosen)
            onCanceled: page.dialogKind = ""
        }
        onLoaded: Qt.callLater(function () { if (item) item.focusStart() })  // po ustaleniu widoczności przycisków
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
        onActiveChanged: if (!active) page.focusFirst()
    }
}
