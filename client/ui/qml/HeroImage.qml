import QtQuick

// Hero w całości (7-7j): od góry, na całą szerokość, w swoich proporcjach, bez obcinania; dół przechodzi w kolor tła.
Image {
    id: hero
    fillMode: Image.PreserveAspectFit
    verticalAlignment: Image.AlignTop
    asynchronous: true
    sourceSize.width: Math.ceil(width)

    Rectangle {
        width: hero.width
        height: Math.ceil(hero.paintedHeight)
        gradient: Gradient {
            GradientStop { position: 0.55; color: Qt.rgba(Theme.background.r, Theme.background.g, Theme.background.b, 0) }
            GradientStop { position: 1.0; color: Theme.background }
        }
    }
}
