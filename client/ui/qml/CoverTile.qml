import QtQuick

// Kafelek okładki (pole 3:4, okładka zawsze w całości i w swoich proporcjach): obraz z lokalnej kopii
// (`image://es/<sha256>`), a bez niego albo przy błędzie odczytu tytuł na Igliwiu. Fokus = obrys Świetlika i lekkie powiększenie (tylko transformacja).
Rectangle {
    id: tile

    property string title
    property string system
    property string cover
    property string gameId      // animacja okładki (7-12); pusty = bez
    property bool still: false  // widok się przewija albo kafelek jest poza ekranem
    property bool focused: false
    property bool named: false  // tytuł także na okładce (7-23: kafelek serii albo kolekcji)
    property bool badge: false  // platforma także na okładce (7-22: serie i kolekcje)
    property bool atTop: false  // okładka przy górnej krawędzi pola zamiast przy dolnej (strona gry)
    readonly property real shownHeight: shown.visible ? shown.paintedHeight + 2 * frame : height
    property real textSize: 16

    radius: width * 0.06
    antialiasing: true
    color: shown.visible ? "transparent" : Theme.surface
    border.color: focused ? Theme.focusRing : Theme.surfaceRaised
    border.width: shown.visible ? 0 : frame
    readonly property Item shown: motion.ready ? motion : art
    readonly property real frame: focused ? Math.max(3, width * 0.025) : 1
    scale: focused ? 1.06 : 1.0
    Behavior on scale { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }

    Image {
        id: art
        objectName: "coverArt"
        anchors.fill: parent
        anchors.margins: tile.frame
        source: tile.cover
        visible: status === Image.Ready && !motion.ready
        asynchronous: true
        cache: true
        fillMode: Image.PreserveAspectFit
        verticalAlignment: tile.atTop ? Image.AlignTop : Image.AlignBottom
        // Rozmiar dekodowania od kafelka, nie od ramki fokusu: zmiana fokusu nie wczytuje obrazu od nowa (miganie).
        sourceSize.width: Math.ceil(tile.width)
        sourceSize.height: Math.ceil(tile.height)
    }
    MotionImage {
        id: motion
        objectName: "coverMotion"
        anchors.fill: art
        gameId: tile.gameId
        title: tile.title
        still: tile.still
        verticalAlignment: tile.atTop ? Image.AlignTop : Image.AlignBottom
        visible: ready
    }
    Rectangle {  // ramka na brzegu okładki, nie pola
        visible: tile.shown.visible
        y: tile.atTop ? 0 : parent.height - height
        anchors.horizontalCenter: parent.horizontalCenter
        width: tile.shown.paintedWidth + 2 * tile.frame
        height: tile.shown.paintedHeight + 2 * tile.frame
        color: "transparent"
        border.color: tile.border.color
        border.width: tile.frame
    }

    Text {
        visible: !tile.shown.visible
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

    Rectangle {
        objectName: "platformBadge"
        visible: tile.badge && tile.shown.visible && tile.system !== ""
        anchors.bottom: parent.bottom
        anchors.bottomMargin: tile.width * 0.05
        anchors.horizontalCenter: parent.horizontalCenter
        width: Math.min(Math.max(badgeText.implicitWidth, tile.named ? nameSize.width : 0) + tile.textSize, tile.width * 0.92)
        height: badgeLines.height + tile.textSize * 0.4
        radius: tile.textSize * 0.35
        color: Theme.background
        border.color: Theme.surfaceRaised
        border.width: 1
        TextMetrics {  // szerokość bez zawijania; `implicitWidth` zawiniętego tekstu zależy od szerokości plakietki
            id: nameSize
            text: tile.title
            font: nameText.font
        }
        Column {
            id: badgeLines
            anchors.centerIn: parent
            width: parent.width - tile.textSize * 0.6
            Text {
                id: nameText
                objectName: "groupName"
                visible: tile.named
                width: parent.width
                text: tile.title
                wrapMode: Text.WordWrap
                maximumLineCount: 2
                elide: Text.ElideRight
                horizontalAlignment: Text.AlignHCenter
                color: Theme.text
                font.family: Theme.bodyFont
                font.pixelSize: tile.textSize * 0.9
                font.bold: true
                textFormat: Text.PlainText
            }
            Text {
                id: badgeText
                width: parent.width
                text: tile.system
                elide: Text.ElideRight
                horizontalAlignment: Text.AlignHCenter
                color: tile.named ? Theme.textMuted : Theme.text
                font.family: Theme.bodyFont
                font.pixelSize: tile.textSize * 0.8
                font.bold: !tile.named
                textFormat: Text.PlainText
            }
        }
    }

    Text {
        visible: !tile.shown.visible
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
