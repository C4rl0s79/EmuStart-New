import QtQuick

// Opcje platformy (8-31): emulator dla wszystkich jej gier i ukrycie. Wybór należy do gracza.
FocusScope {
    id: page

    property string platform: ""  // klucz panelu: `sys:…` albo `src:…`
    property string label: ""
    property real size: 24
    property bool emulatorOnly: false  // z ustawień: od razu lista emulatorów
    property bool picking: emulatorOnly
    readonly property var entry: (AppState.systemEmulators.items || []).find(function (s) { return "sys:" + s.id === page.platform }) || null
    readonly property string waiting: AppState.systemEmulators.message
                                      || (AppState.systemEmulators.items ? "Serwer nie ma emulatora tej platformy." : "Wczytywanie…")
    signal closed()

    function current() {
        if (!entry) return waiting
        var o = entry.options.find(function (x) { return x.key === entry.choice })
        return o ? o.label : "Automatycznie"
    }
    Component.onCompleted: if (platform.startsWith("sys:")) AppState.openSystemEmulators()

    Loader {
        anchors.fill: parent
        focus: true
        sourceComponent: page.picking ? emulators : options
        onLoaded: item.forceActiveFocus()
    }
    Component {
        id: options
        MoreMenu {
            objectName: "platformMenu"
            title: page.label.toUpperCase()
            size: page.size
            items: (page.platform.startsWith("sys:") ? [{key: "emulator", label: "Emulator", value: page.current()}] : [])
                .concat([{key: "hide", label: "Ukryj platformę", value: "cofniesz w Ustawieniach"}])
            onChosen: (key) => {
                if (key === "emulator") { page.picking = true; return }
                AppState.hideSystem(page.platform)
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
