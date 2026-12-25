import QtQuick

// Hero w całości (7-7j): od góry, na całą szerokość, w swoich proporcjach, bez obcinania i bez niczego na wierzchu.
// Przejście w kolor tła zaczyna się pod dolną krawędzią i idzie w dół (7-33): to jej własne kolory, coraz ciemniejsze.
Item {
    id: hero

    property alias source: still_.source
    property alias status: still_.status
    property alias paintedWidth: still_.paintedWidth
    property alias paintedHeight: still_.paintedHeight
    implicitWidth: still_.implicitWidth
    implicitHeight: still_.implicitHeight

    property string gameId  // animowane tło (7-12); pusty = bez
    property string title
    property int year: 0
    property bool still: false
    readonly property bool ready: status === Image.Ready || motion.ready
    readonly property int shownHeight: Math.ceil(motion.ready ? motion.paintedHeight : still_.status === Image.Ready ? still_.paintedHeight : 0)

    Item {
        id: picture
        anchors.fill: parent
        Image {
            id: still_
            anchors.fill: parent
            fillMode: Image.PreserveAspectFit
            verticalAlignment: Image.AlignTop
            asynchronous: true
            sourceSize.width: Math.ceil(width)
        }
        Rectangle {  // wyższe tło statyczne nie wystaje spod animowanego
            visible: motion.ready && motion.opacity === 1
            width: hero.width
            height: Math.ceil(still_.paintedHeight)
            color: Theme.background
        }
        MotionImage {
            id: motion
            objectName: "heroMotion"
            anchors.fill: parent
            kind: "hero"
            gameId: hero.gameId
            title: hero.title
            year: hero.year
            still: hero.still
            atTop: true
        }
    }
    Item {
        objectName: "heroFade"
        visible: hero.shownHeight > 0 && height > 0
        y: hero.shownHeight
        width: hero.width
        height: Math.max(0, Math.min(hero.height - y, hero.height * 0.3))
        ShaderEffectSource {
            anchors.fill: parent
            sourceItem: picture
            sourceRect: Qt.rect(0, Math.max(0, hero.shownHeight - 6), hero.width, 4)
            textureSize: Qt.size(32, 1)  // rozmyte kolory krawędzi zamiast pionowych smug
            smooth: true
        }
        Rectangle {
            anchors.fill: parent
            gradient: Gradient {
                GradientStop { position: 0.0; color: Qt.rgba(Theme.background.r, Theme.background.g, Theme.background.b, 0) }
                GradientStop { position: 1.0; color: Theme.background }
            }
        }
    }
}
