import QtQuick

// Tło ekranu: grafika gry (hero) albo, gdy jej nie ma, rozmyty salon gier. Przyciemnienie trzyma tekst czytelny.
Item {
    id: back

    property string picture: ""
    property bool fadeLeft: false  // tło zaczyna się w środku ekranu: miękka lewa krawędź
    readonly property bool own: picture !== "" && image.status !== Image.Error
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
    Image {
        id: image
        objectName: "backdropPicture"
        anchors.fill: parent
        source: back.picture
        fillMode: Image.PreserveAspectCrop
        asynchronous: true
        sourceSize.width: Math.ceil(back.width)
        opacity: status === Image.Ready ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: 250 } }
    }
    Rectangle {
        anchors.fill: parent
        gradient: Gradient {
            GradientStop { position: 0.0; color: back.shade(back.fadeLeft ? 0.25 : 0.4) }
            GradientStop { position: 0.6; color: back.shade(back.fadeLeft ? 0.75 : 0.45) }
            GradientStop { position: 1.0; color: Theme.background }
        }
    }
    Rectangle {
        visible: back.fadeLeft
        width: parent.width * 0.5
        height: parent.height
        gradient: Gradient {
            orientation: Gradient.Horizontal
            GradientStop { position: 0.0; color: Theme.background }
            GradientStop { position: 1.0; color: back.shade(0) }
        }
    }
}
