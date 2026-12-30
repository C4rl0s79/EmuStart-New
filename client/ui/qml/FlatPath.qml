import QtQuick

// Tor karuzeli pod palec: okładki płasko i równo obok siebie, środkowa większa. `count` musi być nieparzyste.
Path {
    id: path
    property real w
    property real h
    property real item          // szerokość środkowej pozycji
    property real side: 0.8    // skala sąsiadów
    property real space: 12
    property int count: 7
    readonly property real step: item * side + space
    readonly property real first: item * (1 + side) / 2 + space  // środek pierwszego sąsiada od środka
    readonly property real reach: first + step * (count / 2 - 1)

    startX: w / 2 - reach; startY: h / 2
    PathAttribute { name: "itemScale"; value: path.side }
    PathAttribute { name: "itemAngle"; value: 0 }
    PathAttribute { name: "itemZ"; value: 0 }
    PathPercent { value: 0 }
    PathLine { x: path.w / 2 - path.first; y: path.h / 2 }
    PathAttribute { name: "itemScale"; value: path.side }
    PathAttribute { name: "itemZ"; value: 50 }
    PathPercent { value: 0.5 - 1 / path.count }
    PathLine { x: path.w / 2; y: path.h / 2 }
    PathAttribute { name: "itemScale"; value: 1 }
    PathAttribute { name: "itemZ"; value: 100 }
    PathPercent { value: 0.5 }
    PathLine { x: path.w / 2 + path.first; y: path.h / 2 }
    PathAttribute { name: "itemScale"; value: path.side }
    PathAttribute { name: "itemZ"; value: 50 }
    PathPercent { value: 0.5 + 1 / path.count }
    PathLine { x: path.w / 2 + path.reach; y: path.h / 2 }
    PathAttribute { name: "itemScale"; value: path.side }
    PathAttribute { name: "itemAngle"; value: 0 }
    PathAttribute { name: "itemZ"; value: 0 }
    PathPercent { value: 1 }
}
