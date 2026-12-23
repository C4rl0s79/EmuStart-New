import QtQuick

// Ustawienia klienta: profil, interwał i polityka aktualizacji, „Sprawdź teraz”. Góra/dół między pozycjami,
// lewo/prawo albo A zmienia wartość, B wraca (sama klawiatura albo pad).
FocusScope {
    id: page

    signal closed()
    signal exitRequested()

    readonly property real u: AppState.tv ? height / 1080 : 1
    readonly property real size: AppState.tv ? 28 * u : 18
    property int current: 0
    readonly property alias rows: rowsRepeater

    // key = klucz w bazie, field = pole AppState.settings, values = [wartość, etykieta]...
    readonly property var options: [
        {key: "profile", field: "profile", label: "Widok",
         values: [["desktop", "Pulpit"], ["tv", "Telewizor (pad)"]]},
        {key: "updates.check_interval", field: "interval", label: "Sprawdzanie aktualizacji",
         values: [["daily", "Codziennie"], ["weekly", "Co tydzień"]]},
        {key: "updates.apply_policy", field: "policy", label: "Nowe wersje gier",
         values: [["ask", "Pytaj przed instalacją"], ["auto", "Instaluj automatycznie"]]},
        {key: "library.show", field: "show", label: "Pokazuj gry",
         values: [["all", "Wszystkie"], ["installed", "Zainstalowane"], ["missing", "Niezainstalowane"]]},
        // Tymczasowo (5c-21): wybór rozmiaru logo w trybie TV do oceny; po decyzji zostaje jeden.
        {key: "tv.logo_size", field: "logoSize", label: "Logo gry (TV)",
         values: [["small", "Małe"], ["medium", "Średnie"], ["large", "Duże"]]}
    ]
    // Przyciski pod ustawieniami; okno wyboru folderu tylko z myszą i klawiaturą (pad go nie obsłuży).
    readonly property var buttons: ["systems", "art"].concat(AppState.tv ? [] : ["dir.games", "dir.roms"], ["check", "reconnect", "exit"])
    readonly property int count: options.length + buttons.length
    readonly property int hiddenSystems: AppState.systems.filter(function (s) { return !s.shown }).length
    property bool choosingSystems: false
    property bool editingArt: false

    function press(name) {
        if (name === "systems") choosingSystems = true
        else if (name === "art") editingArt = true
        else if (name === "check") AppState.checkUpdatesNow()
        else if (name === "reconnect") reconnect()
        else if (name === "exit") exitRequested()
        else AppState.chooseFolder(name)
    }
    function saveSystems(shown) {
        AppState.setSetting("library.hidden", AppState.systems.map(function (s) { return s.key })
                            .filter(function (k) { return shown.indexOf(k) < 0 }).join(","))
        choosingSystems = false
    }
    onEditingArtChanged: if (!editingArt) forceActiveFocus()
    onChoosingSystemsChanged: if (!choosingSystems) forceActiveFocus()

    function vertical(down) {
        if (current < options.length) {
            current = Math.max(0, current + (down ? 1 : -1))
            return
        }
        var items = buttons.map(function (b, i) { return buttonsRepeater.itemAt(i) })
        var next = Input.vertical(items, items[current - options.length], down)
        if (next) current = options.length + items.indexOf(next)
        else if (!down) current = options.length - 1
    }

    function reconnect() { page.closed(); AppState.startEnroll() }

    function valueIndex(row) {
        var o = options[row]
        for (var i = 0; i < o.values.length; ++i) {
            if (o.values[i][0] === AppState.settings[o.field]) return i
        }
        return 0
    }
    function cycle(row, step) {
        var o = options[row]
        var i = (valueIndex(row) + step + o.values.length) % o.values.length
        AppState.setSetting(o.key, o.values[i][0])
    }

    Component.onCompleted: forceActiveFocus()

    Keys.onPressed: (event) => {
        switch (Input.action(event)) {
        case "up": vertical(false); break
        case "down": vertical(true); break
        case "left":
            if (current < options.length) cycle(current, -1)
            else current = Math.max(options.length, current - 1)
            break
        case "right":
            if (current < options.length) cycle(current, 1)
            else current = Math.min(count - 1, current + 1)
            break
        case "accept":
            if (current < options.length) cycle(current, 1)
            else press(buttons[current - options.length])
            break
        case "back": case "menu": page.closed(); break
        default: return
        }
        event.accepted = true
    }

    Column {
        anchors.fill: parent
        anchors.margins: AppState.tv ? parent.height * 0.05 : 40
        spacing: page.size

        Text {
            text: "USTAWIENIA"
            color: Theme.primary
            font.family: Theme.displayFont
            font.pixelSize: page.size * 1.8
            textFormat: Text.PlainText
        }

        Repeater {
            id: rowsRepeater
            model: page.options.length
            Rectangle {
                required property int index
                objectName: "setting" + index
                readonly property string valueLabel: page.options[index].values[page.valueIndex(index)][1]
                width: Math.min(parent.width, 40 * page.size)
                height: page.size * 3
                radius: 8
                color: page.current === index ? Theme.surfaceRaised : Theme.surface
                border.color: page.current === index ? Theme.focusRing : "transparent"
                border.width: 3
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    x: page.size
                    text: page.options[index].label
                    color: Theme.text
                    font.family: Theme.bodyFont
                    font.pixelSize: page.size
                    textFormat: Text.PlainText
                }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.right: parent.right
                    anchors.rightMargin: page.size
                    text: "‹  " + parent.valueLabel + "  ›"
                    color: Theme.accentPixel
                    font.family: Theme.bodyFont
                    font.pixelSize: page.size
                    textFormat: Text.PlainText
                }
            }
        }

        ButtonRow {
            width: parent.width
            spacing: page.size
            Repeater {
                id: buttonsRepeater
                model: page.buttons
                ActionButton {
                    required property int index
                    required property string modelData
                    objectName: ({systems: "systems", art: "artSources", "dir.games": "gamesDir", "dir.roms": "romsDir",
                                  check: "checkNow", reconnect: "reconnect", exit: "exit"})[modelData]
                    text: ({systems: "WIDOCZNE SYSTEMY…" + (page.hiddenSystems > 0 ? " (UKRYTE: " + page.hiddenSystems + ")" : ""),
                            art: "ŹRÓDŁA GRAFIK…",
                            "dir.games": "FOLDER GIER GOG…", "dir.roms": "FOLDER ROM-ÓW…",
                            check: "SPRAWDŹ AKTUALIZACJE TERAZ", reconnect: "POŁĄCZ Z SERWEREM OD NOWA",
                            exit: "WYJDŹ Z EMUSTART"})[modelData]
                    primary: false
                    size: page.size
                    activeFocusOnTab: false
                    marked: page.current === page.options.length + index
                    onActivated: page.press(modelData)
                }
            }
        }
        Text {
            objectName: "folders"
            width: parent.width
            wrapMode: Text.WordWrap
            text: "Nowe gry GOG: " + (AppState.settings.gamesDir || "folder „games” obok programu")
                  + "\nROM-y: " + (AppState.settings.romsDir || "folder „roms” obok programu") + " (w środku podfoldery systemów)"
            color: Theme.textMuted
            font.family: Theme.bodyFont
            font.pixelSize: page.size
            textFormat: Text.PlainText
        }
        Text {
            objectName: "updatesSummary"
            text: AppState.updatesSummary
            visible: text.length > 0
            color: Theme.text
            font.family: Theme.bodyFont
            font.pixelSize: page.size
            textFormat: Text.PlainText
        }
    }

    HintsBar {
        visible: AppState.tv
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        anchors.margins: parent.height * 0.05
        textSize: page.size
        hints: [{button: "A", label: "Zmień"}, {button: "B", label: "Wróć"}]
    }

    Loader {
        id: artLoader
        anchors.fill: parent
        active: page.editingArt
        focus: active
        sourceComponent: ArtSources { size: page.size; onClosed: page.editingArt = false }
        onLoaded: item.forceActiveFocus()
    }

    Loader {
        anchors.fill: parent
        active: page.choosingSystems
        sourceComponent: OptionsDialog {
            size: page.size
            title: "Widoczne systemy"
            note: "Odznaczone systemy znikają z biblioteki na tym komputerze. Zainstalowane gry zostają na dysku."
            sections: [{id: "systems", title: "Systemy i sklepy", items: AppState.systems.map(function (s) {
                return {key: s.key, label: s.label + "  (" + s.games + ")"} })}]
            chosen: ({systems: AppState.systems.filter(function (s) { return s.shown }).map(function (s) { return s.key })})
            confirmText: "ZAPISZ"
            onConfirmed: (chosen) => page.saveSystems(chosen.systems || [])
            onCanceled: page.choosingSystems = false
        }
        onLoaded: Qt.callLater(function () { if (item) item.focusStart() })
    }
}
