import QtQuick

// „Zapisy” na karcie gry (6c-3): slot, szybkie zapisy, kosz i poprzednie wersje z serwera. Jedna lista z prawej, która
// schodzi poziom niżej; B wraca o poziom.
FocusScope {
    id: screen

    property string gameId: ""
    property real size: 24
    readonly property var saves: AppState.saves
    readonly property bool loaded: saves.gameId === gameId && saves.slot !== undefined
    property string level: "main"  // main / slots / state / number / copy / move / trash / versions
    property string name: ""       // zapis, którego dotyczy poziom
    property int mainRow: 0
    property var restoring: null   // wersja, której przywrócenie czeka na zgodę
    readonly property var state: loaded ? saves.states.find(function (s) { return s.name === name }) : undefined
    signal closed()

    function when(ms) { return new Date(ms).toLocaleString(Qt.locale("pl_PL"), "d MMM yyyy, HH:mm") }
    function stateLabel(s) { return s.number >= 0 ? "Zapis " + s.number : "Automatyczny" }
    function count(n) {
        if (n === 0) return "brak zapisów"
        if (n === 1) return "1 zapis"
        return n + (n % 10 >= 2 && n % 10 <= 4 && (n % 100 < 12 || n % 100 > 14) ? " zapisy" : " zapisów")
    }
    function slotRow(s) {
        return s.at === 0 ? "pusty" : (s.states > 0 ? count(s.states) + ", " : "") + when(s.at)
    }
    readonly property var rows: {
        if (!loaded)
            return [{key: "", label: saves.gameId === gameId && saves.message ? saves.message : "Wczytywanie…"}]
        if (level === "slots" || level === "copy" || level === "move") {
            return saves.slots.map(function (s, i) { return {key: String(i + 1), label: "Miejsce " + (i + 1), value: (level === "slots" && i + 1 === saves.slot ? "✓ " : "") + slotRow(s)} })
                              .filter(function (r) { return level !== "move" || Number(r.key) !== saves.slot })
        }
        if (level === "number")
            return (state ? state.free : []).map(function (n) { return {key: String(n), label: "Zapis " + n} })
        if (level === "trash")
            return saves.trash.map(function (t) { return {key: t.name, label: stateLabel(t), value: when(t.at)} })
        if (level === "versions")
            return saves.versions.map(function (v) { return {key: v.id, label: when(v.at), value: v.device, group: v.kind === "saves" ? "Zapisy w grze" : "Szybkie zapisy"} })
        if (level === "state") {
            var numbered = state && state.number >= 0
            return [{key: "play", label: "Graj od tego zapisu"}]
                .concat(numbered ? [{key: "number", label: "Zmień numer", opens: true}, {key: "copy", label: "Kopiuj do innego miejsca", opens: true},
                                    {key: "move", label: "Przenieś do innego miejsca", opens: true}] : [])
                .concat([{key: "remove", label: "Przenieś do kosza"}])
        }
        var out = saves.message ? [{key: "", label: saves.message}] : []
        out.push({key: "slots", label: "Miejsce " + saves.slot, value: slotRow(saves.slots[saves.slot - 1]), opens: true, group: "Miejsce na zapisy"})
        for (const s of saves.states) out.push({key: "state:" + s.name, label: stateLabel(s), value: when(s.at), opens: true, group: "Szybkie zapisy"})
        if (saves.states.length === 0) out.push({key: "", label: "Brak w tym miejscu", group: "Szybkie zapisy"})
        if (saves.trash.length > 0) out.push({key: "trash", label: "Kosz", value: count(saves.trash.length), opens: true, group: "Odzyskiwanie"})
        if (saves.versions.length > 0) out.push({key: "versions", label: "Poprzednie wersje", value: String(saves.versions.length), opens: true, group: "Odzyskiwanie"})
        return out
    }
    readonly property string title: level === "slots" ? "WYBIERZ MIEJSCE" : level === "copy" ? "KOPIUJ DO MIEJSCA" : level === "move" ? "PRZENIEŚ DO MIEJSCA"
                                    : level === "number" ? "NOWY NUMER" : level === "trash" ? "PRZYWRÓĆ Z KOSZA" : level === "versions" ? "PRZYWRÓĆ WERSJĘ"
                                    : level === "state" && state ? stateLabel(state).toUpperCase() : "ZAPISY"
    // Miniatura zapisu pod kursorem albo otwartego.
    readonly property string picture: {
        if (!loaded) return ""
        if (level === "main") {
            var row = rows[menu.current]
            var s = row && row.key.indexOf("state:") === 0 ? saves.states.find(function (x) { return "state:" + x.name === row.key }) : undefined
            return s ? s.picture : ""
        }
        return state && level !== "slots" && level !== "trash" && level !== "versions" ? state.picture : ""
    }

    function open(where) {
        if (level === "main") mainRow = menu.current
        level = where
        menu.current = where === "slots" ? saves.slot - 1 : 0
    }
    function back() {
        if (level === "main") { closed(); return }
        var up = level === "number" || level === "copy" || level === "move" ? "state" : "main"
        level = up
        menu.current = up === "main" ? Math.min(mainRow, rows.length - 1) : 0
    }
    function change(what, value) {
        AppState.changeSaves(gameId, what, name, String(value))
        level = "main"
        menu.current = 0
    }
    function choose(key) {
        if (key === "") return
        switch (level) {
        case "main":
            if (key.indexOf("state:") === 0) { name = key.substring(6); open("state") }
            else open(key)
            break
        case "state":
            if (key === "play") { AppState.play(gameId, "", name); closed() }
            else if (key === "remove") change("remove", "")
            else open(key)
            break
        case "trash": name = key; change("restore", ""); break
        case "versions": restoring = saves.versions.find(function (v) { return v.id === key }); break
        case "slots": change("slot", key); break
        default: change(level, key)
        }
    }

    Component.onCompleted: AppState.openSaves(gameId)
    onSavesChanged: menu.current = Math.max(0, Math.min(menu.current, rows.length - 1))

    MoreMenu {
        id: menu
        objectName: "savesMenu"
        anchors.fill: parent
        focus: true
        title: screen.title
        note: screen.level === "slots" ? "Każde miejsce ma osobne zapisy tej gry, na przykład dla drugiej osoby albo nowej rozgrywki."
            : screen.level !== "main" ? ""
            : "Szybki zapis zatrzymuje grę w dowolnym momencie. Zwykłe zapisy robisz w samej grze i wracają same."
              + (AppState.settings.hardcore === "1" && AppState.achievements.user ? " Masz włączony tryb osiągnięć bez szybkich zapisów, więc gra ich nie wczyta. Zmienisz to w Ustawieniach, w dziale „Osiągnięcia”." : "")
        size: screen.size
        items: screen.rows
        onChosen: (key) => screen.choose(key)
        onClosed: screen.back()
    }
    Loader {
        anchors.fill: parent
        z: 1
        active: screen.restoring !== null
        sourceComponent: OptionsDialog {
            readonly property var version: screen.restoring || ({})
            objectName: "restoreDialog"
            size: screen.size
            title: version.kind === "saves" ? "Przywrócić zapisy tej gry?" : "Przywrócić szybkie zapisy tej gry?"
            note: "Wersja z " + screen.when(version.at) + (version.device ? ", " + version.device : "") + ", miejsce " + screen.saves.slot + ". "
                  + (version.kind === "saves" ? "Obecne zapisy trafią najpierw do poprzednich wersji." : "Brakujące zapisy wrócą, obecne zostaną.")
            allowEmpty: true
            careful: true
            confirmText: "PRZYWRÓĆ"
            onConfirmed: { var v = version; screen.restoring = null; screen.change(v.kind === "saves" ? "savesVersion" : "statesVersion", v.id) }
            onCanceled: screen.restoring = null
        }
        onLoaded: Qt.callLater(function () { if (item) item.focusStart() })
        onActiveChanged: if (!active) menu.forceActiveFocus()
    }
    Image {
        objectName: "savePicture"
        visible: screen.picture !== ""
        source: screen.picture
        x: (parent.width - screen.size * 27.5 - width) / 2
        anchors.verticalCenter: parent.verticalCenter
        width: Math.max(0, parent.width - screen.size * 27.5) * 0.8
        height: parent.height * 0.6
        fillMode: Image.PreserveAspectFit
        asynchronous: true
    }
}
