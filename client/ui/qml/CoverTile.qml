import QtQuick

// Kafelek okładki (pole 3:4, okładka zawsze w całości i w swoich proporcjach): obraz z lokalnej kopii
// (`image://es/<sha256>`), a bez niego albo przy błędzie odczytu tytuł na Igliwiu. Fokus = obrys Jesieni i lekkie powiększenie (tylko transformacja).
Rectangle {
    id: tile

    property string title
    property string system
    property string platformLogo: ""  // zamiast nazwy platformy (8-89); pusty = nazwa
    property string cover
    property string gameId      // animacja okładki (7-12); pusty = bez
    property bool still: false  // widok się przewija albo kafelek jest poza ekranem
    property bool focused: false
    property bool named: false  // tytuł także na okładce (7-23: kafelek serii albo kolekcji)
    property bool badge: false  // platforma także na okładce (7-22: serie i kolekcje)
    property real textSize: 16
    property string mark: ""    // „ready” albo „paused” (8-37); znak, nie sam kolor

    radius: width * 0.06
    antialiasing: true
    color: shown.visible ? "transparent" : Theme.surface
    border.color: focused ? Theme.focusRing : Theme.surfaceRaised
    border.width: shown.visible ? 0 : frame
    readonly property Item shown: motion.ready ? motion : art
    readonly property bool logoShown: !named && platformArt.status === Image.Ready
    readonly property real frame: focused ? Math.max(3, Math.min(width * 0.025, AppState.tv && AppState.touch ? 4 : width)) : 1
    scale: focused ? 1.06 : 1.0
    Behavior on scale { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }

    Image {
        id: art
        objectName: "coverArt"
        anchors.fill: parent
        anchors.margins: tile.frame
        source: tile.cover
        visible: status === Image.Ready && motion.opacity < 1  // aż animacja całkiem ją zasłoni
        asynchronous: true
        cache: true
        fillMode: Image.PreserveAspectFit
        verticalAlignment: Image.AlignBottom
        // Rozmiar dekodowania od kafelka, nie od ramki fokusu: zmiana fokusu nie wczytuje obrazu od nowa (miganie).
        // Skok co 64 px: przeciąganie krawędzi okna nie dekoduje okładek przy każdym pikselu.
        sourceSize.width: Math.ceil(tile.width / 64) * 64
        sourceSize.height: Math.ceil(tile.height / 64) * 64
    }
    MotionImage {
        id: motion
        objectName: "coverMotion"
        anchors.fill: art
        gameId: tile.gameId
        title: tile.title
        still: tile.still
        atBottom: true
        visible: ready
    }
    Rectangle {  // ramka na brzegu okładki, nie pola
        visible: tile.shown.visible
        y: parent.height - height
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
        anchors.bottomMargin: tile.logoShown ? platform.height + tile.width * 0.08 : anchors.margins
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
        id: platform
        objectName: "platformBadge"
        visible: tile.system !== "" && (tile.shown.visible ? tile.badge : tile.logoShown)
        anchors.bottom: parent.bottom
        anchors.bottomMargin: tile.logoShown ? tile.frame : tile.width * 0.05
        anchors.horizontalCenter: parent.horizontalCenter
        width: tile.logoShown ? (tile.shown.visible ? tile.shown.paintedWidth : tile.width - 2 * tile.frame)
               : Math.min(Math.max(badgeText.implicitWidth, tile.named ? nameSize.width : 0) + tile.textSize, tile.width * 0.92)
        height: tile.logoShown ? tile.width * 0.2 : badgeLines.height + tile.textSize * 0.4
        radius: tile.logoShown ? 0 : tile.textSize * 0.35
        color: Theme.background
        border.color: Theme.surfaceRaised
        border.width: tile.logoShown ? 0 : 1
        Image {
            id: platformArt
            objectName: "platformArt"
            anchors.fill: parent
            anchors.margins: parent.height * 0.18
            visible: tile.logoShown
            source: tile.named ? "" : tile.platformLogo
            // Od kafelka, nie od paska: przed wczytaniem pasek ma jeszcze rozmiar napisu.
            sourceSize: Qt.size(Math.ceil(tile.width / 32) * 32, Math.ceil(tile.width * 0.2 / 16) * 16)
            fillMode: Image.PreserveAspectFit
            asynchronous: true
        }
        TextMetrics {  // szerokość bez zawijania; `implicitWidth` zawiniętego tekstu zależy od szerokości plakietki
            id: nameSize
            text: tile.title
            font: nameText.font
        }
        Column {
            id: badgeLines
            visible: !tile.logoShown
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

    Rectangle {
        objectName: "statusMark"
        visible: tile.mark !== ""
        anchors.right: parent.right
        anchors.rightMargin: tile.width * 0.05
        y: (tile.shown.visible ? parent.height - tile.shown.paintedHeight : 0) + tile.width * 0.05
        width: Math.max(height, markText.implicitWidth + tile.textSize * 0.7)
        height: tile.textSize * 1.4
        radius: height / 2
        color: Theme.background
        border.color: Theme.accentPixel
        border.width: 1
        Text {
            id: markText
            anchors.centerIn: parent
            text: tile.mark === "ready" ? "✓" : "Wstrzymana"
            color: Theme.text
            font.family: Theme.bodyFont
            font.pixelSize: tile.textSize * 0.8
            font.bold: true
            textFormat: Text.PlainText
        }
    }

    Text {
        visible: !tile.shown.visible && !tile.logoShown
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
