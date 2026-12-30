import QtQuick

// Pasek liter (albo lat) pod palec: dotknięcie albo przesunięcie skacze do pierwszej gry w grupie.
Item {
    id: strip
    property var groups: []     // [{label, row}] po kolei (`library.groups`)
    property int row: 0         // zaznaczona gra
    signal picked(int row)

    readonly property int at: {
        var i = groups.length - 1
        while (i > 0 && groups[i].row > strip.row) --i
        return i
    }
    // Za ciasno na wszystkie podpisy: co druga, co trzecia…, ale palec trafia w każdą grupę.
    readonly property real widest: groups.length > 0 && groups[groups.length - 1].label.length > 1 ? 44 : 24
    readonly property int every: Math.max(1, Math.ceil(groups.length * widest / Math.max(1, width)))
    readonly property real cell: groups.length > 0 ? width / groups.length : 0
    height: 44
    visible: groups.length > 1

    function pick(x) {
        var i = Math.max(0, Math.min(groups.length - 1, Math.floor(x / cell)))
        if (i !== at) strip.picked(groups[i].row)
    }
    Accessible.role: Accessible.Slider
    Accessible.name: "Skok do litery" + (at >= 0 ? ": " + groups[at].label : "")
    Accessible.onIncreaseAction: if (at < groups.length - 1) strip.picked(groups[at + 1].row)
    Accessible.onDecreaseAction: if (at > 0) strip.picked(groups[at - 1].row)

    Repeater {
        model: strip.visible ? strip.groups : []
        Text {
            required property int index
            required property var modelData
            visible: index % strip.every === 0 && Math.abs(x + width / 2 - mark.x - mark.width / 2) > (width + mark.width) / 2 + 2
            x: (index + 0.5) * strip.cell - width / 2
            anchors.verticalCenter: parent.verticalCenter
            text: modelData.label
            color: Theme.textMuted
            font.family: Theme.bodyFont
            font.pixelSize: 15
            font.weight: Font.DemiBold
            textFormat: Text.PlainText
        }
    }
    Rectangle {
        id: mark
        objectName: "letterNow"
        readonly property string label: strip.at >= 0 ? strip.groups[strip.at].label : ""
        x: Math.max(0, Math.min(strip.width - width, (strip.at + 0.5) * strip.cell - width / 2))
        y: finger.pressed ? -height - 8 : (strip.height - height) / 2  // pod palcem nie byłoby go widać
        width: now.implicitWidth + (finger.pressed ? 28 : 16)
        height: finger.pressed ? 48 : 26
        radius: 8
        color: Theme.accentPixel
        Text {
            id: now
            anchors.centerIn: parent
            text: mark.label
            color: Theme.background
            font.family: Theme.bodyFont
            font.pixelSize: finger.pressed ? 28 : 15
            font.bold: true
            textFormat: Text.PlainText
        }
    }
    MouseArea {
        id: finger
        anchors.fill: parent
        preventStealing: true
        onPressed: (mouse) => strip.pick(mouse.x)
        onPositionChanged: (mouse) => strip.pick(mouse.x)
    }
}
