import QtQuick
import EmuStart

// Wybór folderu na telefonie i tablecie, palcem albo padem (A2-3). Windows ma własne okno systemu.
MoreMenu {
    id: browser
    property string start: ""
    property var read: (path) => AppState.browseFolders(path)
    property var place: read(start)
    signal picked(string path)

    function shown(path) {
        var i = place.roots.findIndex(function (r) { return path === r || path.startsWith(r + "/") })
        return i < 0 ? path : (i === 0 ? "Pamięć urządzenia" : "Karta pamięci") + path.substring(place.roots[i].length)
    }

    centered: true
    title: "WYBIERZ FOLDER"
    note: place.path === "" ? "Wybierz pamięć." : shown(place.path)
    items: (place.path === "" ? [] : [{key: "=", label: "Użyj tego folderu"}, {key: "^", label: "Folder wyżej"}])
        .concat(place.folders.map(function (f) {
            return {key: f, label: place.path === "" ? shown(f) : f.substring(f.lastIndexOf("/") + 1), opens: true}
        }))
    onChosen: (key) => {
        if (key === "=") { picked(place.path); return }
        place = read(key === "^" ? place.parent : key)
        current = 0
    }
}
