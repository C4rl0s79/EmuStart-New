import QtQuick

// Filtry i sortowanie biblioteki, wspólne dla pulpitu i TV: lista filtrów, A otwiera wartości z liczbą gier, wybór od
// razu zmienia bibliotekę i wraca do listy. B cofa o poziom. Filtry są zapamiętane
// osobno dla każdej platformy, sortowanie i „Pokazuj” są wspólne.
MoreMenu {
    id: filter

    property string facet: ""  // otwarty filtr; pusty = lista filtrów
    signal dismissed()
    signal settingsRequested()
    readonly property bool narrowed: library.activeFilters > 0 || library.search !== "" || (AppState.settings.show || "all") !== "all"
    readonly property int hiddenPlaces: AppState.systems.filter(function (s) { return !s.shown }).length
    property bool typing: false  // klawiatura ekranowa nad listą (TV; na pulpicie jest pole szukania)
    property bool queueing: false
    readonly property bool searchable: AppState.tv
    readonly property int shift: searchable ? 1 : 0  // wiersz „Szukaj” przed filtrami

    readonly property var library: AppState.library
    readonly property var facets: [
        {key: "sort", label: "Sortowanie", now: AppState.settings.sort || "title",
         values: [["title", "Według tytułu"], ["new", "Od najnowszych"], ["old", "Od najstarszych"],
                  ["recent", "Ostatnio grane"], ["time", "Najdłużej grane"], ["size", "Największe"]]},
        {key: "genre", label: "Gatunek", now: library.genre, any: "Wszystkie"},
        {key: "decade", label: "Dekada", now: library.decade, any: "Wszystkie"},
        {key: "players", label: "Liczba graczy", now: library.players, any: "Dowolna"},
        {key: "region", label: "Region", now: library.region, any: "Wszystkie"},
        {key: "developer", label: "Producent", now: library.developer, any: "Wszyscy"},
        {key: "show", label: "Pokazuj gry", now: AppState.settings.show || "all",
         values: [["all", "Wszystkie"], ["installed", "Zainstalowane"], ["missing", "Niezainstalowane"],
                  ["played", "Grane"], ["unplayed", "Niegrane"]]}]
        .filter(function (f) { return f.values || f.now !== "" || library.facet(f.key).length > 0 })
    readonly property var open: facets.find(function (f) { return f.key === facet }) || null

    function valueOf(f) {
        var v = f.values ? f.values.find(function (v) { return v[0] === f.now }) : null
        return v ? v[1] : f.now === "" ? f.any : library.facetLabel(f.key, f.now)
    }
    function valuesOf(f) {
        var list = f.values ? f.values.map(function (v) { return {key: v[0], label: v[1]} })
                            : [{key: "", label: f.any}].concat(library.facet(f.key))
        return list.map(function (v) {
            return {key: v.key, label: v.label, value: v.key === f.now ? "wybrane" : v.games ? "" + v.games : ""} })
    }

    objectName: "libraryFilter"
    title: open ? open.label.toUpperCase() : "FILTRY"
    items: open ? valuesOf(open)
                : (searchable ? [{key: "search", label: "Szukaj tytułu", value: library.search, opens: true}] : [])
                        .concat(facets.map(function (f) { return {key: f.key, label: f.label, value: valueOf(f), opens: true} }))
                        .concat(narrowed ? [{key: "clear", label: "Resetuj widok"}] : [])
                        .concat(hiddenPlaces > 0 ? [{key: "hidden", label: "Ukryte platformy", value: "" + hiddenPlaces, opens: true}] : [])
                        .concat([{key: "queue", label: "Kolejka pobierania", value: AppState.queue.length > 0 ? "" + AppState.queue.length : "pusta", opens: true}])
    onChosen: (key) => {
        if (key === "clear") { AppState.resetView(); current = 0; return }
        if (key === "hidden") { settingsRequested(); return }
        if (key === "search") { typing = true; return }
        if (key === "queue") { queueing = true; return }
        if (!open) { enter(key); return }
        var f = facet
        if (f === "sort" || f === "show") AppState.setSetting("library." + f, key)
        else library[f] = key
        leave()  // po zmianie: „Resetuj widok” wydłuża listę, a to zeruje podświetlenie
    }
    onClosed: open ? leave() : dismissed()

    function enter(key) {
        facet = key
        current = Math.max(0, items.findIndex(function (i) { return i.value === "wybrane" }))
    }
    function leave() {
        var row = facets.findIndex(function (f) { return f.key === facet })
        facet = ""
        current = row + shift
    }

    Loader {
        anchors.fill: parent
        active: filter.queueing
        focus: active
        sourceComponent: QueueMenu {
            size: filter.size
            onDismissed: filter.queueing = false
        }
        onLoaded: item.forceActiveFocus()
        onActiveChanged: if (!active) filter.forceActiveFocus()
    }
    Loader {
        anchors.fill: parent
        active: filter.typing
        focus: active
        sourceComponent: ScreenKeyboard {
            objectName: "screenKeyboard"
            title: "Szukaj tytułu"
            text: filter.library.search
            size: filter.size
            onDone: (text) => { filter.library.search = text.trim(); filter.typing = false }
            onCanceled: filter.typing = false
        }
        onLoaded: item.forceActiveFocus()
        onActiveChanged: if (!active) filter.forceActiveFocus()
    }
}
