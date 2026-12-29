import QtQuick

// Wiersz listy opcji (ustawienia, „Więcej…” na karcie gry): nazwa po lewej, wartość po prawej. Fokus trzyma rodzic.
Rectangle {
    id: row

    property string label
    property string value: ""
    property bool cycles: false    // wartość zmieniana w lewo/prawo
    property bool opens: false     // otwiera kolejne okno
    property bool focused: false
    property bool selected: false  // wybrany dział, gdy fokus jest po prawej
    property real size: 24
    readonly property bool hovering: mouse.containsMouse
    signal activated()
    Accessible.role: Accessible.ListItem
    Accessible.name: value === "" ? label : label + ", " + value
    Accessible.selectable: true
    Accessible.selected: selected || focused
    Accessible.onPressAction: row.activated()

    implicitHeight: size * 2.5
    radius: size * 0.4
    color: focused ? Theme.surfaceRaised : selected ? Theme.secondary : "transparent"
    border.color: focused ? Theme.focusRing : "transparent"
    border.width: Math.max(2, size * 0.13)

    Rectangle {  // wybór widoczny nie tylko kolorem
        visible: row.selected && !row.focused
        y: (row.height - height) / 2
        width: row.size * 0.2
        height: row.size * 1.3
        radius: width / 2
        color: Theme.accentPixel
    }
    Text {
        id: name
        objectName: "rowLabel"
        anchors.verticalCenter: parent.verticalCenter
        x: row.size
        width: Math.min(implicitWidth, row.width - row.size * 2)
        elide: Text.ElideRight
        text: row.label
        color: Theme.text
        font.family: Theme.bodyFont
        font.weight: row.focused || row.selected ? Font.DemiBold : Font.Normal
        font.pixelSize: row.size
        textFormat: Text.PlainText
    }
    Text {
        objectName: "rowValue"
        anchors.verticalCenter: parent.verticalCenter
        anchors.right: parent.right
        anchors.rightMargin: row.size
        width: Math.max(0, Math.min(implicitWidth, row.width - name.width - row.size * 3))
        elide: Text.ElideMiddle
        horizontalAlignment: Text.AlignRight
        text: row.cycles && row.focused ? "‹  " + row.value + "  ›" : row.opens ? row.value + "   ›" : row.value
        color: row.selected && !row.focused ? Theme.text : row.cycles ? Theme.accentPixel : Theme.textMuted
        font.family: Theme.bodyFont
        font.pixelSize: row.size
        textFormat: Text.PlainText
    }
    MouseArea {
        id: mouse
        hoverEnabled: enabled
        anchors.fill: parent
        enabled: !AppState.tv
        onClicked: row.activated()
    }
}
