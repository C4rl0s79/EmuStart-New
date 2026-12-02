import QtQuick

// Kafelek okładki (plakat 3:4). Do etapu 7 bez grafiki: tytuł na Igliwiu. Fokus = obrys Świetlika i lekkie
// powiększenie (tylko transformacja).
Rectangle {
    id: tile

    property string title
    property string system
    property bool focused: false
    property real textSize: 16

    radius: width * 0.06
    antialiasing: true
    color: Theme.surface
    border.color: focused ? Theme.focusRing : Theme.surfaceRaised
    border.width: focused ? Math.max(3, width * 0.025) : 1
    scale: focused ? 1.06 : 1.0
    Behavior on scale { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }

    Text {
        anchors.fill: parent
        anchors.margins: tile.width * 0.08
        text: tile.title
        color: Theme.text
        font.family: Theme.bodyFont
        font.pixelSize: tile.textSize
        font.bold: true
        wrapMode: Text.WordWrap
        elide: Text.ElideRight
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        textFormat: Text.PlainText
    }

    Text {
        anchors.bottom: parent.bottom
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottomMargin: tile.width * 0.06
        text: tile.system
        color: Theme.accentPixel
        font.family: Theme.pixelFont
        font.pixelSize: Math.max(11, tile.textSize * 0.6)
        textFormat: Text.PlainText
    }
}
