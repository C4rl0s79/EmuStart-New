import QtQuick

// Co zawęża listę gier na pulpicie (8-37): każdy filtr da się zdjąć osobno, a „Resetuj widok” zdejmuje wszystkie.
ButtonRow {
    id: chips

    signal removed()
    readonly property var library: AppState.library
    readonly property var shows: ({installed: "Zainstalowane", missing: "Niezainstalowane", played: "Grane", unplayed: "Niegrane"})
    readonly property var active: (library.search !== "" ? [{key: "search", label: "Szukasz: " + library.search}] : [])
        .concat(shows[AppState.settings.show] ? [{key: "show", label: shows[AppState.settings.show]}] : [])
        .concat([["platform", library.platform], ["genre", library.genre], ["decade", library.decade], ["players", library.players], ["region", library.region], ["developer", library.developer]]
                .filter(function (f) { return f[1] !== "" })
                .map(function (f) { return {key: f[0], label: library.facetLabel(f[0], f[1])} }))

    function drop(key) {
        if (key === "show") AppState.setSetting("library.show", "all")
        else library[key] = ""
        removed()
    }

    visible: active.length > 0
    height: visible ? implicitHeight : 0
    Repeater {
        model: chips.active
        ActionButton {
            required property var modelData
            objectName: "chip_" + modelData.key
            primary: false
            quiet: true
            size: 15
            text: modelData.label + "  ✕"
            onActivated: chips.drop(modelData.key)
        }
    }
    ActionButton {
        objectName: "resetView"
        primary: false
        size: 15
        text: "Resetuj widok"
        onActivated: { AppState.resetView(); chips.removed() }
    }
    Text {
        objectName: "viewCount"
        text: "Pozycji: " + chips.library.count
        height: 24
        verticalAlignment: Text.AlignVCenter
        color: Theme.textMuted
        font.family: Theme.bodyFont
        font.pixelSize: 15
        textFormat: Text.PlainText
    }
}
