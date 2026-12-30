import QtQuick

// Ikona kreskowa paska dotykowego, rysowana ze ścieżki SVG (siatka 24×24). Nazwę dla czytnika ekranu ma przycisk.
Canvas {
    id: icon
    property string name
    property color color: Theme.text
    readonly property var paths: ({
        back: "M15 5l-7 7 7 7", search: "M11 4a7 7 0 1 0 0 14a7 7 0 0 0 0-14M16 16l5 5", filter: "M3 6h18M6 12h12M10 18h4",
        queue: "M12 4v11M7 11l5 5 5-5M5 20h14", settings: "M4 7h10M18 7h2M4 17h2M10 17h10M16 5v4M8 15v4",
        close: "M6 6l12 12M18 6L6 18", favorite: "M12 4l2.4 5.2 5.6.6-4.2 3.8 1.2 5.6-5-2.9-5 2.9 1.2-5.6L4 9.8l5.6-.6z",
        collections: "M4 7h16M4 12h16M4 17h10", series: "M4 8h12v12H4zM8 8V4h12v12h-4", art: "M4 5h16v14H4zM4 16l5-5 4 4 3-3 4 4",
        saves: "M5 4h11l3 3v13H5zM8 4v5h7V4M8 20v-6h8v6", emulator: "M7 8h10a4 4 0 0 1 4 4v3a3 3 0 0 1-5.5 1.5h-7A3 3 0 0 1 3 15v-3a4 4 0 0 1 4-4M8 11v3M6.5 12.5h3",
        uninstall: "M5 7h14M10 7V4h4v3M7 7l1 13h8l1-13", version: "M4 6h10l6 6-6 6H4z", update: "M20 12a8 8 0 1 1-2.5-5.8M20 3v5h-5",
        grid: "M4 4h7v7H4zM13 4h7v7h-7zM4 13h7v7H4zM13 13h7v7h-7z", tv: "M4 6h16v11H4zM9 21h6", computer: "M3 7h18v10H3zM7 14h10M7 11h.01M11 11h.01M15 11h.01",
        arcade: "M9 5a3 3 0 1 0 6 0a3 3 0 1 0-6 0M12 8v6M4 14h16v6H4z",
        exit: "M12 3v8M7 6a8 8 0 1 0 10 0", more: "M5 12h.01M12 12h.01M19 12h.01"
    })
    property bool filled: false
    width: 24
    height: 24
    onNameChanged: requestPaint()
    onColorChanged: requestPaint()
    onFilledChanged: requestPaint()
    onPaint: {
        var c = getContext("2d")
        c.reset()
        c.scale(width / 24, height / 24)
        c.strokeStyle = icon.color
        c.lineWidth = icon.name === "more" ? 3 : 2
        c.lineCap = "round"
        c.lineJoin = "round"
        c.path = paths[icon.name] || ""
        if (icon.filled) { c.fillStyle = icon.color; c.fill() }
        c.stroke()
    }
}
