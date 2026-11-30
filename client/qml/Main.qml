import QtQuick

// Stub okna klienta (Etap 2). Widoki, profile Desktop/TV i motyw dojdą w Etapie 4 (moduł es_ui).
Window {
    id: root

    width: 1280
    height: 720
    visible: true
    title: "EmuStart"
    color: "#101418"

    Text {
        anchors.centerIn: parent
        color: "#e6e9ee"
        font.pixelSize: 32
        text: "EmuStart"
    }
}
