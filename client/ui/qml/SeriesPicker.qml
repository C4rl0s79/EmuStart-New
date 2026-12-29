import QtQuick

// Wybór widocznych serii (8-95): szukanie, kilka kolumn na prawie całym ekranie i czynności na całym wyborze.
// Zmiana całego wyboru zawsze pyta (pokaż i ukryj wszystkie dwa razy), a dotychczasowy wybór zapamiętuje, więc da się
// ją cofnąć. Zamknięcie okna zapisuje.
FocusScope {
    id: picker
    readonly property bool tabFence: true  // Input.tab

    property real size: 18
    property var names: []
    property bool allHidden: false  // ukryte jest wszystko poza `marked`, także serie, które dopiero dojdą
    property var marked: ({})       // wyjątki: ukryte, a przy `allHidden` widoczne
    // Zapamiętane wybory: {saved: {at, hidden}, before: {at, hidden}}; `hidden` jak w ustawieniu, `at` w ms.
    readonly property var kept: AppState.settings.seriesSaved ? JSON.parse(AppState.settings.seriesSaved) : ({})
    readonly property int shownCount: names.filter(function (n) { return !isHidden(n) }).length
    readonly property var words: fold(search.text).split(/\s+/).filter(function (w) { return w !== "" })
    readonly property var found: names.filter(function (n) {
        var t = words.length > 0 ? fold(n) : ""
        return words.every(function (w) { return t.indexOf(w) >= 0 })
    })
    property string asking: ""  // czynność, która czeka na zgodę
    property bool again: false  // drugie pytanie
    signal closed()

    function fold(t) { return t.toLowerCase().replace(/ł/g, "l").normalize("NFD").replace(/[\u0300-\u036f]/g, "") }
    function letter(name) {
        var c = fold(name).charAt(0)
        return c >= "a" && c <= "z" ? c : "#"
    }
    // Zapis: ["A"] = ukryte A, *["A"] = widoczne tylko A (nowe serie zostają ukryte), * = żadna, pusty = wszystkie.
    function pack() {
        var list = Object.keys(marked)
        return (allHidden ? "*" : "") + (list.length > 0 ? JSON.stringify(list) : "")
    }
    function unpack(value) {
        var out = {}
        allHidden = value.charAt(0) === "*"
        var list = allHidden ? value.slice(1) : value
        if (list !== "") JSON.parse(list).forEach(function (n) { out[n] = true })
        marked = out
    }
    function isHidden(name) { return allHidden !== (marked[name] === true) }
    function toggle(name) {
        var out = Object.assign({}, marked)
        if (out[name]) delete out[name]
        else out[name] = true
        marked = out
    }
    function keep(slot) {
        var all = Object.assign({}, kept)
        all[slot] = {at: Date.now(), hidden: pack()}
        AppState.setSetting("library.series_saved", JSON.stringify(all))
    }
    function when(slot) { return new Date(kept[slot].at).toLocaleString(Qt.locale("pl_PL"), "d MMMM, HH:mm") }
    function run(key) {
        if (key === "save") { keep("saved"); return }
        var next = key === "all" ? "" : key === "none" ? "*" : kept[key].hidden
        // „Wszystkie” i „żadna” nie są pracą do odzyskania: nie zastępują zapamiętanego wyboru.
        if (pack() !== "" && pack() !== "*" && pack() !== next) keep("before")
        unpack(next)
    }
    function press(key) {
        if (key === "save" && !kept.saved) run(key)
        else { again = false; asking = key }
    }
    function confirm() {
        if ((asking === "all" || asking === "none") && !again) { again = true; return }
        var key = asking
        asking = ""
        run(key)
    }
    function close() {
        AppState.setSetting("library.hidden_series", pack())
        closed()
    }
    function toGrid() { if (grid.count > 0) grid.forceActiveFocus() }
    function toButtons() { var b = buttons.children[0]; if (b) b.forceActiveFocus() }
    function jump(step) {
        var i = grid.currentIndex
        if (i < 0) return
        var now = letter(found[i])
        if (step > 0) { while (i < found.length - 1 && letter(found[i]) === now) ++i }
        else {
            if (i > 0 && letter(found[i - 1]) !== now) now = letter(found[--i])
            while (i > 0 && letter(found[i - 1]) === now) --i
        }
        grid.currentIndex = i
    }
    readonly property var questions: ({
        all: ["Pokazać wszystkie serie?", "Twój obecny wybór zniknie z ekranu. Program go zapamięta i będzie można go cofnąć.", "POKAŻ WSZYSTKIE"],
        none: ["Ukryć wszystkie serie?", "Twój obecny wybór zniknie z ekranu. Program go zapamięta i będzie można go cofnąć.", "UKRYJ WSZYSTKIE"],
        save: ["Zastąpić zapisany wybór?", "Zapisany " + (kept.saved ? when("saved") : "") + " zostanie zastąpiony obecnym.", "ZASTĄP"],
        saved: ["Przywrócić zapisany wybór?", "Wróci wybór zapisany " + (kept.saved ? when("saved") : "") + ".", "PRZYWRÓĆ"],
        before: ["Cofnąć zmianę całego wyboru?", "Wróci wybór sprzed zmiany z " + (kept.before ? when("before") : "") + ".", "COFNIJ"]})

    Component.onCompleted: {
        unpack(AppState.settings.hiddenSeries || "")
        names = AppState.library.seriesNames()
        grid.currentIndex = names.length > 0 ? 0 : -1
        if (names.length > 0) toGrid(); else search.forceActiveFocus()
    }
    onAskingChanged: if (asking === "") toGrid()

    Keys.onPressed: (event) => {
        var a = Input.action(event)
        event.accepted = true  // nic nie wychodzi pod okno
        if (search.activeFocus) {
            if (a === "up") toButtons()
            else if (a === "down" || a === "accept") toGrid()
            else if (event.key === Qt.Key_Escape) { if (search.text !== "") search.text = ""; else close() }
            return
        }
        if (!grid.activeFocus) {  // przyciski
            var all = Array.from(buttons.children).filter(function (b) { return b.visible && b.activated })
            var from = Input.focused(all)
            var next = a === "up" || a === "down" ? Input.vertical(all, from, a === "down") : null
            if (a === "back") close()
            else if (a === "left" || a === "right") all[Math.max(0, Math.min(all.length - 1, all.indexOf(from) + (a === "right" ? 1 : -1)))].forceActiveFocus()
            else if (next) next.forceActiveFocus()
            else if (a === "down") search.forceActiveFocus()
            return
        }
        var at = grid.currentIndex, page = grid.columns * Math.max(1, Math.floor(grid.height / grid.cellHeight))
        switch (a) {
        case "up": if (at < grid.columns) search.forceActiveFocus(); else grid.currentIndex = at - grid.columns; break
        case "down": grid.currentIndex = Math.min(grid.count - 1, at + grid.columns); break
        case "left": grid.currentIndex = Math.max(0, at - 1); break
        case "right": grid.currentIndex = Math.min(grid.count - 1, at + 1); break
        case "prev": grid.currentIndex = Math.max(0, at - page); break
        case "next": grid.currentIndex = Math.min(grid.count - 1, at + page); break
        case "zoomOut": jump(-1); break
        case "zoomIn": jump(1); break
        case "accept": if (at >= 0) toggle(found[at]); break
        case "options": search.forceActiveFocus(); break
        case "back": close(); break
        }
    }

    Rectangle { anchors.fill: parent; color: Theme.background; opacity: 0.6 }
    MouseArea { anchors.fill: parent }

    Rectangle {
        id: panel
        objectName: "seriesPanel"
        anchors.centerIn: parent
        width: parent.width * 0.94
        height: parent.height * 0.94
        radius: picker.size * 0.6
        color: Theme.surface
        border.color: Theme.surfaceRaised
        border.width: 2
        readonly property real pad: picker.size * 1.5

        Text {
            id: heading
            x: panel.pad
            y: panel.pad
            text: "WIDOCZNE SERIE"
            color: Theme.accentPixel
            font.family: Theme.displayFont
            font.pixelSize: picker.size * 1.35
            textFormat: Text.PlainText
        }
        Text {
            objectName: "seriesCount"
            anchors.right: parent.right
            anchors.rightMargin: panel.pad
            anchors.baseline: heading.baseline
            text: "Widoczne: " + picker.shownCount + " z " + picker.names.length + (picker.allHidden ? "  ·  nowe serie będą ukryte" : "  ·  nowe serie będą widoczne")
            color: Theme.text
            font.family: Theme.bodyFont
            font.pixelSize: picker.size
            textFormat: Text.PlainText
        }
        ButtonRow {
            id: buttons
            x: panel.pad
            width: parent.width - 2 * x
            anchors.top: heading.bottom
            anchors.topMargin: picker.size * 0.8
            spacing: picker.size * 0.6
            ActionButton { objectName: "seriesClose"; size: picker.size; text: "ZAPISZ I WRÓĆ"; onActivated: picker.close() }
            ActionButton { objectName: "seriesSave"; size: picker.size; primary: false; text: "ZAPAMIĘTAJ TEN WYBÓR"; onActivated: picker.press("save") }
            ActionButton {
                objectName: "seriesRestore"; size: picker.size; primary: false; visible: !!picker.kept.saved
                text: "PRZYWRÓĆ ZAPAMIĘTANY"; onActivated: picker.press("saved")
            }
            ActionButton {
                objectName: "seriesUndo"; size: picker.size; primary: false; visible: !!picker.kept.before
                text: "COFNIJ ZMIANĘ WSZYSTKICH"; onActivated: picker.press("before")
            }
            ActionButton { objectName: "seriesAll"; size: picker.size; danger: true; text: "POKAŻ WSZYSTKIE"; onActivated: picker.press("all") }
            ActionButton { objectName: "seriesNone"; size: picker.size; danger: true; text: "UKRYJ WSZYSTKIE"; onActivated: picker.press("none") }
        }
        FormField {
            id: search
            objectName: "seriesSearch"
            x: panel.pad
            width: Math.min(parent.width - 2 * x, picker.size * 32)
            anchors.top: buttons.bottom
            anchors.topMargin: picker.size * 0.8
            size: picker.size
            placeholder: "Szukaj serii…"
            onTextChanged: grid.currentIndex = picker.found.length > 0 ? 0 : -1
        }
        Text {
            objectName: "seriesFound"
            visible: picker.words.length > 0
            anchors.left: search.right
            anchors.leftMargin: picker.size
            anchors.verticalCenter: search.verticalCenter
            text: picker.found.length > 0 ? "Znalezione: " + picker.found.length : "Nie ma takiej serii."
            color: Theme.textMuted
            font.family: Theme.bodyFont
            font.pixelSize: picker.size
            textFormat: Text.PlainText
        }
        GridView {
            id: grid
            objectName: "seriesGrid"
            readonly property int columns: Math.max(1, Math.floor(width / (picker.size * 19)))
            x: panel.pad
            width: parent.width - 2 * x
            anchors.top: search.bottom
            anchors.topMargin: picker.size * 0.8
            anchors.bottom: hints.top
            anchors.bottomMargin: picker.size * 0.6
            cellWidth: Math.floor(width / columns)
            cellHeight: picker.size * 2.4
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            keyNavigationEnabled: false
            model: picker.found
            onCurrentIndexChanged: wheel.follow()
            SmoothWheel { id: wheel; target: grid }
            delegate: Item {
                id: cell
                required property string modelData
                required property int index
                readonly property bool off: picker.isHidden(modelData)
                width: grid.cellWidth
                height: grid.cellHeight
                MenuRow {
                    anchors.fill: parent
                    anchors.rightMargin: picker.size * 0.5
                    size: picker.size
                    wraps: false
                    label: cell.modelData
                    value: cell.off ? "ukryta" : "✓"
                    focused: grid.activeFocus && cell.index === grid.currentIndex
                    Accessible.name: cell.modelData + (cell.off ? ", ukryta" : ", widoczna")
                    onActivated: { grid.currentIndex = cell.index; grid.forceActiveFocus(); picker.toggle(cell.modelData) }
                }
            }
        }
        HintsBar {
            id: hints
            x: panel.pad
            anchors.bottom: parent.bottom
            anchors.bottomMargin: panel.pad * 0.6
            textSize: picker.size
            hints: AppState.tv ? [{button: "A", label: "Pokaż / ukryj"}, {button: "X", label: "Szukaj"}, {button: "LT RT", label: "Litera"},
                                  {button: "B", label: "Zapisz i wróć"}] : []
        }
    }
    Loader {
        objectName: "seriesAsk"
        anchors.fill: parent
        active: picker.asking !== ""
        sourceComponent: OptionsDialog {
            readonly property var q: picker.questions[picker.asking] || ["", "", ""]
            size: picker.size
            title: picker.again ? "Na pewno? To zmieni wszystkie serie naraz (" + picker.names.length + ")." : q[0]
            note: q[1]
            allowEmpty: true
            showTotal: false
            careful: true
            danger: picker.asking === "all" || picker.asking === "none"
            confirmText: picker.again ? "TAK, " + q[2] : q[2]
            onConfirmed: { picker.confirm(); if (picker.asking !== "") focusStart() }
            onCanceled: picker.asking = ""
        }
        onLoaded: Qt.callLater(function () { if (item) item.focusStart() })
    }
}
