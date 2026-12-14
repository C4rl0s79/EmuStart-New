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
    signal installExtras(var skipped)
    signal chooseExtras(var skipped)
    signal chooseDlcs(var dlcs)
    signal repair()
    signal play()
    signal remove(bool removeGame, var extrasRemove)
    signal cancel()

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
    // Otwarte okno: "" = brak, "install", "dlc", "extras", "remove".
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
                               : "Języki gry",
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
                                        : extras === "installed" ? ["install", "uninstall"]
                                        : ["install"]
    readonly property var extrasActions: jobActive || !hasPackage || pkgState === "installing" ? []
                                         : (extrasFiles.length > 0 && extras !== "" ? ["extras"] : [])
                                           .concat(extras === "installed" ? ["extras_open"] : [])
    readonly property var dlcActions: !jobActive && hasPackage && pkgState === "installed" && dlcs.length > 0
                                      ? ["dlc"] : []
    readonly property var actions: stateActions.concat(dlcActions, extrasActions, ["close"])

    function buttonFor(name) {
        return {cancel: cancelButton, play: playButton, uninstall: uninstallButton, repair: repairButton,
                resume: resumeButton, install: installButton, dlc: dlcButton, extras: extrasButton, extras_open: extrasOpen,
                close: closeButton}[name]
    }
    function focusFirst() {
        if (dialogKind !== "")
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
        if (a === "back") {
            page.closed()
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

        Column {
            anchors.left: cover.right
            anchors.leftMargin: AppState.tv ? 60 * page.u : 40
            anchors.right: parent.right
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
            // Flow, nie Row: przy wąskim oknie przyciski schodzą do następnej linii zamiast znikać za krawędzią.
            Flow {
                objectName: "actions"
                width: parent.width
                spacing: 24 * page.u
                ActionButton { id: installButton; objectName: "install"; text: "ZAINSTALUJ"; size: AppState.tv ? 36 * page.u : 24
                               visible: page.actions.indexOf("install") >= 0; onActivated: page.openDialog("install") }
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
                ActionButton { id: dlcButton; objectName: "dlc"; text: "DLC…"; primary: false
                               size: AppState.tv ? 28 * page.u : 18
                               visible: page.actions.indexOf("dlc") >= 0; onActivated: page.openDialog("dlc") }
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
                      : !page.hasPackage ? "Ta gra nie ma jeszcze pakietu do instalacji na tym komputerze." : ""
                color: Theme.textMuted
                font.family: Theme.bodyFont
                font.pixelSize: page.bodySize
                textFormat: Text.PlainText
            }
            JobBar {
                width: parent.width
                visible: page.jobActive || AppState.jobMessage.length > 0
                size: page.bodySize
            }
            Text {
                objectName: "description"
                width: parent.width
                text: page.loaded ? page.view.description : ""
                color: Theme.text
                font.family: Theme.bodyFont
                font.pixelSize: page.bodySize
                lineHeight: 1.25
                wrapMode: Text.WordWrap
                maximumLineCount: 10
                elide: Text.ElideRight
                textFormat: Text.PlainText
            }
        }

        HintsBar {
            visible: AppState.tv
            anchors.bottom: parent.bottom
            textSize: page.bodySize
            hints: [{button: "A", label: "Wybierz"}, {button: "B", label: "Wróć"}]
        }

        Text {
            visible: !AppState.tv
            anchors.bottom: parent.bottom
            text: "Esc — wróć do biblioteki"
            color: Theme.textMuted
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
                   : "Odinstalowanie: " + (page.game ? page.game.title : "")
            sections: page.dialogSections
            chosen: page.dialogDefaults
            // Instalacja bez DLC i extras albo usunięcie wszystkich DLC to też wybór.
            allowEmpty: page.dialogKind === "install" || page.dialogKind === "dlc"
            confirmText: page.dialogKind === "install" ? "ZAINSTALUJ"
                         : page.dialogKind === "dlc" ? "ZAPISZ WYBÓR"
                         : page.dialogKind === "extras" ? (page.extras === "installed" ? "ZAPISZ WYBÓR" : "POBIERZ")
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
}
