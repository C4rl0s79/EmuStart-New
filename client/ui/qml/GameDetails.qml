import QtQuick

// Szczegóły gry: okładka, tytuł, system, rok, opis z serwera (w TV 8–10 linii) i akcje zależne od stanu pakietu:
// ZAINSTALUJ / GRAJ + NAPRAW + ODINSTALUJ / WZNÓW; w trakcie zadania postęp i ANULUJ. Lewo/prawo między
// przyciskami, B wraca. Gra z kilkoma językami: rząd języków nad ZAINSTALUJ (góra/dół, Enter przełącza).
// Extras (pobrane przez serwer): przełącznik „Z EXTRAS” przy ZAINSTALUJ, POBIERZ / OTWÓRZ / WYBIERZ / USUŃ EXTRAS
// w każdym stanie gry, a ODINSTALUJ przy extras na dysku pyta, czy je zostawić. „Z EXTRAS”, POBIERZ i WYBIERZ
// otwierają listę plików extras w miejscu języków (Enter zaznacza; część extras to całe stare wersje gier).
FocusScope {
    id: page

    property var game: null  // wiersz biblioteki (gameId, title, system, year)
    property var view: ({})  // AppState.game: package, state, description; pusty = jeszcze się ładuje
    property bool jobActive: false
    signal closed()
    signal install(var languages, bool withExtras, var extrasSkipped)
    signal installExtras(var skipped)
    signal chooseExtras(var skipped)
    signal removeExtras()
    signal repair()
    signal play()
    signal uninstall(bool keepExtras)
    signal cancel()

    readonly property real u: AppState.tv ? height / 1080 : 1
    readonly property real bodySize: AppState.tv ? 28 * u : 18
    readonly property bool loaded: view !== undefined && view.gameId !== undefined
    readonly property string pkgState: loaded ? view.state : ""
    readonly property bool hasPackage: loaded && view.package.length > 0
    // Przyciski widoczne w bieżącym stanie, od lewej.
    readonly property string extras: loaded && view.extras ? view.extras : ""
    property bool withExtras: false
    property bool askExtras: false  // ODINSTALUJ wciśnięte przy extras na dysku: pytanie zamiast akcji
    property bool askRemoveExtras: false  // USUŃ EXTRAS: potwierdzenie
    // Lista plików extras: "" = zamknięta, "get" (POBIERZ), "install" („Z EXTRAS”), "change" (WYBIERZ).
    property string extrasPick: ""
    readonly property var extrasFiles: loaded && view.extrasFiles ? view.extrasFiles : []
    property var extrasChosen: []  // ścieżki wybranych plików
    onViewChanged: {
        askExtras = false
        askRemoveExtras = false
        extrasPick = ""
        extrasChosen = extrasFiles.filter(function (f) { return f.selected }).map(function (f) { return f.path })
    }
    function extrasSkipped() {
        return extrasFiles.filter(function (f) { return extrasChosen.indexOf(f.path) < 0 })
                          .map(function (f) { return f.path })
    }
    function toggleExtra(path) {
        var on = extrasChosen.indexOf(path) >= 0
        extrasChosen = extrasFiles.filter(function (f) { return f.path === path ? !on : extrasChosen.indexOf(f.path) >= 0 })
                                  .map(function (f) { return f.path })
    }
    function mb(bytes) {
        return (bytes / 1000000).toLocaleString(Qt.locale(), "f", bytes < 10000000 ? 1 : 0) + " MB"
    }
    readonly property real chosenBytes: {
        var sum = 0
        for (var i = 0; i < extrasFiles.length; ++i)
            if (extrasChosen.indexOf(extrasFiles[i].path) >= 0)
                sum += extrasFiles[i].bytes
        return sum
    }
    // Bez listy z serwera (pusta): POBIERZ od razu pobiera całość.
    function openExtras(mode) {
        if (extrasFiles.length === 0) {
            if (mode === "get")
                installExtras([])
            else if (mode === "install")
                withExtras = true
            return
        }
        extrasPick = mode
    }
    function confirmExtras() {
        var mode = extrasPick
        extrasPick = ""
        if (mode === "get")
            installExtras(extrasSkipped())
        else if (mode === "install")
            withExtras = true
        else
            chooseExtras(extrasSkipped())
    }
    readonly property var extrasActions: extras === "installed"
                                         ? ["extras_open"].concat(extrasFiles.length > 0 ? ["extras_choose"] : [], ["extras_remove"])
                                         : extras === "available" ? ["extras_get"] : []
    // Pytania i lista extras mają własne wyjście; poza nimi zawsze widoczny powrót do biblioteki.
    readonly property bool modal: !jobActive && (extrasPick !== "" || askRemoveExtras || askExtras)
    readonly property var actions: modal ? stateActions : stateActions.concat(["close"])
    readonly property var stateActions: jobActive ? ["cancel"]
                                   : extrasPick !== "" ? (extrasChosen.length > 0 ? ["extras_confirm", "extras_back"] : ["extras_back"])
                                   : askRemoveExtras ? ["remove_extras_yes", "remove_extras_no"]
                                   : askExtras ? ["keep_extras", "drop_extras", "back"]
                                   : !hasPackage ? []
                                   : pkgState === "installed"
                                     ? (view.package.indexOf("gog:") === 0 ? ["play", "repair", "uninstall"]
                                                                           : ["play", "uninstall"]).concat(extrasActions)
                                   : pkgState === "installing" ? ["resume"]
                                   : extras === "available" ? ["install", "extras_toggle", "extras_get"]
                                   : ["install"].concat(extrasActions)
    // Języki do wyboru (domyślny pierwszy) i wybór gracza w tej samej kolejności; pierwszy wybrany = główny.
    readonly property var languages: loaded && view.languages ? view.languages : []
    readonly property bool choosingLanguages: actions.indexOf("install") >= 0 && languages.length > 1
    property var chosen: []
    onLanguagesChanged: chosen = languages.length > 0 ? [languages[0]] : []

    function toggleLanguage(code) {
        var on = chosen.indexOf(code) >= 0
        if (on && chosen.length === 1)
            return  // co najmniej jeden język
        chosen = languages.filter(function (l) { return l === code ? !on : chosen.indexOf(l) >= 0 })
    }
    // Rząd wyboru nad przyciskami: języki albo pliki extras.
    readonly property bool choosing: choosingLanguages || extrasPick !== ""
    function languageButtons() {
        var row = extrasPick !== "" ? extrasRow : languageRow
        var out = []
        for (var i = 0; i < row.count; ++i)
            out.push(row.itemAt(i))
        return out
    }

    function buttonFor(name) {
        return {cancel: cancelButton, play: playButton, uninstall: uninstallButton, repair: repairButton,
                resume: resumeButton, install: installButton, extras_toggle: extrasToggle, extras_get: extrasGet,
                extras_open: extrasOpen, keep_extras: keepExtrasButton, drop_extras: dropExtrasButton,
                back: backButton, extras_choose: extrasChoose, extras_remove: extrasRemove,
                extras_confirm: extrasConfirm, extras_back: extrasBack, remove_extras_yes: removeExtrasYes,
                remove_extras_no: removeExtrasNo, close: closeButton}[name]
    }
    function focusFirst() {
        if (actions.length > 0)
            buttonFor(actions[0]).forceActiveFocus()
        else
            page.forceActiveFocus()
    }
    onActionsChanged: focusFirst()
    Component.onCompleted: focusFirst()

    Keys.onPressed: (event) => {
        var a = Input.action(event)
        if (a === "back" && extrasPick !== "") {
            extrasPick = ""
        } else if (a === "back") {
            page.closed()
        } else if (choosing && (a === "up" || a === "down")) {
            if (a === "up")
                languageButtons()[0].forceActiveFocus()
            else
                focusFirst()
        } else if (a === "left" || a === "right") {
            var langs = languageButtons()
            for (var k = 0; k < langs.length; ++k) {
                if (langs[k].activeFocus) {
                    langs[Math.max(0, Math.min(langs.length - 1, k + (a === "right" ? 1 : -1)))].forceActiveFocus()
                    event.accepted = true
                    return
                }
            }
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
            Text {
                visible: page.choosingLanguages
                text: "Języki gry:"
                color: Theme.textMuted
                font.family: Theme.bodyFont
                font.pixelSize: page.bodySize
                textFormat: Text.PlainText
            }
            Flow {
                objectName: "languages"
                width: parent.width
                visible: page.choosingLanguages
                spacing: 16 * page.u
                Repeater {
                    id: languageRow
                    model: page.choosingLanguages ? page.languages : []
                    ActionButton {
                        required property string modelData
                        objectName: "lang_" + modelData
                        readonly property bool on: page.chosen.indexOf(modelData) >= 0
                        // Znacznik ✓ obok koloru: wybór widać nie tylko po barwie.
                        text: (on ? "✓ " : "") + Qt.locale(modelData).nativeLanguageName.toUpperCase()
                        primary: on
                        size: AppState.tv ? 26 * page.u : 18
                        onActivated: page.toggleLanguage(modelData)
                    }
                }
            }
            Text {
                visible: page.extrasPick !== ""
                width: parent.width
                wrapMode: Text.WordWrap
                text: "Pliki extras (Enter zaznacza) — wybrane: " + page.mb(page.chosenBytes)
                      + (page.extrasPick === "change" ? ". Odznaczone pliki zostaną usunięte z dysku." : "")
                color: Theme.textMuted
                font.family: Theme.bodyFont
                font.pixelSize: page.bodySize
                textFormat: Text.PlainText
            }
            Flow {
                objectName: "extrasFiles"
                width: parent.width
                visible: page.extrasPick !== ""
                spacing: 16 * page.u
                Repeater {
                    id: extrasRow
                    model: page.extrasPick !== "" ? page.extrasFiles : []
                    ActionButton {
                        required property var modelData
                        objectName: "extra_" + modelData.name
                        readonly property bool on: page.extrasChosen.indexOf(modelData.path) >= 0
                        // Znacznik ✓ obok koloru: wybór widać nie tylko po barwie.
                        text: (on ? "✓ " : "") + modelData.name + "  " + page.mb(modelData.bytes)
                        primary: on
                        size: AppState.tv ? 24 * page.u : 16
                        onActivated: page.toggleExtra(modelData.path)
                    }
                }
            }
            Row {
                objectName: "actions"
                spacing: 24 * page.u
                ActionButton { id: installButton; objectName: "install"; text: "ZAINSTALUJ"; size: AppState.tv ? 36 * page.u : 24
                               visible: page.actions.indexOf("install") >= 0
                               onActivated: page.install(page.choosingLanguages ? page.chosen : [], page.withExtras,
                                                         page.withExtras ? page.extrasSkipped() : []) }
                // Znacznik ✓ obok koloru: wybór widać nie tylko po barwie.
                ActionButton { id: extrasToggle; objectName: "extras_toggle"; primary: page.withExtras
                               text: (page.withExtras ? "✓ " : "") + "Z EXTRAS ("
                                     + (page.extrasFiles.length > 0 ? page.mb(page.chosenBytes) : page.view.extrasMb + " MB") + ")"
                               size: AppState.tv ? 28 * page.u : 18
                               visible: page.actions.indexOf("extras_toggle") >= 0
                               onActivated: { if (page.withExtras) page.withExtras = false; else page.openExtras("install") } }
                ActionButton { id: resumeButton; objectName: "resume"; text: "WZNÓW INSTALACJĘ"; size: AppState.tv ? 36 * page.u : 24
                               visible: page.actions.indexOf("resume") >= 0; onActivated: page.install([], false) }
                ActionButton { id: playButton; objectName: "play"; text: "GRAJ"; size: AppState.tv ? 36 * page.u : 24
                               visible: page.actions.indexOf("play") >= 0; onActivated: page.play() }
                ActionButton { id: repairButton; objectName: "repair"; text: "NAPRAW"; primary: false
                               size: AppState.tv ? 28 * page.u : 18
                               visible: page.actions.indexOf("repair") >= 0; onActivated: page.repair() }
                ActionButton { id: uninstallButton; objectName: "uninstall"; text: "ODINSTALUJ"; primary: false
                               size: AppState.tv ? 28 * page.u : 18
                               visible: page.actions.indexOf("uninstall") >= 0
                               onActivated: { if (page.extras === "installed") page.askExtras = true; else page.uninstall(false) } }
                ActionButton { id: extrasGet; objectName: "extras_get"; primary: false
                               text: "POBIERZ EXTRAS (" + page.view.extrasMb + " MB)"
                               size: AppState.tv ? 28 * page.u : 18
                               visible: page.actions.indexOf("extras_get") >= 0; onActivated: page.openExtras("get") }
                ActionButton { id: extrasOpen; objectName: "extras_open"; text: "OTWÓRZ EXTRAS"; primary: false
                               size: AppState.tv ? 28 * page.u : 18
                               visible: page.actions.indexOf("extras_open") >= 0
                               onActivated: Qt.openUrlExternally(page.view.extrasUrl) }
                ActionButton { id: extrasChoose; objectName: "extras_choose"; text: "WYBIERZ EXTRAS"; primary: false
                               size: AppState.tv ? 28 * page.u : 18
                               visible: page.actions.indexOf("extras_choose") >= 0; onActivated: page.openExtras("change") }
                ActionButton { id: extrasRemove; objectName: "extras_remove"; text: "USUŃ EXTRAS"; primary: false
                               size: AppState.tv ? 28 * page.u : 18
                               visible: page.actions.indexOf("extras_remove") >= 0; onActivated: page.askRemoveExtras = true }
                ActionButton { id: extrasConfirm; objectName: "extras_confirm"
                               text: page.extrasPick === "get" ? "POBIERZ ZAZNACZONE (" + page.mb(page.chosenBytes) + ")"
                                     : page.extrasPick === "install" ? "GOTOWE" : "ZAPISZ WYBÓR"
                               size: AppState.tv ? 28 * page.u : 18
                               visible: page.actions.indexOf("extras_confirm") >= 0; onActivated: page.confirmExtras() }
                ActionButton { id: extrasBack; objectName: "extras_back"; text: "ANULUJ"; primary: false
                               size: AppState.tv ? 28 * page.u : 18
                               visible: page.actions.indexOf("extras_back") >= 0; onActivated: page.extrasPick = "" }
                ActionButton { id: removeExtrasYes; objectName: "remove_extras_yes"; text: "USUŃ EXTRAS Z DYSKU"
                               size: AppState.tv ? 28 * page.u : 18
                               visible: page.actions.indexOf("remove_extras_yes") >= 0
                               onActivated: { page.askRemoveExtras = false; page.removeExtras() } }
                ActionButton { id: removeExtrasNo; objectName: "remove_extras_no"; text: "NIE USUWAJ"; primary: false
                               size: AppState.tv ? 28 * page.u : 18
                               visible: page.actions.indexOf("remove_extras_no") >= 0; onActivated: page.askRemoveExtras = false }
                ActionButton { id: keepExtrasButton; objectName: "keep_extras"; text: "ZOSTAW EXTRAS"
                               size: AppState.tv ? 28 * page.u : 18
                               visible: page.actions.indexOf("keep_extras") >= 0
                               onActivated: { page.askExtras = false; page.uninstall(true) } }
                ActionButton { id: dropExtrasButton; objectName: "drop_extras"; text: "USUŃ TEŻ EXTRAS"; primary: false
                               size: AppState.tv ? 28 * page.u : 18
                               visible: page.actions.indexOf("drop_extras") >= 0
                               onActivated: { page.askExtras = false; page.uninstall(false) } }
                ActionButton { id: backButton; objectName: "back"; text: "NIE ODINSTALOWUJ"; primary: false
                               size: AppState.tv ? 28 * page.u : 18
                               visible: page.actions.indexOf("back") >= 0; onActivated: page.askExtras = false }
                ActionButton { id: closeButton; objectName: "close"; text: "WRÓĆ DO BIBLIOTEKI"; primary: false
                               size: AppState.tv ? 28 * page.u : 18
                               visible: page.actions.indexOf("close") >= 0; onActivated: page.closed() }
                ActionButton { id: cancelButton; objectName: "cancel"; text: "ANULUJ"; primary: false
                               size: AppState.tv ? 28 * page.u : 18
                               visible: page.actions.indexOf("cancel") >= 0; onActivated: page.cancel() }
            }
            Text {
                objectName: "status"
                width: parent.width
                wrapMode: Text.WordWrap
                visible: text.length > 0
                text: page.askRemoveExtras ? "Usunąć extras z dysku? Gra zostaje bez zmian; extras można pobrać ponownie."
                      : page.askExtras ? "Odinstalować grę? Extras (podręczniki, muzyka) mogą zostać na dysku."
                      : !page.loaded ? "Wczytuję szczegóły…"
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
}
