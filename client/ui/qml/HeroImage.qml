import QtQuick

// Hero w całości (7-7j): od góry, na całą szerokość, w swoich proporcjach, bez obcinania; dół przechodzi w kolor tła.
Image {
    id: hero
    property string gameId  // animowane tło (7-12); pusty = bez
    property string title
    property int year: 0
    property bool still: false
    readonly property bool ready: status === Image.Ready || motion.ready
    fillMode: Image.PreserveAspectFit
    verticalAlignment: Image.AlignTop
    asynchronous: true
    sourceSize.width: Math.ceil(width)

    Rectangle {  // wyższe tło statyczne nie wystaje spod animowanego
        visible: motion.ready
        width: hero.width
        height: Math.ceil(hero.paintedHeight)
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
        verticalAlignment: Image.AlignTop
    }
    Rectangle {
        width: hero.width
        height: Math.ceil(motion.ready ? motion.paintedHeight : hero.paintedHeight)
        gradient: Gradient {
            GradientStop { position: 0.55; color: Qt.rgba(Theme.background.r, Theme.background.g, Theme.background.b, 0) }
            GradientStop { position: 1.0; color: Theme.background }
        }
    }
}
