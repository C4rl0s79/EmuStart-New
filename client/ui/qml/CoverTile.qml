import QtQuick

// Kafelek okładki (plakat 3:4): obraz z lokalnej kopii (`image://es/<sha256>`), a bez niego albo przy błędzie
// odczytu tytuł na Igliwiu. Fokus = obrys Świetlika i lekkie powiększenie (tylko transformacja).
Rectangle {
    id: tile

    property string title
    property string system
    property string cover
    property bool focused: false
    property real textSize: 16

    radius: width * 0.06
    antialiasing: true
    color: Theme.surface
    border.color: focused ? Theme.focusRing : Theme.surfaceRaised
    border.width: focused ? Math.max(3, width * 0.025) : 1
    scale: focused ? 1.06 : 1.0
    Behavior on scale { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }

    Image {
        id: art
        objectName: "coverArt"
        anchors.fill: parent
        anchors.margins: tile.border.width
        source: tile.cover
        visible: status === Image.Ready
        asynchronous: true
        cache: true
        fillMode: Image.PreserveAspectCrop
        // Rozmiar dekodowania od kafelka, nie od ramki fokusu: zmiana fokusu nie wczytuje obrazu od nowa (miganie).
        sourceSize.width: Math.ceil(tile.width)
        sourceSize.height: Math.ceil(tile.height)
    }

    Text {
        visible: !art.visible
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
        visible: !art.visible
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
