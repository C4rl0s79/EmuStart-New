import QtQuick

// Opcje platformy (8-31): emulator dla wszystkich jej gier i ukrycie. Wybór należy do gracza.
// Ulubione (8-71): eksport do Batocery.
FocusScope {
    id: page

    property string platform: ""  // klucz panelu: `sys:…` albo `src:…`
    property string label: ""
    property real size: 24
    property bool emulatorOnly: false  // z ustawień: od razu lista emulatorów
    property bool picking: emulatorOnly
    property bool exporting: false
    readonly property bool favorites: platform.startsWith("fav:")
    readonly property var entry: (AppState.systemEmulators.items || []).find(function (s) { return "sys:" + s.id === page.platform }) || null
    readonly property string waiting: AppState.systemEmulators.message
                                      || (AppState.systemEmulators.items ? "Serwer nie ma emulatora tej platformy." : "Wczytywanie…")
    signal closed()

    // Emulator, który dostanie gra bez własnego wyboru.
    readonly property var used: entry ? entry.options.find(function (o) { return entry.choice !== "" ? o.key === entry.choice : o.standard }) || null : null

    function current() {
        if (!entry) return waiting
        var o = entry.options.find(function (x) { return x.key === entry.choice })
        return o ? o.label : "Automatycznie"
    }
    Component.onCompleted: if (platform.startsWith("sys:")) AppState.openSystemEmulators()

    Loader {
        anchors.fill: parent
        focus: true
        sourceComponent: page.exporting ? batocera : page.picking ? emulators : options
        onLoaded: item.forceActiveFocus()
    }
    Component {
        id: options
        MoreMenu {
            objectName: "platformMenu"
            title: page.label.toUpperCase()
            size: page.size
            items: page.favorites ? [{key: "batocera", label: "Eksportuj do Batocery"}] : (page.platform.startsWith("sys:") ? [{key: "emulator", label: "Emulator", value: page.current()}] : [])
                .concat(page.used ? [{key: "open", label: "Otwórz emulator bez gry", value: page.used.label}] : [])
                .concat([{key: "hide", label: "Ukryj platformę", value: "cofniesz w Ustawieniach"}])
            onChosen: (key) => {
                if (key === "emulator") { page.picking = true; return }
                if (key === "open") { AppState.openEmulator(page.used.key); page.closed(); return }
                if (key === "batocera") { AppState.planExport(page.platform); page.exporting = true; return }
                AppState.hideSystem(page.platform)
                page.closed()
            }
            onClosed: page.closed()
        }
    }
    Component {
        id: batocera
        MoreMenu {
            readonly property var plan: AppState.batocera
            readonly property bool ready: plan.games > 0 && plan.fits
            function gb(b) { return b < 1e9 ? Math.max(1, Math.round(b / 1e6)) + " MB" : (b / 1e9).toLocaleString(Qt.locale("pl_PL"), "f", 1) + " GB" }
            objectName: "batoceraMenu"
            title: "EKSPORT DO BATOCERY"
            size: page.size
            note: plan.running ? "Eksport trwa. Możesz w tym czasie grać i korzystać z biblioteki."
                  : plan.error ? plan.error
                  : plan.games === undefined ? "Sprawdzam, ile to zajmie…"
                  : plan.games === 0 ? "W Ulubionych nie ma gier z ROM-ów. Gry z GOG i Steam nie działają w Batocerze."
                  : "Gry: " + plan.games + ". "
                    + (plan.missing > 0 ? "Do pobrania: " + plan.missing + " (" + gb(plan.bytes) + "). " : "Wszystkie są już na tym komputerze. ")
                    + (plan.free !== undefined ? "Wolne na dysku " + plan.drive + " " + gb(plan.free) + ". " : "")
                    + (plan.fits ? "" : "To za mało miejsca. ")
                    + (plan.skipped > 0 ? "Pominięte, bo to gry z GOG, Steam albo niedostępne na serwerze: " + plan.skipped + ". " : "")
                    + "Folder: " + plan.dir
            items: plan.running ? [{key: "stop", label: "Zatrzymaj eksport"}]
                   : (ready ? [{key: "start", label: "Rozpocznij eksport"}] : []).concat([{key: "close", label: "Zamknij"}])
            onChosen: (key) => {
                if (key === "start") AppState.startExport()
                else if (key === "stop") AppState.stopExport()
                page.closed()
            }
            onClosed: page.closed()
        }
    }
    Component {
        id: emulators
        MoreMenu {
            objectName: "platformEmulators"
            title: "EMULATOR: " + page.label.toUpperCase()
            note: "Wybór gry ma pierwszeństwo. Brakujący rdzeń pobierze serwer."
            size: page.size
            items: !page.entry ? [{key: "-", label: page.waiting}]
                : [{key: "", label: "Automatycznie", value: page.entry.choice === "" ? "wybrany" : ""}].concat(page.entry.options.map(function (o) {
                    return {key: o.key, label: o.label, value: o.key === page.entry.choice ? "wybrany" : o.standard ? "domyślny" : ""} }))
            onChosen: (key) => {
                if (!page.entry) return
                AppState.chooseSystemEmulator(page.entry.id, key)
                page.closed()
            }
            onClosed: if (page.emulatorOnly) page.closed(); else page.picking = false
        }
    }
}
