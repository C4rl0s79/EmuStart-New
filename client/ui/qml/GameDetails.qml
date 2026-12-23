import QtQuick

// Szczegóły gry: okładka, tytuł, system, rok, opis z serwera (w TV 8–10 linii) i rząd akcji zależnych od stanu
// pakietu: GRAJ / ZAINSTALUJ / WZNÓW, NAPRAW, ODINSTALUJ, DLC…, EXTRAS…, OTWÓRZ EXTRAS, WRÓĆ DO BIBLIOTEKI; w
// trakcie zadania ANULUJ. Lewo/prawo między przyciskami, B wraca. Wybór (języki, DLC, extras) i to, co usunąć, w
// osobnych oknach (`OptionsDialog`) po ZAINSTALUJ, DLC…, EXTRAS… i ODINSTALUJ — ekran gry zostaje na akcje.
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
    signal repair()
    signal play()
    signal remove(bool removeGame, var extrasRemove)
    signal cancel()
    signal chooseArt(string kind, bool animated, string ref)
    property bool artOpen: false

    readonly property real u: AppState.tv ? height / 1080 : 1
    readonly property real bodySize: AppState.tv ? 28 * u : 18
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
    // Otwarte okno: "" = brak, "install", "dlc", "extras", "remove", "variant".
    property string dialogKind: ""
    onViewChanged: dialogKind = ""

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

    readonly property var stateActions: jobActive ? ["cancel"]
                                        : !hasPackage ? []
                                        : pkgState === "installed"
                                          ? (view.package.indexOf("gog:") === 0 ? ["play", "repair", "uninstall"]
                                                                                : ["play", "uninstall"])
                                        : pkgState === "installing" ? ["resume"]
                                        : view.found ? ["adopt"]  // pliki gry są na dysku (6b-18)
                                        : extras === "installed" ? ["install", "remove_extras"]  // gra niezainstalowana
                                        : ["install"]
    readonly property var extrasActions: jobActive || !hasPackage || pkgState === "installing" ? []
                                         : (extrasFiles.length > 0 && extras !== "" ? ["extras"] : [])
                                           .concat(extras === "installed" ? ["extras_open"] : [])
    readonly property var dlcActions: !jobActive && hasPackage && pkgState === "installed" && dlcs.length > 0
                                      ? ["dlc"] : []
    readonly property var variantActions: !jobActive && hasPackage && pkgState === "installed" && launchTasks.length > 1
                                          ? ["variant"] : []
    readonly property var actions: stateActions.concat(variantActions, dlcActions, extrasActions, ["art", "close"])

    function buttonFor(name) {
        return {cancel: cancelButton, adopt: adoptButton, play: playButton, uninstall: uninstallButton, remove_extras: removeExtrasButton,
                repair: repairButton, variant: variantButton,
                resume: resumeButton, install: installButton, dlc: dlcButton, extras: extrasButton, extras_open: extrasOpen, art: artButton,
                close: closeButton}[name]
    }
    function focusFirst() {
        if (dialogKind !== "" || artOpen)
            return
        if (actions.length > 0)
            buttonFor(actions[0]).forceActiveFocus()
        else
            page.forceActiveFocus()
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

    Item {
        anchors.fill: parent
        anchors.margins: AppState.tv ? parent.height * 0.05 : 40

        CoverTile {
            id: cover
            width: height * 0.75
            height: parent.height * (AppState.tv ? 0.72 : 0.7)
            title: page.game ? page.game.title : ""
            system: page.game ? page.game.system : ""
            cover: page.game && page.game.cover ? page.game.cover : ""
            textSize: AppState.tv ? 34 * page.u : 22
        }

        // Szczegóły pod okładką: tylko pola, które serwer zna.
        Column {
            id: factsColumn
            objectName: "facts"
            anchors.top: cover.bottom
            anchors.topMargin: 18 * page.u
            width: cover.width
            spacing: 6 * page.u
            readonly property var rows: {
                if (!page.loaded)
                    return []
                var v = page.view
                var out = []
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
                Text {
                    required property var modelData
                    objectName: "fact_" + modelData.k
                    width: factsColumn.width
                    text: modelData.k + ": " + modelData.v
                    color: Theme.textMuted
                    font.family: Theme.bodyFont
                    font.pixelSize: page.bodySize * 0.9
                    wrapMode: Text.WordWrap
                    textFormat: Text.PlainText
                }
            }
        }

        Column {
            id: infoColumn
            anchors.left: cover.right
            anchors.leftMargin: AppState.tv ? 60 * page.u : 40
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.bottomMargin: AppState.tv ? 90 * page.u : 40  // podpowiedzi na dole
            spacing: 18 * page.u
            Text {
                objectName: "detailsTitle"
                width: parent.width
                text: page.game ? page.game.title.toUpperCase() : ""
                color: Theme.text
                font.family: Theme.displayFont
                font.pixelSize: AppState.tv ? 56 * page.u : 36
                wrapMode: Text.WordWrap
                textFormat: Text.PlainText
            }
            Text {
                text: page.game ? page.game.system + (page.game.year ? "  ·  " + page.game.year : "") : ""
                color: Theme.accentPixel
                font.family: Theme.bodyFont
                font.pixelSize: page.bodySize
                textFormat: Text.PlainText
            }
            ButtonRow {
                objectName: "actions"
                spacing: 24 * page.u
                ActionButton { id: installButton; objectName: "install"; text: "ZAINSTALUJ"; size: AppState.tv ? 36 * page.u : 24
                               visible: page.actions.indexOf("install") >= 0; onActivated: page.openDialog("install") }
                ActionButton { id: adoptButton; objectName: "adopt"; text: "PRZYŁĄCZ"; size: AppState.tv ? 36 * page.u : 24
                               visible: page.actions.indexOf("adopt") >= 0; onActivated: page.adopt() }
                ActionButton { id: resumeButton; objectName: "resume"; text: "WZNÓW INSTALACJĘ"; size: AppState.tv ? 36 * page.u : 24
                               visible: page.actions.indexOf("resume") >= 0; onActivated: page.install([], false, [], undefined) }
                ActionButton { id: playButton; objectName: "play"; text: "GRAJ"; size: AppState.tv ? 36 * page.u : 24
                               visible: page.actions.indexOf("play") >= 0; onActivated: page.play() }
                ActionButton { id: repairButton; objectName: "repair"; text: "NAPRAW"; primary: false
                               size: AppState.tv ? 28 * page.u : 18
                               visible: page.actions.indexOf("repair") >= 0; onActivated: page.repair() }
                ActionButton { id: uninstallButton; objectName: "uninstall"; text: "ODINSTALUJ"; primary: false
                               size: AppState.tv ? 28 * page.u : 18
                               visible: page.actions.indexOf("uninstall") >= 0; onActivated: page.openDialog("remove") }
                ActionButton { id: removeExtrasButton; objectName: "remove_extras"; text: "USUŃ EXTRAS"; primary: false
                               size: AppState.tv ? 28 * page.u : 18
                               visible: page.actions.indexOf("remove_extras") >= 0; onActivated: page.openDialog("remove") }
                ActionButton { id: dlcButton; objectName: "dlc"; text: "DLC…"; primary: false
                               size: AppState.tv ? 28 * page.u : 18
                               visible: page.actions.indexOf("dlc") >= 0; onActivated: page.openDialog("dlc") }
                ActionButton { id: variantButton; objectName: "variant"; text: "WARIANT…"; primary: false
                               size: AppState.tv ? 28 * page.u : 18
                               visible: page.actions.indexOf("variant") >= 0; onActivated: page.openDialog("variant") }
                ActionButton { id: extrasButton; objectName: "extras"; text: "EXTRAS…"; primary: false
                               size: AppState.tv ? 28 * page.u : 18
                               visible: page.actions.indexOf("extras") >= 0; onActivated: page.openDialog("extras") }
                ActionButton { id: extrasOpen; objectName: "extras_open"; text: "OTWÓRZ EXTRAS"; primary: false
                               size: AppState.tv ? 28 * page.u : 18
                               visible: page.actions.indexOf("extras_open") >= 0
                               onActivated: Qt.openUrlExternally(page.view.extrasUrl) }
                ActionButton { id: cancelButton; objectName: "cancel"; text: "ANULUJ"; primary: false
                               size: AppState.tv ? 28 * page.u : 18
                               visible: page.actions.indexOf("cancel") >= 0; onActivated: page.cancel() }
                ActionButton { id: artButton; objectName: "art"; text: "GRAFIKI…"; primary: false
                               size: AppState.tv ? 28 * page.u : 18
                               visible: page.actions.indexOf("art") >= 0; onActivated: page.artOpen = true }
                ActionButton { id: closeButton; objectName: "close"; text: "WRÓĆ DO BIBLIOTEKI"; primary: false
                               size: AppState.tv ? 28 * page.u : 18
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
                   ? [{button: "A", label: "Wybierz"}, {button: "↕", label: "Przewiń opis"}, {button: "B", label: "Wróć"}]
                   : [{button: "A", label: "Wybierz"}, {button: "B", label: "Wróć"}]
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
            onChosen: (kind, animated, ref) => { page.artOpen = false; page.chooseArt(kind, animated, ref) }
        }
        onActiveChanged: if (!active) artButton.forceActiveFocus()
    }
}
