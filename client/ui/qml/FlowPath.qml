import QtQuick

// Tor karuzeli (Cover Flow): środek na wprost, sąsiedzi obróceni i mniejsi. `gap` = odstęp pierwszego sąsiada od
// środka, jako część szerokości.
Path {
    id: path
    property real w
    property real h
    property real gap: 0.08
    property real side: 0.85  // skala pierwszego sąsiada
    property real far: 0.6    // skala na brzegu
    property real before: 0.5 - gap  // jaka część pozycji leży przed pierwszym sąsiadem

    startX: 0; startY: h / 2
    PathAttribute { name: "itemScale"; value: path.far }
    PathAttribute { name: "itemAngle"; value: 55 }
    PathAttribute { name: "itemZ"; value: 0 }
    PathPercent { value: 0 }
    PathLine { x: path.w * (0.5 - path.gap); y: path.h / 2 }
    PathAttribute { name: "itemScale"; value: path.side }
    PathAttribute { name: "itemAngle"; value: 40 }
    PathAttribute { name: "itemZ"; value: 50 }
    PathPercent { value: path.before }
    PathLine { x: path.w * 0.5; y: path.h / 2 }
    PathAttribute { name: "itemScale"; value: 1.0 }
    PathAttribute { name: "itemAngle"; value: 0 }
    PathAttribute { name: "itemZ"; value: 100 }
    PathPercent { value: 0.5 }
    PathLine { x: path.w * (0.5 + path.gap); y: path.h / 2 }
    PathAttribute { name: "itemScale"; value: path.side }
    PathAttribute { name: "itemAngle"; value: -40 }
    PathAttribute { name: "itemZ"; value: 50 }
    PathPercent { value: 1 - path.before }
    PathLine { x: path.w; y: path.h / 2 }
    PathAttribute { name: "itemScale"; value: path.far }
    PathAttribute { name: "itemAngle"; value: -55 }
    PathAttribute { name: "itemZ"; value: 0 }
    PathPercent { value: 1 }
}
