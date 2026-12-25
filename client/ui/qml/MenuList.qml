import QtQuick

// Przewijana lista wierszy z nagłówkami grup: [{key, label, value, group, cycles, opens}]. Fokus i klawisze ma rodzic.
ListView {
    id: list

    property var items: []
    property real size: 24
    property bool active: true
    property int hovered: -1  // wiersz pod myszą
    signal activated(int index)

    model: items.length
    clip: true
    boundsBehavior: Flickable.StopAtBounds
    keyNavigationEnabled: false
    highlightFollowsCurrentItem: false
    onCurrentIndexChanged: wheel.follow()
    SmoothWheel { id: wheel; target: list }
    spacing: size * 0.15
    delegate: Column {
        id: entry
        required property int index
        readonly property var item: list.items[index] || ({})
        width: list.width
        Text {
            readonly property string group: entry.item.group || ""
            visible: group !== "" && (entry.index === 0 || (list.items[entry.index - 1] || {}).group !== group)
            text: group.toUpperCase()
            leftPadding: list.size
            topPadding: entry.index === 0 ? 0 : list.size * 0.7
            bottomPadding: list.size * 0.3
            color: Theme.accentPixel
            font.family: Theme.bodyFont
            font.weight: Font.DemiBold
            font.pixelSize: list.size * 0.85
            textFormat: Text.PlainText
        }
        MenuRow {
            objectName: "row_" + (entry.item.key || "")
            width: parent.width
            size: list.size
            label: entry.item.label || ""
            value: entry.item.value || ""
            cycles: entry.item.cycles === true
            opens: entry.item.opens === true
            focused: list.active && list.currentIndex === entry.index
            onHoveringChanged: if (hovering) list.hovered = entry.index; else if (list.hovered === entry.index) list.hovered = -1
            onActivated: { list.currentIndex = entry.index; list.activated(entry.index) }
        }
    }
    Rectangle {  // pasek przewijania: widać, że lista ma ciąg dalszy
        parent: list
        visible: list.contentHeight > list.height + 1
        x: list.width - width
        y: list.height * list.visibleArea.yPosition
        width: list.size * 0.2
        height: list.height * list.visibleArea.heightRatio
        radius: width / 2
        color: Theme.textMuted
    }
}
