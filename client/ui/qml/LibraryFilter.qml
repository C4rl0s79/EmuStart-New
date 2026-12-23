import QtQuick

// Filtry i sortowanie biblioteki, wspólne dla pulpitu i TV: lista filtrów, A otwiera wartości z liczbą gier, wybór od
// razu zmienia bibliotekę i wraca do listy. B cofa o poziom. Filtry działają do zamknięcia programu, sortowanie i
// „Pokazuj” są w ustawieniach.
MoreMenu {
    id: filter

    property string facet: ""  // otwarty filtr; pusty = lista filtrów
    signal dismissed()

    readonly property var library: AppState.library
    readonly property var facets: [
        {key: "sort", label: "Sortowanie", now: AppState.settings.sort || "title",
         values: [["title", "Według tytułu"], ["new", "Od najnowszych"], ["old", "Od najstarszych"]]},
        {key: "genre", label: "Gatunek", now: library.genre, any: "Wszystkie"},
        {key: "decade", label: "Dekada", now: library.decade, any: "Wszystkie"},
        {key: "players", label: "Liczba graczy", now: library.players, any: "Dowolna"},
        {key: "show", label: "Pokazuj gry", now: AppState.settings.show || "all",
         values: [["all", "Wszystkie"], ["installed", "Zainstalowane"], ["missing", "Niezainstalowane"]]}]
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
                : facets.map(function (f) { return {key: f.key, label: f.label, value: valueOf(f), opens: true} })
                        .concat(library.activeFilters > 0 ? [{key: "clear", label: "Wyczyść filtry"}] : [])
    onChosen: (key) => {
        if (key === "clear") { library.clearFilters(); current = 0; return }
        if (!open) { enter(key); return }
        var f = facet
        leave()
        if (f === "sort" || f === "show") AppState.setSetting("library." + f, key)
        else library[f] = key
    }
    onClosed: open ? leave() : dismissed()

    function enter(key) {
        facet = key
        current = Math.max(0, items.findIndex(function (i) { return i.value === "wybrane" }))
    }
    function leave() {
        var row = facets.findIndex(function (f) { return f.key === facet })
        facet = ""
        current = row
    }
}
