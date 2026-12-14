import QtQuick

// Szczegóły gry: okładka, tytuł, system, rok, opis z serwera (w TV 8–10 linii) i akcje zależne od stanu pakietu:
// ZAINSTALUJ / GRAJ + NAPRAW + ODINSTALUJ / WZNÓW; w trakcie zadania postęp i ANULUJ. Lewo/prawo między
// przyciskami, B wraca. Gra z kilkoma językami: rząd języków nad ZAINSTALUJ (góra/dół, Enter przełącza).
// Extras (pobrane przez serwer): przełącznik „Z EXTRAS” przy ZAINSTALUJ, POBIERZ / OTWÓRZ EXTRAS w każdym stanie
// gry, a ODINSTALUJ przy extras na dysku pyta, czy je zostawić.
FocusScope {
    id: page

    property var game: null  // wiersz biblioteki (gameId, title, system, year)
    property var view: ({})  // AppState.game: package, state, description; pusty = jeszcze się ładuje
    property bool jobActive: false
    signal closed()
    signal install(var languages, bool withExtras)
    signal installExtras()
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
    onViewChanged: askExtras = false
    readonly property var extrasActions: extras === "installed" ? ["extras_open"]
                                         : extras === "available" ? ["extras_get"] : []
    readonly property var actions: jobActive ? ["cancel"]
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
    function languageButtons() {
        var out = []
        for (var i = 0; i < languageRow.count; ++i)
            out.push(languageRow.itemAt(i))
        return out
    }

    function buttonFor(name) {
        return {cancel: cancelButton, play: playButton, uninstall: uninstallButton, repair: repairButton,
                resume: resumeButton, install: installButton, extras_toggle: extrasToggle, extras_get: extrasGet,
                extras_open: extrasOpen, keep_extras: keepExtrasButton, drop_extras: dropExtrasButton,
                back: backButton}[name]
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
        if (a === "back") {
            page.closed()
        } else if (choosingLanguages && (a === "up" || a === "down")) {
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
            Row {
                objectName: "actions"
                spacing: 24 * page.u
                ActionButton { id: installButton; objectName: "install"; text: "ZAINSTALUJ"; size: AppState.tv ? 36 * page.u : 24
                               visible: page.actions.indexOf("install") >= 0
                               onActivated: page.install(page.choosingLanguages ? page.chosen : [], page.withExtras) }
                // Znacznik ✓ obok koloru: wybór widać nie tylko po barwie.
                ActionButton { id: extrasToggle; objectName: "extras_toggle"; primary: page.withExtras
                               text: (page.withExtras ? "✓ " : "") + "Z EXTRAS (" + page.view.extrasMb + " MB)"
                               size: AppState.tv ? 28 * page.u : 18
                               visible: page.actions.indexOf("extras_toggle") >= 0
                               onActivated: page.withExtras = !page.withExtras }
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
                               visible: page.actions.indexOf("extras_get") >= 0; onActivated: page.installExtras() }
                ActionButton { id: extrasOpen; objectName: "extras_open"; text: "OTWÓRZ EXTRAS"; primary: false
                               size: AppState.tv ? 28 * page.u : 18
                               visible: page.actions.indexOf("extras_open") >= 0
                               onActivated: Qt.openUrlExternally(page.view.extrasUrl) }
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
                ActionButton { id: cancelButton; objectName: "cancel"; text: "ANULUJ"; primary: false
                               size: AppState.tv ? 28 * page.u : 18
                               visible: page.actions.indexOf("cancel") >= 0; onActivated: page.cancel() }
            }
            Text {
                objectName: "status"
                width: parent.width
                wrapMode: Text.WordWrap
                visible: text.length > 0
                text: page.askExtras ? "Odinstalować grę? Extras (podręczniki, muzyka) mogą zostać na dysku."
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
