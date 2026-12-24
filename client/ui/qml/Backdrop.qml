import QtQuick

// Tło ekranu: grafika gry (hero) albo, gdy jej nie ma, rozmyty salon gier. Przyciemnienie trzyma tekst czytelny.
Item {
    id: back

    property string picture: ""
    property alias gameId: image.gameId
    property alias title: image.title
    property alias year: image.year
    readonly property bool own: image.ready || (picture !== "" && image.status !== Image.Error)
    function shade(a) { return Qt.rgba(Theme.background.r, Theme.background.g, Theme.background.b, a) }

    Image {
        objectName: "hall"
        anchors.fill: parent
        visible: !back.own
        source: "qrc:/emustart/hall-backdrop.jpg"
        fillMode: Image.PreserveAspectCrop
        asynchronous: true
        opacity: 0.4
    }
    HeroImage {
        id: image
        objectName: "backdropPicture"
        anchors.fill: parent
        source: back.picture
        opacity: ready ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: 250 } }
    }
    Rectangle {
        anchors.fill: parent
        gradient: Gradient {
            GradientStop { position: 0.0; color: back.shade(0.4) }
            GradientStop { position: 0.6; color: back.shade(0.45) }
            GradientStop { position: 1.0; color: Theme.background }
        }
    }
}
