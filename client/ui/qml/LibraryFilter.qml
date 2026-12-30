import QtQuick

// Filtry i sortowanie biblioteki, wspólne dla pulpitu i TV: lista filtrów, A otwiera wartości z liczbą gier, wybór od
// razu zmienia bibliotekę i wraca do listy. B cofa o poziom. Tu jest tylko to, co zawęża
// albo układa listę gier (8-87). Filtry są zapamiętane osobno dla każdej platformy, sortowanie i „Pokazuj” są wspólne.
MoreMenu {
    id: filter

    property string facet: ""  // otwarty filtr; pusty = lista filtrów
    property bool searching: false  // otwarte lupą: po szukaniu od razu z powrotem do gier
    signal dismissed()
    readonly property bool narrowed: library.activeFilters > 0 || library.search !== "" || (AppState.settings.show || "all") !== "all"
    property bool typing: searching  // klawiatura ekranowa nad listą (TV; na pulpicie jest pole szukania)
    readonly property bool searchable: AppState.tv

    readonly property var library: AppState.library
    readonly property var facets: [
        {key: "show", label: "Pokazuj gry", now: AppState.settings.show || "all",
         values: [["all", "Wszystkie"], ["installed", "Zainstalowane"], ["missing", "Niezainstalowane"],
                  ["played", "Grane"], ["unplayed", "Niegrane"]]},
        {key: "sort", label: "Sortowanie", now: AppState.settings.sort || "title",
         values: [["title", "Według tytułu"], ["new", "Od najnowszych"], ["old", "Od najstarszych"],
                  ["recent", "Ostatnio grane"], ["time", "Najdłużej grane"], ["size", "Największe"]]},
        {key: "platform", label: "Platforma", now: library.platform, any: "Wszystkie"},
        {key: "genre", label: "Gatunek", now: library.genre, any: "Wszystkie"},
        {key: "decade", label: "Dekada", now: library.decade, any: "Wszystkie"},
        {key: "players", label: "Liczba graczy", now: library.players, any: "Dowolna"},
        {key: "region", label: "Region", now: library.region, any: "Wszystkie"},
        {key: "developer", label: "Producent", now: library.developer, any: "Wszyscy"}]
        .filter(function (f) { return f.values || f.now !== "" || library.facet(f.key).length > 0 })
    readonly property var rows: facets.map(function (f) { return {key: f.key, label: f.label, value: valueOf(f), opens: true} })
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
    centered: true
    title: open ? open.label.toUpperCase() : "FILTRY"
    items: open ? valuesOf(open)
                : rows.slice(0, 1)
                        .concat(searchable ? [{key: "search", label: "Szukaj tytułu", value: library.search, opens: true}] : [], rows.slice(1))
                        .concat(narrowed ? [{key: "clear", label: "Resetuj widok"}] : [])
    onChosen: (key) => {
        if (key === "clear") { AppState.resetView(); current = 0; return }
        if (key === "search") { typing = true; return }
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
        var left = facet
        facet = ""
        current = Math.max(0, items.findIndex(function (i) { return i.key === left }))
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
            onDone: (text) => { filter.library.search = text.trim(); filter.typing = false; filter.current = 1; if (filter.searching) filter.dismissed() }  // nowy wiersz „Resetuj widok” zeruje podświetlenie
            onCanceled: { filter.typing = false; if (filter.searching) filter.dismissed() }
        }
        onLoaded: item.forceActiveFocus()
        onActiveChanged: if (!active) filter.forceActiveFocus()
    }
}
